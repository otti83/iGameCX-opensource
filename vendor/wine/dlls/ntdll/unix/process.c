/*
 * NT process handling
 *
 * Copyright 1996-1998 Marcus Meissner
 * Copyright 2018, 2020 Alexandre Julliard
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#ifdef __APPLE__
#include <dlfcn.h>
#endif
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <execinfo.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/time.h>
#ifdef HAVE_SYS_TIMES_H
# include <sys/times.h>
#endif
#include <sys/types.h>
#include <sys/wait.h>
#ifdef HAVE_SYS_SYSCTL_H
# include <sys/sysctl.h>
#endif
#ifdef HAVE_SYS_PARAM_H
# include <sys/param.h>
#endif
#ifdef HAVE_SYS_QUEUE_H
# include <sys/queue.h>
#endif
#ifdef HAVE_SYS_USER_H
# include <sys/user.h>
#endif
#ifdef HAVE_LIBPROCSTAT_H
# include <libprocstat.h>
#endif
#include <unistd.h>
#ifdef HAVE_MACH_MACH_H
# include <mach/mach.h>
#endif
#ifdef __APPLE__
# include <TargetConditionals.h>
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"
#include "winioctl.h"
#include "ddk/ntddk.h"
#include "unix_private.h"
#include "wine/condrv.h"
#include "wine/server.h"
#include "wine/debug.h"
#include "wine/igamecx_role_census.h"

WINE_DEFAULT_DEBUG_CHANNEL(process);


static ULONG execute_flags = MEM_EXECUTE_OPTION_DISABLE;

static UINT process_error_mode;
ULONG process_cookie = 0xdeadbeef;

static int igx_role_census_enabled(void)
{
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
    const char *value = getenv( "IGAMECX_SIM_STEAM_ROLE_CENSUS" );
    return value && !strcmp( value, "1" );
#else
    return 0;
#endif
}

static struct igx_wait_snapshot *wait_snapshot;
static uint64_t wait_snapshot_calls, wait_snapshot_value, wait_snapshot_call;

void igx_wait_snapshot_init(void)
{
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
    const char *enabled, *directory;
    struct stat st;
    struct igx_wait_snapshot *map;
    char leaf[48];
    int dir, fd, saved_errno = errno;
    enabled = getenv( "IGAMECX_SIM_WAIT_SNAPSHOT" );
    directory = getenv( "IGAMECX_SIM_WAIT_SNAPSHOT_DIRECTORY" );
    if (!enabled || strcmp( enabled, "1" ) || !directory || directory[0] != '/')
    { errno = saved_errno; return; }
    if ((dir = open( directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC )) < 0)
    { errno = saved_errno; return; }
    if (fstat( dir, &st ) || st.st_uid != getuid() || (st.st_mode & 0777) != 0700)
    { close( dir ); errno = saved_errno; return; }
    snprintf( leaf, sizeof(leaf), "%u.wait", (unsigned int)getpid() );
    fd = openat( dir, leaf, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600 );
    close( dir );
    if (fd < 0) { errno = saved_errno; return; }
    if (fstat( fd, &st ) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
        fchmod( fd, 0600 ) || ftruncate( fd, sizeof(*map) ))
    { close( fd ); errno = saved_errno; return; }
    map = mmap( NULL, sizeof(*map), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0 );
    close( fd );
    if (map == MAP_FAILED) { errno = saved_errno; return; }
    map->host_pid = getpid();
    map->main_tid = (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread;
    __atomic_store_n( &map->magic, IGX_WAIT_MAGIC, __ATOMIC_SEQ_CST );
    wait_snapshot_calls = wait_snapshot_value = wait_snapshot_call = 0;
    __atomic_store_n( &wait_snapshot, map, __ATOMIC_RELEASE );
    errno = saved_errno;
#endif
}

struct igx_wait_scope igx_wait_snapshot_begin( unsigned int api, const void *timeout )
{
    struct igx_wait_scope scope = {0};
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
    struct igx_wait_snapshot *map = __atomic_load_n( &wait_snapshot, __ATOMIC_ACQUIRE );
    if (!map || process_exiting || map->host_pid != getpid() ||
        map->main_tid != (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread) return scope;
    scope.previous_value = wait_snapshot_value;
    scope.previous_call = wait_snapshot_call;
    scope.value = api | UINT64_C(0x100) | ((uint64_t)(timeout ? 2 : 1) << 16);
    scope.call_id = ++wait_snapshot_calls;
    wait_snapshot_value = scope.value;
    wait_snapshot_call = scope.call_id;
    igx_wait_publish( map, scope.call_id, scope.value );
#endif
    return scope;
}

void igx_wait_snapshot_end( struct igx_wait_scope scope, NTSTATUS status )
{
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
    struct igx_wait_snapshot *map = __atomic_load_n( &wait_snapshot, __ATOMIC_ACQUIRE );
    if (!scope.call_id || process_exiting || !map || map->host_pid != getpid() ||
        map->main_tid != (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread) return;
    if (((scope.previous_value >> 8) & 255) == 1)
    {
        wait_snapshot_value = scope.previous_value;
        wait_snapshot_call = scope.previous_call;
    }
    else
    {
        wait_snapshot_value = (scope.value & UINT64_C(0x00ff00ff)) | UINT64_C(0x200) |
                              ((uint64_t)(uint32_t)status << 32);
        wait_snapshot_call = scope.call_id;
    }
    igx_wait_publish( map, wait_snapshot_call, wait_snapshot_value );
#endif
}

#if defined(__APPLE__) && TARGET_OS_SIMULATOR
static pthread_once_t role_sink_once = PTHREAD_ONCE_INIT;
static FILE *role_sink;
static unsigned int role_sink_records;

static void init_role_sink(void)
{
    const char *directory = getenv( "IGAMECX_SIM_ROLE_DIRECTORY" );
    char path[4096];
    struct stat st;
    int fd, len;
    if (!directory || directory[0] != '/') return;
    if (lstat( directory, &st ) || !S_ISDIR( st.st_mode ) ||
        st.st_uid != getuid() || (st.st_mode & 0777) != 0700) return;
    len = snprintf( path, sizeof(path), "%s/%u.role", directory, (unsigned int)getpid() );
    if (len < 0 || len >= sizeof(path)) return;
    fd = open( path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600 );
    if (fd == -1) return;
    if (fstat( fd, &st ) || !S_ISREG( st.st_mode ) || st.st_nlink != 1 || fchmod( fd, 0600 ))
    {
        close( fd );
        return;
    }
    role_sink = fdopen( fd, "w" );
    if (!role_sink) close( fd );
    else setvbuf( role_sink, NULL, _IONBF, 0 );
}
#endif

FILE *igx_role_census_private_stream(void)
{
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
    unsigned int count;

    if (!igx_role_census_enabled()) return NULL;
    pthread_once( &role_sink_once, init_role_sink );
    count = __atomic_load_n( &role_sink_records, __ATOMIC_RELAXED );
    do
    {
        if (count >= 255) return NULL;
    } while (!__atomic_compare_exchange_n( &role_sink_records, &count, count + 1, FALSE,
                                           __ATOMIC_RELAXED, __ATOMIC_RELAXED ));
    return role_sink;
#else
    return NULL;
#endif
}

FILE *igx_role_census_private_terminal_stream(void)
{
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
    unsigned int count;

    if (!igx_role_census_enabled()) return NULL;
    pthread_once( &role_sink_once, init_role_sink );
    count = __atomic_load_n( &role_sink_records, __ATOMIC_RELAXED );
    do
    {
        if (count >= 256) return NULL;
    } while (!__atomic_compare_exchange_n( &role_sink_records, &count, count + 1, FALSE,
                                           __ATOMIC_RELAXED, __ATOMIC_RELAXED ));
    return role_sink;
#else
    return NULL;
#endif
}

static void igx_role_census_spawn_allocated( const RTL_USER_PROCESS_PARAMETERS *params,
                                             ULONG child_pid )
{
    struct igx_role_metadata metadata;
    unsigned int caller_pid;
    FILE *stream;
    if (!igx_role_census_enabled()) return;
    if (!(stream = igx_role_census_private_stream())) return;
    metadata = igx_role_classify( (const uint16_t *)params->ImagePathName.Buffer,
                                  params->ImagePathName.Length,
                                  (const uint16_t *)params->CommandLine.Buffer,
                                  params->CommandLine.Length );
    caller_pid = (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess;
    igx_role_write_spawn( stream, (unsigned int)getpid(), (unsigned int)getppid(), caller_pid,
                          (unsigned int)child_pid, &metadata );
}

static void igx_role_spawn_progress( ULONG child_pid, const char *step, NTSTATUS status, BOOL success )
{
    int saved_errno = errno;
    FILE *stream = igx_role_census_private_stream();
    if (stream)
        fprintf( stream, "[igx-role-v1] phase=spawn-progress host-pid=%u caller-wine-pid=%u "
                 "child-wine-pid=%u step=%s status=%08x success=%u\n",
                 (unsigned int)getpid(), (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                 (unsigned int)child_pid, step, (unsigned int)status, !!success );
    errno = saved_errno;
}

static char **build_argv( const UNICODE_STRING *cmdline, int reserved )
{
    char **argv, *arg, *src, *dst;
    int argc, in_quotes = 0, bcount = 0, len = cmdline->Length / sizeof(WCHAR);

    if (!(src = malloc( len * 3 + 1 ))) return NULL;
    len = ntdll_wcstoumbs( cmdline->Buffer, len, src, len * 3, FALSE );
    src[len++] = 0;

    argc = reserved + 2 + len / 2;
    argv = malloc( argc * sizeof(*argv) + len );
    arg = dst = (char *)(argv + argc);
    argc = reserved;
    while (*src)
    {
        if ((*src == ' ' || *src == '\t') && !in_quotes)
        {
            /* skip the remaining spaces */
            while (*src == ' ' || *src == '\t') src++;
            if (!*src) break;
            /* close the argument and copy it */
            *dst++ = 0;
            argv[argc++] = arg;
            /* start with a new argument */
            arg = dst;
            bcount = 0;
        }
        else if (*src == '\\')
        {
            *dst++ = *src++;
            bcount++;
        }
        else if (*src == '"')
        {
            if ((bcount & 1) == 0)
            {
                /* Preceded by an even number of '\', this is half that
                 * number of '\', plus a '"' which we discard.
                 */
                dst -= bcount / 2;
                src++;
                if (in_quotes && *src == '"') *dst++ = *src++;
                else in_quotes = !in_quotes;
            }
            else
            {
                /* Preceded by an odd number of '\', this is half that
                 * number of '\' followed by a '"'
                 */
                dst -= bcount / 2 + 1;
                *dst++ = *src++;
            }
            bcount = 0;
        }
        else  /* a regular character */
        {
            *dst++ = *src++;
            bcount = 0;
        }
    }
    *dst = 0;
    argv[argc++] = arg;
    argv[argc] = NULL;
    return argv;
}


/***********************************************************************
 *           get_non_pe_file_info
 */
static NTSTATUS get_non_pe_file_info( int fd, struct pe_image_info *info )
{
    union
    {
        struct
        {
            unsigned char magic[4];
            unsigned char class;
            unsigned char data;
            unsigned char version;
            unsigned char ignored1[9];
            unsigned short type;
            unsigned short machine;
            unsigned char ignored2[8];
            unsigned int phoff;
            unsigned char ignored3[12];
            unsigned short phnum;
        } elf;
        struct
        {
            unsigned char magic[4];
            unsigned char class;
            unsigned char data;
            unsigned char ignored1[10];
            unsigned short type;
            unsigned short machine;
            unsigned char ignored2[12];
            unsigned __int64 phoff;
            unsigned char ignored3[16];
            unsigned short phnum;
        } elf64;
        struct
        {
            unsigned int magic;
            unsigned int cputype;
            unsigned int cpusubtype;
            unsigned int filetype;
        } macho;
        IMAGE_DOS_HEADER mz;
    } header;

    off_t pos;

    if (pread( fd, &header, sizeof(header), 0 ) != sizeof(header)) return STATUS_INVALID_IMAGE_NOT_MZ;

    if (!memcmp( header.elf.magic, "\177ELF", 4 ))
    {
        unsigned int type;
        unsigned short phnum;

        if (header.elf.version != 1 /* EV_CURRENT */) return STATUS_INVALID_IMAGE_NOT_MZ;
#ifdef WORDS_BIGENDIAN
        if (header.elf.data != 2 /* ELFDATA2MSB */) return STATUS_INVALID_IMAGE_NOT_MZ;
#else
        if (header.elf.data != 1 /* ELFDATA2LSB */) return STATUS_INVALID_IMAGE_NOT_MZ;
#endif
        switch (header.elf.machine)
        {
        case 3:   info->machine = IMAGE_FILE_MACHINE_I386; break;
        case 40:  info->machine = IMAGE_FILE_MACHINE_ARMNT; break;
        case 62:  info->machine = IMAGE_FILE_MACHINE_AMD64; break;
        case 183: info->machine = IMAGE_FILE_MACHINE_ARM64; break;
        }
        if (header.elf.type != 3 /* ET_DYN */) return STATUS_INVALID_IMAGE_NOT_MZ;
        if (header.elf.class == 2 /* ELFCLASS64 */)
        {
            pos = header.elf64.phoff;
            phnum = header.elf64.phnum;
        }
        else
        {
            pos = header.elf.phoff;
            phnum = header.elf.phnum;
        }
        while (phnum--)
        {
            if (pread( fd, &type, sizeof(type), pos ) != sizeof(type)) return STATUS_INVALID_IMAGE_NOT_MZ;
            if (type == 3 /* PT_INTERP */) return STATUS_INVALID_IMAGE_NOT_MZ;
            pos += (header.elf.class == 2) ? 56 : 32;
        }
        return STATUS_SUCCESS;
    }
    else if (header.macho.magic == 0xfeedface || header.macho.magic == 0xfeedfacf)
    {
        switch (header.macho.cputype)
        {
        case 0x00000007: info->machine = IMAGE_FILE_MACHINE_I386; break;
        case 0x01000007: info->machine = IMAGE_FILE_MACHINE_AMD64; break;
        case 0x0000000c: info->machine = IMAGE_FILE_MACHINE_ARMNT; break;
        case 0x0100000c: info->machine = IMAGE_FILE_MACHINE_ARM64; break;
        }
        if (header.macho.filetype == 8) return STATUS_SUCCESS;
    }
    else if (header.mz.e_magic == IMAGE_DOS_SIGNATURE)
    {
        IMAGE_OS2_HEADER os2;

        if (pread( fd, &os2, sizeof(os2), header.mz.e_lfanew ) != sizeof(os2))
            return STATUS_INVALID_IMAGE_PROTECT;
        if (os2.ne_magic != IMAGE_OS2_SIGNATURE) return STATUS_INVALID_IMAGE_PROTECT;
        if (os2.ne_exetyp != 2) return STATUS_INVALID_IMAGE_NE_FORMAT;
        if (os2.ne_flags & 0x8000 /* NE_FFLAGS_LIBMODULE */) return STATUS_INVALID_IMAGE_FORMAT;
        return STATUS_INVALID_IMAGE_WIN_16;
    }
    return STATUS_INVALID_IMAGE_NOT_MZ;
}


/***********************************************************************
 *           get_pe_file_info
 */
static unsigned int get_pe_file_info( OBJECT_ATTRIBUTES *attr, UNICODE_STRING *nt_name,
                                      char **unix_name, HANDLE *handle, struct pe_image_info *info )
{
    unsigned int status;
    HANDLE mapping;

    *handle = 0;
    memset( info, 0, sizeof(*info) );
    if (!(status = get_nt_and_unix_names( attr, nt_name, unix_name, FILE_OPEN, FALSE )))
    {
        status = open_unix_file( handle, *unix_name, GENERIC_READ | SYNCHRONIZE, attr, 0,
                                 FILE_SHARE_READ | FILE_SHARE_DELETE,
                                 FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0 );
    }
    if (status) goto done;

    if (!(status = NtCreateSection( &mapping, STANDARD_RIGHTS_REQUIRED | SECTION_QUERY |
                                    SECTION_MAP_READ | SECTION_MAP_EXECUTE,
                                    NULL, NULL, PAGE_EXECUTE_READ, SEC_IMAGE, *handle )))
    {
        SERVER_START_REQ( get_mapping_info )
        {
            req->handle = wine_server_obj_handle( mapping );
            req->access = SECTION_QUERY;
            wine_server_set_reply( req, info, sizeof(*info) );
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        NtClose( mapping );
        if (info->image_charact & IMAGE_FILE_DLL) return STATUS_INVALID_IMAGE_FORMAT;
    }
    else if (status == STATUS_INVALID_IMAGE_NOT_MZ || status == STATUS_INVALID_IMAGE_WIN_16)
    {
        int unix_fd, needs_close;

        if (!server_get_unix_fd( *handle, FILE_READ_DATA, &unix_fd, &needs_close, NULL, NULL ))
        {
            status = get_non_pe_file_info( unix_fd, info );
            if (needs_close) close( unix_fd );
        }
    }

 done:
    if (status && is_prefix_bootstrap && is_system_dir_path( attr->ObjectName, &info->machine ))
    {
        TRACE( "assuming %04x builtin for %s\n", info->machine, debugstr_us(attr->ObjectName));
        return STATUS_SUCCESS;
    }
    return status;
}


/***********************************************************************
 *           get_env_size
 */
static ULONG get_env_size( const RTL_USER_PROCESS_PARAMETERS *params, char **winedebug )
{
    WCHAR *ptr = params->Environment;

    while (*ptr)
    {
        static const WCHAR WINEDEBUG[] = {'W','I','N','E','D','E','B','U','G','=',0};
        if (!*winedebug && !wcsncmp( ptr, WINEDEBUG, ARRAY_SIZE( WINEDEBUG ) - 1 ))
        {
            DWORD len = wcslen(ptr) * 3 + 1;
            if ((*winedebug = malloc( len )))
                ntdll_wcstoumbs( ptr, wcslen(ptr) + 1, *winedebug, len, FALSE );
        }
        ptr += wcslen(ptr) + 1;
    }
    ptr++;
    return (ptr - params->Environment) * sizeof(WCHAR);
}

static WCHAR *create_x86launcher_loader_diag_env( const UNICODE_STRING *image,
                                                  const void *source, ULONG source_size,
                                                  ULONG *result_size )
{
    static const char target[] = "\\??\\C:\\SteamW64\\bin\\x86launcher.exe";
    static const char request_name[] = "IGAMECX_LOADER_DEP_DIAG=";
    static const char entry[] = "IGAMECX_LOADER_DEP_DIAG=1";
    const WCHAR *ptr = source;
    WCHAR *copy, *out;
    const char *request = getenv( "IGAMECX_LOADER_DEP_DIAG_REQUEST" );
    size_t i, target_len = strlen(target), entry_len = strlen(entry);

    if (!request || strcmp( request, "1" ) || !image ||
        image->Length != target_len * sizeof(WCHAR)) return NULL;
    for (i = 0; i < target_len; ++i)
        if (image->Buffer[i] != (unsigned char)target[i]) return NULL;

    while (*ptr)
    {
        BOOL same = TRUE;
        size_t ptr_len = wcslen(ptr), name_len = strlen(request_name);
        if (ptr_len < name_len) same = FALSE;
        for (i = 0; same && i < name_len; ++i)
            if (towupper(ptr[i]) != request_name[i]) same = FALSE;
        if (same)
        {
            fprintf( stderr, "[IGX-LOADER-ENV] qualified=0 existing_entry=1\n" );
            return NULL;
        }
        ptr += wcslen(ptr) + 1;
    }

    *result_size = source_size + (entry_len + 1) * sizeof(WCHAR);
    if (!(copy = malloc( *result_size )))
    {
        fprintf( stderr, "[IGX-LOADER-ENV] qualified=0 allocation_failed=1 bytes=%u\n",
                 *result_size );
        return NULL;
    }
    memcpy( copy, source, source_size - sizeof(WCHAR) );
    out = (WCHAR *)((char *)copy + source_size - sizeof(WCHAR));
    for (i = 0; i < entry_len; ++i) out[i] = (unsigned char)entry[i];
    out[entry_len] = 0;
    out += entry_len + 1;
    *out = 0;
    fprintf( stderr, "[IGX-LOADER-ENV] qualified=1 source_bytes=%u result_bytes=%u\n",
             source_size, *result_size );
    return copy;
}

static WCHAR *strip_nsi_session_owner_env( const void *source, ULONG source_size,
                                           ULONG *result_size, BOOL *marker_found )
{
    static const char marker[] = "IGAMECX_NSI_SESSION_OWNER=";
    const WCHAR *ptr = source, *end = (const WCHAR *)((const char *)source + source_size);
    WCHAR *copy, *out;
    size_t marker_len = strlen(marker), i;
    BOOL found = FALSE;

    *marker_found = FALSE;

    while (ptr < end && *ptr)
    {
        size_t len = wcslen(ptr);
        BOOL same = len >= marker_len;
        for (i = 0; same && i < marker_len; ++i)
            if (towupper(ptr[i]) != marker[i]) same = FALSE;
        if (same) { found = TRUE; break; }
        ptr += len + 1;
    }
    if (!found) return NULL;
    *marker_found = TRUE;
    if (!(copy = malloc(source_size))) return NULL;
    out = copy;
    ptr = source;
    while (ptr < end && *ptr)
    {
        size_t len = wcslen(ptr);
        BOOL same = len >= marker_len;
        for (i = 0; same && i < marker_len; ++i)
            if (towupper(ptr[i]) != marker[i]) same = FALSE;
        if (!same)
        {
            memcpy(out, ptr, (len + 1) * sizeof(WCHAR));
            out += len + 1;
        }
        ptr += len + 1;
    }
    *out++ = 0;
    *result_size = (char *)out - (char *)copy;
    fprintf(stderr, "[iGameCX NSI owner] stripped root capability from child environment\n");
    return copy;
}


/***********************************************************************
 *           get_unix_curdir
 */
static int get_unix_curdir( const RTL_USER_PROCESS_PARAMETERS *params )
{
    UNICODE_STRING nt_name, true_nt_name;
    OBJECT_ATTRIBUTES attr;
    NTSTATUS status;
    HANDLE handle;
    int fd = -1;
    char *unix_name;

    if (get_nt_path( params->CurrentDirectory.DosPath.Buffer, &nt_name )) return -1;
    nt_name.Length = wcslen( nt_name.Buffer ) * sizeof(WCHAR);

    InitializeObjectAttributes( &attr, &nt_name, OBJ_CASE_INSENSITIVE, 0, NULL );
    status = get_nt_and_unix_names( &attr, &true_nt_name, &unix_name, FILE_OPEN, FALSE );
    if (status) goto done;
    status = open_unix_file( &handle, unix_name, FILE_TRAVERSE | SYNCHRONIZE, &attr, 0,
                             FILE_SHARE_READ | FILE_SHARE_DELETE,
                             FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0 );
    if (status) goto done;
    wine_server_handle_to_fd( handle, FILE_TRAVERSE, &fd, NULL );
    NtClose( handle );

done:
    free( unix_name );
    free( nt_name.Buffer );
    free( true_nt_name.Buffer );
    return fd;
}


/***********************************************************************
 *           set_stdio_fd
 */
static void set_stdio_fd( int stdin_fd, int stdout_fd )
{
    int fd = -1;

    if (stdin_fd == -1 || stdout_fd == -1)
    {
        fd = open( "/dev/null", O_RDWR );
        if (stdin_fd == -1) stdin_fd = fd;
        if (stdout_fd == -1) stdout_fd = fd;
    }

    if (stdin_fd != 0) dup2( stdin_fd, 0 );
    if (stdout_fd != 1) dup2( stdout_fd, 1 );
    if (fd != -1) close( fd );
}


/***********************************************************************
 *           is_unix_console_handle
 */
static BOOL is_unix_console_handle( HANDLE handle )
{
    return !sync_ioctl( handle, IOCTL_CONDRV_IS_UNIX, NULL, 0, NULL, 0 );
}


/***********************************************************************
 *           spawn_process
 */
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
static BOOL igx_sim_wilds_smc_target( const UNICODE_STRING *path )
{
    static const WCHAR name[] = {'m','o','n','s','t','e','r','h','u','n','t','e','r',
                                 'w','i','l','d','s','.','e','x','e'};
    const WCHAR *tail;
    unsigned int count, i;

    if (!path || !path->Buffer || (path->Length % sizeof(WCHAR))) return FALSE;
    count = path->Length / sizeof(WCHAR);
    if (count < ARRAY_SIZE(name)) return FALSE;
    tail = path->Buffer + count - ARRAY_SIZE(name);
    if (tail != path->Buffer && tail[-1] != '\\' && tail[-1] != '/') return FALSE;
    for (i = 0; i < ARRAY_SIZE(name); ++i)
    {
        WCHAR value = tail[i];
        if (value >= 'A' && value <= 'Z') value += 'a' - 'A';
        if (value != name[i]) return FALSE;
    }
    return TRUE;
}

static BOOL igx_sim_wilds_smc_argv( const char *arg )
{
    const char *base = arg, *ptr;
    if (!arg) return FALSE;
    for (ptr = arg; *ptr; ++ptr) if (*ptr == '/' || *ptr == '\\') base = ptr + 1;
    return !strcasecmp( base, "MonsterHunterWilds.exe" );
}
#endif

#ifdef __APPLE__
struct igx_slot_spawn_request
{
    int          argc;
    char       **argv;
    const char **env;
};

extern USHORT igamecx_complus_machine(void);

static int igx_slots_enabled(void)
{
    int (*enabled)(void) = (int (*)(void))dlsym( RTLD_DEFAULT, "igx_host_slots_enabled" );
    return enabled && enabled();
}

static NTSTATUS igx_spawn_in_slot( const RTL_USER_PROCESS_PARAMETERS *params, int socketfd, char *winedebug,
                                   const struct pe_image_info *pe_info )
{
    int (*spawn)( const struct igx_slot_spawn_request * ) =
        (int (*)( const struct igx_slot_spawn_request * ))dlsym( RTLD_DEFAULT, "igx_host_slot_spawn" );
    char socket_env[64], reserve_env[64], band_env[64];
    const char *env[14], *band_size, *be, *orig, *pe32;
    BOOL box64;
    struct igx_slot_spawn_request req;
    WORD machine = pe_info->machine;
    char **argv;
    int fd, n = 0, slot, argc = 0;

    if (pe_info->image_flags & IMAGE_FLAGS_ComPlusNativeReady) machine = igamecx_complus_machine();
    if (!spawn) return STATUS_NOT_SUPPORTED;
    if ((fd = dup( socketfd )) == -1) return STATUS_TOO_MANY_OPENED_FILES;
    fcntl( fd, F_SETFD, FD_CLOEXEC );

    snprintf( socket_env, sizeof(socket_env), "WINESERVERSOCKET=%u", fd );
    env[n++] = socket_env;
    env[n++] = "WINELOADERNOEXEC=1";
    env[n++] = machine == IMAGE_FILE_MACHINE_I386 ? "IGAMECX_GUEST_BASE=1" : "IGAMECX_GUEST_BASE";
    be = getenv( "IGAMECX_CPU_BACKEND" );
    orig = getenv( "IGAMECX_CPU_BACKEND_PARENT" );
    pe32 = getenv( "IGAMECX_BOX64_PE32" );
    box64 = (be && !strcmp( be, "box64" )) || (orig && !strcmp( orig, "box64" ));
    if (box64 && (is_machine_64bit( machine ) || !pe32 || pe32[0] != '0'))
    {
        env[n++] = "IGAMECX_CPU_BACKEND=box64";
        env[n++] = "IGAMECX_CPU_BACKEND_PARENT";
    }
    else if (box64)
    {
        env[n++] = "IGAMECX_CPU_BACKEND=fex";
        env[n++] = "IGAMECX_CPU_BACKEND_PARENT=box64";
        fprintf( stderr, "[iGameCX] 32-bit child process in a slot: CPU backend FEX (the parent runs on Box64)\n" );
    }
    else
    {
        env[n++] = "IGAMECX_CPU_BACKEND=fex";
        env[n++] = "IGAMECX_CPU_BACKEND_PARENT";
    }
    band_size = getenv( "IGAMECX_SLOT_VA_SIZE" );
    if (!band_size || !*band_size)
    {
        const char *low_va = getenv( "IGAMECX_WINE_LOW_VA" );
        BOOL small = low_va && *low_va && strtoull( low_va, NULL, 0 ) <= 0x400000000ull;
        band_size = !small ? "0x1000000000" : machine == IMAGE_FILE_MACHINE_I386 ? "0x40000000" : "0x80000000";
    }
    snprintf( band_env, sizeof(band_env), "IGAMECX_SLOT_VA_BAND=%s", band_size );
    env[n++] = band_env;
    if (!is_machine_64bit( machine ) && pe_info->base && !pe_info->wine_fakedll)
    {
        snprintf( reserve_env, sizeof(reserve_env), "WINEPRELOADRESERVE=%x-%x",
                  (UINT)pe_info->base, (UINT)(pe_info->base + pe_info->map_size) );
        env[n++] = reserve_env;
    }
    if (winedebug) env[n++] = winedebug;
    env[n] = NULL;

    argv = build_argv( &params->CommandLine, 1 );
    if (!argv) { close( fd ); return STATUS_NO_MEMORY; }
    argv[0] = (char *)"wine";
    while (argv[argc]) argc++;
    req.argc = argc;
    req.argv = argv;
    req.env = env;
    slot = spawn( &req );
    if (slot <= 0)
    {
        ERR( "iGameCX slot: no in-process child for %s (host error %d)\n", debugstr_us(&params->ImagePathName), slot );
        close( fd );
        free( argv );
        return STATUS_NO_MEMORY;
    }
    TRACE( "iGameCX slot: started %s in slot %d (server fd %d)\n", debugstr_us(&params->ImagePathName), slot, fd );
    return STATUS_SUCCESS;
}
#endif

static NTSTATUS spawn_process( const RTL_USER_PROCESS_PARAMETERS *params, int socketfd,
                               int unixdir, char *winedebug, const struct pe_image_info *pe_info )
{
    struct igx_exec_diag_record
    {
        char phase;
        int error;
        unsigned int status;
    };
    NTSTATUS status = STATUS_SUCCESS;
    int stdin_fd = -1, stdout_fd = -1, exec_diag[2] = { -1, -1 };
    const char *trace = getenv( "IGAMECX_P6_119_REQ_TRACE" );
    BOOL exec_diag_enabled = trace && *trace == '1';
    pid_t pid;
    char **argv;

#ifdef __APPLE__
    if (igx_slots_enabled()) return igx_spawn_in_slot( params, socketfd, winedebug, pe_info );
#endif

    if (wine_server_handle_to_fd( params->hStdInput, FILE_READ_DATA, &stdin_fd, NULL ) &&
        isatty(0) && is_unix_console_handle( params->hStdInput ))
        stdin_fd = 0;

    if (wine_server_handle_to_fd( params->hStdOutput, FILE_WRITE_DATA, &stdout_fd, NULL ) &&
        isatty(1) && is_unix_console_handle( params->hStdOutput ))
        stdout_fd = 1;

    if (exec_diag_enabled)
    {
        if (pipe( exec_diag ) == -1) exec_diag[0] = exec_diag[1] = -1;
    }

    if (!(pid = fork()))  /* child */
    {
        if (!(pid = fork()))  /* grandchild */
        {
            struct igx_exec_diag_record record = { 'P', 0, 0 };
            if (exec_diag[0] != -1) close( exec_diag[0] );
            if ((peb && peb->ProcessParameters &&
                 params->ProcessGroupId != peb->ProcessParameters->ProcessGroupId) ||
                params->ConsoleHandle == CONSOLE_HANDLE_ALLOC ||
                params->ConsoleHandle == CONSOLE_HANDLE_ALLOC_NO_WINDOW ||
                params->ConsoleHandle == NULL)
            {
                setsid();
                set_stdio_fd( -1, -1 );  /* close stdin and stdout */
            }
            else set_stdio_fd( stdin_fd, stdout_fd );

            if (stdin_fd != -1 && stdin_fd != 0) close( stdin_fd );
            if (stdout_fd != -1 && stdout_fd != 1) close( stdout_fd );

            if (winedebug) putenv( winedebug );
            if (unixdir != -1)
            {
                fchdir( unixdir );
                close( unixdir );
            }
            argv = build_argv( &params->CommandLine, 2 );

#if defined(__APPLE__) && TARGET_OS_SIMULATOR
            if (getenv( "IGAMECX_SIM_WILDS_SMC_FULL" ) &&
                !strcmp( getenv( "IGAMECX_SIM_WILDS_SMC_FULL" ), "1" ))
            {
                BOOL image_match = igx_sim_wilds_smc_target( &params->ImagePathName );
                BOOL argv_match = argv && igx_sim_wilds_smc_argv( argv[2] );
                fprintf( stderr, "[igx-sim-wilds-smc] control host-pid=%u image=%u argv=%u\n",
                         (unsigned int)getpid(), image_match, argv_match );
                if (image_match && argv_match)
                {
                    setenv( "IGAMECX_FEX_SMC_FULL", "1", 1 );
                    fprintf( stderr, "[igx-sim-wilds-smc] game-child full validation host-pid=%u\n",
                             (unsigned int)getpid() );
                }
            }
#endif

            {
                const char *be = getenv( "IGAMECX_CPU_BACKEND" ), *orig = getenv( "IGAMECX_CPU_BACKEND_PARENT" );
                const char *pe32 = getenv( "IGAMECX_BOX64_PE32" );
                if (pe_info->machine == IMAGE_FILE_MACHINE_I386 && pe32 && pe32[0] == '0')
                {
                    if (be && !strcmp( be, "box64" ))
                    {
                        setenv( "IGAMECX_CPU_BACKEND_PARENT", "box64", 1 );
                        setenv( "IGAMECX_CPU_BACKEND", "fex", 1 );
                        fprintf( stderr, "[iGameCX] 32-bit child process: CPU backend FEX (the parent runs on Box64)\n" );
                    }
                }
                else if (orig && !strcmp( orig, "box64" ))
                {
                    setenv( "IGAMECX_CPU_BACKEND", "box64", 1 );
                    unsetenv( "IGAMECX_CPU_BACKEND_PARENT" );
                }
            }

            {
                char diag_fd_env[64];
                if (exec_diag[1] != -1)
                {
                    snprintf( diag_fd_env, sizeof(diag_fd_env), "IGAMECX_EXEC_DIAG_FD=%d", exec_diag[1] );
                    putenv( diag_fd_env );
                }
                if (exec_diag[1] != -1) write( exec_diag[1], &record, sizeof(record) );
                NTSTATUS exec_status = exec_wineloader( argv, socketfd, pe_info );
                record.phase = 'R';
                record.error = errno;
                record.status = exec_status;
                if (exec_diag[1] != -1) write( exec_diag[1], &record, sizeof(record) );
                if (trace && *trace == '1')
                    fprintf( stderr, "[iGameCX P6-206 spawn] exec_wineloader returned status=%#x errno=%d\n",
                             (unsigned int)exec_status, errno );
            }
            _exit(1);
        }

        if (exec_diag[0] != -1) close( exec_diag[0] );
        if (exec_diag[1] != -1) close( exec_diag[1] );
        _exit(pid == -1);
    }

    if (exec_diag[1] != -1)
    {
        struct igx_exec_diag_record record;
        ssize_t count;
        close( exec_diag[1] );
        exec_diag[1] = -1;
        while ((count = read( exec_diag[0], &record, sizeof(record) )) == sizeof(record))
            ERR( "iGameCX P6-206 EXEC-DIAG: phase=%s errno=%d status=%#x\n",
                 record.phase == 'P' ? "PRE_EXEC" :
                 record.phase == 'M' ? "LOADER_MAIN" :
                 record.phase == 'D' ? "NTDLL_LOADED" :
                 record.phase == 'I' ? "INIT_CALL" :
                 record.phase == 'E' ? "LOADER_ERROR" : "EXEC_RETURN",
                 record.error, record.status );
        close( exec_diag[0] );
        exec_diag[0] = -1;
    }

    if (pid != -1)
    {
        /* reap child */
        pid_t wret;
        do {
            wret = waitpid(pid, NULL, 0);
            if (wret < 0 && errno == EINTR) igx_quit_poll();
        } while (wret < 0 && errno == EINTR);
    }
    else status = STATUS_NO_MEMORY;

    if (stdin_fd != -1 && stdin_fd != 0) close( stdin_fd );
    if (stdout_fd != -1 && stdout_fd != 1) close( stdout_fd );
    return status;
}


/***********************************************************************
 *           __wine_unix_spawnvp
 */
NTSTATUS WINAPI __wine_unix_spawnvp( char * const argv[], int wait )
{
    pid_t pid, wret;
    int fd[2], status, err;

#if defined(HAVE_PIPE2) && !defined(__APPLE__)
    if (pipe2( fd, O_CLOEXEC ) == -1)
#endif
    {
        if (pipe(fd) == -1) return STATUS_TOO_MANY_OPENED_FILES;
        fcntl( fd[0], F_SETFD, FD_CLOEXEC );
        fcntl( fd[1], F_SETFD, FD_CLOEXEC );
    }

    if (!(pid = fork()))
    {
        /* in child */
        close( fd[0] );
        signal( SIGPIPE, SIG_DFL );
        if (!wait)
        {
            if (!(pid = fork())) execvp( argv[0], argv ); /* in grandchild */
            if (pid > 0) _exit(0); /* exit child if fork succeeded */
        }
        else execvp( argv[0], argv );

        err = errno_to_status( errno );
        write( fd[1], &err, sizeof(err) );
        _exit(1);
    }
    close( fd[1] );

    if (pid != -1)
    {
        while (pid != (wret = waitpid( pid, &status, 0 )))
        {
            if (wret == -1 && errno != EINTR) break;
            igx_quit_poll();
        }

        if (read( fd[0], &err, sizeof(err) ) <= 0)  /* if we read something, exec or second fork failed */
        {
            if (pid == wret && WIFEXITED(status)) err = WEXITSTATUS(status);
            else err = 255;  /* abnormal exit with an abort or an interrupt */
        }
    }
    else err = errno_to_status( errno );

    close( fd[0] );
    return err;
}


/***********************************************************************
 *           unixcall_wine_spawnvp
 */
NTSTATUS unixcall_wine_spawnvp( void *args )
{
    struct wine_spawnvp_params *params = args;

    return __wine_unix_spawnvp( params->argv, params->wait );
}


#ifdef _WIN64
/***********************************************************************
 *		wow64_wine_spawnvp
 */
NTSTATUS wow64_wine_spawnvp( void *args )
{
    struct
    {
        ULONG argv;
        int   wait;
    } const *params32 = args;

    ULONG *argv32 = ULongToPtr( params32->argv );
    unsigned int i, count = 0;
    char **argv;
    NTSTATUS ret;

    while (argv32[count]) count++;
    argv = malloc( (count + 1) * sizeof(*argv) );
    for (i = 0; i < count; i++) argv[i] = ULongToPtr( argv32[i] );
    argv[count] = NULL;
    ret = __wine_unix_spawnvp( argv, params32->wait );
    free( argv );
    return ret;
}
#endif

static BOOL igx_in_app_host(void)
{
    static int found = -1;
    if (found < 0) found = dlsym( RTLD_DEFAULT, "igx_host_slot_spawn" ) != NULL;
    return found;
}

/***********************************************************************
 *           fork_and_exec
 *
 * Fork and exec a new Unix binary, checking for errors.
 */
static NTSTATUS fork_and_exec( OBJECT_ATTRIBUTES *attr, const char *unix_name, int unixdir,
                               const RTL_USER_PROCESS_PARAMETERS *params )
{
    pid_t pid;
    int fd[2], stdin_fd = -1, stdout_fd = -1;
    char **argv;
    NTSTATUS status = STATUS_SUCCESS;

#if defined(HAVE_PIPE2) && !defined(__APPLE__)
    if (pipe2( fd, O_CLOEXEC ) == -1)
#endif
    {
        if (pipe(fd) == -1) return STATUS_TOO_MANY_OPENED_FILES;
        fcntl( fd[0], F_SETFD, FD_CLOEXEC );
        fcntl( fd[1], F_SETFD, FD_CLOEXEC );
    }

    if (wine_server_handle_to_fd( params->hStdInput, FILE_READ_DATA, &stdin_fd, NULL ) &&
        isatty(0) && is_unix_console_handle( params->hStdInput ))
        stdin_fd = 0;

    if (wine_server_handle_to_fd( params->hStdOutput, FILE_WRITE_DATA, &stdout_fd, NULL ) &&
        isatty(1) && is_unix_console_handle( params->hStdOutput ))
        stdout_fd = 1;

    if (!(pid = fork()))  /* child */
    {
        if (!(pid = fork()))  /* grandchild */
        {
            close( fd[0] );

            if ((peb && peb->ProcessParameters &&
                 params->ProcessGroupId != peb->ProcessParameters->ProcessGroupId) ||
                params->ConsoleHandle == CONSOLE_HANDLE_ALLOC ||
                params->ConsoleHandle == CONSOLE_HANDLE_ALLOC_NO_WINDOW ||
                params->ConsoleHandle == NULL)
            {
                setsid();
                set_stdio_fd( -1, -1 );  /* close stdin and stdout */
            }
            else set_stdio_fd( stdin_fd, stdout_fd );

            if (stdin_fd != -1 && stdin_fd != 0) close( stdin_fd );
            if (stdout_fd != -1 && stdout_fd != 1) close( stdout_fd );

            /* Reset signals that we previously set to SIG_IGN */
            signal( SIGPIPE, SIG_DFL );

            argv = build_argv( &params->CommandLine, 0 );
            if (unixdir != -1)
            {
                fchdir( unixdir );
                close( unixdir );
            }
            execv( unix_name, argv );
        }

        if (pid <= 0)  /* grandchild if exec failed or child if fork failed */
        {
            switch (errno)
            {
            case EPERM:
            case EACCES: status = STATUS_ACCESS_DENIED; break;
            case ENOENT: status = STATUS_OBJECT_NAME_NOT_FOUND; break;
            case EMFILE:
            case ENFILE: status = STATUS_TOO_MANY_OPENED_FILES; break;
            case ENOEXEC:
            case EINVAL: status = STATUS_INVALID_IMAGE_FORMAT; break;
            default:     status = STATUS_NO_MEMORY; break;
            }
            write( fd[1], &status, sizeof(status) );
            _exit(1);
        }
        _exit(0); /* child if fork succeeded */
    }
    close( fd[1] );

    if (pid != -1)
    {
        /* reap child */
        pid_t wret;
        do {
            wret = waitpid(pid, NULL, 0);
            if (wret < 0 && errno == EINTR) igx_quit_poll();
        } while (wret < 0 && errno == EINTR);
        read( fd[0], &status, sizeof(status) );  /* if we read something, exec or second fork failed */
    }
    else status = STATUS_NO_MEMORY;

    close( fd[0] );
    if (stdin_fd != -1 && stdin_fd != 0) close( stdin_fd );
    if (stdout_fd != -1 && stdout_fd != 1) close( stdout_fd );
    return status;
}

static NTSTATUS alloc_handle_list( const PS_ATTRIBUTE *handles_attr, obj_handle_t **handles, data_size_t *handles_len )
{
    SIZE_T count, i;
    HANDLE *src;

    *handles = NULL;
    *handles_len = 0;

    if (!handles_attr) return STATUS_SUCCESS;

    count = handles_attr->Size / sizeof(HANDLE);

    if (!(*handles = calloc( sizeof(**handles), count ))) return STATUS_NO_MEMORY;

    src = handles_attr->ValuePtr;
    for (i = 0; i < count; ++i)
        (*handles)[i] = wine_server_obj_handle( src[i] );

    *handles_len = count * sizeof(**handles);

    return STATUS_SUCCESS;
}

static const WCHAR *igx_wcs_ifind( const WCHAR *hay, size_t hay_len, const WCHAR *needle )
{
    size_t nlen = 0, i, j;
    while (needle[nlen]) nlen++;
    if (!nlen || hay_len < nlen) return NULL;
    for (i = 0; i + nlen <= hay_len; i++)
    {
        for (j = 0; j < nlen; j++)
        {
            WCHAR a = hay[i+j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
        }
        if (j == nlen) return hay + i;
    }
    return NULL;
}

static int igx_cmd_has_arg( const WCHAR *cmd, size_t len, const WCHAR *arg )
{
    const WCHAR *p = cmd;
    size_t arg_len = 0;
    while (arg[arg_len]) arg_len++;
    while (p < cmd + len)
    {
        const WCHAR *match = igx_wcs_ifind( p, cmd + len - p, arg );
        WCHAR before, after;
        if (!match) return 0;
        before = match == cmd ? ' ' : match[-1];
        after = match + arg_len == cmd + len ? ' ' : match[arg_len];
        if ((before == ' ' || before == '\t' || before == '"') &&
            (after == ' ' || after == '\t' || after == '"')) return 1;
        p = match + 1;
    }
    return 0;
}

static void igx_sanitize_webhelper_cmdline( RTL_USER_PROCESS_PARAMETERS *params )
{
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
    const char *inline_gpu = getenv( "IGAMECX_SIM_CEF_IN_PROCESS_GPU" );
    if (inline_gpu && !strcmp( inline_gpu, "1" ) && igx_role_census_enabled() &&
        params->CommandLine.Length <= params->CommandLine.MaximumLength &&
        params->ImagePathName.Length <= params->ImagePathName.MaximumLength)
    {
        static const WCHAR append[] = {' ','-','-','i','n','-','p','r','o','c','e','s','s','-','g','p','u',0};
        UNICODE_STRING *command = &params->CommandLine;
        struct igx_role_metadata metadata = igx_role_classify(
            (const uint16_t *)params->ImagePathName.Buffer, params->ImagePathName.Length,
            (const uint16_t *)command->Buffer, command->Length );
        if (igx_role_inline_gpu_candidate( metadata ) && command->Length <= command->MaximumLength &&
            command->Length <= UINT16_MAX - sizeof(append))
        {
            WCHAR *buffer = malloc( command->Length + sizeof(append) );
            if (buffer)
            {
                FILE *stream;
                memcpy( buffer, command->Buffer, command->Length );
                memcpy( (char *)buffer + command->Length, append, sizeof(append) );
                command->Buffer = buffer;
                command->Length += sizeof(append) - sizeof(WCHAR);
                command->MaximumLength = command->Length + sizeof(WCHAR);
                stream = igx_role_census_private_stream();
                if (stream) fprintf( stream, "[igx-role-v1] phase=cef-topology-applied host-pid=%u wine-pid=%u mode=in-process-gpu\n",
                                     (unsigned int)getpid(), (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess );
            }
        }
    }
#endif
    static const WCHAR webhelper[] = {'s','t','e','a','m','w','e','b','h','e','l','p','e','r','.','e','x','e',0};
    static const WCHAR type_sw[]   = {'-','-','t','y','p','e','=',0};
    static const WCHAR start_sp[]  = {'-','-','s','t','a','r','t','-','s','t','a','c','k','-','p','r','o','f','i','l','e','r',0};
    static const WCHAR disable_sp[]= {' ','-','-','d','i','s','a','b','l','e','-','s','t','a','c','k','-','p','r','o','f','i','l','e','r',0};
    static const WCHAR disable_gpu[] = {'-','-','d','i','s','a','b','l','e','-','g','p','u',0};
    static const WCHAR disable_gpu_comp[] = {'-','-','d','i','s','a','b','l','e','-','g','p','u','-','c','o','m','p','o','s','i','t','i','n','g',0};
    static const WCHAR no_sandbox[] = {'-','-','n','o','-','s','a','n','d','b','o','x',0};
    static const WCHAR inproc_gpu[] = {'-','-','i','n','-','p','r','o','c','e','s','s','-','g','p','u',0};
    static const WCHAR add_disable_gpu[] = {' ','-','-','d','i','s','a','b','l','e','-','g','p','u',0};
    static const WCHAR add_disable_gpu_comp[] = {' ','-','-','d','i','s','a','b','l','e','-','g','p','u','-','c','o','m','p','o','s','i','t','i','n','g',0};
    static const WCHAR add_no_sandbox[] = {' ','-','-','n','o','-','s','a','n','d','b','o','x',0};
    static const WCHAR add_inproc_gpu[] = {' ','-','-','i','n','-','p','r','o','c','e','s','s','-','g','p','u',0};
    static const WCHAR renderer_sw[] = {'-','-','t','y','p','e','=','r','e','n','d','e','r','e','r',0};
    static const WCHAR renderer_log[] = {' ','-','-','e','n','a','b','l','e','-','l','o','g','g','i','n','g','=','s','t','d','e','r','r',' ','-','-','v','=','1',0};
    static int sp_gate = -1;
    static int inproc_gate = -1;
    static int renderer_log_gate = -1;
    UNICODE_STRING *cl;
    unsigned int clen;
    int is_child;
    const WCHAR *tok;

    if (sp_gate < 0) sp_gate = getenv( "IGAMECX_STEAM_NO_STACK_PROFILER" ) ? 1 : 0;
    if (inproc_gate < 0)
    {
        const char *value = getenv( "IGAMECX_STEAM_CEF_IN_PROCESS_GPU" );
        inproc_gate = value && value[0] == '1' && !value[1];
    }
    if (renderer_log_gate < 0)
    {
        const char *value = getenv( "IGAMECX_STEAM_CEF_RENDERER_STDERR" );
        renderer_log_gate = value && value[0] == '1' && !value[1];
    }
    if ((!sp_gate && !inproc_gate && !renderer_log_gate) || !params->ImagePathName.Buffer || !params->CommandLine.Buffer) return;
    if (!igx_wcs_ifind( params->ImagePathName.Buffer,
                        params->ImagePathName.Length / sizeof(WCHAR), webhelper )) return;

    cl = &params->CommandLine;
    clen = cl->Length / sizeof(WCHAR);
    is_child = igx_wcs_ifind( cl->Buffer, clen, type_sw ) != NULL;

    if (renderer_log_gate && igx_cmd_has_arg( cl->Buffer, clen, renderer_sw ))
    {
        unsigned int addlen = ARRAY_SIZE(renderer_log) - 1;
        USHORT newbytes = (USHORT)((clen + addlen) * sizeof(WCHAR));
        WCHAR *nb = malloc( newbytes + sizeof(WCHAR) );
        if (nb)
        {
            memcpy( nb, cl->Buffer, clen * sizeof(WCHAR) );
            memcpy( nb + clen, renderer_log, addlen * sizeof(WCHAR) );
            nb[clen + addlen] = 0;
            cl->Buffer = nb;
            cl->Length = newbytes;
            cl->MaximumLength = (USHORT)(newbytes + sizeof(WCHAR));
            clen += addlen;
        }
    }

    if (sp_gate && (tok = igx_wcs_ifind( cl->Buffer, clen, start_sp )))
    {
        WCHAR *s = (WCHAR *)tok, *e = s + (ARRAY_SIZE(start_sp) - 1);
        unsigned int tail;
        while (*e == ' ') e++;
        if (s > cl->Buffer && s[-1] == ' ') s--;
        tail = clen - (unsigned int)(e - cl->Buffer);
        memmove( s, e, tail * sizeof(WCHAR) );
        cl->Length -= (USHORT)((e - s) * sizeof(WCHAR));
        clen = cl->Length / sizeof(WCHAR);
        if (cl->Length + sizeof(WCHAR) <= cl->MaximumLength) cl->Buffer[clen] = 0;
    }

    if (!is_child)
    {
        int add_disable_comp = inproc_gate && !igx_cmd_has_arg( cl->Buffer, clen, disable_gpu_comp );
        int add_disable = inproc_gate && !igx_cmd_has_arg( cl->Buffer, clen, disable_gpu );
        int add_nosandbox = inproc_gate && !igx_cmd_has_arg( cl->Buffer, clen, no_sandbox );
        int add_inproc = inproc_gate && !igx_cmd_has_arg( cl->Buffer, clen, inproc_gpu );
        unsigned int addlen = (sp_gate ? ARRAY_SIZE(disable_sp) - 1 : 0) +
                              (add_disable_comp ? ARRAY_SIZE(add_disable_gpu_comp) - 1 : 0) +
                              (add_disable ? ARRAY_SIZE(add_disable_gpu) - 1 : 0) +
                              (add_nosandbox ? ARRAY_SIZE(add_no_sandbox) - 1 : 0) +
                              (add_inproc ? ARRAY_SIZE(add_inproc_gpu) - 1 : 0);
        if (addlen)
        {
            USHORT newbytes = (USHORT)((clen + addlen) * sizeof(WCHAR));
            WCHAR *nb = malloc( newbytes + sizeof(WCHAR) ), *p;
            if (nb)
            {
                memcpy( nb, cl->Buffer, clen * sizeof(WCHAR) );
                p = nb + clen;
                if (sp_gate) { memcpy( p, disable_sp, (ARRAY_SIZE(disable_sp)-1)*sizeof(WCHAR) ); p += ARRAY_SIZE(disable_sp)-1; }
                if (add_disable_comp) { memcpy( p, add_disable_gpu_comp, (ARRAY_SIZE(add_disable_gpu_comp)-1)*sizeof(WCHAR) ); p += ARRAY_SIZE(add_disable_gpu_comp)-1; }
                if (add_disable) { memcpy( p, add_disable_gpu, (ARRAY_SIZE(add_disable_gpu)-1)*sizeof(WCHAR) ); p += ARRAY_SIZE(add_disable_gpu)-1; }
                if (add_nosandbox) { memcpy( p, add_no_sandbox, (ARRAY_SIZE(add_no_sandbox)-1)*sizeof(WCHAR) ); p += ARRAY_SIZE(add_no_sandbox)-1; }
                if (add_inproc) { memcpy( p, add_inproc_gpu, (ARRAY_SIZE(add_inproc_gpu)-1)*sizeof(WCHAR) ); p += ARRAY_SIZE(add_inproc_gpu)-1; }
                *p = 0;
                cl->Buffer = nb;
                cl->Length = newbytes;
                cl->MaximumLength = (USHORT)(newbytes + sizeof(WCHAR));
            }
        }
    }

    fprintf( stderr, "[iGameCX P6-119 spawn] steamwebhelper %s:%s\n", is_child ? "child" : "BROWSER",
             sp_gate ? " stack-profiler-disabled" : inproc_gate ? " in-process-gpu-gate" : "" );
}

/**********************************************************************
 *           NtCreateUserProcess  (NTDLL.@)
 */
NTSTATUS WINAPI NtCreateUserProcess( HANDLE *process_handle_ptr, HANDLE *thread_handle_ptr,
                                     ACCESS_MASK process_access, ACCESS_MASK thread_access,
                                     OBJECT_ATTRIBUTES *process_attr, OBJECT_ATTRIBUTES *thread_attr,
                                     ULONG process_flags, ULONG thread_flags,
                                     RTL_USER_PROCESS_PARAMETERS *params, PS_CREATE_INFO *info,
                                     PS_ATTRIBUTE_LIST *ps_attr )
{
    unsigned int status;
    BOOL success = FALSE;
    HANDLE file_handle, process_info = 0, process_handle = 0, thread_handle = 0;
    struct object_attributes *objattr;
    data_size_t attr_len;
    char *winedebug = NULL;
    char *unix_name = NULL;
    WCHAR *server_environment = NULL;
    struct startup_info_data *startup_info = NULL;
    ULONG startup_info_size, env_size;
    int unixdir, socketfd[2] = { -1, -1 };
    struct pe_image_info pe_info;
    ULONG process_id, thread_id;
    USHORT machine = 0;
    HANDLE parent = 0, debug = 0, token = 0;
    UNICODE_STRING nt_name, path = {0};
    OBJECT_ATTRIBUTES attr, empty_attr = { sizeof(empty_attr) };
    SIZE_T i, attr_count = (ps_attr->TotalLength - sizeof(ps_attr->TotalLength)) / sizeof(PS_ATTRIBUTE);
    const PS_ATTRIBUTE *handles_attr = NULL, *jobs_attr = NULL;
    data_size_t handles_size, jobs_size;
    obj_handle_t *handles, *jobs;

    if (thread_flags & THREAD_CREATE_FLAGS_HIDE_FROM_DEBUGGER)
    {
        WARN( "Invalid thread flags %#x.\n", thread_flags );

        return STATUS_INVALID_PARAMETER;
    }

    if (thread_flags & ~THREAD_CREATE_FLAGS_CREATE_SUSPENDED)
        FIXME( "Unsupported thread flags %#x.\n", thread_flags );

    for (i = 0; i < attr_count; i++)
    {
        switch (ps_attr->Attributes[i].Attribute)
        {
        case PS_ATTRIBUTE_PARENT_PROCESS:
            parent = ps_attr->Attributes[i].ValuePtr;
            break;
        case PS_ATTRIBUTE_DEBUG_PORT:
            debug = ps_attr->Attributes[i].ValuePtr;
            break;
        case PS_ATTRIBUTE_IMAGE_NAME:
            path.Length = ps_attr->Attributes[i].Size;
            path.Buffer = ps_attr->Attributes[i].ValuePtr;
            break;
        case PS_ATTRIBUTE_TOKEN:
            token = ps_attr->Attributes[i].ValuePtr;
            break;
        case PS_ATTRIBUTE_HANDLE_LIST:
            if (process_flags & PROCESS_CREATE_FLAGS_INHERIT_HANDLES)
                handles_attr = &ps_attr->Attributes[i];
            break;
        case PS_ATTRIBUTE_JOB_LIST:
            jobs_attr = &ps_attr->Attributes[i];
            break;
        case PS_ATTRIBUTE_MACHINE_TYPE:
            machine = ps_attr->Attributes[i].Value;
            break;
        default:
            if (ps_attr->Attributes[i].Attribute & PS_ATTRIBUTE_INPUT)
                FIXME( "unhandled input attribute %lx\n", ps_attr->Attributes[i].Attribute );
            break;
        }
    }
    if (!process_attr) process_attr = &empty_attr;

    if (!igx_role_census_enabled())
        TRACE( "%s image %s cmdline %s parent %p machine %x\n", debugstr_us( &path ),
               debugstr_us( &params->ImagePathName ), debugstr_us( &params->CommandLine ), parent, machine );

    igx_sanitize_webhelper_cmdline( params );

    unixdir = get_unix_curdir( params );

    InitializeObjectAttributes( &attr, &path, OBJ_CASE_INSENSITIVE, 0, 0 );
    if (!igx_role_census_enabled())
        ERR( "iGameCX P6-197 SPAWN-CENSUS: image=%s cmdline=%s machine=%x pflags=%lx tflags=%lx\n",
             debugstr_us( &path ), debugstr_us( &params->CommandLine ),
             machine, process_flags, thread_flags );
    if ((status = get_pe_file_info( &attr, &nt_name, &unix_name, &file_handle, &pe_info )))
    {
        if (status == STATUS_INVALID_IMAGE_NOT_MZ && !igx_in_app_host() && !fork_and_exec( &attr, unix_name, unixdir, params ))
        {
            *process_handle_ptr = *thread_handle_ptr = 0;
            memset( info, 0, sizeof(*info) );
            free( unix_name );
            free( nt_name.Buffer );
            return STATUS_SUCCESS;
        }
        goto done;
    }
    if (!machine)
    {
        machine = pe_info.machine;
        if (is_arm64ec() && pe_info.is_hybrid && machine == IMAGE_FILE_MACHINE_ARM64)
            machine = main_image_info.Machine;
    }
    if (!(startup_info = create_startup_info( attr.ObjectName, process_flags, params, &pe_info, &startup_info_size )))
        goto done;
    env_size = get_env_size( params, &winedebug );
    {
        ULONG serialized_env_size, stripped_env_size;
        WCHAR *stripped_environment;
        BOOL owner_marker_found;
        server_environment = create_x86launcher_loader_diag_env( attr.ObjectName,
                                                                  params->Environment, env_size,
                                                                  &serialized_env_size );
        if (server_environment) env_size = serialized_env_size;
        stripped_environment = strip_nsi_session_owner_env(
            server_environment ? server_environment : params->Environment, env_size,
            &stripped_env_size, &owner_marker_found );
        if (owner_marker_found && !stripped_environment)
        {
            status = STATUS_NO_MEMORY;
            goto done;
        }
        if (stripped_environment)
        {
            free(server_environment);
            server_environment = stripped_environment;
            env_size = stripped_env_size;
        }
    }

    if ((status = wine_server_alloc_object_attributes( process_attr, &objattr, &attr_len ))) goto done;

    if ((status = alloc_handle_list( handles_attr, &handles, &handles_size )))
    {
        free( objattr );
        goto done;
    }

    if ((status = alloc_handle_list( jobs_attr, &jobs, &jobs_size )))
    {
        free( objattr );
        free( handles );
        goto done;
    }

    /* create the socket for the new process */

    if (socketpair( PF_UNIX, SOCK_STREAM, 0, socketfd ) == -1)
    {
        status = STATUS_TOO_MANY_OPENED_FILES;
        free( objattr );
        free( handles );
        free( jobs );
        goto done;
    }
#ifdef SO_PASSCRED
    else
    {
        int enable = 1;
        setsockopt( socketfd[0], SOL_SOCKET, SO_PASSCRED, &enable, sizeof(enable) );
    }
#endif

    wine_server_send_fd( socketfd[1] );

    /* create the process on the server side */

    SERVER_START_REQ( new_process )
    {
        req->token          = wine_server_obj_handle( token );
        req->debug          = wine_server_obj_handle( debug );
        req->parent_process = wine_server_obj_handle( parent );
        req->flags          = process_flags;
        req->socket_fd      = socketfd[1];
        req->access         = process_access;
        req->machine        = machine;
        req->info_size      = startup_info_size;
        req->handles_size   = handles_size;
        req->jobs_size      = jobs_size;
        wine_server_add_data( req, objattr, attr_len );
        wine_server_add_data( req, handles, handles_size );
        wine_server_add_data( req, jobs, jobs_size );
        wine_server_add_data( req, startup_info, startup_info_size );
        wine_server_add_data( req, server_environment ? server_environment : params->Environment,
                              env_size );
        if (!(status = wine_server_call( req )))
        {
            process_handle = wine_server_ptr_handle( reply->handle );
            process_id     = reply->pid;
            igx_role_census_spawn_allocated( params, process_id );
        }
        process_info = wine_server_ptr_handle( reply->info );
    }
    SERVER_END_REQ;
    close( socketfd[1] );
    free( objattr );
    free( handles );
    free( jobs );

    if (status)
    {
        switch (status)
        {
        case STATUS_INVALID_IMAGE_WIN_64:
            ERR( "64-bit application %s not supported in 32-bit prefix\n", debugstr_us(&path) );
            break;
        case STATUS_INVALID_IMAGE_FORMAT:
            ERR( "%s not supported on this installation (machine %04x)\n",
                 debugstr_us(&path), pe_info.machine );
            break;
        }
        goto done;
    }

    if ((status = wine_server_alloc_object_attributes( thread_attr, &objattr, &attr_len ))) goto done;

    SERVER_START_REQ( new_thread )
    {
        req->process    = wine_server_obj_handle( process_handle );
        req->access     = thread_access;
        req->flags      = thread_flags;
        req->request_fd = -1;
        wine_server_add_data( req, objattr, attr_len );
        if (!(status = wine_server_call( req )))
        {
            thread_handle = wine_server_ptr_handle( reply->handle );
            thread_id     = reply->tid;
        }
    }
    SERVER_END_REQ;
    free( objattr );
    igx_role_spawn_progress( process_id, "thread-created", status, !status );
    if (status) goto done;

    /* create the child process */

    status = spawn_process( params, socketfd[0], unixdir, winedebug, &pe_info );
    igx_role_spawn_progress( process_id, "host-spawn", status, !status );
    if (status) goto done;

    close( socketfd[0] );
    socketfd[0] = -1;

    /* wait for the new process info to be ready */

    {
        NTSTATUS wait_status = NtWaitForSingleObject( process_info, FALSE, NULL );
        igx_role_spawn_progress( process_id, "startup-wait", wait_status, !wait_status );
    }
    SERVER_START_REQ( get_new_process_info )
    {
        req->info = wine_server_obj_handle( process_info );
        wine_server_call( req );
        success = reply->success;
        status = reply->exit_code;
    }
    SERVER_END_REQ;
    igx_role_spawn_progress( process_id, "startup-result", status, success );

    if (!success)
    {
        if (!igx_role_census_enabled())
            ERR( "iGameCX P6-197 SPAWN-CENSUS: image=%s FAILED, server exit_code=%x "
                 "(server-side constant, not the child's status)\n",
                 debugstr_us( &path ), (unsigned)status );
        if (!status) status = STATUS_INTERNAL_ERROR;
        goto done;
    }

    TRACE( "%s pid %04x tid %04x handles %p/%p\n", debugstr_us(&path),
           process_id, thread_id, process_handle, thread_handle );

    /* update output attributes */

    for (i = 0; i < attr_count; i++)
    {
        switch (ps_attr->Attributes[i].Attribute)
        {
        case PS_ATTRIBUTE_CLIENT_ID:
        {
            CLIENT_ID id = make_client_id( process_id, thread_id );
            SIZE_T size = min( ps_attr->Attributes[i].Size, sizeof(id) );
            memcpy( ps_attr->Attributes[i].ValuePtr, &id, size );
            if (ps_attr->Attributes[i].ReturnLength) *ps_attr->Attributes[i].ReturnLength = size;
            break;
        }
        case PS_ATTRIBUTE_IMAGE_INFO:
        {
            SECTION_IMAGE_INFORMATION info;
            SIZE_T size = min( ps_attr->Attributes[i].Size, sizeof(info) );
            virtual_fill_image_information( &pe_info, &info );
            memcpy( ps_attr->Attributes[i].ValuePtr, &info, size );
            if (ps_attr->Attributes[i].ReturnLength) *ps_attr->Attributes[i].ReturnLength = size;
            break;
        }
        case PS_ATTRIBUTE_TEB_ADDRESS:
        default:
            if (!(ps_attr->Attributes[i].Attribute & PS_ATTRIBUTE_INPUT))
                FIXME( "unhandled output attribute %lx\n", ps_attr->Attributes[i].Attribute );
            break;
        }
    }
    *process_handle_ptr = process_handle;
    *thread_handle_ptr = thread_handle;
    process_handle = thread_handle = 0;
    status = STATUS_SUCCESS;

done:
    if (file_handle) NtClose( file_handle );
    if (process_info) NtClose( process_info );
    if (process_handle) NtClose( process_handle );
    if (thread_handle) NtClose( thread_handle );
    if (socketfd[0] != -1) close( socketfd[0] );
    if (unixdir != -1) close( unixdir );
    free( startup_info );
    free( server_environment );
    free( winedebug );
    free( unix_name );
    free( nt_name.Buffer );
    return status;
}


/******************************************************************************
 *              NtTerminateProcess  (NTDLL.@)
 */
NTSTATUS WINAPI NtTerminateProcess( HANDLE handle, LONG exit_code )
{
    unsigned int ret;
    BOOL self = FALSE;
    ULONG diagnostic_target = 0;
    NTSTATUS diagnostic_query = STATUS_NOT_SUPPORTED;
    BOOL diagnostic_other = handle && handle != NtCurrentProcess() && igx_role_census_enabled();

#if defined(__APPLE__) && TARGET_OS_SIMULATOR
    if (exit_code == 83 && getenv( "IGAMECX_SIM_WILDS_SMC_FULL" ) &&
        !strcmp( getenv( "IGAMECX_SIM_WILDS_SMC_FULL" ), "1" ) &&
        getenv( "IGAMECX_FEX_SMC_FULL" ) &&
        !strcmp( getenv( "IGAMECX_FEX_SMC_FULL" ), "1" ))
    {
        extern __thread uint64_t g_igx_last_syscall_rip, g_igx_last_syscall_rsp;
        MEMORY_IMAGE_INFORMATION image = {0};
        ULONG_PTR base = (ULONG_PTR)NtCurrentTeb()->Peb->ImageBaseAddress;
        FILE *stream = igx_role_census_private_stream();
        unsigned int found = 0, i;
        if (stream && g_igx_last_syscall_rsp && base &&
            !NtQueryVirtualMemory( GetCurrentProcess(), (void *)base, MemoryImageInformation,
                                   &image, sizeof(image), NULL ) &&
            (ULONG_PTR)image.ImageBase == base && image.SizeOfImage == 0x12fe6000)
        {
            MEMORY_IMAGE_INFORMATION caller_image = {0};
            if (g_igx_last_syscall_rip &&
                !NtQueryVirtualMemory( GetCurrentProcess(), (void *)(ULONG_PTR)g_igx_last_syscall_rip,
                                       MemoryImageInformation, &caller_image,
                                       sizeof(caller_image), NULL ))
            {
                ULONG_PTR caller_base = (ULONG_PTR)caller_image.ImageBase;
                ULONG_PTR caller_rip = (ULONG_PTR)g_igx_last_syscall_rip;
                if (caller_rip >= caller_base && caller_rip - caller_base < caller_image.SizeOfImage)
                    fprintf( stream, "[igx-role-v1] phase=exit-game-syscall host-pid=%u wine-pid=%u kind=%s image-size=%016llx image-rva=%016llx\n",
                             (unsigned int)getpid(),
                             (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                             caller_base == base ? "main" : "other",
                             (unsigned long long)caller_image.SizeOfImage,
                             (unsigned long long)(caller_rip - caller_base) );
            }
            for (i = 0; i < 32 && found < 12; ++i)
            {
                uint64_t value = 0;
                vm_size_t copied = 0;
                MEMORY_IMAGE_INFORMATION return_image = {0};
                if (vm_read_overwrite( mach_task_self(),
                        (vm_address_t)(g_igx_last_syscall_rsp + i * sizeof(value)),
                        sizeof(value), (vm_address_t)&value, &copied ) != KERN_SUCCESS ||
                    copied != sizeof(value)) break;
                if (!value || NtQueryVirtualMemory( GetCurrentProcess(), (void *)(ULONG_PTR)value,
                        MemoryImageInformation, &return_image, sizeof(return_image), NULL )) continue;
                if (value < (ULONG_PTR)return_image.ImageBase ||
                    value - (ULONG_PTR)return_image.ImageBase >= return_image.SizeOfImage) continue;
                fprintf( stream, "[igx-role-v1] phase=exit-image-return host-pid=%u wine-pid=%u stack-index=%u kind=%s image-size=%016llx image-rva=%016llx\n",
                         (unsigned int)getpid(),
                         (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                         i, (ULONG_PTR)return_image.ImageBase == base ? "main" : "other",
                         (unsigned long long)return_image.SizeOfImage,
                         (unsigned long long)(value - (ULONG_PTR)return_image.ImageBase) );
                ++found;
            }
        }
    }
#endif

    if (diagnostic_other)
    {
        PROCESS_BASIC_INFORMATION info;
        diagnostic_query = NtQueryInformationProcess( handle, ProcessBasicInformation,
                                                      &info, sizeof(info), NULL );
        if (!diagnostic_query) diagnostic_target = (ULONG_PTR)info.UniqueProcessId;
    }

    if (getenv( "IGAMECX_TERMINATE_TRACE_MIN" ))
    {
        extern __thread uint64_t g_igx_last_syscall_rip;
        fprintf( stderr,
                 "[iGameCX EXIT-MIN pid=%d ppid=%d] NtTerminateProcess handle=%p "
                 "exit_code=%d (%#x) guest_syscall_rip=0x%llx\n",
                 getpid(), getppid(), handle, (int)exit_code, (unsigned)exit_code,
                 (unsigned long long)g_igx_last_syscall_rip );
        fflush( stderr );
    }

    if (getenv( "IGAMECX_TRACE_EXIT" ))
    {
        extern __thread uint64_t g_igx_last_syscall_rip, g_igx_last_syscall_rsp;
        void *bt[32];
        int n = backtrace( bt, 32 );
        fprintf( stderr, "[iGameCX EXIT] NtTerminateProcess handle=%p exit_code=%d (%#x)\n",
                 handle, (int)exit_code, (unsigned)exit_code );
        fprintf( stderr, "[iGameCX EXIT] guest syscall rip=0x%llx rsp=0x%llx\n",
                 (unsigned long long)g_igx_last_syscall_rip,
                 (unsigned long long)g_igx_last_syscall_rsp );
        if (g_igx_last_syscall_rsp)
        {
            const unsigned long long *sp = (const unsigned long long *)(uintptr_t)g_igx_last_syscall_rsp;
            int i;
            for (i = 0; i < 64; i++)
            {
                unsigned long long v = sp[i];
                if (v >= 0x140001000ull && v < 0x140156000ull)
                    fprintf( stderr, "[iGameCX EXIT]   guest-ret exe+0x%llx (sp+0x%x)\n",
                             v - 0x140000000ull, i * 8 );
                else if (v >= 0x6FFFFE9C0000ull && v < 0x6FFFFEC70000ull)
                    fprintf( stderr, "[iGameCX EXIT]   guest-ret Runtime+0x%llx (sp+0x%x)\n",
                             v - 0x6FFFFE9C0000ull, i * 8 );
            }
        }
        fflush( stderr );
        backtrace_symbols_fd( bt, n, 2 );
    }

    IGX_EXITDBG( "NtTerminateProcess enter handle/exit", (ULONG_PTR)handle, exit_code );
    if (__builtin_expect( igx_exitdbg_on, 0 )) { extern void igx_exitdbg_mark_term(void); if (!handle) igx_exitdbg_mark_term(); }
    SERVER_START_REQ( terminate_process )
    {
        req->handle    = wine_server_obj_handle( handle );
        req->exit_code = exit_code;
        ret = wine_server_call( req );
        self = reply->self;
        exit_code = reply->exit_code;
    }
    SERVER_END_REQ;
    IGX_EXITDBG( "NtTerminateProcess server returned self/ret", self, ret );
    if (diagnostic_other && !self)
    {
        FILE *stream = igx_role_census_private_stream();
        if (stream)
            fprintf( stream, "[igx-role-v1] phase=terminate-other host-pid=%u wine-pid=%u target-wine-pid=%u query-status=%08x exit-code=%08x status=%08x\n",
                     (unsigned int)getpid(),
                     (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                     diagnostic_target, (unsigned int)diagnostic_query,
                     (unsigned int)exit_code, ret );
    }
    if (self)
    {
        FILE *stream = igx_role_census_private_stream();
        if (stream)
            fprintf( stream, "[igx-role-v1] phase=terminate-self host-pid=%u wine-pid=%u exit-code=%08x\n",
                     (unsigned int)getpid(),
                     (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                     (unsigned int)exit_code );
        if (process_exiting) exit_process( exit_code );
        else if (!handle) process_exiting = TRUE;
        else abort_process( exit_code );
    }
    return ret;
}


#if defined(HAVE_MACH_MACH_H)

void fill_vm_counters( VM_COUNTERS_EX *pvmi, int unix_pid )
{
#if defined(MACH_TASK_BASIC_INFO)
    struct mach_task_basic_info info;
    mach_msg_type_number_t infoCount;

    if (unix_pid != -1) return; /* FIXME: Retrieve information for other processes. */

    infoCount = MACH_TASK_BASIC_INFO_COUNT;
    if(task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &infoCount) == KERN_SUCCESS)
    {
        pvmi->VirtualSize = info.resident_size + info.virtual_size;
        pvmi->PagefileUsage = info.virtual_size;
        pvmi->WorkingSetSize = info.resident_size;
        pvmi->PeakWorkingSetSize = info.resident_size_max;
    }
#endif
}

#elif defined(linux)

void fill_vm_counters( VM_COUNTERS_EX *pvmi, int unix_pid )
{
    FILE *f;
    char line[256], path[26];
    unsigned long value;

    if (unix_pid == -1)
        strcpy( path, "/proc/self/status" );
    else
        snprintf( path, sizeof(path), "/proc/%u/status", unix_pid);
    f = fopen( path, "r" );
    if (!f) return;

    while (fgets(line, sizeof(line), f))
    {
        if (sscanf(line, "VmPeak: %lu", &value))
            pvmi->PeakVirtualSize = (ULONG64)value * 1024;
        else if (sscanf(line, "VmSize: %lu", &value))
            pvmi->VirtualSize = (ULONG64)value * 1024;
        else if (sscanf(line, "VmHWM: %lu", &value))
            pvmi->PeakWorkingSetSize = (ULONG64)value * 1024;
        else if (sscanf(line, "VmRSS: %lu", &value))
            pvmi->WorkingSetSize = (ULONG64)value * 1024;
        else if (sscanf(line, "RssAnon: %lu", &value))
            pvmi->PagefileUsage += (ULONG64)value * 1024;
        else if (sscanf(line, "VmSwap: %lu", &value))
            pvmi->PagefileUsage += (ULONG64)value * 1024;
    }
    pvmi->PeakPagefileUsage = pvmi->PagefileUsage;

    fclose(f);
}

#elif defined(HAVE_LIBPROCSTAT)

void fill_vm_counters( VM_COUNTERS_EX *pvmi, int unix_pid )
{
    struct procstat *pstat;
    struct kinfo_proc *kip;
    unsigned int proc_count;

    pstat = procstat_open_sysctl();
    if (pstat)
    {
        kip = procstat_getprocs( pstat, KERN_PROC_PID, unix_pid == -1 ? getpid() : unix_pid, &proc_count );
        if (kip)
        {
            pvmi->VirtualSize = kip->ki_size;
            pvmi->PeakVirtualSize = kip->ki_size;
            pvmi->WorkingSetSize = kip->ki_rssize << PAGE_SHIFT;
            pvmi->PeakWorkingSetSize = kip->ki_rusage.ru_maxrss * 1024;
            procstat_freeprocs( pstat, kip );
        }
        procstat_close( pstat );
    }
}

#else

void fill_vm_counters( VM_COUNTERS_EX *pvmi, int unix_pid )
{
    /* FIXME : real data */
}

#endif

#define UNIMPLEMENTED_INFO_CLASS(c) \
    case c: \
        FIXME( "(process=%p) Unimplemented information class: " #c "\n", handle); \
        ret = STATUS_INVALID_INFO_CLASS; \
        break

/**********************************************************************
 *           NtQueryInformationProcess  (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryInformationProcess( HANDLE handle, PROCESSINFOCLASS class, void *info,
                                           ULONG size, ULONG *ret_len )
{
    unsigned int ret = STATUS_SUCCESS;
    ULONG len = 0;

    TRACE( "(%p,0x%08x,%p,0x%08x,%p)\n", handle, class, info, size, ret_len );

    switch (class)
    {
    UNIMPLEMENTED_INFO_CLASS(ProcessBasePriority);
    UNIMPLEMENTED_INFO_CLASS(ProcessRaisePriority);
    UNIMPLEMENTED_INFO_CLASS(ProcessExceptionPort);
    UNIMPLEMENTED_INFO_CLASS(ProcessAccessToken);
    UNIMPLEMENTED_INFO_CLASS(ProcessLdtInformation);
    UNIMPLEMENTED_INFO_CLASS(ProcessLdtSize);
    UNIMPLEMENTED_INFO_CLASS(ProcessIoPortHandlers);
    UNIMPLEMENTED_INFO_CLASS(ProcessPooledUsageAndLimits);
    UNIMPLEMENTED_INFO_CLASS(ProcessWorkingSetWatch);
    UNIMPLEMENTED_INFO_CLASS(ProcessUserModeIOPL);
    UNIMPLEMENTED_INFO_CLASS(ProcessEnableAlignmentFaultFixup);
    UNIMPLEMENTED_INFO_CLASS(ProcessWx86Information);
    UNIMPLEMENTED_INFO_CLASS(ProcessDeviceMap);
    UNIMPLEMENTED_INFO_CLASS(ProcessForegroundInformation);
    UNIMPLEMENTED_INFO_CLASS(ProcessLUIDDeviceMapsEnabled);
    UNIMPLEMENTED_INFO_CLASS(ProcessBreakOnTermination);
    UNIMPLEMENTED_INFO_CLASS(ProcessHandleTracing);

    case ProcessBasicInformation:
        {
            PROCESS_BASIC_INFORMATION pbi;
            const ULONG_PTR affinity_mask = get_system_affinity_mask();

            if (size >= sizeof(PROCESS_BASIC_INFORMATION))
            {
                if (!info) ret = STATUS_ACCESS_VIOLATION;
                else
                {
                    SERVER_START_REQ(get_process_info)
                    {
                        req->handle = wine_server_obj_handle( handle );
                        if ((ret = wine_server_call( req )) == STATUS_SUCCESS)
                        {
                            pbi.ExitStatus = reply->exit_code;
                            pbi.PebBaseAddress = wine_server_get_ptr( reply->peb );
                            pbi.AffinityMask = reply->affinity & affinity_mask;
                            pbi.BasePriority = reply->base_priority;
                            pbi.UniqueProcessId = reply->pid;
                            pbi.InheritedFromUniqueProcessId = reply->ppid;
                            if (is_old_wow64())
                            {
                                if (!is_machine_64bit( reply->machine ))
                                    pbi.PebBaseAddress = (PEB *)((char *)pbi.PebBaseAddress + 0x1000);
                                else
                                    pbi.PebBaseAddress = NULL;
                            }
                        }
                    }
                    SERVER_END_REQ;

                    memcpy( info, &pbi, sizeof(PROCESS_BASIC_INFORMATION) );
                    len = sizeof(PROCESS_BASIC_INFORMATION);
                }
                if (size > sizeof(PROCESS_BASIC_INFORMATION)) ret = STATUS_INFO_LENGTH_MISMATCH;
            }
            else
            {
                len = sizeof(PROCESS_BASIC_INFORMATION);
                ret = STATUS_INFO_LENGTH_MISMATCH;
            }
        }
        break;

    case ProcessIoCounters:
        {
            IO_COUNTERS pii;

            if (size >= sizeof(IO_COUNTERS))
            {
                if (!info) ret = STATUS_ACCESS_VIOLATION;
                else if (!handle) ret = STATUS_INVALID_HANDLE;
                else
                {
                    /* FIXME : real data */
                    memset(&pii, 0 , sizeof(IO_COUNTERS));
                    memcpy(info, &pii, sizeof(IO_COUNTERS));
                    len = sizeof(IO_COUNTERS);
                }
                if (size > sizeof(IO_COUNTERS)) ret = STATUS_INFO_LENGTH_MISMATCH;
            }
            else
            {
                len = sizeof(IO_COUNTERS);
                ret = STATUS_INFO_LENGTH_MISMATCH;
            }
        }
        break;

    case ProcessVmCounters:
        {
            VM_COUNTERS_EX pvmi;

            /* older Windows versions don't have the PrivateUsage field */
            if (size >= sizeof(VM_COUNTERS))
            {
                if (!info) ret = STATUS_ACCESS_VIOLATION;
                else
                {
                    memset(&pvmi, 0, sizeof(pvmi));
                    if (handle == GetCurrentProcess()) fill_vm_counters( &pvmi, -1 );
                    else
                    {
                        SERVER_START_REQ(get_process_vm_counters)
                        {
                            req->handle = wine_server_obj_handle( handle );
                            if (!(ret = wine_server_call( req )))
                            {
                                pvmi.PeakVirtualSize = reply->peak_virtual_size;
                                pvmi.VirtualSize = reply->virtual_size;
                                pvmi.PeakWorkingSetSize = reply->peak_working_set_size;
                                pvmi.WorkingSetSize = reply->working_set_size;
                                pvmi.PagefileUsage = reply->pagefile_usage;
                                pvmi.PeakPagefileUsage = reply->peak_pagefile_usage;
                            }
                        }
                        SERVER_END_REQ;
                        if (ret) break;
                    }
                    if (size >= sizeof(VM_COUNTERS_EX))
                        pvmi.PrivateUsage = pvmi.PagefileUsage;
                    len = size;
                    if (len != sizeof(VM_COUNTERS)) len = sizeof(VM_COUNTERS_EX);
                    memcpy(info, &pvmi, min(size, sizeof(pvmi)));
                }
                if (size != sizeof(VM_COUNTERS) && size != sizeof(VM_COUNTERS_EX))
                    ret = STATUS_INFO_LENGTH_MISMATCH;
            }
            else
            {
                len = sizeof(pvmi);
                ret = STATUS_INFO_LENGTH_MISMATCH;
            }
        }
        break;

    case ProcessTimes:
        {
            KERNEL_USER_TIMES pti = {{{0}}};

            if (size >= sizeof(KERNEL_USER_TIMES))
            {
                if (!info) ret = STATUS_ACCESS_VIOLATION;
                else if (!handle) ret = STATUS_INVALID_HANDLE;
                else
                {
                    long ticks = sysconf(_SC_CLK_TCK);
                    struct tms tms;

                    /* FIXME: user/kernel times only work for current process */
                    if (ticks && times( &tms ) != -1)
                    {
                        pti.UserTime.QuadPart = (ULONGLONG)tms.tms_utime * 10000000 / ticks;
                        pti.KernelTime.QuadPart = (ULONGLONG)tms.tms_stime * 10000000 / ticks;
                    }

                    SERVER_START_REQ(get_process_info)
                    {
                        req->handle = wine_server_obj_handle( handle );
                        if ((ret = wine_server_call( req )) == STATUS_SUCCESS)
                        {
                            pti.CreateTime.QuadPart = reply->start_time;
                            pti.ExitTime.QuadPart = reply->end_time;
                        }
                    }
                    SERVER_END_REQ;

                    memcpy(info, &pti, sizeof(KERNEL_USER_TIMES));
                    len = sizeof(KERNEL_USER_TIMES);
                }
                if (size > sizeof(KERNEL_USER_TIMES)) ret = STATUS_INFO_LENGTH_MISMATCH;
            }
            else
            {
                len = sizeof(KERNEL_USER_TIMES);
                ret = STATUS_INFO_LENGTH_MISMATCH;
            }
        }
        break;

    case ProcessDebugPort:
        len = sizeof(DWORD_PTR);
        if (size != len) return STATUS_INFO_LENGTH_MISMATCH;
        if (!info) ret = STATUS_ACCESS_VIOLATION;
        else
        {
            HANDLE debug;

            SERVER_START_REQ(get_process_debug_info)
            {
                req->handle = wine_server_obj_handle( handle );
                ret = wine_server_call( req );
                debug = wine_server_ptr_handle( reply->debug );
            }
            SERVER_END_REQ;
            if (ret == STATUS_SUCCESS)
            {
                *(DWORD_PTR *)info = ~0ul;
                NtClose( debug );
            }
            else if (ret == STATUS_PORT_NOT_SET)
            {
                *(DWORD_PTR *)info = 0;
                ret = STATUS_SUCCESS;
            }
            else return ret;
        }
        break;

    case ProcessPriorityBoost:
        len = sizeof(ULONG);
        if (size != len) return STATUS_INFO_LENGTH_MISMATCH;
        if (!info) ret = STATUS_ACCESS_VIOLATION;
        else
        {
            ULONG *disable_boost = info;
            SERVER_START_REQ(get_process_info)
            {
                req->handle = wine_server_obj_handle( handle );
                ret = wine_server_call( req );
                *disable_boost = reply->disable_boost;
            }
            SERVER_END_REQ;
        }
        break;

    case ProcessDebugFlags:
        len = sizeof(DWORD);
        if (size == len)
        {
            if (!info) ret = STATUS_ACCESS_VIOLATION;
            else
            {
                HANDLE debug;

                SERVER_START_REQ(get_process_debug_info)
                {
                    req->handle = wine_server_obj_handle( handle );
                    ret = wine_server_call( req );
                    debug = wine_server_ptr_handle( reply->debug );
                    *(DWORD *)info = reply->debug_children;
                }
                SERVER_END_REQ;
                if (ret == STATUS_SUCCESS) NtClose( debug );
                else if (ret == STATUS_PORT_NOT_SET) ret = STATUS_SUCCESS;
            }
        }
        else ret = STATUS_INFO_LENGTH_MISMATCH;
        break;

    case ProcessDefaultHardErrorMode:
        len = sizeof(process_error_mode);
        if (size == len) memcpy(info, &process_error_mode, len);
        else ret = STATUS_INFO_LENGTH_MISMATCH;
        break;

    case ProcessDebugObjectHandle:
        len = sizeof(HANDLE);
        if (size && ((ULONG_PTR)info & 3)) return STATUS_DATATYPE_MISALIGNMENT;
        /* STATUS_ACCESS_VIOLATION is returned on Windows for unaccessible ret_len even if ret_len is
         * not going to be written. */
        if (ret_len) *(volatile ULONG *)ret_len |= 0;
        if (size != len) return STATUS_INFO_LENGTH_MISMATCH;
        SERVER_START_REQ(get_process_debug_info)
        {
            req->handle = wine_server_obj_handle( handle );
            ret = wine_server_call( req );
            *(HANDLE *)info = wine_server_ptr_handle( reply->debug );
        }
        SERVER_END_REQ;
        break;

    case ProcessHandleCount:
        if (size >= 4)
        {
            if (!info) ret = STATUS_ACCESS_VIOLATION;
            else if (!handle) ret = STATUS_INVALID_HANDLE;
            else
            {
                FIXME( "ProcessHandleCount (%p,%p,0x%08x,%p) stub\n", handle, info, size, ret_len );
                memset(info, 0, 4);
                len = 4;
            }
            if (size > 4) ret = STATUS_INFO_LENGTH_MISMATCH;
        }
        else
        {
            len = 4;
            ret = STATUS_INFO_LENGTH_MISMATCH;
        }
        break;

    case ProcessHandleTable:
        FIXME( "ProcessHandleTable (%p,%p,0x%08x,%p) stub\n", handle, info, size, ret_len );
        len = 0;
        break;

    case ProcessAffinityMask:
        len = sizeof(ULONG_PTR);
        if (size == len)
        {
            const ULONG_PTR system_mask = get_system_affinity_mask();

            SERVER_START_REQ(get_process_info)
            {
                req->handle = wine_server_obj_handle( handle );
                if (!(ret = wine_server_call( req )))
                    *(ULONG_PTR *)info = reply->affinity & system_mask;
            }
            SERVER_END_REQ;
        }
        else return STATUS_INFO_LENGTH_MISMATCH;
        break;

    case ProcessSessionInformation:
        len = sizeof(DWORD);
        if (size == len)
        {
            SERVER_START_REQ(get_process_info)
            {
                req->handle = wine_server_obj_handle( handle );
                if (!(ret = wine_server_call( req )))
                    *(DWORD *)info = reply->session_id;
            }
            SERVER_END_REQ;
        }
        else ret = STATUS_INFO_LENGTH_MISMATCH;
        break;

    case ProcessWow64Information:
        len = sizeof(ULONG_PTR);
        if (size != len) return STATUS_INFO_LENGTH_MISMATCH;
        if (handle == GetCurrentProcess())
            *(ULONG_PTR *)info = is_old_wow64() ? (ULONG_PTR)peb : (ULONG_PTR)wow_peb;
        else
        {
            ULONG_PTR val = 0;

            SERVER_START_REQ( get_process_info )
            {
                req->handle = wine_server_obj_handle( handle );
                ret = wine_server_call( req );
                if (!ret && !is_machine_64bit( reply->machine ) && is_machine_64bit( native_machine ))
                    val = reply->peb + 0x1000;
            }
            SERVER_END_REQ;
            if (!ret) *(ULONG_PTR *)info = val;
        }
        break;

    case ProcessImageFileName:
        /* FIXME: Should return a device path */
    case ProcessImageFileNameWin32:
        SERVER_START_REQ( get_process_image_name )
        {
            const unsigned int min_size = sizeof(UNICODE_STRING) + sizeof(WCHAR);
            UNICODE_STRING *str = info;

            req->handle = wine_server_obj_handle( handle );
            req->win32  = (class == ProcessImageFileNameWin32);
            wine_server_set_reply( req, str ? str + 1 : NULL,
                                   size > min_size ? size - min_size : 0 );
            ret = wine_server_call( req );
            if (ret == STATUS_BUFFER_TOO_SMALL) ret = STATUS_INFO_LENGTH_MISMATCH;
            len = min_size + reply->len;
            if (ret == STATUS_SUCCESS)
            {
                str->Length = reply->len;
                str->MaximumLength = str->Length + sizeof(WCHAR);
                str->Buffer = (PWSTR)(str + 1);
                str->Buffer[str->Length / sizeof(WCHAR)] = 0;
            }
        }
        SERVER_END_REQ;
        break;

    case ProcessExecuteFlags:
        len = sizeof(ULONG);
        if (size != len)
            ret = STATUS_INFO_LENGTH_MISMATCH;
        else if (is_win64 && !is_wow64())
            *(ULONG *)info = MEM_EXECUTE_OPTION_DISABLE |
                             MEM_EXECUTE_OPTION_DISABLE_THUNK_EMULATION |
                             MEM_EXECUTE_OPTION_PERMANENT;
        else
            *(ULONG *)info = execute_flags;
        break;

    case ProcessPriorityClass:
        len = sizeof(PROCESS_PRIORITY_CLASS);
        if (size == len)
        {
            if (!info) ret = STATUS_ACCESS_VIOLATION;
            else
            {
                PROCESS_PRIORITY_CLASS *priority = info;

                SERVER_START_REQ(get_process_info)
                {
                    req->handle = wine_server_obj_handle( handle );
                    if ((ret = wine_server_call( req )) == STATUS_SUCCESS)
                    {
                        priority->PriorityClass = reply->priority;
                        /* FIXME: Not yet supported by the wineserver */
                        priority->Foreground = FALSE;
                    }
                }
                SERVER_END_REQ;
            }
        }
        else ret = STATUS_INFO_LENGTH_MISMATCH;
        break;

    case ProcessCookie:
        if (handle == NtCurrentProcess())
        {
            len = sizeof(ULONG);
            if (size == len) *(ULONG *)info = process_cookie;
            else ret = STATUS_INFO_LENGTH_MISMATCH;
        }
        else ret = STATUS_INVALID_PARAMETER;
        break;

    case ProcessImageInformation:
        len = sizeof(SECTION_IMAGE_INFORMATION);
        if (size == len)
        {
            if (info)
            {
                struct pe_image_info pe_info;

                SERVER_START_REQ( get_process_info )
                {
                    req->handle = wine_server_obj_handle( handle );
                    wine_server_set_reply( req, &pe_info, sizeof(pe_info) );
                    if ((ret = wine_server_call( req )) == STATUS_SUCCESS)
                        virtual_fill_image_information( &pe_info, info );
                }
                SERVER_END_REQ;
            }
            else ret = STATUS_ACCESS_VIOLATION;
        }
        else ret = STATUS_INFO_LENGTH_MISMATCH;
        break;

    case ProcessCycleTime:
        len = sizeof(PROCESS_CYCLE_TIME_INFORMATION);
        if (size == len)
        {
            if (!info) ret = STATUS_ACCESS_VIOLATION;
            else
            {
                PROCESS_CYCLE_TIME_INFORMATION cycles;

                FIXME( "ProcessCycleTime (%p,%p,0x%08x,%p) stub\n", handle, info, size, ret_len );
                cycles.AccumulatedCycles = 0;
                cycles.CurrentCycleCount = 0;

                memcpy(info, &cycles, sizeof(PROCESS_CYCLE_TIME_INFORMATION));
            }
        }
        else ret = STATUS_INFO_LENGTH_MISMATCH;
        break;

    case ProcessQuotaLimits:
        {
            QUOTA_LIMITS qlimits;

            FIXME( "ProcessQuotaLimits (%p,%p,0x%08x,%p) stub\n", handle, info, size, ret_len );

            len = sizeof(QUOTA_LIMITS);
            if (size == len)
            {
                if (!handle) ret = STATUS_INVALID_HANDLE;
                else
                {
                    /* FIXME: SetProcessWorkingSetSize can also set the quota values.
                                Quota Limits should be stored inside the process. */
                    qlimits.PagedPoolLimit = (SIZE_T)-1;
                    qlimits.NonPagedPoolLimit = (SIZE_T)-1;
                    /* Default minimum working set size is 204800 bytes (50 Pages) */
                    qlimits.MinimumWorkingSetSize = 204800;
                    /* Default maximum working set size is 1413120 bytes (345 Pages) */
                    qlimits.MaximumWorkingSetSize = 1413120;
                    qlimits.PagefileLimit = (SIZE_T)-1;
                    qlimits.TimeLimit.QuadPart = -1;
                    memcpy(info, &qlimits, len);
                }
            }
            else ret = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }

    default:
        FIXME("(%p,info_class=%d,%p,0x%08x,%p) Unknown information class\n",
              handle, class, info, size, ret_len );
        ret = STATUS_INVALID_INFO_CLASS;
        break;
    }

    if (ret_len) *ret_len = len;
    return ret;
}

#ifndef _WIN64

/**********************************************************************
 *           NtWow64QueryInformationProcess64  (NTDLL.@)
 */
NTSTATUS WINAPI NtWow64QueryInformationProcess64( HANDLE handle, PROCESSINFOCLASS class, void *info,
                                                  ULONG size, ULONG *ret_len )
{
    NTSTATUS ret;
    ULONG len = 0;

    TRACE( "(%p,0x%08x,%p,0x%08x,%p)\n", handle, class, info, size, ret_len );

    switch (class)
    {
    case ProcessBasicInformation:
        {
            PROCESS_BASIC_INFORMATION64 pbi;
            const ULONG_PTR affinity_mask = get_system_affinity_mask();

            if (size >= sizeof(PROCESS_BASIC_INFORMATION64))
            {
                if (!info) ret = STATUS_ACCESS_VIOLATION;
                else
                {
                    SERVER_START_REQ(get_process_info)
                    {
                        req->handle = wine_server_obj_handle( handle );
                        if ((ret = wine_server_call( req )) == STATUS_SUCCESS)
                        {
                            pbi.ExitStatus = reply->exit_code;
                            pbi.PebBaseAddress = (ULONG)wine_server_get_ptr( reply->peb );
                            pbi.AffinityMask = reply->affinity & affinity_mask;
                            pbi.BasePriority = reply->base_priority;
                            pbi.UniqueProcessId = reply->pid;
                            pbi.InheritedFromUniqueProcessId = reply->ppid;
                        }
                    }
                    SERVER_END_REQ;

                    memcpy( info, &pbi, sizeof(PROCESS_BASIC_INFORMATION64) );
                    len = sizeof(PROCESS_BASIC_INFORMATION64);
                }
                if (size > sizeof(PROCESS_BASIC_INFORMATION64)) ret = STATUS_INFO_LENGTH_MISMATCH;
            }
            else
            {
                len = sizeof(PROCESS_BASIC_INFORMATION64);
                ret = STATUS_INFO_LENGTH_MISMATCH;
            }
        }
        break;

    default:
        return STATUS_NOT_IMPLEMENTED;
    }

    if (ret_len) *ret_len = len;
    return ret;
}

#endif

/**********************************************************************
 *           NtSetInformationProcess  (NTDLL.@)
 */
NTSTATUS WINAPI NtSetInformationProcess( HANDLE handle, PROCESSINFOCLASS class, void *info, ULONG size )
{
    unsigned int ret = STATUS_SUCCESS;

    switch (class)
    {
    case ProcessAccessToken:
    {
        const PROCESS_ACCESS_TOKEN *token = info;

        if (size != sizeof(PROCESS_ACCESS_TOKEN)) return STATUS_INFO_LENGTH_MISMATCH;

        SERVER_START_REQ( set_process_info )
        {
            req->handle = wine_server_obj_handle( handle );
            req->token = wine_server_obj_handle( token->Token );
            req->mask = SET_PROCESS_INFO_TOKEN;
            ret = wine_server_call( req );
        }
        SERVER_END_REQ;
        break;
    }

    case ProcessDefaultHardErrorMode:
        if (size != sizeof(UINT)) return STATUS_INVALID_PARAMETER;
        process_error_mode = *(UINT *)info;
        break;

    case ProcessAffinityMask:
    {
        const ULONG_PTR system_mask = get_system_affinity_mask();

        if (size != sizeof(DWORD_PTR)) return STATUS_INVALID_PARAMETER;
        if (*(PDWORD_PTR)info & ~system_mask)
            return STATUS_INVALID_PARAMETER;
        if (!*(PDWORD_PTR)info)
            return STATUS_INVALID_PARAMETER;
        SERVER_START_REQ( set_process_info )
        {
            req->handle   = wine_server_obj_handle( handle );
            req->affinity = *(PDWORD_PTR)info;
            req->mask     = SET_PROCESS_INFO_AFFINITY;
            ret = wine_server_call( req );
        }
        SERVER_END_REQ;
        break;
    }
    case ProcessPriorityClass:
        if (size != sizeof(PROCESS_PRIORITY_CLASS)) return STATUS_INVALID_PARAMETER;
        else
        {
            PROCESS_PRIORITY_CLASS* ppc = info;

            SERVER_START_REQ( set_process_info )
            {
                req->handle   = wine_server_obj_handle( handle );
                /* FIXME Foreground isn't used */
                req->priority = ppc->PriorityClass;
                req->mask     = SET_PROCESS_INFO_PRIORITY;
                ret = wine_server_call( req );
            }
            SERVER_END_REQ;
        }
        break;

    case ProcessBasePriority:
        if (size != sizeof(KPRIORITY)) return STATUS_INVALID_PARAMETER;
        else
        {
            KPRIORITY* base_priority = info;

            SERVER_START_REQ( set_process_info )
            {
                req->handle        = wine_server_obj_handle( handle );
                req->base_priority = *base_priority;
                req->mask          = SET_PROCESS_INFO_BASE_PRIORITY;
                ret = wine_server_call( req );
            }
            SERVER_END_REQ;
        }
        break;

    case ProcessPriorityBoost:
        if (size != sizeof(ULONG)) return STATUS_INVALID_PARAMETER;
        else
        {
            ULONG* disable_boost = info;

            SERVER_START_REQ( set_process_info )
            {
                req->handle        = wine_server_obj_handle( handle );
                req->disable_boost = *disable_boost;
                req->mask          = SET_PROCESS_INFO_DISABLE_BOOST;
                ret = wine_server_call( req );
            }
            SERVER_END_REQ;
        }
        break;

    case ProcessExecuteFlags:
        if ((is_win64 && !is_wow64()) || size != sizeof(ULONG)) return STATUS_INVALID_PARAMETER;
        if (execute_flags & MEM_EXECUTE_OPTION_PERMANENT) return STATUS_ACCESS_DENIED;
        else
        {
            BOOL enable;
            switch (*(ULONG *)info & (MEM_EXECUTE_OPTION_ENABLE|MEM_EXECUTE_OPTION_DISABLE))
            {
            case MEM_EXECUTE_OPTION_ENABLE:
                enable = TRUE;
                break;
            case MEM_EXECUTE_OPTION_DISABLE:
                enable = FALSE;
                break;
            default:
                return STATUS_INVALID_PARAMETER;
            }
            execute_flags = *(ULONG *)info;
            virtual_set_force_exec( enable );
        }
        break;

    case ProcessInstrumentationCallback:
    {
        PROCESS_INSTRUMENTATION_CALLBACK_INFORMATION *instr = info;
        void *callback;

        if (size < sizeof(callback)) return STATUS_INFO_LENGTH_MISMATCH;
        if (size >= sizeof(PROCESS_INSTRUMENTATION_CALLBACK_INFORMATION)) callback = instr->Callback;
        else                                                              callback = *(void **)info;
        ret = STATUS_SUCCESS;
        if (handle != GetCurrentProcess())
        {
            FIXME( "Setting ProcessInstrumentationCallback is not yet supported for other process.\n" );
            break;
        }
        set_process_instrumentation_callback( callback );
        break;
    }

    case ProcessThreadStackAllocation:
    {
        void *addr = NULL;
        SIZE_T reserve;
        PROCESS_STACK_ALLOCATION_INFORMATION *stack = info;
        if (size == sizeof(PROCESS_STACK_ALLOCATION_INFORMATION_EX))
            stack = &((PROCESS_STACK_ALLOCATION_INFORMATION_EX *)info)->AllocInfo;
        else if (size != sizeof(*stack)) return STATUS_INFO_LENGTH_MISMATCH;

        reserve = stack->ReserveSize;
        ret = NtAllocateVirtualMemory( GetCurrentProcess(), &addr, stack->ZeroBits, &reserve,
                                       MEM_RESERVE, PAGE_READWRITE );
        if (!ret)
        {
#ifdef VALGRIND_STACK_REGISTER
            VALGRIND_STACK_REGISTER( addr, (char *)addr + reserve );
#endif
            stack->StackBase = addr;
        }
        break;
    }

    case ProcessManageWritesToExecutableMemory:
    {
#ifdef __aarch64__
        const MANAGE_WRITES_TO_EXECUTABLE_MEMORY *mem = info;

        if (size != sizeof(*mem)) return STATUS_INFO_LENGTH_MISMATCH;
        if (handle != GetCurrentProcess()) return STATUS_NOT_SUPPORTED;
        if (mem->Version != 2) return STATUS_REVISION_MISMATCH;
        if (mem->ThreadAllowWrites) return STATUS_INVALID_PARAMETER;
        virtual_enable_write_exceptions( mem->ProcessEnableWriteExceptions );
        break;
#else
        return STATUS_NOT_SUPPORTED;
#endif
    }

    case ProcessWineMakeProcessSystem:
        if (size != sizeof(HANDLE *)) return STATUS_INFO_LENGTH_MISMATCH;
        SERVER_START_REQ( make_process_system )
        {
            req->handle = wine_server_obj_handle( handle );
            if (!(ret = wine_server_call( req )))
                *(HANDLE *)info = wine_server_ptr_handle( reply->event );
        }
        SERVER_END_REQ;
        return ret;

    case ProcessWineGrantAdminToken:
        SERVER_START_REQ( grant_process_admin_token )
        {
            req->handle = wine_server_obj_handle( handle );
            ret = wine_server_call( req );
        }
        SERVER_END_REQ;
        break;

    case ProcessPowerThrottlingState:
        FIXME( "ProcessPowerThrottlingState - stub\n" );
        return STATUS_SUCCESS;

    default:
        FIXME( "(%p,0x%08x,%p,0x%08x) stub\n", handle, class, info, size );
        ret = STATUS_NOT_IMPLEMENTED;
        break;
    }
    return ret;
}


/**********************************************************************
 *           NtOpenProcess  (NTDLL.@)
 */
NTSTATUS WINAPI NtOpenProcess( HANDLE *handle, ACCESS_MASK access,
                               const OBJECT_ATTRIBUTES *attr, const CLIENT_ID *id )
{
    unsigned int status;

    *handle = 0;

    SERVER_START_REQ( open_process )
    {
        req->pid        = HandleToULong( id->UniqueProcess );
        req->access     = access;
        req->attributes = attr ? attr->Attributes : 0;
        status = wine_server_call( req );
        if (!status) *handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;
    return status;
}


/**********************************************************************
 *           NtSuspendProcess  (NTDLL.@)
 */
NTSTATUS WINAPI NtSuspendProcess( HANDLE handle )
{
    unsigned int ret;

    SERVER_START_REQ( suspend_process )
    {
        req->handle = wine_server_obj_handle( handle );
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/**********************************************************************
 *           NtResumeProcess  (NTDLL.@)
 */
NTSTATUS WINAPI NtResumeProcess( HANDLE handle )
{
    unsigned int ret;

    SERVER_START_REQ( resume_process )
    {
        req->handle = wine_server_obj_handle( handle );
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/**********************************************************************
 *           NtGetNextProcess  (NTDLL.@)
 */
NTSTATUS WINAPI NtGetNextProcess( HANDLE process, ACCESS_MASK access, ULONG attributes,
                                  ULONG flags, HANDLE *handle )
{
    HANDLE ret_handle = 0;
    unsigned int ret;

    TRACE( "process %p, access %#x, attributes %#x, flags %#x, handle %p.\n",
           process, access, attributes, flags, handle );

    SERVER_START_REQ( get_next_process )
    {
        req->last = wine_server_obj_handle( process );
        req->access = access;
        req->attributes = attributes;
        req->flags = flags;
        if (!(ret = wine_server_call( req ))) ret_handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;

    *handle = ret_handle;
    return ret;
}


/**********************************************************************
 *           NtDebugActiveProcess  (NTDLL.@)
 */
NTSTATUS WINAPI NtDebugActiveProcess( HANDLE process, HANDLE debug )
{
    unsigned int ret;

    SERVER_START_REQ( debug_process )
    {
        req->handle = wine_server_obj_handle( process );
        req->debug  = wine_server_obj_handle( debug );
        req->attach = 1;
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/**********************************************************************
 *           NtRemoveProcessDebug  (NTDLL.@)
 */
NTSTATUS WINAPI NtRemoveProcessDebug( HANDLE process, HANDLE debug )
{
    unsigned int ret;

    SERVER_START_REQ( debug_process )
    {
        req->handle = wine_server_obj_handle( process );
        req->debug  = wine_server_obj_handle( debug );
        req->attach = 0;
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/**********************************************************************
 *           NtDebugContinue  (NTDLL.@)
 */
NTSTATUS WINAPI NtDebugContinue( HANDLE handle, CLIENT_ID *client, NTSTATUS status )
{
    unsigned int ret;

    SERVER_START_REQ( continue_debug_event )
    {
        req->debug  = wine_server_obj_handle( handle );
        req->pid    = HandleToULong( client->UniqueProcess );
        req->tid    = HandleToULong( client->UniqueThread );
        req->status = status;
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}
