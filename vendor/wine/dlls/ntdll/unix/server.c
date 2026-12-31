/*
 * Wine server communication
 *
 * Copyright (C) 1998 Alexandre Julliard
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
#ifdef __APPLE__
# include "wine/igx_fw.h"
#else
# define igx_dlopen dlopen
#endif

#ifdef __APPLE__
# include <TargetConditionals.h>
#endif

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#ifdef HAVE_LWP_H
#include <lwp.h>
#endif
#ifdef HAVE_PTHREAD_NP_H
# include <pthread_np.h>
#endif
#ifdef HAVE_PWD_H
# include <pwd.h>
#endif
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#ifdef HAVE_SYS_UN_H
#include <sys/un.h>
#endif
#ifdef HAVE_SYS_PRCTL_H
# include <sys/prctl.h>
#endif
#include <sys/stat.h>
#ifdef HAVE_SYS_SYSCALL_H
# include <sys/syscall.h>
#endif
#ifdef HAVE_SYS_UIO_H
#include <sys/uio.h>
#endif
#ifdef HAVE_SYS_THR_H
#include <sys/thr.h>
#endif
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#include <spawn.h>
#ifndef _POSIX_SPAWN_DISABLE_ASLR
#define _POSIX_SPAWN_DISABLE_ASLR 0x0100
#endif
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winnt.h"
#include "winioctl.h"
#include "wine/server.h"
#include "wine/debug.h"
#include "wine/igamecx_role_census.h"
#include "wine/unixlib.h"
#include "unix_private.h"
#include "ddk/wdm.h"
#include "igx_guest_accessor_shim.h"

WINE_DEFAULT_DEBUG_CHANNEL(server);
WINE_DECLARE_DEBUG_CHANNEL(syscall);

#ifndef MSG_CMSG_CLOEXEC
#define MSG_CMSG_CLOEXEC 0
#endif

#define SOCKETNAME "socket"        /* name of the socket file */
#define LOCKNAME   "lock"          /* name of the lock file */

static const char *server_dir;

unsigned int supported_machines_count = 0;
USHORT supported_machines[8] = { 0 };
USHORT native_machine = 0;
BOOL process_exiting = FALSE;

timeout_t server_start_time = 0;  /* time of server startup */

sigset_t server_block_set;  /* signals to block during server calls */
static int fd_socket = -1;  /* socket to exchange file descriptors with the server */
static int initial_cwd = -1;
static pid_t server_pid;
pthread_mutex_t fd_cache_mutex = PTHREAD_MUTEX_INITIALIZER;

/* atomically exchange a 64-bit value */
static inline LONG64 interlocked_xchg64( LONG64 *dest, LONG64 val )
{
#ifdef _WIN64
    return (LONG64)InterlockedExchangePointer( (void **)dest, (void *)val );
#else
    LONG64 tmp = *dest;
    while (InterlockedCompareExchange64( dest, val, tmp ) != tmp) tmp = *dest;
    return tmp;
#endif
}

#ifdef __GNUC__
static void fatal_error( const char *err, ... ) __attribute__((noreturn, format(printf,1,2)));
static void fatal_perror( const char *err, ... ) __attribute__((noreturn, format(printf,1,2)));
static void server_connect_error( const char *serverdir ) __attribute__((noreturn));
#endif

/* die on a fatal error; use only during initialization */
static void fatal_error( const char *err, ... )
{
    va_list args;

    va_start( args, err );
    fprintf( stderr, "wine: " );
    vfprintf( stderr, err, args );
    va_end( args );
    exit(1);
}

/* die on a fatal error; use only during initialization */
static void fatal_perror( const char *err, ... )
{
    va_list args;

    va_start( args, err );
    fprintf( stderr, "wine: " );
    vfprintf( stderr, err, args );
    perror( " " );
    va_end( args );
    exit(1);
}

/***********************************************************************
 *           server_protocol_error
 */
static DECLSPEC_NORETURN void server_protocol_error( const char *err, ... )
{
    va_list args;

    va_start( args, err );
    fprintf( stderr, "wine client error:%x: ", GetCurrentThreadId() );
    vfprintf( stderr, err, args );
    va_end( args );
    abort_thread(1);
}


/***********************************************************************
 *           server_protocol_perror
 */
static DECLSPEC_NORETURN void server_protocol_perror( const char *err )
{
    fprintf( stderr, "wine client error:%x: ", GetCurrentThreadId() );
    perror( err );
    abort_thread(1);
}


/***********************************************************************
 *           send_request
 *
 * Send a request to the server.
 */
static int igamecx_sc_trace_on(void)
{
    static int v = -1;
    if (v < 0) v = getenv( "IGAMECX_SERVERCALL_TRACE" ) ? 1 : 0;
    return v;
}
#define IGAMECX_SC_LOG(...) do { if (igamecx_sc_trace_on()) fprintf( stderr, __VA_ARGS__ ); } while (0)

static unsigned int send_request( const struct __server_request_info *req )
{
    int request_fd = get_thread_data()->request_fd;
    enum request igx_req = req->u.req.request_header.req;
    int igx_cd = (igx_req == REQ_create_device);
    int igx_cdm = 0;

    if (igx_cd)
    {
        IGAMECX_SC_LOG( "[servercall-trace] send_request: create_device fd=%d "
                        "request_size=%u data_count=%u\n", request_fd,
                        req->u.req.request_header.request_size, req->data_count );
        IGAMECX_SC_LOG( "[reqlayout-trace] unix-side send_request layout req_base=%p "
                        "sizeof_info=%zu off_data=%zu off_data_count=%zu\n",
                        (void *)req, sizeof(struct __server_request_info),
                        (size_t)offsetof(struct __server_request_info, data),
                        (size_t)offsetof(struct __server_request_info, data_count) );
        IGAMECX_SC_LOG( "[reqlayout-trace] unix-side send_request data[0] read "
                        "data0_addr=%p data0_ptr=%p data0_size=%u\n",
                        (void *)&req->data[0], (void *)req->data[0].ptr,
                        (unsigned int)req->data[0].size );
    }

    if (!req->u.req.request_header.request_size)
    {
        data_size_t to_write = sizeof(req->u.req);
        const char *write_ptr = (const char *)&req->u.req;

        if (igx_cdm)
            IGAMECX_SC_LOG( "[servercall-trace] send_request: create_device_manager (compare) "
                            "fd=%d buf=%p len=%u\n", request_fd, (void *)write_ptr,
                            (unsigned int)to_write );
        for (;;)
        {
            ssize_t ret = write( request_fd, write_ptr, to_write );
            if (igx_cdm)
                IGAMECX_SC_LOG( "[servercall-trace] send_request: create_device_manager write -> "
                                "ret=%zd errno=%d\n", ret, errno );
            if (ret == to_write) return STATUS_SUCCESS;
            if (ret < 0) break;
            to_write -= ret;
            write_ptr += ret;
        }
    }
    else
    {
        data_size_t to_write = sizeof(req->u.req) + req->u.req.request_header.request_size;
        struct iovec vec[__SERVER_MAX_DATA+1];
        unsigned int i, j;

        vec[0].iov_base = (void *)&req->u.req;
        vec[0].iov_len = sizeof(req->u.req);
        for (i = 0; i < req->data_count; i++)
        {
            vec[i+1].iov_base = (void *)req->data[i].ptr;
            vec[i+1].iov_len = req->data[i].size;
        }

        if (igx_cd)
        {
            unsigned int k;
            for (k = 0; k < i + 1; k++)
                IGAMECX_SC_LOG( "[servercall-trace] send_request: create_device vec[%u] "
                                "base=%p len=%u\n", k, vec[k].iov_base,
                                (unsigned int)vec[k].iov_len );
        }

        for (;;)
        {
            ssize_t ret = writev( request_fd, vec, i + 1 );
            if (igx_cd)
                IGAMECX_SC_LOG( "[servercall-trace] send_request: create_device writev -> "
                                "ret=%zd errno=%d\n", ret, errno );
            if (ret == to_write) return STATUS_SUCCESS;
            if (ret < 0) break;
            to_write -= ret;
            for (j = 0; j < i + 1; j++)
            {
                if (ret >= vec[j].iov_len)
                {
                    ret -= vec[j].iov_len;
                    vec[j].iov_len = 0;
                }
                else
                {
                    vec[j].iov_base = (char *)vec[j].iov_base + ret;
                    vec[j].iov_len -= ret;
                    break;
                }
            }
        }
    }

    if (igx_cd)
        IGAMECX_SC_LOG( "[servercall-trace] send_request: create_device send FAILED errno=%d (%s)\n",
                        errno,
                        errno == EFAULT ? "EFAULT -> STATUS_ACCESS_VIOLATION" :
                        errno == EPIPE  ? "EPIPE -> abort_thread" : "other -> server_protocol_perror" );

    if (errno == EPIPE) abort_thread(0);
    if (errno == EFAULT) return STATUS_ACCESS_VIOLATION;
    server_protocol_perror( "write" );
}


/***********************************************************************
 *           read_reply_data
 *
 * Read data from the reply buffer; helper for wait_reply.
 */
static void read_reply_data( int reply_fd, void *buffer, size_t size )
{
    int ret;

    for (;;)
    {
        if ((ret = read( reply_fd, buffer, size )) > 0)
        {
            if (!(size -= ret)) return;
            buffer = (char *)buffer + ret;
            continue;
        }
        if (!ret) break;
        if (errno == EINTR)
        {
            igamecx_replay_deferred_suspend();
            igx_quit_poll();
            continue;
        }
        if (errno == EPIPE) break;
        server_protocol_perror("read");
    }
    /* the server closed the connection; time to die... */
    abort_thread(0);
}


/***********************************************************************
 *           wait_reply
 *
 * Wait for a reply from the server.
 */
static inline unsigned int wait_reply( int reply_fd, struct __server_request_info *req )
{
    read_reply_data( reply_fd, &req->u.reply, sizeof(req->u.reply) );
    if (req->u.reply.reply_header.reply_size)
        read_reply_data( reply_fd, req->reply_data, req->u.reply.reply_header.reply_size );
    return req->u.reply.reply_header.error;
}


/***********************************************************************
 *           server_call_unlocked
 */
unsigned int server_call_unlocked( void *req_ptr )
{
    struct thread_data *data = get_thread_data();
    struct __server_request_info * const req = req_ptr;
    unsigned int ret;

    if ((ret = send_request( req ))) return ret;
    return wait_reply( data->reply_fd, req );
}


/***********************************************************************
 *           wine_server_call
 *
 * Perform a server call.
 */
unsigned int CDECL wine_server_call( void *req_ptr )
{
    sigset_t old_set;
    unsigned int ret;

    pthread_sigmask( SIG_BLOCK, &server_block_set, &old_set );
    ret = server_call_unlocked( req_ptr );
    pthread_sigmask( SIG_SETMASK, &old_set, NULL );
    return ret;
}


/***********************************************************************
 *           unixcall_wine_server_call
 *
 * Perform a server call.
 */
NTSTATUS unixcall_wine_server_call( void *args )
{
    if (igamecx_sc_trace_on())
    {
        const struct __server_request_info *r = args;
        if (r->u.req.request_header.req == REQ_create_device)
            IGAMECX_SC_LOG( "[reqthunk-trace] unixcall_wine_server_call (64-bit path) "
                            "create_device args=%p\n", args );
    }
    return wine_server_call( args );
}


#define IGX_MAXHELD 32
static __thread pthread_mutex_t *igx_held[IGX_MAXHELD];
static __thread int igx_held_n;

static inline BOOL igx_exit_without_locks(void)
{
    return process_exiting && !igx_self_slot();
}

static void igx_held_add( pthread_mutex_t *mutex )
{
    int n = igx_held_n;

    igx_held_n = n + 1;
    if (n < IGX_MAXHELD) igx_held[n] = mutex;
}

static void igx_held_remove( pthread_mutex_t *mutex )
{
    int cnt = igx_held_n < IGX_MAXHELD ? igx_held_n : IGX_MAXHELD, i = cnt, k;

    while (i-- > 0) if (igx_held[i] == mutex) break;
    if (i >= 0)
    {
        for (k = i; k + 1 < cnt; k++) igx_held[k] = igx_held[k + 1];
        igx_held[cnt - 1] = NULL;
        igx_held_n--;
    }
    else if (igx_held_n > IGX_MAXHELD) igx_held_n--;
}

__attribute__((visibility("default"))) int igx_unix_mutex_lock( pthread_mutex_t *mutex )
{
    int ret = pthread_mutex_lock( mutex );
    if (!ret) igx_held_add( mutex );
    return ret;
}

__attribute__((visibility("default"))) int igx_unix_mutex_trylock( pthread_mutex_t *mutex )
{
    int ret = pthread_mutex_trylock( mutex );
    if (!ret) igx_held_add( mutex );
    return ret;
}

__attribute__((visibility("default"))) int igx_unix_mutex_unlock( pthread_mutex_t *mutex )
{
    igx_held_remove( mutex );
    return pthread_mutex_unlock( mutex );
}

__attribute__((visibility("default"))) int igx_unix_mutex_held( pthread_mutex_t *mutex )
{
    int i = igx_held_n < IGX_MAXHELD ? igx_held_n : IGX_MAXHELD;

    while (i-- > 0) if (igx_held[i] == mutex) return 1;
    return 0;
}

void mutex_lock( pthread_mutex_t *mutex )
{
    if (igx_exit_without_locks()) return;
    pthread_mutex_lock( mutex );
    igx_held_add( mutex );
}

void mutex_unlock( pthread_mutex_t *mutex )
{
    igx_held_remove( mutex );
    if (!igx_exit_without_locks()) pthread_mutex_unlock( mutex );
}

int igx_held_sections(void)
{
    return igx_held_n;
}

int igx_release_held_sections_above( int keep )
{
    int n = igx_held_n;
    while (n > keep)
    {
        pthread_mutex_t *m = (--n < IGX_MAXHELD) ? igx_held[n] : NULL;
        if (!m) continue;
        igx_held[n] = NULL;
        if (!igx_exit_without_locks()) pthread_mutex_unlock( m );
    }
    igx_held_n = n;
    return n;
}

void igx_release_held_sections(void)
{
    IGX_EXITDBG( "abort_thread: releasing held sections", igx_held_n, 0 );
    igx_release_held_sections_above( 0 );
}

/***********************************************************************
 *           server_enter_uninterrupted_section
 */
void server_enter_uninterrupted_section( pthread_mutex_t *mutex, sigset_t *sigset )
{
    pthread_sigmask( SIG_BLOCK, &server_block_set, sigset );
    mutex_lock( mutex );
}


/***********************************************************************
 *           server_leave_uninterrupted_section
 */
void server_leave_uninterrupted_section( pthread_mutex_t *mutex, sigset_t *sigset )
{
    mutex_unlock( mutex );
    pthread_sigmask( SIG_SETMASK, sigset, NULL );
}


/***********************************************************************
 *              wait_select_reply
 *
 * Wait for a reply on the waiting pipe of the current thread.
 */
static int wait_select_reply( int wait_fd[2], void *cookie )
{
    int signaled;
    struct wake_up_reply reply;

    for (;;)
    {
        int ret;
        igx_safe_wait_begin();
        ret = read( wait_fd[0], &reply, sizeof(reply) );
        igx_safe_wait_end();
        if (ret == sizeof(reply))
        {
            if (!reply.cookie) abort_thread( reply.signaled );  /* thread got killed */
            if (wine_server_get_ptr(reply.cookie) == cookie) return reply.signaled;
            /* we stole another reply, wait for the real one */
            signaled = wait_select_reply( wait_fd, cookie );
            /* and now put the wrong one back in the pipe */
            for (;;)
            {
                ret = write( wait_fd[1], &reply, sizeof(reply) );
                if (ret == sizeof(reply)) break;
                if (ret >= 0) server_protocol_error( "partial wakeup write %d\n", ret );
                if (errno == EINTR) continue;
                server_protocol_perror("wakeup write");
            }
            return signaled;
        }
        if (ret >= 0) server_protocol_error( "partial wakeup read %d\n", ret );
        if (errno == EINTR)
        {
            igamecx_replay_deferred_suspend();
            igx_quit_poll();
            continue;
        }
        server_protocol_perror("wakeup read");
    }
}


static void (*g_igx_fex_apply_ctx_fn)(const void *);
extern int (*g_igx_fex_capture_ctx_fn)(void *);

static int igx_user_apc_enabled(void)
{
    static int on = -1;
    if (on < 0)
    {
        const char *e = getenv( "IGAMECX_NO_USER_APC" );
        on = !(e && *e == '1');
    }
    return on;
}

struct igx_amd64_machine_frame { ULONG64 rip, cs, eflags, rsp, ss; };
struct igx_amd64_exception_stack
{
    AMD64_CONTEXT context;
    CONTEXT_EX context_ex;
    EXCEPTION_RECORD record;
    ULONG64 align;
    struct igx_amd64_machine_frame machine_frame;
    ULONG64 align2;
};
C_ASSERT( offsetof(struct igx_amd64_exception_stack, record) == 0x4f0 );
C_ASSERT( offsetof(struct igx_amd64_exception_stack, machine_frame) == 0x590 );
C_ASSERT( sizeof(struct igx_amd64_exception_stack) == 0x5c0 );

static BOOL igx_exception_identity_range( const void *ptr, SIZE_T size )
{
    ULONG_PTR start = (ULONG_PTR)ptr, end, page;
    if (!size || start + size < start) return FALSE;
    end = start + size - 1;
    for (page = start & ~(ULONG_PTR)0xfff; ; page += 0x1000)
    {
        if (igx_guest_range_scattered( (const void *)page, 1 )) return FALSE;
        if ((end & ~(ULONG_PTR)0xfff) == page) return TRUE;
    }
}

static int (*g_igx_xstate_offered_fn)(void);
static int (*g_igx_get_ymm_high_fn)( UINT64 * );
static int (*g_igx_set_ymm_high_fn)( const UINT64 * );
#define IGX_AMD64_XSTATE_FRAME_SIZE 0x700
#define IGX_AMD64_XSTATE_AREA_SIZE  0x140

static int (*g_igx_fex_get_state32_fn)( void *, void * );
static int (*g_igx_fex_get_ymm_high_th_fn)( void *, UINT64 * );
static int  (*g_igx_fex_set_ctx_exact_fn)( const void *, const UINT64 * );
static void (*g_igx_fex_set_state32_fn)( void *, const void * );
static int  (*g_igx_fex_set_ymm_high_th_fn)( void *, const UINT64 * );
int igx_susp_apply_amd64( const void *context, const UINT64 *ymm )
{
    return g_igx_fex_set_ctx_exact_fn && g_igx_fex_set_ctx_exact_fn( context, ymm );
}
static int (*g_igx_fex_set_ctx_sysexit_fn)( const void *, const UINT64 *, int );
int igx_susp_apply_amd64_sysexit( const void *context, const UINT64 *ymm, int rip_changed )
{
    return g_igx_fex_set_ctx_sysexit_fn && g_igx_fex_set_ctx_sysexit_fn( context, ymm, rip_changed );
}
int igx_susp_sysexit_available(void) { return g_igx_fex_set_ctx_sysexit_fn != NULL; }
static int (*g_igx_fex_thread_in_run_fn)( void * );
int igx_wow64_thread_outside_run(void)
{
    struct thread_data *data = get_thread_data();

    return data && data->igx_fex_th && g_igx_fex_set_state32_fn && g_igx_fex_thread_in_run_fn &&
           !g_igx_fex_thread_in_run_fn( data->igx_fex_th );
}
int igx_susp_apply_state32( const void *st, const UINT64 *ymm )
{
    struct thread_data *data = get_thread_data();

    if (!data || !data->igx_fex_th || !g_igx_fex_set_state32_fn) return 0;
    g_igx_fex_set_state32_fn( data->igx_fex_th, st );
    if (ymm && g_igx_fex_set_ymm_high_th_fn) g_igx_fex_set_ymm_high_th_fn( data->igx_fex_th, ymm );
    return 1;
}
int igx_wow64_capture_state32( void *st, UINT64 *ymm, BOOL *have_ymm )
{
    struct thread_data *data = get_thread_data();

    *have_ymm = FALSE;
    if (!data || !data->igx_fex_th || !g_igx_fex_get_state32_fn) return 0;
    if (!g_igx_fex_get_state32_fn( data->igx_fex_th, st )) return 0;
    *have_ymm = g_igx_fex_get_ymm_high_th_fn && g_igx_fex_get_ymm_high_th_fn( data->igx_fex_th, ymm );
    return 1;
}

BOOL igx_amd64_xstate_offered(void)
{
    return g_igx_xstate_offered_fn && g_igx_get_ymm_high_fn && g_igx_set_ymm_high_fn && g_igx_xstate_offered_fn();
}

int igx_amd64_get_ymm_high_current( UINT64 *ymm )
{
    return igx_amd64_xstate_offered() && g_igx_get_ymm_high_fn( ymm );
}

static NTSTATUS igx_amd64_context_xstate_read( const AMD64_CONTEXT *context_ptr, UINT64 *ymm, BOOL *present )
{
    const CONTEXT_EX *ex_ptr = (const CONTEXT_EX *)(context_ptr + 1);
    CONTEXT_EX ex;
    XSAVE_AREA_HEADER hdr;
    const BYTE *xs;
    ULONG flags;

    *present = FALSE;
    flags = *(const volatile ULONG *)&context_ptr->ContextFlags;
    if ((flags & CONTEXT_AMD64_XSTATE) != CONTEXT_AMD64_XSTATE) return STATUS_SUCCESS;
    if (!igx_amd64_xstate_offered()) return STATUS_SUCCESS;
    if (!igx_exception_identity_range( ex_ptr, sizeof(ex) )) return STATUS_NOT_SUPPORTED;
    if (!virtual_check_buffer_for_read( ex_ptr, sizeof(ex) )) return STATUS_ACCESS_VIOLATION;
    memcpy( &ex, ex_ptr, sizeof(ex) );
    if (ex.XState.Offset < (LONG)sizeof(ex) || ex.XState.Offset > 0x10000 ||
        ex.XState.Length < sizeof(hdr) || ex.XState.Length > 0x10000) return STATUS_INVALID_PARAMETER;
    xs = (const BYTE *)ex_ptr + ex.XState.Offset;
    if (!igx_exception_identity_range( xs, ex.XState.Length )) return STATUS_NOT_SUPPORTED;
    if (!virtual_check_buffer_for_read( xs, ex.XState.Length )) return STATUS_ACCESS_VIOLATION;
    memcpy( &hdr, xs, sizeof(hdr) );
    if (hdr.CompactionMask || (hdr.Mask & ~(ULONG64)7)) return STATUS_INVALID_PARAMETER;
    if (hdr.Mask & 4)
    {
        if (ex.XState.Length < IGX_AMD64_XSTATE_AREA_SIZE) return STATUS_INVALID_PARAMETER;
        memcpy( ymm, xs + sizeof(hdr), 16 * 16 );
    }
    else memset( ymm, 0, 16 * 16 );
    *present = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS igx_raise_exception_amd64( const EXCEPTION_RECORD *record_ptr,
                                         const AMD64_CONTEXT *context_ptr, BOOL first_chance )
{
    EXCEPTION_RECORD record;
    AMD64_CONTEXT context, redirect;
    struct igx_amd64_exception_stack *stack;
    ULONG64 frame_addr, dispatcher;
    NTSTATUS status;
    UINT64 ymm[32];
    BOOL have_ymm = FALSE;
    const BOOL xstate = igx_amd64_xstate_offered();
    const SIZE_T frame_size = xstate ? IGX_AMD64_XSTATE_FRAME_SIZE : sizeof(*stack);
    extern int igamecx_query_range_writable( UINT64 base, UINT64 size );
    extern int (*g_igx_host_stack_watch_contains_fn)(unsigned long long);

    if (!g_igx_fex_apply_ctx_fn) return STATUS_NOT_SUPPORTED;
    if (!igx_exception_identity_range( record_ptr, sizeof(record) ) ||
        !igx_exception_identity_range( context_ptr, sizeof(context) )) return STATUS_NOT_SUPPORTED;
    if (!virtual_check_buffer_for_read( record_ptr, sizeof(record) ) ||
        !virtual_check_buffer_for_read( context_ptr, sizeof(context) )) return STATUS_ACCESS_VIOLATION;
    memcpy( &record, record_ptr, sizeof(record) );
    memcpy( &context, context_ptr, sizeof(context) );
    if (record.NumberParameters > EXCEPTION_MAXIMUM_PARAMETERS) return STATUS_INVALID_PARAMETER;
    if ((context.ContextFlags & CONTEXT_AMD64_FULL) != CONTEXT_AMD64_FULL)
        return STATUS_INVALID_PARAMETER;
    if ((status = igx_amd64_context_xstate_read( context_ptr, ymm, &have_ymm ))) return status;
    context.ContextFlags &= ~(CONTEXT_AMD64_XSTATE & ~CONTEXT_AMD64);
    if (xstate && !have_ymm && !g_igx_get_ymm_high_fn( ymm )) return STATUS_NOT_SUPPORTED;

    status = igx_send_debug_event_amd64( &record, &context, first_chance, xstate ? ymm : NULL );
    if (status == DBG_CONTINUE || status == DBG_EXCEPTION_HANDLED)
    {
        if (context.Rsp < 0x10008 ||
            !igx_exception_identity_range( (void *)(ULONG_PTR)(context.Rsp - 8), 8 ) ||
            (g_igx_host_stack_watch_contains_fn &&
             (g_igx_host_stack_watch_contains_fn( context.Rsp - 8 ) ||
              g_igx_host_stack_watch_contains_fn( context.Rsp - 1 ))) ||
            igamecx_query_range_writable( context.Rsp - 8, 8 ) != 1)
            return STATUS_ACCESS_VIOLATION;
        g_igx_fex_apply_ctx_fn( &context );
        if (have_ymm || xstate) g_igx_set_ymm_high_fn( ymm );
        return STATUS_SUCCESS;
    }
    if (status && status != DBG_EXCEPTION_NOT_HANDLED) return status;
    if (!first_chance)
    {
        NtTerminateProcess( NtCurrentProcess(), record.ExceptionCode );
        return STATUS_SUCCESS;
    }
    if (!pLdrSystemDllInitBlock ||
        !(dispatcher = pLdrSystemDllInitBlock->pKiUserExceptionDispatcher)) return STATUS_NOT_SUPPORTED;
    if (context.Rsp < 0x10000 + frame_size + 64) return STATUS_STACK_OVERFLOW;
    frame_addr = (context.Rsp - frame_size) & ~(ULONG64)63;
    if (!igx_exception_identity_range( (void *)(ULONG_PTR)(frame_addr - 8), frame_size + 8 ))
        return STATUS_NOT_SUPPORTED;
    if (g_igx_host_stack_watch_contains_fn &&
        (g_igx_host_stack_watch_contains_fn( frame_addr - 8 ) ||
         g_igx_host_stack_watch_contains_fn( frame_addr + frame_size - 1 )))
        return STATUS_BAD_STACK;
    if (igamecx_query_range_writable( frame_addr - 8, frame_size + 8 ) != 1)
        return STATUS_STACK_OVERFLOW;
    stack = (void *)(ULONG_PTR)frame_addr;
    memset( stack, 0, frame_size );
    stack->context = context;
    if (record.ExceptionCode == EXCEPTION_BREAKPOINT) stack->context.Rip--;
    stack->context_ex.Legacy.Offset = -(LONG)sizeof(context);
    stack->context_ex.Legacy.Length = sizeof(context);
    stack->context_ex.All.Offset = -(LONG)sizeof(context);
    if (xstate)
    {
        XSAVE_AREA_HEADER *hdr = (XSAVE_AREA_HEADER *)((BYTE *)stack + sizeof(*stack));

        stack->context.ContextFlags |= CONTEXT_AMD64_XSTATE;
        stack->context_ex.All.Length = IGX_AMD64_XSTATE_FRAME_SIZE;
        stack->context_ex.XState.Offset = (BYTE *)hdr - (BYTE *)&stack->context_ex;
        stack->context_ex.XState.Length = IGX_AMD64_XSTATE_AREA_SIZE;
        hdr->Mask = 4;
        memcpy( hdr + 1, ymm, 16 * 16 );
    }
    else
    {
        stack->context_ex.All.Length = sizeof(context) + 24;
        stack->context_ex.XState.Length = 25;
    }
    stack->record = record;
    stack->machine_frame.rip = stack->context.Rip;
    stack->machine_frame.cs = context.SegCs;
    stack->machine_frame.eflags = context.EFlags;
    stack->machine_frame.rsp = context.Rsp;
    stack->machine_frame.ss = context.SegSs;
    redirect = context;
    redirect.Rip = dispatcher;
    redirect.Rsp = frame_addr;
    redirect.EFlags &= ~(0x100 | 0x400 | 0x40000);
    g_igx_fex_apply_ctx_fn( &redirect );
    return STATUS_SUCCESS;
}

static int igx_exception_frame_writable( UINT64 base, UINT64 size )
{
    extern int igamecx_query_range_writable( UINT64 base, UINT64 size );
    return igx_exception_identity_range( (const void *)(ULONG_PTR)base, size ) &&
           igamecx_query_range_writable( base, size ) == 1;
}

struct igx_amd64_apc_callback_data { ULONG64 parameter, context_record, reserved0, reserved1; };
struct igx_amd64_apc_stack_layout
{
    BYTE                               context[0x4d0];
    BYTE                               context_ex[0x20];
    KCONTINUE_ARGUMENT                 continue_arg;
    ULONG64                            align1;
    struct igx_amd64_apc_callback_data callback_data;
    struct igx_amd64_machine_frame     machine_frame;
    ULONG64                            align2;
};
C_ASSERT( offsetof(struct igx_amd64_apc_stack_layout, continue_arg) == 0x4f0 );
C_ASSERT( offsetof(struct igx_amd64_apc_stack_layout, callback_data) == 0x510 );
C_ASSERT( offsetof(struct igx_amd64_apc_stack_layout, machine_frame) == 0x530 );
C_ASSERT( sizeof(struct igx_amd64_apc_stack_layout) == 0x560 );

static ULONG64 igx_actx_rd64( const void *ctx, size_t off )
{
    ULONG64 v;
    memcpy( &v, (const char *)ctx + off, sizeof(v) );
    return v;
}
static void igx_actx_wr64( void *ctx, size_t off, ULONG64 v )
{
    memcpy( (char *)ctx + off, &v, sizeof(v) );
}

static NTSTATUS igamecx_deliver_user_apc_amd64( const void *guest_continue_ctx, const UINT64 *continue_ymm,
                                                const struct user_apc *apc, NTSTATUS status )
{
    const BOOL xstate = igx_amd64_xstate_offered();
    const SIZE_T frame_size = xstate ? 0x6c0 : sizeof(struct igx_amd64_apc_stack_layout);
    UINT64 ymm[32];
    BYTE ictx[0x4d0], rctx[0x4d0];
    struct igx_amd64_apc_stack_layout *stack;
    ULONG64 rsp, dispatcher;
    static unsigned int igx_apc_log;

    if (!pLdrSystemDllInitBlock ||
        !(dispatcher = pLdrSystemDllInitBlock->pKiUserApcDispatcher))
        return status;

    if (guest_continue_ctx)
    {
        memcpy( ictx, guest_continue_ctx, sizeof(ictx) );
        ((AMD64_CONTEXT *)ictx)->ContextFlags &= ~(ULONG)(CONTEXT_AMD64_XSTATE & ~CONTEXT_AMD64);
    }
    else
    {
        ULONG64 rip;
        if (!g_igx_fex_capture_ctx_fn( ictx )) return status;
        rip = igx_actx_rd64( ictx, 0xf8 );
        if (rip >= 0x10002 && rip < 0x800000000000ULL &&
            (((const volatile BYTE *)(uintptr_t)rip)[0] != 0x0f || ((const volatile BYTE *)(uintptr_t)rip)[1] != 0x05) &&
            ((const volatile BYTE *)(uintptr_t)rip)[-2] == 0x0f && ((const volatile BYTE *)(uintptr_t)rip)[-1] == 0x05)
            rip -= 2;
        if (rip < 0x10000 || rip >= 0x800000000000ULL ||
            ((const volatile BYTE *)(uintptr_t)rip)[0] != 0x0f ||
            ((const volatile BYTE *)(uintptr_t)rip)[1] != 0x05)
        {
            if (igx_apc_log < 8)
            {
                igx_apc_log++;
                fprintf( stderr, "[iGameCX APC] entry rip 0x%llx is not a syscall insn — APC not delivered\n",
                         (unsigned long long)rip );
            }
            return status;
        }
        igx_actx_wr64( ictx, 0xf8, rip + 2 );
        igx_actx_wr64( ictx, 0x78, (ULONG64)(UINT)status );
    }

    rsp = igx_actx_rd64( ictx, 0x98 ) & ~(ULONG64)15;
    if (rsp < 0x10000 + frame_size + 64 || rsp >= 0x800000000000ULL) return status;
    if (xstate)
    {
        if (continue_ymm) memcpy( ymm, continue_ymm, sizeof(ymm) );
        else if (!g_igx_get_ymm_high_fn( ymm )) return status;
        stack = (struct igx_amd64_apc_stack_layout *)(uintptr_t)((rsp - frame_size) & ~(ULONG64)63);
    }
    else stack = (struct igx_amd64_apc_stack_layout *)(uintptr_t)rsp - 1;

    {
        extern int (*g_igx_host_stack_watch_contains_fn)(unsigned long long);
        if (g_igx_host_stack_watch_contains_fn &&
            (g_igx_host_stack_watch_contains_fn( (unsigned long long)(uintptr_t)stack ) ||
             g_igx_host_stack_watch_contains_fn( rsp - 8 )))
        {
            fprintf( stderr,
                     "[iGameCX APC-STACKHIT] APC Rsp=0x%llx targets a LIVE NATIVE STACK "
                     "(layout@0x%llx..0x%llx) — DROPPING APC to avoid clobbering the creator "
                     "frame (P6-148). guest_ctx=%p\n",
                     (unsigned long long)rsp, (unsigned long long)(uintptr_t)stack,
                     (unsigned long long)rsp, guest_continue_ctx );
            return status;
        }
    }

    memset( stack, 0, frame_size );
    memcpy( stack->context, ictx, sizeof(ictx) );
    if (xstate)
    {
        CONTEXT_EX *ex = (CONTEXT_EX *)((BYTE *)stack + 0x4d0);
        XSAVE_AREA_HEADER *hdr = (XSAVE_AREA_HEADER *)((BYTE *)stack + 0x580);

        C_ASSERT( sizeof(struct igx_amd64_apc_stack_layout) == 0x560 );
        ((AMD64_CONTEXT *)stack->context)->ContextFlags |= CONTEXT_AMD64_XSTATE;
        ex->All.Offset = ex->Legacy.Offset = -0x4d0;
        ex->Legacy.Length = 0x4d0;
        ex->All.Length = 0x6c0;
        ex->XState.Offset = 0x580 - 0x4d0;
        ex->XState.Length = IGX_AMD64_XSTATE_AREA_SIZE;
        hdr->Mask = 4;
        memcpy( hdr + 1, ymm, 16 * 16 );
    }
    igx_actx_wr64( stack->context, 0x00, apc->args[0] );
    igx_actx_wr64( stack->context, 0x10, apc->args[2] );
    igx_actx_wr64( stack->context, 0x18, (ULONG64)(uintptr_t)wine_server_get_ptr( apc->func ) );
    if (apc->flags & SERVER_USER_APC_CALLBACK_DATA_CONTEXT)
    {
        stack->callback_data.parameter      = apc->args[1];
        stack->callback_data.context_record = (ULONG64)(uintptr_t)stack->context;
        igx_actx_wr64( stack->context, 0x08, (ULONG64)(uintptr_t)&stack->callback_data );
    }
    else igx_actx_wr64( stack->context, 0x08, apc->args[1] );
    stack->continue_arg.ContinueType  = KCONTINUE_RESUME;
    stack->continue_arg.ContinueFlags = KCONTINUE_FLAG_TEST_ALERT | KCONTINUE_FLAG_DELIVER_APC;
    stack->machine_frame.rip = igx_actx_rd64( stack->context, 0xf8 );
    stack->machine_frame.rsp = igx_actx_rd64( stack->context, 0x98 );

    memcpy( rctx, ictx, sizeof(rctx) );
    igx_actx_wr64( rctx, 0xf8, dispatcher );
    igx_actx_wr64( rctx, 0x98, (ULONG64)(uintptr_t)stack );
    g_igx_fex_apply_ctx_fn( rctx );

    if (igx_apc_log < 16)
    {
        igx_apc_log++;
        fprintf( stderr, "[iGameCX APC] delivered func=0x%llx arg1=0x%llx resume_rip=0x%llx layout=%p%s\n",
                 (unsigned long long)wine_server_get_ptr( apc->func ),
                 (unsigned long long)apc->args[0],
                 (unsigned long long)stack->machine_frame.rip, (void *)stack,
                 guest_continue_ctx ? " (continue-chain)" : "" );
    }
    return status;
}

/***********************************************************************
 *              invoke_user_apc
 */
static NTSTATUS invoke_user_apc( CONTEXT *context, const struct user_apc *apc, NTSTATUS status )
{
    if (igx_user_apc_enabled() && main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64 &&
        g_igx_fex_capture_ctx_fn && g_igx_fex_apply_ctx_fn)
    {
        if (!context) return igamecx_deliver_user_apc_amd64( NULL, NULL, apc, status );
        {
            static int warned;
            if (!warned++)
                fprintf( stderr, "[iGameCX APC] invoke_user_apc with host CONTEXT under AMD64 guest — not delivered\n" );
        }
    }
    return call_user_apc_dispatcher( context, apc->flags, apc->args[0], apc->args[1], apc->args[2],
                                     wine_server_get_ptr( apc->func ), status );
}


/***********************************************************************
 *              invoke_system_apc
 */
static void invoke_system_apc( const union apc_call *call, union apc_result *result, BOOL self )
{
    SIZE_T size, bits;
    void *addr;

    memset( result, 0, sizeof(*result) );

    switch (call->type)
    {
    case APC_NONE:
        break;
    case APC_ASYNC_IO:
    {
        struct async_fileio *user = wine_server_get_ptr( call->async_io.user );
        ULONG_PTR info = call->async_io.result;
        unsigned int status;

        result->type = call->type;
        status = call->async_io.status;
        if (user->callback( user, &info, &status ))
        {
            result->async_io.status = status;
            result->async_io.total = info;
            /* the server will pass us NULL if a call failed synchronously */
            set_async_iosb( call->async_io.sb, result->async_io.status, info );
        }
        else result->async_io.status = STATUS_PENDING; /* restart it */
        break;
    }
    case APC_VIRTUAL_ALLOC:
        result->type = call->type;
        addr = wine_server_get_ptr( call->virtual_alloc.addr );
        size = call->virtual_alloc.size;
        bits = call->virtual_alloc.zero_bits;
        if ((ULONG_PTR)addr == call->virtual_alloc.addr && size == call->virtual_alloc.size &&
            bits == call->virtual_alloc.zero_bits)
        {
            result->virtual_alloc.status = NtAllocateVirtualMemory( NtCurrentProcess(), &addr, bits, &size,
                                                                    call->virtual_alloc.op_type,
                                                                    call->virtual_alloc.prot );
            result->virtual_alloc.addr = wine_server_client_ptr( addr );
            result->virtual_alloc.size = size;
        }
        else result->virtual_alloc.status = STATUS_WORKING_SET_LIMIT_RANGE;
        break;
    case APC_VIRTUAL_ALLOC_EX:
    {
        MEM_ADDRESS_REQUIREMENTS r;
        MEM_EXTENDED_PARAMETER ext[2];
        ULONG count = 0;

        result->type = call->type;
        addr = wine_server_get_ptr( call->virtual_alloc_ex.addr );
        size = call->virtual_alloc_ex.size;
        if ((ULONG_PTR)addr != call->virtual_alloc_ex.addr || size != call->virtual_alloc_ex.size)
        {
            result->virtual_alloc_ex.status = STATUS_WORKING_SET_LIMIT_RANGE;
            break;
        }
        if (call->virtual_alloc_ex.limit_low || call->virtual_alloc_ex.limit_high || call->virtual_alloc_ex.align)
        {
            SYSTEM_BASIC_INFORMATION sbi;
            SIZE_T limit_low, limit_high, align;

            virtual_get_system_info( &sbi, is_wow64() );
            limit_low = call->virtual_alloc_ex.limit_low;
            limit_high = min( (ULONG_PTR)sbi.HighestUserAddress, call->virtual_alloc_ex.limit_high );
            align = call->virtual_alloc_ex.align;
            if (limit_low != call->virtual_alloc_ex.limit_low || align != call->virtual_alloc_ex.align)
            {
                result->virtual_alloc_ex.status = STATUS_WORKING_SET_LIMIT_RANGE;
                break;
            }
            r.LowestStartingAddress = (void *)limit_low;
            r.HighestEndingAddress = (void *)limit_high;
            r.Alignment = align;
            ext[count].Type = MemExtendedParameterAddressRequirements;
            ext[count].Pointer = &r;
            count++;
        }
        if (call->virtual_alloc_ex.attributes)
        {
            ext[count].Type = MemExtendedParameterAttributeFlags;
            ext[count].ULong64 = call->virtual_alloc_ex.attributes;
            count++;
        }
        result->virtual_alloc_ex.status = NtAllocateVirtualMemoryEx( NtCurrentProcess(), &addr, &size,
                                                                     call->virtual_alloc_ex.op_type,
                                                                     call->virtual_alloc_ex.prot,
                                                                     ext, count );
        result->virtual_alloc_ex.addr = wine_server_client_ptr( addr );
        result->virtual_alloc_ex.size = size;
        break;
    }
    case APC_VIRTUAL_FREE:
        result->type = call->type;
        addr = wine_server_get_ptr( call->virtual_free.addr );
        size = call->virtual_free.size;
        if ((ULONG_PTR)addr == call->virtual_free.addr && size == call->virtual_free.size)
        {
            result->virtual_free.status = NtFreeVirtualMemory( NtCurrentProcess(), &addr, &size,
                                                               call->virtual_free.op_type );
            result->virtual_free.addr = wine_server_client_ptr( addr );
            result->virtual_free.size = size;
        }
        else result->virtual_free.status = STATUS_INVALID_PARAMETER;
        break;
    case APC_VIRTUAL_QUERY:
    {
        MEMORY_BASIC_INFORMATION info;
        result->type = call->type;
        addr = wine_server_get_ptr( call->virtual_query.addr );
        if ((ULONG_PTR)addr == call->virtual_query.addr)
            result->virtual_query.status = NtQueryVirtualMemory( NtCurrentProcess(),
                                                                 addr, MemoryBasicInformation, &info,
                                                                 sizeof(info), NULL );
        else
            result->virtual_query.status = STATUS_WORKING_SET_LIMIT_RANGE;

        if (result->virtual_query.status == STATUS_SUCCESS)
        {
            result->virtual_query.base       = wine_server_client_ptr( info.BaseAddress );
            result->virtual_query.alloc_base = wine_server_client_ptr( info.AllocationBase );
            result->virtual_query.size       = info.RegionSize;
            result->virtual_query.prot       = info.Protect;
            result->virtual_query.alloc_prot = info.AllocationProtect;
            result->virtual_query.state      = info.State >> 12;
            result->virtual_query.alloc_type = info.Type >> 16;
        }
        break;
    }
    case APC_VIRTUAL_PROTECT:
        result->type = call->type;
        addr = wine_server_get_ptr( call->virtual_protect.addr );
        size = call->virtual_protect.size;
        if ((ULONG_PTR)addr == call->virtual_protect.addr && size == call->virtual_protect.size)
        {
            ULONG prot;
            result->virtual_protect.status = NtProtectVirtualMemory( NtCurrentProcess(), &addr, &size,
                                                                     call->virtual_protect.prot, &prot );
            if (!result->virtual_protect.status &&
                (call->virtual_protect.prot & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            {
                extern void igamecx_smc_open_range( void *base, SIZE_T size );
                igamecx_smc_open_range( addr, size );
            }
            result->virtual_protect.addr = wine_server_client_ptr( addr );
            result->virtual_protect.size = size;
            result->virtual_protect.prot = prot;
        }
        else result->virtual_protect.status = STATUS_INVALID_PARAMETER;
        break;
    case APC_VIRTUAL_FLUSH:
        result->type = call->type;
        addr = wine_server_get_ptr( call->virtual_flush.addr );
        size = call->virtual_flush.size;
        if ((ULONG_PTR)addr == call->virtual_flush.addr && size == call->virtual_flush.size)
        {
            result->virtual_flush.status = NtFlushVirtualMemory( NtCurrentProcess(),
                                                                 (const void **)&addr, &size, NULL );
            result->virtual_flush.addr = wine_server_client_ptr( addr );
            result->virtual_flush.size = size;
        }
        else result->virtual_flush.status = STATUS_INVALID_PARAMETER;
        break;
    case APC_VIRTUAL_LOCK:
        result->type = call->type;
        addr = wine_server_get_ptr( call->virtual_lock.addr );
        size = call->virtual_lock.size;
        if ((ULONG_PTR)addr == call->virtual_lock.addr && size == call->virtual_lock.size)
        {
            result->virtual_lock.status = NtLockVirtualMemory( NtCurrentProcess(), &addr, &size, 0 );
            result->virtual_lock.addr = wine_server_client_ptr( addr );
            result->virtual_lock.size = size;
        }
        else result->virtual_lock.status = STATUS_INVALID_PARAMETER;
        break;
    case APC_VIRTUAL_UNLOCK:
        result->type = call->type;
        addr = wine_server_get_ptr( call->virtual_unlock.addr );
        size = call->virtual_unlock.size;
        if ((ULONG_PTR)addr == call->virtual_unlock.addr && size == call->virtual_unlock.size)
        {
            result->virtual_unlock.status = NtUnlockVirtualMemory( NtCurrentProcess(), &addr, &size, 0 );
            result->virtual_unlock.addr = wine_server_client_ptr( addr );
            result->virtual_unlock.size = size;
        }
        else result->virtual_unlock.status = STATUS_INVALID_PARAMETER;
        break;
    case APC_MAP_VIEW:
        result->type = call->type;
        addr = wine_server_get_ptr( call->map_view.addr );
        size = call->map_view.size;
        bits = call->map_view.zero_bits;
        if ((ULONG_PTR)addr == call->map_view.addr && size == call->map_view.size &&
            bits == call->map_view.zero_bits)
        {
            LARGE_INTEGER offset;
            offset.QuadPart = call->map_view.offset;
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
            extern NTSTATUS WINAPI igamecx_NtMapViewOfSection_apple(
                HANDLE, HANDLE, PVOID *, ULONG_PTR, SIZE_T,
                const LARGE_INTEGER *, SIZE_T *, SECTION_INHERIT, ULONG, ULONG );
            result->map_view.status = igamecx_NtMapViewOfSection_apple(
                wine_server_ptr_handle(call->map_view.handle),
                NtCurrentProcess(),
                &addr, bits, 0, &offset, &size, 0,
                call->map_view.alloc_type, call->map_view.prot );
#else
            result->map_view.status = NtMapViewOfSection( wine_server_ptr_handle(call->map_view.handle),
                                                          NtCurrentProcess(),
                                                          &addr, bits, 0, &offset, &size, 0,
                                                          call->map_view.alloc_type, call->map_view.prot );
#endif
            result->map_view.addr = wine_server_client_ptr( addr );
            result->map_view.size = size;
        }
        else result->map_view.status = STATUS_INVALID_PARAMETER;
        if (!self) NtClose( wine_server_ptr_handle(call->map_view.handle) );
        break;
    case APC_MAP_VIEW_EX:
    {
        MEM_ADDRESS_REQUIREMENTS addr_req;
        MEM_EXTENDED_PARAMETER ext[2];
        ULONG count = 0;
        LARGE_INTEGER offset;
        ULONG_PTR limit_low, limit_high;

        result->type = call->type;
        addr = wine_server_get_ptr( call->map_view_ex.addr );
        size = call->map_view_ex.size;
        offset.QuadPart = call->map_view_ex.offset;
        limit_low = call->map_view_ex.limit_low;
        if ((ULONG_PTR)addr != call->map_view_ex.addr || size != call->map_view_ex.size ||
            limit_low != call->map_view_ex.limit_low)
        {
            result->map_view_ex.status = STATUS_WORKING_SET_LIMIT_RANGE;
            break;
        }
        if (call->map_view_ex.limit_low || call->map_view_ex.limit_high)
        {
            SYSTEM_BASIC_INFORMATION sbi;

            virtual_get_system_info( &sbi, is_wow64() );
            limit_high = min( (ULONG_PTR)sbi.HighestUserAddress, call->map_view_ex.limit_high );
            addr_req.LowestStartingAddress = (void *)limit_low;
            addr_req.HighestEndingAddress = (void *)limit_high;
            addr_req.Alignment = 0;
            ext[count].Type = MemExtendedParameterAddressRequirements;
            ext[count].Pointer = &addr_req;
            count++;
        }
        if (call->map_view_ex.machine)
        {
            ext[count].Type = MemExtendedParameterImageMachine;
            ext[count].ULong = call->map_view_ex.machine;
            count++;
        }
        result->map_view_ex.status = NtMapViewOfSectionEx( wine_server_ptr_handle(call->map_view_ex.handle),
                                                           NtCurrentProcess(), &addr, &offset, &size,
                                                           call->map_view_ex.alloc_type,
                                                           call->map_view_ex.prot, ext, count );
        result->map_view_ex.addr = wine_server_client_ptr( addr );
        result->map_view_ex.size = size;
        if (!self) NtClose( wine_server_ptr_handle(call->map_view_ex.handle) );
        break;
    }
    case APC_UNMAP_VIEW:
        result->type = call->type;
        addr = wine_server_get_ptr( call->unmap_view.addr );
        if ((ULONG_PTR)addr == call->unmap_view.addr)
            result->unmap_view.status = NtUnmapViewOfSectionEx( NtCurrentProcess(), addr, call->unmap_view.flags );
        else
            result->unmap_view.status = STATUS_INVALID_PARAMETER;
        break;
    case APC_CREATE_THREAD:
    {
        ULONG_PTR buffer[offsetof( PS_ATTRIBUTE_LIST, Attributes[2] ) / sizeof(ULONG_PTR)];
        PS_ATTRIBUTE_LIST *attr = (PS_ATTRIBUTE_LIST *)buffer;
        CLIENT_ID id;
        HANDLE handle;
        TEB *teb;
        ULONG_PTR zero_bits = call->create_thread.zero_bits;
        SIZE_T reserve = call->create_thread.reserve;
        SIZE_T commit = call->create_thread.commit;
        void *func = wine_server_get_ptr( call->create_thread.func );
        void *arg  = wine_server_get_ptr( call->create_thread.arg );

        result->type = call->type;
        if (reserve == call->create_thread.reserve && commit == call->create_thread.commit &&
            (ULONG_PTR)func == call->create_thread.func && (ULONG_PTR)arg == call->create_thread.arg)
        {
            /* FIXME: hack for debugging 32-bit process without a 64-bit ntdll */
            if (is_old_wow64() && func == (void *)0x7ffe1000) func = pDbgUiRemoteBreakin;
            attr->TotalLength = sizeof(buffer);
            attr->Attributes[0].Attribute    = PS_ATTRIBUTE_CLIENT_ID;
            attr->Attributes[0].Size         = sizeof(id);
            attr->Attributes[0].ValuePtr     = &id;
            attr->Attributes[0].ReturnLength = NULL;
            attr->Attributes[1].Attribute    = PS_ATTRIBUTE_TEB_ADDRESS;
            attr->Attributes[1].Size         = sizeof(teb);
            attr->Attributes[1].ValuePtr     = &teb;
            attr->Attributes[1].ReturnLength = NULL;
            result->create_thread.status = NtCreateThreadEx( &handle, THREAD_ALL_ACCESS, NULL,
                                                             NtCurrentProcess(), func, arg,
                                                             call->create_thread.flags, zero_bits,
                                                             commit, reserve, attr );
            result->create_thread.handle = wine_server_obj_handle( handle );
            result->create_thread.pid = HandleToULong(id.UniqueProcess);
            result->create_thread.tid = HandleToULong(id.UniqueThread);
            result->create_thread.teb = wine_server_client_ptr( teb );
        }
        else result->create_thread.status = STATUS_INVALID_PARAMETER;
        break;
    }
    case APC_DUP_HANDLE:
    {
        HANDLE dst_handle = NULL;

        result->type = call->type;

        result->dup_handle.status = NtDuplicateObject( NtCurrentProcess(),
                                                       wine_server_ptr_handle(call->dup_handle.src_handle),
                                                       wine_server_ptr_handle(call->dup_handle.dst_process),
                                                       &dst_handle, call->dup_handle.access,
                                                       call->dup_handle.attributes, call->dup_handle.options );
        result->dup_handle.handle = wine_server_obj_handle( dst_handle );
        if (!self) NtClose( wine_server_ptr_handle(call->dup_handle.dst_process) );
        break;
    }
    default:
        server_protocol_error( "get_apc_request: bad type %d\n", call->type );
        break;
    }
}


/***********************************************************************
 *              server_select
 */
unsigned int server_select( const union select_op *select_op, data_size_t size, UINT flags,
                            timeout_t abs_timeout, struct context_data *context, struct user_apc *user_apc )
{
    unsigned int ret;
    int cookie;
    struct thread_data *data = get_thread_data();
    obj_handle_t apc_handle = 0;
    BOOL suspend_context = !!context;
    union apc_result result;
    sigset_t old_set;
    int signaled;
    data_size_t reply_size;
    struct
    {
        union apc_call call;
        struct context_data context[2];
    } reply_data;

    memset( &result, 0, sizeof(result) );

    static int igx_repoll_ms = -2;
    if (igx_repoll_ms == -2)
    {
        const char *e = getenv( "IGAMECX_WAIT_REPOLL_MS" );
        igx_repoll_ms = (e && e[0]) ? atoi( e ) : 0;
        if (igx_repoll_ms < 0) igx_repoll_ms = 0;
    }
    {
    const timeout_t real_timeout = abs_timeout;
    int repoll_again;

    do
    {
        repoll_again = 0;
        if (igx_repoll_ms > 0)
        {
            LARGE_INTEGER now;
            timeout_t cap;
            NtQueryPerformanceCounter( &now, NULL );
            cap = -(now.QuadPart + (timeout_t)igx_repoll_ms * 10000);
            if (real_timeout == TIMEOUT_INFINITE || cap > real_timeout) abs_timeout = cap;
            else abs_timeout = real_timeout;
        }
        pthread_sigmask( SIG_BLOCK, &server_block_set, &old_set );
        for (;;)
        {
            SERVER_START_REQ( select )
            {
                req->flags    = flags;
                req->cookie   = wine_server_client_ptr( &cookie );
                req->prev_apc = apc_handle;
                req->timeout  = abs_timeout;
                req->size     = size;
                wine_server_add_data( req, &result, sizeof(result) );
                wine_server_add_data( req, select_op, size );
                if (suspend_context)
                {
                    data_size_t ctx_size = (context[1].machine ? 2 : 1) * sizeof(*context);
                    wine_server_add_data( req, context, ctx_size );
                    suspend_context = FALSE; /* server owns the context now */
                }
                wine_server_set_reply( req, &reply_data,
                                       context ? sizeof(reply_data) : sizeof(reply_data.call) );
                ret = server_call_unlocked( req );
                signaled    = reply->signaled;
                apc_handle  = reply->apc_handle;
                reply_size  = wine_server_reply_size( reply );
            }
            SERVER_END_REQ;

            if (ret != STATUS_KERNEL_APC) break;
            invoke_system_apc( &reply_data.call, &result, FALSE );

            /* don't signal multiple times */
            if (size >= sizeof(select_op->signal_and_wait) && select_op->op == SELECT_SIGNAL_AND_WAIT)
                size = offsetof( union select_op, signal_and_wait.signal );
        }
        pthread_sigmask( SIG_SETMASK, &old_set, NULL );
        if (signaled) break;

        ret = wait_select_reply( data->wait_fd, &cookie );

        if (ret == STATUS_TIMEOUT && igx_repoll_ms > 0 && abs_timeout != real_timeout)
        {
            if (real_timeout == TIMEOUT_INFINITE) repoll_again = 1;
            else
            {
                LARGE_INTEGER now;
                NtQueryPerformanceCounter( &now, NULL );
                if (-now.QuadPart > real_timeout) repoll_again = 1;
            }
        }
    }
    while (ret == STATUS_USER_APC || ret == STATUS_KERNEL_APC || repoll_again);
    }

    if (ret == STATUS_USER_APC) *user_apc = reply_data.call.user;
    if (reply_size > sizeof(reply_data.call))
    {
        memcpy( context, reply_data.context, reply_size - sizeof(reply_data.call) );
        context[0].flags &= ~SERVER_CTX_EXEC_SPACE;
        context[1].flags &= ~SERVER_CTX_EXEC_SPACE;
    }
    return ret;
}


/***********************************************************************
 *              server_wait
 */
unsigned int server_wait( const union select_op *select_op, data_size_t size, UINT flags,
                          const LARGE_INTEGER *timeout )
{
    timeout_t abs_timeout = timeout ? timeout->QuadPart : TIMEOUT_INFINITE;
    unsigned int ret;
    struct user_apc apc;

    if (abs_timeout < 0)
    {
        LARGE_INTEGER now;

        NtQueryPerformanceCounter( &now, NULL );
        abs_timeout -= now.QuadPart;
    }

    ret = server_select( select_op, size, flags, abs_timeout, NULL, &apc );
    if (ret == STATUS_USER_APC) return invoke_user_apc( NULL, &apc, ret );

    /* A test on Windows 2000 shows that Windows always yields during
       a wait, but a wait that is hit by an event gets a priority
       boost as well.  This seems to model that behavior the closest.  */
    if (ret == STATUS_TIMEOUT) NtYieldExecution();
    return ret;
}


/* helper function to perform a server-side wait on an internal handle without
 * using the fast synchronization path */
unsigned int server_wait_for_object( HANDLE handle, BOOL alertable, const LARGE_INTEGER *timeout )
{
    union select_op select_op;
    UINT flags = SELECT_INTERRUPTIBLE;

    if (alertable) flags |= SELECT_ALERTABLE;

    select_op.wait.op = SELECT_WAIT;
    select_op.wait.handles[0] = wine_server_obj_handle( handle );
    return server_wait( &select_op, offsetof( union select_op, wait.handles[1] ), flags, timeout );
}


/***********************************************************************
 *              NtContinue  (NTDLL.@)
 */
NTSTATUS WINAPI NtContinue( CONTEXT *context, BOOLEAN alertable )
{
    return NtContinueEx( context, ULongToPtr(alertable) );
}


/***********************************************************************
 *              NtContinueEx  (NTDLL.@)
 */
NTSTATUS WINAPI NtContinueEx( CONTEXT *context, KCONTINUE_ARGUMENT *args )
{
    struct user_apc apc;
    NTSTATUS status;
    BOOL alertable;

    if ((UINT_PTR)args > 0xff)
        alertable = args->ContinueFlags & KCONTINUE_FLAG_TEST_ALERT;
    else
        alertable = !!args;

    if (alertable)
    {
        status = server_select( NULL, 0, SELECT_INTERRUPTIBLE | SELECT_ALERTABLE, 0, NULL, &apc );
        if (status == STATUS_USER_APC) return invoke_user_apc( context, &apc, status );
    }
    return signal_set_full_context( context );
}


/***********************************************************************
 *              NtTestAlert  (NTDLL.@)
 */
NTSTATUS WINAPI NtTestAlert(void)
{
    struct user_apc apc;
    NTSTATUS status;

    status = server_select( NULL, 0, SELECT_INTERRUPTIBLE | SELECT_ALERTABLE, 0, NULL, &apc );
    if (status == STATUS_USER_APC) invoke_user_apc( NULL, &apc, STATUS_SUCCESS );
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           server_queue_process_apc
 */
unsigned int server_queue_process_apc( HANDLE process, const union apc_call *call, union apc_result *result )
{
    for (;;)
    {
        unsigned int ret;
        HANDLE handle = 0;
        BOOL self = FALSE;

        SERVER_START_REQ( queue_apc )
        {
            req->handle = wine_server_obj_handle( process );
            wine_server_add_data( req, call, sizeof(*call) );
            if (!(ret = wine_server_call( req )))
            {
                handle = wine_server_ptr_handle( reply->handle );
                self = reply->self;
            }
        }
        SERVER_END_REQ;
        if (ret != STATUS_SUCCESS) return ret;

        if (self)
        {
            invoke_system_apc( call, result, TRUE );
        }
        else
        {
            sigset_t sigset;

            NtWaitForSingleObject( handle, FALSE, NULL );

            server_enter_uninterrupted_section( &fd_cache_mutex, &sigset );

            /* remove the handle from the cache, get_apc_result will close it for us */
            close_inproc_sync( handle );

            SERVER_START_REQ( get_apc_result )
            {
                req->handle = wine_server_obj_handle( handle );
                if (!(ret = server_call_unlocked( req ))) *result = reply->result;
            }
            SERVER_END_REQ;

            server_leave_uninterrupted_section( &fd_cache_mutex, &sigset );

            if (!ret && result->type == APC_NONE) continue;  /* APC didn't run, try again */
        }
        return ret;
    }
}


/***********************************************************************
 *           wine_server_send_fd
 *
 * Send a file descriptor to the server.
 */
void CDECL wine_server_send_fd( int fd )
{
    struct send_fd data;
    struct msghdr msghdr;
    struct iovec vec;
    char cmsg_buffer[256];
    struct cmsghdr *cmsg;
    int ret;

    msghdr.msg_name    = NULL;
    msghdr.msg_namelen = 0;
    msghdr.msg_iov     = &vec;
    msghdr.msg_iovlen  = 1;
    msghdr.msg_control = cmsg_buffer;
    msghdr.msg_controllen = sizeof(cmsg_buffer);
    msghdr.msg_flags   = 0;

    vec.iov_base = (void *)&data;
    vec.iov_len  = sizeof(data);

    data.tid = GetCurrentThreadId();
    data.fd  = fd;

    cmsg = CMSG_FIRSTHDR( &msghdr );
    cmsg->cmsg_len   = CMSG_LEN( sizeof(fd) );
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type  = SCM_RIGHTS;
    *(int *)CMSG_DATA(cmsg) = fd;
    msghdr.msg_controllen = cmsg->cmsg_len;

    for (;;)
    {
        if ((ret = sendmsg( fd_socket, &msghdr, 0 )) == sizeof(data)) return;
        if (ret >= 0) server_protocol_error( "partial write %d\n", ret );
        if (errno == EINTR) { igx_quit_poll(); continue; }
        if (errno == EPIPE) abort_thread(0);
        server_protocol_perror( "sendmsg" );
    }
}


/***********************************************************************
 *           receive_fd
 *
 * Receive a file descriptor passed from the server.
 */
int wine_server_receive_fd( obj_handle_t *handle )
{
    struct iovec vec;
    struct msghdr msghdr;
    char cmsg_buffer[256];
    int ret, fd = -1;

    msghdr.msg_name    = NULL;
    msghdr.msg_namelen = 0;
    msghdr.msg_iov     = &vec;
    msghdr.msg_iovlen  = 1;
    msghdr.msg_control = cmsg_buffer;
    msghdr.msg_controllen = sizeof(cmsg_buffer);
    msghdr.msg_flags   = 0;

    vec.iov_base = (void *)handle;
    vec.iov_len  = sizeof(*handle);

    for (;;)
    {
        if ((ret = recvmsg( fd_socket, &msghdr, MSG_CMSG_CLOEXEC )) > 0)
        {
            struct cmsghdr *cmsg;
            for (cmsg = CMSG_FIRSTHDR( &msghdr ); cmsg; cmsg = CMSG_NXTHDR( &msghdr, cmsg ))
            {
                if (cmsg->cmsg_level != SOL_SOCKET) continue;
                if (cmsg->cmsg_type == SCM_RIGHTS) fd = *(int *)CMSG_DATA(cmsg);
#ifdef SCM_CREDENTIALS
                else if (cmsg->cmsg_type == SCM_CREDENTIALS)
                {
                    struct ucred *ucred = (struct ucred *)CMSG_DATA(cmsg);
                    server_pid = ucred->pid;
                }
#endif
            }
            if (fd != -1) fcntl( fd, F_SETFD, FD_CLOEXEC ); /* in case MSG_CMSG_CLOEXEC is not supported */
            return fd;
        }
        if (!ret) break;
        if (errno == EINTR) { igx_quit_poll(); continue; }
        if (errno == EPIPE) break;
        server_protocol_perror("recvmsg");
    }
    /* the server closed the connection; time to die... */
    abort_thread(0);
}


/***********************************************************************/
/* fd cache support */

union fd_cache_entry
{
    LONG64 data;
    struct
    {
        int fd;
        enum server_fd_type type : 5;
        unsigned int        access : 3;
        unsigned int        options : 24;
    } s;
};

C_ASSERT( sizeof(union fd_cache_entry) == sizeof(LONG64) );

#define FD_CACHE_BLOCK_SIZE  (65536 / sizeof(union fd_cache_entry))
#define FD_CACHE_ENTRIES     128

static union fd_cache_entry *fd_cache[FD_CACHE_ENTRIES];
static union fd_cache_entry fd_cache_initial_block[FD_CACHE_BLOCK_SIZE];

static inline unsigned int handle_to_index( HANDLE handle, unsigned int *entry )
{
    unsigned int idx = (wine_server_obj_handle(handle) >> 2) - 1;
    *entry = idx / FD_CACHE_BLOCK_SIZE;
    return idx % FD_CACHE_BLOCK_SIZE;
}


/***********************************************************************
 *           add_fd_to_cache
 *
 * Caller must hold fd_cache_mutex.
 */
static BOOL add_fd_to_cache( HANDLE handle, int fd, enum server_fd_type type,
                            unsigned int access, unsigned int options )
{
    unsigned int entry, idx = handle_to_index( handle, &entry );
    union fd_cache_entry cache;

    if (entry >= FD_CACHE_ENTRIES)
    {
        FIXME( "too many allocated handles, not caching %p\n", handle );
        return FALSE;
    }

    if (!fd_cache[entry])  /* do we need to allocate a new block of entries? */
    {
        if (!entry) fd_cache[0] = fd_cache_initial_block;
        else
        {
            void *ptr = anon_mmap_alloc( FD_CACHE_BLOCK_SIZE * sizeof(union fd_cache_entry),
                                         PROT_READ | PROT_WRITE );
            if (ptr == MAP_FAILED) return FALSE;
            fd_cache[entry] = ptr;
        }
    }

    /* store fd+1 so that 0 can be used as the unset value */
    cache.s.fd = fd + 1;
    cache.s.type = type;
    cache.s.access = access;
    cache.s.options = options;
    cache.data = interlocked_xchg64( &fd_cache[entry][idx].data, cache.data );
    assert( !cache.s.fd );
    return TRUE;
}


/***********************************************************************
 *           get_cached_fd
 */
static inline NTSTATUS get_cached_fd( HANDLE handle, int *fd, enum server_fd_type *type,
                                      unsigned int *access, unsigned int *options )
{
    unsigned int entry, idx = handle_to_index( handle, &entry );
    union fd_cache_entry cache;

    if (entry >= FD_CACHE_ENTRIES || !fd_cache[entry]) return STATUS_INVALID_HANDLE;

    cache.data = InterlockedCompareExchange64( &fd_cache[entry][idx].data, 0, 0 );
    if (!cache.data) return STATUS_INVALID_HANDLE;

    /* if fd type is invalid, fd stores an error value */
    if (cache.s.type == FD_TYPE_INVALID) return cache.s.fd - 1;

    *fd = cache.s.fd - 1;
    if (type) *type = cache.s.type;
    if (access) *access = cache.s.access;
    if (options) *options = cache.s.options;
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           remove_fd_from_cache
 */
static int remove_fd_from_cache( HANDLE handle )
{
    unsigned int entry, idx = handle_to_index( handle, &entry );
    int fd = -1;

    if (entry < FD_CACHE_ENTRIES && fd_cache[entry])
    {
        union fd_cache_entry cache;
        cache.data = interlocked_xchg64( &fd_cache[entry][idx].data, 0 );
        if (cache.s.type != FD_TYPE_INVALID) fd = cache.s.fd - 1;
    }

    return fd;
}

#ifdef __APPLE__
void igx_close_fd_cache(void)
{
    unsigned int entry, idx;

    for (entry = 0; entry < FD_CACHE_ENTRIES; entry++)
    {
        if (!fd_cache[entry]) continue;
        for (idx = 0; idx < FD_CACHE_BLOCK_SIZE; idx++)
        {
            union fd_cache_entry cache = { .data = fd_cache[entry][idx].data };
            fd_cache[entry][idx].data = 0;
            if (cache.data && cache.s.type != FD_TYPE_INVALID && cache.s.fd > 0) close( cache.s.fd - 1 );
        }
    }
}
#endif


/***********************************************************************
 *           server_get_unix_fd
 *
 * The returned unix_fd should be closed iff needs_close is non-zero.
 */
int server_get_unix_fd( HANDLE handle, unsigned int wanted_access, int *unix_fd,
                        int *needs_close, enum server_fd_type *type, unsigned int *options )
{
    sigset_t sigset;
    obj_handle_t fd_handle;
    int ret, fd = -1;
    unsigned int access = 0;

    *unix_fd = -1;
    *needs_close = 0;
    wanted_access &= FILE_READ_DATA | FILE_WRITE_DATA | FILE_APPEND_DATA;

    ret = get_cached_fd( handle, &fd, type, &access, options );
    if (ret != STATUS_INVALID_HANDLE) goto done;

    server_enter_uninterrupted_section( &fd_cache_mutex, &sigset );
    ret = get_cached_fd( handle, &fd, type, &access, options );
    if (ret == STATUS_INVALID_HANDLE)
    {
        SERVER_START_REQ( get_handle_fd )
        {
            req->handle = wine_server_obj_handle( handle );
            if (!(ret = wine_server_call( req )))
            {
                if (type) *type = reply->type;
                if (options) *options = reply->options;
                access = reply->access;
                if ((fd = wine_server_receive_fd( &fd_handle )) != -1)
                {
                    assert( wine_server_ptr_handle(fd_handle) == handle );
                    *needs_close = (!reply->cacheable ||
                                    !add_fd_to_cache( handle, fd, reply->type,
                                                      reply->access, reply->options ));
                }
                else ret = STATUS_TOO_MANY_OPENED_FILES;
            }
            else if (reply->cacheable)
            {
                add_fd_to_cache( handle, ret, FD_TYPE_INVALID, 0, 0 );
            }
        }
        SERVER_END_REQ;
    }
    server_leave_uninterrupted_section( &fd_cache_mutex, &sigset );

done:
    if (!ret && ((access & wanted_access) != wanted_access))
    {
        ret = STATUS_ACCESS_DENIED;
        if (*needs_close) close( fd );
    }
    if (!ret) *unix_fd = fd;
    return ret;
}


/***********************************************************************
 *           wine_server_fd_to_handle
 */
NTSTATUS CDECL wine_server_fd_to_handle( int fd, unsigned int access, unsigned int attributes, HANDLE *handle )
{
    unsigned int ret;

    *handle = 0;
    wine_server_send_fd( fd );

    SERVER_START_REQ( alloc_file_handle )
    {
        req->access     = access;
        req->attributes = attributes;
        req->fd         = fd;
        if (!(ret = wine_server_call( req ))) *handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;
    return ret;
}


/***********************************************************************
 *           unixcall_wine_server_fd_to_handle
 */
NTSTATUS unixcall_wine_server_fd_to_handle( void *args )
{
    struct wine_server_fd_to_handle_params *params = args;

    return wine_server_fd_to_handle( params->fd, params->access, params->attributes, params->handle );
}


/***********************************************************************
 *           wine_server_handle_to_fd
 *
 * Retrieve the file descriptor corresponding to a file handle.
 */
NTSTATUS CDECL wine_server_handle_to_fd( HANDLE handle, unsigned int access, int *unix_fd,
                                         unsigned int *options )
{
    int needs_close;
    NTSTATUS ret = server_get_unix_fd( handle, access, unix_fd, &needs_close, NULL, options );

    if (!ret && !needs_close)
    {
        if ((*unix_fd = dup(*unix_fd)) == -1) ret = STATUS_TOO_MANY_OPENED_FILES;
    }
    return ret;
}


/***********************************************************************
 *           unixcall_wine_server_handle_to_fd
 */
NTSTATUS unixcall_wine_server_handle_to_fd( void *args )
{
    struct wine_server_handle_to_fd_params *params = args;

    return wine_server_handle_to_fd( params->handle, params->access, params->unix_fd, params->options );
}


/***********************************************************************
 *           server_pipe
 *
 * Create a pipe for communicating with the server.
 */
int server_pipe( int fd[2] )
{
    int ret;
#if defined(HAVE_PIPE2) && !defined(__APPLE__)
    static BOOL have_pipe2 = TRUE;

    if (have_pipe2)
    {
        if (!(ret = pipe2( fd, O_CLOEXEC ))) return ret;
        if (errno == ENOSYS || errno == EINVAL) have_pipe2 = FALSE;  /* don't try again */
    }
#endif
    if (!(ret = pipe( fd )))
    {
        fcntl( fd[0], F_SETFD, FD_CLOEXEC );
        fcntl( fd[1], F_SETFD, FD_CLOEXEC );
    }
    return ret;
}


/***********************************************************************
 *           init_server_dir
 */
static const char *init_server_dir( dev_t dev, ino_t ino )
{
    char *dir = NULL;

#ifdef __ANDROID__  /* there's no /tmp dir on Android */
    asprintf( &dir, "%s/.wineserver/server-%llx-%llx", config_dir, (unsigned long long)dev, (unsigned long long)ino );
#else
    {
        const char *rt = getenv( "IGAMECX_WINE_RUNTIME_DIR" );
        if (rt && rt[0] == '/')
            asprintf( &dir, "%s/.wine-%u/server-%llx-%llx", rt, getuid(),
                      (unsigned long long)dev, (unsigned long long)ino );
        else
            asprintf( &dir, "/tmp/.wine-%u/server-%llx-%llx", getuid(),
                      (unsigned long long)dev, (unsigned long long)ino );
    }
#endif
    return dir;
}


/***********************************************************************
 *           setup_config_dir
 *
 * Setup the wine configuration dir.
 */
static int setup_config_dir(void)
{
    char *p, *dir;
    struct stat st;
    int fd_cwd = open( ".", O_RDONLY );

    if (chdir( config_dir ) == -1)
    {
        if (errno != ENOENT) fatal_perror( "cannot use directory %s", config_dir );
        dir = strdup( config_dir );
        if ((p = strrchr( dir, '/' )) && p != dir)
        {
            while (p > dir + 1 && p[-1] == '/') p--;
            *p = 0;
            if (!stat( dir, &st ) && st.st_uid != getuid())
                fatal_error( "'%s' is not owned by you, refusing to create a configuration directory there\n", dir );
        }
        free( dir );
        mkdir( config_dir, 0777 );
        if (chdir( config_dir ) == -1) fatal_perror( "chdir to %s", config_dir );
        MESSAGE( "wine: created the configuration directory '%s'\n", config_dir );
    }

    if (stat( ".", &st ) == -1) fatal_perror( "stat %s", config_dir );
    if (st.st_uid != getuid()) fatal_error( "'%s' is not owned by you\n", config_dir );

    server_dir = init_server_dir( st.st_dev, st.st_ino );

    if (!mkdir( "dosdevices", 0777 ))
    {
        mkdir( "drive_c", 0777 );
        symlink( "../drive_c", "dosdevices/c:" );
        symlink( "/", "dosdevices/z:" );
    }
    else if (errno != EEXIST) fatal_perror( "cannot create %s/dosdevices", config_dir );

    if (fd_cwd == -1) fd_cwd = open( "dosdevices/c:", O_RDONLY );
    fcntl( fd_cwd, F_SETFD, FD_CLOEXEC );
    return fd_cwd;
}


/***********************************************************************
 *           server_connect_error
 *
 * Try to display a meaningful explanation of why we couldn't connect
 * to the server.
 */
static void server_connect_error( const char *serverdir )
{
    int fd;
    struct flock fl;

    if ((fd = open( LOCKNAME, O_WRONLY )) == -1)
        fatal_error( "for some mysterious reason, the wine server never started.\n" );

    fl.l_type   = F_WRLCK;
    fl.l_whence = SEEK_SET;
    fl.l_start  = 0;
    fl.l_len    = 1;
    if (fcntl( fd, F_GETLK, &fl ) != -1)
    {
        if (fl.l_type == F_WRLCK)  /* the file is locked */
            fatal_error( "a wine server seems to be running, but I cannot connect to it.\n"
                         "   You probably need to kill that process (it might be pid %d).\n",
                         (int)fl.l_pid );
        fatal_error( "for some mysterious reason, the wine server failed to run.\n" );
    }
    fatal_error( "the file system of '%s' doesn't support locks,\n"
          "   and there is a 'socket' file in that directory that prevents wine from starting.\n"
          "   You should make sure no wine server is running, remove that file and try again.\n",
                 serverdir );
}


/***********************************************************************
 *           server_connect
 *
 * Attempt to connect to an existing server socket.
 */
static int server_connect(void)
{
    struct sockaddr_un addr;
    struct stat st;
    int s, slen, retry;

    initial_cwd = setup_config_dir();

    /* chdir to the server directory */
    if (chdir( server_dir ) == -1)
    {
        if (errno != ENOENT) fatal_perror( "chdir to %s", server_dir );
        start_server( TRACE_ON(server) );
        if (chdir( server_dir ) == -1) fatal_perror( "chdir to %s", server_dir );
    }

    /* make sure we are at the right place */
    if (stat( ".", &st ) == -1) fatal_perror( "stat %s", server_dir );
    if (st.st_uid != getuid()) fatal_error( "'%s' is not owned by you\n", server_dir );
    if (st.st_mode & 077) fatal_error( "'%s' must not be accessible by other users\n", server_dir );

    for (retry = 0; retry < 6; retry++)
    {
        /* if not the first try, wait a bit to leave the previous server time to exit */
        if (retry)
        {
            usleep( 100000 * retry * retry );
            start_server( TRACE_ON(server) );
            if (lstat( SOCKETNAME, &st ) == -1) continue;  /* still no socket, wait a bit more */
        }
        else if (lstat( SOCKETNAME, &st ) == -1) /* check for an already existing socket */
        {
            if (errno != ENOENT) fatal_perror( "lstat %s/%s", server_dir, SOCKETNAME );
            start_server( TRACE_ON(server) );
            if (lstat( SOCKETNAME, &st ) == -1) continue;  /* still no socket, wait a bit more */
        }

        /* make sure the socket is sane (ISFIFO needed for Solaris) */
        if (!S_ISSOCK(st.st_mode) && !S_ISFIFO(st.st_mode))
            fatal_error( "'%s/%s' is not a socket\n", server_dir, SOCKETNAME );
        if (st.st_uid != getuid())
            fatal_error( "'%s/%s' is not owned by you\n", server_dir, SOCKETNAME );

        /* try to connect to it */
        addr.sun_family = AF_UNIX;
        strcpy( addr.sun_path, SOCKETNAME );
        slen = sizeof(addr) - sizeof(addr.sun_path) + strlen(addr.sun_path) + 1;
#ifdef HAVE_STRUCT_SOCKADDR_UN_SUN_LEN
        addr.sun_len = slen;
#endif
        if ((s = socket( AF_UNIX, SOCK_STREAM, 0 )) == -1) fatal_perror( "socket" );
#ifdef SO_PASSCRED
        else
        {
            int enable = 1;
            setsockopt( s, SOL_SOCKET, SO_PASSCRED, &enable, sizeof(enable) );
        }
#endif
        if (connect( s, (struct sockaddr *)&addr, slen ) != -1)
        {
            fchdir( initial_cwd );  /* switch back to the starting directory */
            fcntl( s, F_SETFD, FD_CLOEXEC );
            return s;
        }
        close( s );
    }
    server_connect_error( server_dir );
}


#ifdef __APPLE__
# include <TargetConditionals.h>
#include <mach/mach.h>
#include <mach/mach_error.h>
#if !TARGET_OS_IPHONE || TARGET_OS_SIMULATOR
#if TARGET_OS_SIMULATOR
typedef char bootstrap_name_t[128];
extern kern_return_t bootstrap_look_up( mach_port_t bp, const bootstrap_name_t service_name,
                                        mach_port_t *sp );
#else
#include <servers/bootstrap.h>
#endif

extern NTSTATUS apple_spawn_main_thread(void);
static mach_port_t wineserver_port; /* port to send mach messages to wineserver */
static mach_port_t message_port; /* port to receive mach messages from wineserver */
static pthread_mutex_t mach_mutex = PTHREAD_MUTEX_INITIALIZER;

static void send_mach_port( mach_port_t port, obj_handle_t handle )
{
    struct
    {
        mach_msg_header_t           header;
        obj_handle_t                handle;
        unsigned int                tid;
    } msg;
    mach_msg_return_t ret;

    msg.header.msgh_bits        = MACH_MSGH_BITS_SET_PORTS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_COPY_SEND, 0);
    msg.header.msgh_size        = sizeof(msg);
    msg.header.msgh_remote_port = wineserver_port;
    msg.header.msgh_local_port  = port;
    msg.handle = handle;
    msg.tid = GetCurrentThreadId();

    if ((ret = mach_msg_send( &msg.header ))) server_protocol_error( "mach_msg_send failed: 0x%08x\n", ret );
}

static mach_port_t receive_mach_port( obj_handle_t *handle )
{
    struct
    {
        mach_msg_header_t           header;
        obj_handle_t                handle;
        mach_msg_trailer_t          trailer;
    } msg;
    mach_msg_return_t ret;

    msg.header.msgh_bits        = 0;
    msg.header.msgh_size        = sizeof(msg);
    msg.header.msgh_remote_port = MACH_PORT_NULL;
    msg.header.msgh_local_port  = message_port;

    if ((ret = mach_msg_receive( &msg.header )) != MACH_MSG_SUCCESS || msg.header.msgh_size != offsetof(typeof(msg), trailer))
        fatal_error( "mach_msg_receive failed: 0x%08x, size %#x\n", ret, msg.header.msgh_size );

    *handle = msg.handle;
    return MACH_PORT_VALID(msg.header.msgh_remote_port) ? msg.header.msgh_remote_port : MACH_PORT_NULL;
}

/* send our task port to the server */
static void init_wineserver_port(void)
{
    mach_port_t bootstrap_port;
    kern_return_t kret;

    if (task_get_bootstrap_port(mach_task_self(), &bootstrap_port) != KERN_SUCCESS) return;

    if (!server_dir)
    {
        struct stat st;
        stat( config_dir, &st );
        server_dir = init_server_dir( st.st_dev, st.st_ino );
    }
    kret = bootstrap_look_up(bootstrap_port, server_dir, &wineserver_port);
    if (kret != KERN_SUCCESS)
    {
        const char *nonfatal = getenv( "IGAMECX_P6_119_BOOTSTRAP_NONFATAL" );
        if (nonfatal && *nonfatal == '1')
        {
            fprintf( stderr, "wine: warning: cannot find the server port: 0x%08x "
                     "(thread suspend/cross-process APC will not work)\n", kret );
            mach_port_deallocate(mach_task_self(), bootstrap_port);
            return;
        }
        fatal_error( "cannot find the server port: 0x%08x\n", kret );
    }
    {
        const char *trc = getenv( "IGAMECX_P6_119_REQ_TRACE" );
        if (trc && *trc == '1')
            fprintf( stderr, "[iGameCX P6-119 mach-client] pid=%d bootstrap_look_up(\"%s\") ok port=0x%x\n",
                     getpid(), server_dir, wineserver_port );
    }

    mach_port_deallocate(mach_task_self(), bootstrap_port);

    if (mach_port_allocate( mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &message_port ) != KERN_SUCCESS)
        fatal_error( "Can't allocate port\n" );
    if (mach_port_insert_right( mach_task_self(), message_port, message_port,
                                MACH_MSG_TYPE_MAKE_SEND ) != KERN_SUCCESS)
        fatal_error( "Error inserting rights\n" );

    send_mach_port( mach_task_self(), 1 );
    send_mach_port( message_port, 2 );
}

/***********************************************************************
 *           wine_server_send_mach_port
 *
 * Send a mach port to the server.
 */
void wine_server_send_mach_port( mach_port_t port )
{
    send_mach_port( port, port );
}

/***********************************************************************
 *           wine_server_handle_to_mach_port
 *
 * Retrieve the mach port corresponding to a file handle.
 */
NTSTATUS wine_server_handle_to_mach_port( HANDLE handle, unsigned int wanted_access, mach_port_t *mach_port )
{
    unsigned int access = 0;
    obj_handle_t token;
    mach_port_t port;
    sigset_t sigset;
    NTSTATUS ret;

    wanted_access &= FILE_READ_DATA | FILE_WRITE_DATA | FILE_APPEND_DATA;

    server_enter_uninterrupted_section( &mach_mutex, &sigset );

    SERVER_START_REQ( get_handle_mach_port )
    {
        req->handle = wine_server_obj_handle( handle );
        if (!(ret = wine_server_call( req )))
        {
            access = reply->access;
            if ((port = receive_mach_port( &token )))
                assert( wine_server_ptr_handle( token ) == handle );
            else
                ret = STATUS_TOO_MANY_OPENED_FILES;
        }
    }
    SERVER_END_REQ;

    server_leave_uninterrupted_section( &mach_mutex, &sigset );

    if (!ret && ((access & wanted_access) != wanted_access))
    {
        ret = STATUS_ACCESS_DENIED;
        mach_port_deallocate( mach_task_self(), port );
    }
    if (!ret) *mach_port = port;
    return ret;
}

#endif

#if TARGET_OS_IPHONE && !TARGET_OS_SIMULATOR
void wine_server_send_mach_port( mach_port_t port )
{
}

NTSTATUS wine_server_handle_to_mach_port( HANDLE handle, unsigned int wanted_access, mach_port_t *mach_port )
{
    return STATUS_NOT_IMPLEMENTED;
}
#endif
#endif  /* __APPLE__ */


/***********************************************************************
 *           get_unix_tid
 *
 * Retrieve the Unix tid to use on the server side for the current thread.
 */
static int get_unix_tid(void)
{
    int ret = -1;
#ifdef HAVE_PTHREAD_GETTHREADID_NP
    ret = pthread_getthreadid_np();
#elif defined(linux)
    ret = syscall( __NR_gettid );
#elif defined(__sun)
    ret = pthread_self();
#elif defined(__APPLE__)
    ret = mach_thread_self();
    mach_port_deallocate(mach_task_self(), ret);
#elif defined(__NetBSD__)
    ret = _lwp_self();
#elif defined(__FreeBSD__)
    long lwpid;
    thr_self( &lwpid );
    ret = lwpid;
#elif defined(__DragonFly__)
    ret = lwp_gettid();
#endif
    return ret;
}


/***********************************************************************
 *           init_thread_pipe
 *
 * Create the server->client communication pipe.
 */
static int init_thread_pipe( struct thread_data *data )
{
    int reply_pipe[2];
    stack_t ss;

    ss.ss_sp    = data->signal_stack;
    ss.ss_size  = signal_stack_size;
    ss.ss_flags = 0;
    sigaltstack( &ss, NULL );

    if (server_pipe( reply_pipe ) == -1) server_protocol_perror( "pipe" );
    if (server_pipe( data->wait_fd ) == -1) server_protocol_perror( "pipe" );
    wine_server_send_fd( reply_pipe[1] );
    wine_server_send_fd( data->wait_fd[1] );
    data->reply_fd = reply_pipe[0];
    return reply_pipe[1];
}


/***********************************************************************
 *           init_teb_data
 */
static void init_teb_data( struct thread_data *data )
{
    struct teb_data *teb_data = get_teb_data( data );

    teb_data->syscall_table = KeServiceDescriptorTable;
    teb_data->syscall_trace = TRACE_ON(syscall);
}


/***********************************************************************
 *           process_exit_wrapper
 *
 * Close server socket and exit process normally.
 */
extern void igx_exitdbg_mark_exit(void);
extern void igx_exitdbg_init(void);
void igx_host_guest_exit( int status )
{
    static void (*fn)( int );
#ifdef __APPLE__
    if (igx_self_slot() > 0)
    {
        void (*begin_exit)( int, int ) = (void (*)( int, int ))dlsym( RTLD_DEFAULT, "igx_host_slot_begin_exit" );
        void (*slot_exit)( int, int ) = (void (*)( int, int ))dlsym( RTLD_DEFAULT, "igx_host_slot_exit" );
        if (begin_exit)
        {
            fd_socket = -1;
            begin_exit( igx_self_slot(), status );
            igx_slot_exit_thread( status );
        }
        close( fd_socket );
        fd_socket = -1;
        if (slot_exit) slot_exit( igx_self_slot(), status );
        for (;;) pause();
    }
    {
        int (*running)( void ) = (int (*)( void ))dlsym( RTLD_DEFAULT, "igx_host_slots_running" );
        void (*root_exit)( int ) = (void (*)( int ))dlsym( RTLD_DEFAULT, "igx_host_root_exit" );
        if (running && root_exit && running() > 0)
        {
            close( fd_socket );
            fd_socket = -1;
            root_exit( status );
        }
    }
#endif
    if (!fn) fn = (void (*)( int ))dlsym( RTLD_DEFAULT, "igamecx_host_guest_exit" );
    if (fn) fn( status );
}

void process_exit_wrapper( int status )
{
    igx_host_guest_exit( status );
    if (__builtin_expect( igx_exitdbg_on, 0 )) igx_exitdbg_mark_exit();
    IGX_EXITDBG( "process_exit_wrapper: close(fd_socket)", status, 0 );
    close( fd_socket );
    IGX_EXITDBG( "process_exit_wrapper: exit() called", status, 0 );
    exit( status );
}

/***********************************************************************
 *           server_init_process
 *
 * Start the server and create the initial socket pair.
 */
void server_init_process( struct thread_data *data )
{
    igx_exitdbg_init();
    const char *arch = getenv( "WINEARCH" );
    const char *env_socket = getenv( "WINESERVERSOCKET" );
    obj_handle_t version;
    unsigned int i;
    int ret, reply_pipe;
    struct sigaction sig_act;

    server_pid = -1;
    if (env_socket)
    {
        fd_socket = atoi( env_socket );
        if (fcntl( fd_socket, F_SETFD, FD_CLOEXEC ) == -1)
            fatal_perror( "Bad server socket %d", fd_socket );
        unsetenv( "WINESERVERSOCKET" );
    }
    else
    {
        const char *arch = getenv( "WINEARCH" );

        if (is_win64 && arch && !strcmp( arch, "win32" ))
            fatal_error( "WINEARCH is set to 'win32' but this is not supported in wow64 mode.\n" );
        if (arch && strcmp( arch, "win32" ) && strcmp( arch, "win64" ) && strcmp( arch, "wow64" ))
            fatal_error( "WINEARCH set to invalid value '%s', it must be win32, win64, or wow64.\n", arch );

        fd_socket = server_connect();
    }

    /* setup the signal mask */
    sigemptyset( &server_block_set );
    sigaddset( &server_block_set, SIGALRM );
    sigaddset( &server_block_set, SIGIO );
    sigaddset( &server_block_set, SIGINT );
    sigaddset( &server_block_set, SIGHUP );
    sigaddset( &server_block_set, SIGQUIT );
    sigaddset( &server_block_set, SIGUSR1 );
    sigaddset( &server_block_set, SIGUSR2 );
    sigaddset( &server_block_set, SIGCHLD );
    pthread_sigmask( SIG_BLOCK, &server_block_set, NULL );

    /* receive the first thread request fd on the main socket */
    data->request_fd = wine_server_receive_fd( &version );

#ifdef SO_PASSCRED
    /* now that we hopefully received the server_pid, disable SO_PASSCRED */
    {
        int enable = 0;
        setsockopt( fd_socket, SOL_SOCKET, SO_PASSCRED, &enable, sizeof(enable) );
    }
#endif

    if (version != SERVER_PROTOCOL_VERSION)
        server_protocol_error( "version mismatch %d/%d.\n"
                               "Your %s binary was not upgraded correctly,\n"
                               "or you have an older one somewhere in your PATH.\n"
                               "Or maybe the wrong wineserver is still running?\n",
                               version, SERVER_PROTOCOL_VERSION,
                               (version > SERVER_PROTOCOL_VERSION) ? "wine" : "wineserver" );
#if defined(__linux__) && defined(HAVE_PRCTL)
    /* work around Ubuntu's ptrace breakage */
    if (server_pid != -1) prctl( 0x59616d61 /* PR_SET_PTRACER */, server_pid );
#endif

    /* ignore SIGPIPE so that we get an EPIPE error instead  */
    sig_act.sa_handler = SIG_IGN;
    sig_act.sa_flags   = 0;
    sigemptyset( &sig_act.sa_mask );
    sigaction( SIGPIPE, &sig_act, NULL );

    reply_pipe = init_thread_pipe( data );
    close( reply_pipe );

    SERVER_START_REQ( init_first_thread )
    {
        req->unix_pid    = getpid();
        req->unix_tid    = get_unix_tid();
        req->reply_fd    = reply_pipe;
        req->wait_fd     = data->wait_fd[1];
        req->debug_level = (TRACE_ON(server) != 0);
        req->page_size   = get_host_page_size();
        wine_server_set_reply( req, supported_machines, sizeof(supported_machines) );
        if (!(ret = wine_server_call( req )))
        {
            obj_handle_t handle;
            pid               = reply->pid;
            data->tid         = reply->tid;
            session_id        = reply->session_id;
            startup_info_size = reply->info_size;
            server_start_time = reply->server_start;
            supported_machines_count = wine_server_reply_size( reply ) / sizeof(*supported_machines);
            if (reply->inproc_device)
            {
                inproc_device_fd = wine_server_receive_fd( &handle );
                assert( handle == reply->inproc_device );
            }
        }
    }
    SERVER_END_REQ;

    if (ret) server_protocol_error( "init_first_thread failed with status %x\n", ret );
#ifdef __APPLE__
    if (igx_self_slot() > 0)
    {
        void (*set_pid)( int, unsigned int ) = (void (*)( int, unsigned int ))dlsym( RTLD_DEFAULT, "igx_host_slot_set_pid" );
        if (set_pid) set_pid( igx_self_slot(), (unsigned int)pid );
    }
#endif

    if (!supported_machines_count)
        fatal_error( "'%s' is a 64-bit installation, it cannot be used with a 32-bit wineserver.\n",
                     config_dir );

    native_machine = supported_machines[0];
    if (is_machine_64bit( native_machine ))
    {
        if (arch && !strcmp( arch, "win32" ))
            fatal_error( "WINEARCH set to win32 but '%s' is a 64-bit installation.\n", config_dir );
    }
    else
    {
        if (is_win64)
            fatal_error( "'%s' is a 32-bit installation, it cannot support 64-bit applications.\n", config_dir );
        if (arch && (!strcmp( arch, "win64" ) || !strcmp( arch, "wow64" )))
            fatal_error( "WINEARCH set to %s but '%s' is a 32-bit installation.\n", arch, config_dir );
    }

    for (i = 0; i < supported_machines_count; i++)
        if (supported_machines[i] == current_machine) return;

    fatal_error( "wineserver doesn't support the %04x architecture\n", current_machine );
}


/***********************************************************************
 *           server_init_process_done
 */
void server_init_process_done(void)
{
    unsigned int status;
    FILE_FS_DEVICE_INFORMATION info;
    struct thread_data *data = get_thread_data();
    TEB64 *teb64 = get_teb64( data->teb );

    if (!get_device_info( initial_cwd, &info ) && (info.Characteristics & FILE_REMOVABLE_MEDIA))
        chdir( "/" );
    close( initial_cwd );

#if defined(__APPLE__) && (!TARGET_OS_IPHONE || TARGET_OS_SIMULATOR)
    init_wineserver_port();
#if !defined(IGAMECX_MACOS_NATIVE)
    if ((status = apple_spawn_main_thread()))
        ERR("Failed to spawn main thread, status %x\n", status);
#endif
#endif

    /* Install signal handlers; this cannot be done earlier, since we cannot
     * send exceptions to the debugger before the create process event that
     * is sent by init_process_done */
    signal_init_process( data->teb );
    init_teb_data( data );

    /* Signal the parent process to continue */
    SERVER_START_REQ( init_process_done )
    {
        req->teb = wine_server_client_ptr( teb64 ? (void *)teb64 : (void *)data->teb );
        req->peb = teb64 ? teb64->Peb : wine_server_client_ptr( peb );
        status = wine_server_call( req );
        data->suspend = reply->suspend;
    }
    SERVER_END_REQ;

    if (status) ERR( "init_process_done failed: %08x\n", status );
    assert( !status );
    if (!status) igx_role_census_child_started();

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64) {
        extern void igamecx_dispatch_x64_main_via_fex( void *entry );
        igamecx_dispatch_x64_main_via_fex( main_image_info.TransferAddress );
        ERR( "iGameCX FEX dispatch returned for x86_64 main; aborting\n" );
        _exit(1);
    }
    if (main_image_info.Machine == IMAGE_FILE_MACHINE_I386) {
        extern void igamecx_register_host_display_driver(void);
        igamecx_register_host_display_driver();
    }
#endif

    signal_start_thread( main_image_info.TransferAddress, peb, data->teb );
}


#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))

#include <stdint.h>
#include <dlfcn.h>
#include <sys/mman.h>

typedef struct igamecx_fex_ctx_opaque   igamecx_fex_ctx_t;
typedef struct igamecx_fex_thread_opaque igamecx_fex_thread_t;

typedef struct {
    uint32_t version;
    uint32_t is_64bit;
    uint64_t shadow_base;
    int      enable_lse_atomics;
} igamecx_fex_init_cfg_t;

#define IGAMECX_FEX_API_VERSION 1

typedef struct {
    uint64_t rax, rcx, rdx, r8, r9, r10, r11;
    uint64_t rip, rsp;
    uint64_t *stack_args_or_null;
    uint64_t guest_gregs[16];
} igamecx_fex_syscall_req_t;

typedef uint64_t (*igamecx_fex_syscall_hook_t)(void *user,
                                               const igamecx_fex_syscall_req_t *req);

#define IGX_REG_RAX 0
#define IGX_REG_RCX 1
#define IGX_REG_RDX 2
#define IGX_REG_RSP 4
#define IGX_REG_R8  8
#define IGX_REG_R9  9
#define IGX_REG_R10 10

typedef uint64_t (*sysfn16_t)( uint64_t, uint64_t, uint64_t, uint64_t,
                               uint64_t, uint64_t, uint64_t, uint64_t,
                               uint64_t, uint64_t, uint64_t, uint64_t,
                               uint64_t, uint64_t, uint64_t, uint64_t );

static igamecx_fex_ctx_t *g_igx_fex_ctx = NULL;
void (*g_igx_fex_register_fn)(igamecx_fex_ctx_t *, uint64_t, uint64_t, int) = NULL;
void (*g_igx_fex_invalidate_fn)(igamecx_fex_ctx_t *, uint64_t, uint64_t) = NULL;
static void (*g_igx_wilds_map_retire_fn)( uint64_t, uint64_t ) = NULL;
static void (*g_igx_fex_process_invalidate_fn)(igamecx_fex_ctx_t *, uint64_t, uint64_t) = NULL;
static pthread_once_t g_igx_fex_process_invalidate_once = PTHREAD_ONCE_INIT;

static void igamecx_resolve_process_invalidate(void)
{
    g_igx_fex_process_invalidate_fn =
        (void (*)(igamecx_fex_ctx_t *, uint64_t, uint64_t))
        dlsym( RTLD_DEFAULT, "igamecx_fex_invalidate_code_range" );
}
void (*g_igx_host_stack_watch_add_fn)(uint64_t, uint64_t) = NULL;
void (*g_igx_host_stack_watch_remove_fn)(uint64_t, uint64_t) = NULL;
int (*g_igx_host_stack_watch_contains_fn)(unsigned long long) = NULL;
int (*g_igx_fex_smc_write_fault_fn)(UINT_PTR) = NULL;
int (*g_igx_fex_smc_unaligned_write_fn)(UINT_PTR) = NULL;
int (*g_igx_fex_smc_leave_unit_fn)(uint64_t, uint64_t, const uint64_t *, const void *, uint64_t *) = NULL;
int (*g_igx_fex_mprotect_fn)(void *, size_t, int) = NULL;
void (*g_igx_fex_smc_set_fault_pc_fn)(UINT_PTR) = NULL;
int (*g_igx_txm_register_range_fn)(UINT64, UINT64) = NULL;

void igamecx_register_exec_range_if_ready( UINT_PTR base, UINT_PTR size, int writable )
{
    static int en = -1;
    if (en < 0) { const char *e = getenv( "IGAMECX_FEX_SMC_MTRACK" ); en = (e && e[0] == '0') ? 0 : 1; }
    if (!en || !base || !size) return;
    if (g_igx_fex_register_fn)
        g_igx_fex_register_fn( g_igx_fex_ctx, (UINT64)base, (UINT64)size, writable );
}

void igamecx_invalidate_code_range_if_ready( UINT_PTR base, UINT_PTR size )
{
    static int trace = -1;
    if (trace < 0)
    {
        const char *env = getenv( "IGAMECX_INVALIDATE_TRACE" );
        trace = env && env[0] == '1';
    }
    if (!base || !size) return;
    void (*fn)(igamecx_fex_ctx_t *, uint64_t, uint64_t) = g_igx_fex_invalidate_fn;
    if (!fn)
    {
        pthread_once( &g_igx_fex_process_invalidate_once, igamecx_resolve_process_invalidate );
        fn = g_igx_fex_process_invalidate_fn;
    }
    if (trace)
    {
        Dl_info info;
        const char *path = "(unresolved)";
        if (fn && dladdr((const void *)fn, &info) && info.dli_fname)
            path = info.dli_fname;
        fprintf( stderr, "[iGameCX INVAL] fn=%p image=%s guest_base=%p size=0x%lx\n",
                 fn, path, (void *)base, (unsigned long)size );
    }
    if (fn) fn( NULL, (UINT64)base, (UINT64)size );
}

void igamecx_retire_executable_image_if_ready( UINT_PTR base, UINT_PTR size )
{
    if (!base || !size) return;
    if (g_igx_wilds_map_retire_fn)
        g_igx_wilds_map_retire_fn( (UINT64)base, (UINT64)size );
}

int (*g_igx_softmmu_scatter_fn)( UINT64, UINT64, unsigned int ) = NULL;

int   (*g_igx_softmmu_enabled_fn)(void) = NULL;
void *(*g_igx_guest_pin_fn)(uint64_t, size_t, int, struct igx_guest_pin *) = NULL;
int   (*g_igx_guest_unpin_fn)(struct igx_guest_pin *) = NULL;
int   (*g_igx_softmmu_is_scattered_fn)(uint64_t) = NULL;
int   (*g_igx_guest_memmove_fn)(uint64_t, uint64_t, size_t) = NULL;

void igamecx_softmmu_scatter_if_tagged( UINT64 base, UINT64 size )
{
    static int en = -1;
    if (en < 0) { const char *e = getenv( "IGAMECX_SOFTMMU_SCATTER" ); en = (e && e[0] && e[0] != '0') ? 1 : 0; }
    if (!en || !base || size != 0x14000 ) return;
    if (igx_hybrid_enabled() && !igx_hybrid_in_window( base ))
    {
        fprintf( stderr, "[iGameCX C-scatter S2] SKIP non-window base=0x%llx under HYBRID — stays identity\n",
                 (unsigned long long)base );
        return;
    }
    if (g_igx_softmmu_scatter_fn)
    {
        int r = g_igx_softmmu_scatter_fn( base, size, 0x100 );
        fprintf( stderr, "[iGameCX C-scatter S2] relocate tagged alloc base=0x%llx size=0x%llx r=%d\n",
                 (unsigned long long)base, (unsigned long long)size, r );
    }
}
static int  (*g_igx_fex_create_thread_fn)(igamecx_fex_ctx_t *, uint64_t, uint64_t, igamecx_fex_thread_t **) = NULL;
static int  (*g_igx_fex_run_fn)(igamecx_fex_thread_t *) = NULL;
static void (*g_igx_fex_destroy_thread_fn)(igamecx_fex_thread_t *) = NULL;
static void (*g_igx_fex_thread_exiting_fn)(void *) = NULL;
static uint64_t (*g_igx_fex_get_gpr_fn)(igamecx_fex_thread_t *, int) = NULL;
static void (*g_igx_fex_set_rip_fn)( igamecx_fex_thread_t *, uint64_t ) = NULL;
static int (*g_igx_fex_warm_thread_fn)(void) = NULL;

void igx_fex_thread_exiting( void *fex_th )
{
    if (g_igx_fex_thread_exiting_fn) g_igx_fex_thread_exiting_fn( fex_th );
}

static pthread_once_t g_igx_wow_lane_once = PTHREAD_ONCE_INIT;
static void igx_wow_lane_register(void)
{
    extern int (*g_igx_fex_pc_in_exec_fn)(void *, uint64_t);
    extern void (*g_igx_fex_quit_arm_fn)(void *);
    void (*set_quit_abort)( void (*)(void) ) = (void (*)( void (*)(void) ))dlsym( RTLD_DEFAULT, "igamecx_fex_set_quit_abort_fn" );
    void (*set_quit_attach)( volatile int *(*)( void *, void ** ) ) =
        (void (*)( volatile int *(*)( void *, void ** ) ))dlsym( RTLD_DEFAULT, "igamecx_fex_set_quit_attach_fn" );

    if (!g_igx_fex_thread_exiting_fn) g_igx_fex_thread_exiting_fn = (void (*)(void *))dlsym( RTLD_DEFAULT, "igamecx_fex_thread_exiting" );
    if (!g_igx_fex_warm_thread_fn) g_igx_fex_warm_thread_fn = (int (*)(void))dlsym( RTLD_DEFAULT, "igamecx_fex_warm_thread" );
    if (!g_igx_fex_pc_in_exec_fn) g_igx_fex_pc_in_exec_fn = (int (*)(void *, uint64_t))dlsym( RTLD_DEFAULT, "igamecx_fex_pc_in_guest_exec" );
    if (!g_igx_fex_quit_arm_fn) g_igx_fex_quit_arm_fn = (void (*)(void *))dlsym( RTLD_DEFAULT, "igamecx_fex_quit_arm" );
    if (set_quit_abort) set_quit_abort( igx_quit_abort_here );
    if (set_quit_attach) set_quit_attach( igx_quit_attach );
    {
        extern void igx_suspend_coop_register( void *set_fns, void *defer_fn );
        igx_suspend_coop_register( dlsym( RTLD_DEFAULT, "igamecx_fex_set_suspend_fns" ), dlsym( RTLD_DEFAULT, "igamecx_fex_suspend_defer" ) );
        g_igx_fex_set_ctx_exact_fn = (int (*)( const void *, const UINT64 * ))dlsym( RTLD_DEFAULT, "igamecx_fex_set_amd64_context_exact" );
        g_igx_fex_set_state32_fn = (void (*)( void *, const void * ))dlsym( RTLD_DEFAULT, "igamecx_fex_set_state32" );
        g_igx_fex_set_ymm_high_th_fn = (int (*)( void *, const UINT64 * ))dlsym( RTLD_DEFAULT, "igamecx_fex_set_ymm_high" );
        if (!(getenv( "IGAMECX_SUSPEND_COOP" ) && getenv( "IGAMECX_SUSPEND_COOP" )[0] == '0'))
            g_igx_fex_thread_in_run_fn = (int (*)( void * ))dlsym( RTLD_DEFAULT, "igamecx_fex_thread_in_run" );
    }
}

void igx_wow64_thread_prepare(void)
{
    pthread_once( &g_igx_wow_lane_once, igx_wow_lane_register );
    if (g_igx_fex_warm_thread_fn) g_igx_fex_warm_thread_fn();
}

__attribute__((visibility("default")))
void igamecx_wow64_set_fex_thread( void *th )
{
    struct thread_data *data = get_thread_data();
    if (th && !g_igx_fex_get_state32_fn)
    {
        g_igx_fex_get_ymm_high_th_fn = (int (*)(void *, UINT64 *))dlsym( RTLD_DEFAULT, "igamecx_fex_get_ymm_high" );
        g_igx_fex_get_state32_fn = (int (*)(void *, void *))dlsym( RTLD_DEFAULT, "igamecx_fex_get_state32" );
    }
    if (data) data->igx_fex_th = th;
}
static int  (*g_igx_fex_get_final_state_fn)(igamecx_fex_thread_t *, uint64_t *, uint64_t *) = NULL;
static int  (*g_igx_fex_dispatch_av_fn)(igamecx_fex_thread_t *, uint64_t) = NULL;
static void (*g_igx_fex_set_gpr_fn)(igamecx_fex_thread_t *, int, uint64_t) = NULL;
static void (*g_igx_fex_set_seg_fn)(igamecx_fex_thread_t *, int, uint64_t) = NULL;
static uint64_t (*g_igx_fex_get_hlt_exit_va_fn)(igamecx_fex_ctx_t *) = NULL;
static void (*g_igx_fex_apply_ctx_fn)(const void *) = NULL;
int (*g_igx_fex_capture_ctx_fn)(void *) = NULL;
int (*g_igx_fex_capture_host_ctx_fn)(void *, uint64_t, uint64_t, const uint64_t *, const void *) = NULL;
int (*g_igx_fex_try_defer_signal_fn)(void) = NULL;
int (*g_igx_fex_check_intr_fault_fn)(void *) = NULL;
int (*g_igx_fex_handle_unaligned_fn)(uint64_t, uint64_t, uint64_t, uint64_t *, int *) = NULL;
int (*g_igx_fex_query_unaligned_write_fn)(uint64_t, const uint64_t *, uint64_t *, uint64_t *) = NULL;
int (*g_igx_fex_handle_scatter_fault_fn)(uint64_t, uint64_t, uint64_t, uint64_t *, void *, int *) = NULL;
int (*g_igx_fex_dispatch_jit_data_av_fn)(uint64_t, uint64_t, uint64_t, int, uint64_t, uint64_t *, void *, uint64_t *) = NULL;
int (*g_igx_fex_dispatch_jit_data_av2_fn)(uint64_t, uint64_t, uint64_t, int, uint64_t, uint64_t *, void *, uint64_t *, unsigned int) = NULL;
int (*g_igx_fex_dispatch_guest_fault32_fn)(uint64_t, uint64_t, uint64_t, int, uint64_t, uint64_t *, void *, uint64_t *, unsigned int) = NULL;
int g_igx_fault32_before_syscall = 0;
int (*g_igx_fex_cb_active_fn)(void) = NULL;
unsigned int (*g_igx_fex_call_cb_fn)(unsigned int, const void *, unsigned int,
                                     void **, unsigned int *, uint64_t) = NULL;
void (*g_igx_fex_finish_cb_fn)(uint64_t, unsigned int, unsigned int) = NULL;
uint64_t g_igx_fex_guest_dispatcher_va = 0;

#define IGAMECX_SYSC_RING_SZ 1024
typedef struct {
    uint32_t post;
    uint32_t status;
    uint64_t sn;
    uint64_t args[7];
    uint64_t rip;
} igamecx_sysc_ent_t;
static igamecx_sysc_ent_t g_sysc_ring[IGAMECX_SYSC_RING_SZ];
static unsigned int g_sysc_ring_count;

static BOOL igamecx_sysc_records_on(void)
{
    static int on = -1;

    if (on < 0)
    {
        static const char * const names[] = { "IGAMECX_SYSCALL_RING", "IGAMECX_SYSCALL_POST_LOG", "IGAMECX_P463R_VERBOSE",
                                              "IGAMECX_P463R_MALLOC_LOG", "IGAMECX_THREAD_LOCAL_API_RING", "IGAMECX_STAGEB_CAPTURE_V2",
                                              "IGAMECX_TRACE_EXIT", "IGAMECX_TERMINATE_TRACE_MIN", "IGAMECX_SIM_WILDS_SMC_FULL" };
        int found = 0;
        unsigned int i;

        for (i = 0; i < ARRAY_SIZE(names); i++)
        {
            const char *e = getenv( names[i] );
            if (e && *e && *e != '0') found = 1;
        }
        on = found;
    }
    return on;
}

typedef struct { uint64_t sn; const char *name; } igamecx_sn_name_ent_t;
#define SYSCALL_ENTRY(id, name, args) { (uint64_t)(id), #name },
static const igamecx_sn_name_ent_t igamecx_sn_ntdll_names[] = {
#include "../ntsyscalls.h"
    ALL_SYSCALLS
    { 0, NULL }
};
#undef ALL_SYSCALLS
#undef ALL_SYSCALLS32
#undef ALL_SYSCALL_STUBS
static const igamecx_sn_name_ent_t igamecx_sn_win32u_names[] = {
#include "../../win32u/win32syscalls.h"
    ALL_SYSCALLS
    { 0, NULL }
};
#undef SYSCALL_ENTRY

static const char *igamecx_sysc_name( uint64_t sn )
{
    const igamecx_sn_name_ent_t *t = (sn & 0x1000)
        ? igamecx_sn_win32u_names : igamecx_sn_ntdll_names;
    for (; t->name; ++t) if (t->sn == sn) return t->name;
    return "?";
}

static void igamecx_sysc_ring_push( uint32_t post, uint64_t sn,
                                    const uint64_t *args, uint64_t rip,
                                    uint64_t status )
{
    igamecx_sysc_ent_t *e = &g_sysc_ring[ g_sysc_ring_count % IGAMECX_SYSC_RING_SZ ];
    e->post = post;
    e->sn = sn;
    e->rip = rip;
    e->status = (uint32_t)status;
    for (int i = 0; i < 7; ++i) e->args[i] = args[i];
    g_sysc_ring_count++;
}

#define IGAMECX_TL_RING_SZ 64
typedef struct {
    uint64_t sn;
    uint64_t args[4];
    uint64_t rip;
    uint32_t status;
    uint32_t order;
} igamecx_tl_ring_ent_t;

static __thread igamecx_tl_ring_ent_t g_tl_ring[IGAMECX_TL_RING_SZ];
static __thread unsigned int g_tl_ring_count;

static int g_p648b3_tl_ring_inited = 0;
static int g_p648b3_tl_ring_enabled = 0;
static int g_p648b3_wait_obj_inited = 0;
static int g_p648b3_wait_obj_enabled = 0;

static inline void igamecx_tl_ring_push( uint64_t sn, const uint64_t *args,
                                         uint64_t rip, uint32_t status )
{
    if (__builtin_expect(!g_p648b3_tl_ring_inited, 0)) {
        const char *e = getenv("IGAMECX_THREAD_LOCAL_API_RING");
        g_p648b3_tl_ring_enabled = (e && *e && *e != '0') ? 1 : 0;
        if (g_p648b3_tl_ring_enabled)
            fprintf(stderr, "[iGameCX P6-48B3] thread-local API ring enabled\n");
        g_p648b3_tl_ring_inited = 1;
    }
    if (!g_p648b3_tl_ring_enabled) return;
    igamecx_tl_ring_ent_t *e = &g_tl_ring[ g_tl_ring_count % IGAMECX_TL_RING_SZ ];
    e->sn = sn;
    e->args[0] = args[0]; e->args[1] = args[1];
    e->args[2] = args[2]; e->args[3] = args[3];
    e->rip = rip;
    e->status = status;
    e->order = g_tl_ring_count;
    g_tl_ring_count++;
}

static void igamecx_wait_obj_trace( uint64_t sn, const uint64_t *args, uint64_t rip )
{
    if (__builtin_expect(!g_p648b3_wait_obj_inited, 0)) {
        const char *e = getenv("IGAMECX_WAIT_OBJECT_TRACE");
        g_p648b3_wait_obj_enabled = (e && *e && *e != '0') ? 1 : 0;
        if (g_p648b3_wait_obj_enabled)
            fprintf(stderr, "[iGameCX P6-48B3] wait object trace enabled\n");
        g_p648b3_wait_obj_inited = 1;
    }
    if (!g_p648b3_wait_obj_enabled) return;
    if (sn == 0x004) {
        fprintf(stderr,
                "[iGameCX P6-48B3 WAIT_OBJ] NtWaitForSingleObject handle=0x%llx alert=%llu to_ptr=0x%llx rip=0x%llx\n",
                (unsigned long long)args[0], (unsigned long long)args[1],
                (unsigned long long)args[2],
                (unsigned long long)rip);
    } else if (sn == 0x05B) {
        fprintf(stderr,
                "[iGameCX P6-48B3 WAIT_OBJ] NtWaitForMultipleObjects count=%llu handles_ptr=0x%llx wt=%llu alert=%llu to_ptr=0x%llx rip=0x%llx\n",
                (unsigned long long)args[0], (unsigned long long)args[1],
                (unsigned long long)args[2], (unsigned long long)args[3],
                (unsigned long long)args[4],
                (unsigned long long)rip);
    } else if (sn == 0x09A) {
        fprintf(stderr,
                "[iGameCX P6-48B3 WAIT_OBJ] NtRemoveIoCompletion port=0x%llx to_ptr=0x%llx rip=0x%llx\n",
                (unsigned long long)args[0], (unsigned long long)args[4],
                (unsigned long long)rip);
    } else if (sn == 0x048) {
        fprintf(stderr,
                "[iGameCX P6-48B3 WAIT_OBJ] NtCreateEvent access=0x%llx type=%llu init=%llu rip=0x%llx\n",
                (unsigned long long)args[1], (unsigned long long)args[3],
                (unsigned long long)args[4], (unsigned long long)rip);
    } else if (sn == 0x040) {
        fprintf(stderr,
                "[iGameCX P6-48B3 WAIT_OBJ] NtOpenEvent access=0x%llx rip=0x%llx\n",
                (unsigned long long)args[1], (unsigned long long)rip);
    } else if (sn == 0x00E) {
        fprintf(stderr,
                "[iGameCX P6-48B3 WAIT_OBJ] NtSetEvent handle=0x%llx rip=0x%llx\n",
                (unsigned long long)args[0], (unsigned long long)rip);
    } else if (sn == 0x007) {
        fprintf(stderr,
                "[iGameCX P6-48B3 WAIT_OBJ] NtDeviceIoControlFile handle=0x%llx ioctl=0x%llx insz=%llu outsz=%llu rip=0x%llx\n",
                (unsigned long long)args[0], (unsigned long long)args[5],
                (unsigned long long)args[7], (unsigned long long)args[9],
                (unsigned long long)rip);
    } else if (sn == 0x011) {
        fprintf(stderr,
                "[iGameCX P6-48B3 WAIT_OBJ] NtQueryInformationFile handle=0x%llx class=%llu rip=0x%llx\n",
                (unsigned long long)args[0], (unsigned long long)args[4],
                (unsigned long long)rip);
    } else if (sn == 0x049) {
        fprintf(stderr,
                "[iGameCX P6-48B3 WAIT_OBJ] NtQueryVolumeInformationFile handle=0x%llx class=%llu rip=0x%llx\n",
                (unsigned long long)args[0], (unsigned long long)args[4],
                (unsigned long long)rip);
    }
}

static void igamecx_hid_poll_caller_trace( const char *op, unsigned long long detail, uint64_t guest_rsp )
{
    static int inited = 0, enabled = 0;
    if (!inited) {
        const char *e = getenv("IGAMECX_HID_POLL_CALLER_TRACE");
        enabled = (e && *e && *e != '0') ? 1 : 0;
        if (enabled) fprintf(stderr, "[iGameCX P6-114] HID poll caller trace enabled\n");
        inited = 1;
    }
    if (!enabled) return;
    if (guest_rsp < 0x10000ULL || guest_rsp >= 0x800000000000ULL) return;
    uint64_t ffxiv[6]; int n = 0;
    for (int i = 0; i < 128 && n < 6; ++i) {
        uint64_t a = guest_rsp + (uint64_t)i * 8;
        if (a < 0x10000ULL || a >= 0x800000000000ULL) break;
        uint64_t v = *(const volatile uint64_t *)(uintptr_t)a;
        if (v >= 0x140001000ULL && v < 0x141e66000ULL) {
            if (n == 0 || ffxiv[n-1] != v) ffxiv[n++] = v;
        }
    }
    fprintf(stderr, "[iGameCX P6-114 HIDCALL] %s detail=0x%llx rsp=0x%llx ffxiv:",
            op, detail, (unsigned long long)guest_rsp);
    for (int i = 0; i < n; ++i)
        fprintf(stderr, " 0x%llx(rva=0x%llx)",
                (unsigned long long)ffxiv[i],
                (unsigned long long)(ffxiv[i] - 0x140000000ULL));
    fprintf(stderr, "\n");
}

static void igamecx_tl_ring_dump( const char *tag, unsigned long delay_count )
{
    if (!g_p648b3_tl_ring_enabled) return;
    unsigned int count = g_tl_ring_count;
    fprintf(stderr,
            "[iGameCX P6-48B3 TL-RING] === dump tag=%s sleep#%lu tid=%lx count=%u ===\n",
            tag, delay_count, (unsigned long)(uintptr_t)pthread_self(), count);
    unsigned int total = (count < IGAMECX_TL_RING_SZ) ? count : IGAMECX_TL_RING_SZ;
    unsigned int start = (count < IGAMECX_TL_RING_SZ) ? 0
                        : (count % IGAMECX_TL_RING_SZ);
    for (unsigned int i = 0; i < total; ++i) {
        igamecx_tl_ring_ent_t *e = &g_tl_ring[(start + i) % IGAMECX_TL_RING_SZ];
        fprintf(stderr,
                "[iGameCX P6-48B3 TL-RING]   #%u sn=0x%llx %-26s args=%llx,%llx,%llx,%llx rip=0x%llx st=0x%x\n",
                e->order, (unsigned long long)e->sn, igamecx_sysc_name(e->sn),
                (unsigned long long)e->args[0], (unsigned long long)e->args[1],
                (unsigned long long)e->args[2], (unsigned long long)e->args[3],
                (unsigned long long)e->rip, e->status);
    }
    fprintf(stderr,
            "[iGameCX P6-48B3 TL-RING] === dump end ===\n");
}

static int g_p648b3r3_v2_inited = 0;
static int g_p648b3r3_v2_enabled = 0;

static __thread int g_stageb_marked = 0;
static __thread unsigned long g_stageb_sleep_count = 0;
static __thread int g_stageb_last_external_sn = -1;
static __thread int g_stageb_last_external_status = 0;
static __thread unsigned long g_stageb_external_count_since_last_dump = 0;

static inline void igamecx_stageb_v2_init_check(void)
{
    if (__builtin_expect(!g_p648b3r3_v2_inited, 0)) {
        const char *e = getenv("IGAMECX_STAGEB_CAPTURE_V2");
        g_p648b3r3_v2_enabled = (e && *e && *e != '0') ? 1 : 0;
        if (g_p648b3r3_v2_enabled)
            fprintf(stderr, "[iGameCX P6-48B3R3] Stage B capture v2 enabled (= low-perturb minimal mode)\n");
        g_p648b3r3_v2_inited = 1;
    }
}

static void igamecx_stageb_v2_dump(void)
{
    if (!g_p648b3r3_v2_enabled || !g_stageb_marked) return;
    const char *sn_name = (g_stageb_last_external_sn < 0)
        ? "(none = no external API since last dump)"
        : igamecx_sysc_name((uint64_t)g_stageb_last_external_sn);
    fprintf(stderr,
            "[iGameCX P6-48B3R3 V2] === dump tid=%lx sleep_count=%lu ===\n",
            (unsigned long)(uintptr_t)pthread_self(),
            g_stageb_sleep_count);
    fprintf(stderr,
            "[iGameCX P6-48B3R3 V2]   external_since_last_dump=%lu last_sn=0x%x status=0x%x %s\n",
            g_stageb_external_count_since_last_dump,
            (unsigned int)g_stageb_last_external_sn,
            (unsigned int)g_stageb_last_external_status,
            sn_name);
    fprintf(stderr,
            "[iGameCX P6-48B3R3 V2] === dump end ===\n");
    g_stageb_external_count_since_last_dump = 0;
    g_stageb_last_external_sn = -1;
    g_stageb_last_external_status = 0;
}

static inline void igamecx_stageb_v2_detect(uint64_t sn, const uint64_t *args,
                                            uint64_t guest_rsp)
{
    igamecx_stageb_v2_init_check();
    if (!g_p648b3r3_v2_enabled || g_stageb_marked) return;
    if (sn != 0x34) return;
    if (guest_rsp < 0x10000ULL || guest_rsp >= 0x800000000000ULL) return;
    uint64_t caller = *(const volatile uint64_t *)(uintptr_t)guest_rsp;
    if (caller == 0x6fffff3b70efULL && args[0] == 0) {
        g_stageb_marked = 1;
        fprintf(stderr,
                "[iGameCX P6-48B3R3 V2] thread tid=%lx marked as Stage B candidate (caller=0x%llx alert=0)\n",
                (unsigned long)(uintptr_t)pthread_self(),
                (unsigned long long)caller);
    }
}

static inline void igamecx_stageb_v2_sleep_tick(uint64_t sn)
{
    if (!g_p648b3r3_v2_enabled || !g_stageb_marked) return;
    if (sn != 0x34) return;
    g_stageb_sleep_count++;
    int dump = 0;
    if (g_stageb_sleep_count == 8) dump = 1;
    else if (g_stageb_sleep_count == 64) dump = 1;
    else if (g_stageb_sleep_count == 256) dump = 1;
    else if (g_stageb_sleep_count == 512) dump = 1;
    if (dump) igamecx_stageb_v2_dump();
}

static inline void igamecx_stageb_v2_record_external(uint64_t sn, uint64_t status)
{
    if (!g_p648b3r3_v2_enabled || !g_stageb_marked) return;
    if (sn == 0x34) return;
    g_stageb_last_external_sn = (int)(sn & 0xffff);
    g_stageb_last_external_status = (int)(status & 0xff);
    g_stageb_external_count_since_last_dump++;
}

static igamecx_sysc_ent_t g_sysc_inflight;
static int g_sysc_inflight_valid;
static void igamecx_sysc_inflight_set( uint32_t post, uint64_t sn,
                                       const uint64_t *args, uint64_t rip )
{
    g_sysc_inflight.post = post;
    g_sysc_inflight.sn = sn;
    g_sysc_inflight.rip = rip;
    g_sysc_inflight.status = 0xDEADBEEFu;
    for (int i = 0; i < 7; ++i) g_sysc_inflight.args[i] = args[i];
    g_sysc_inflight_valid = 1;
}
static void igamecx_sysc_inflight_clear(void) { g_sysc_inflight_valid = 0; }

static __thread int g_igx_guest_valloc_active;
int igamecx_in_guest_valloc(void) { return g_igx_guest_valloc_active > 0; }

#define IGAMECX_MALLOC_REC_SZ 32768
typedef struct {
    uint64_t ptr;
    uint32_t size;
    uint32_t alloc_post;
    uint32_t free_post;
    uint32_t flags;
    uint64_t alloc_lr;
    uint64_t free_lr;
} igamecx_malloc_rec_t;
static igamecx_malloc_rec_t g_malloc_recs[IGAMECX_MALLOC_REC_SZ];
static unsigned int g_malloc_recs_count;
static unsigned int g_malloc_ring_enabled;
static unsigned int g_syscall_count_for_malloc;

static uint64_t igamecx_capture_user_lr(void)
{
    uint64_t fp;
    __asm__ volatile ("mov %0, x29" : "=r"(fp));
    for (int i = 0; i < 6; ++i) {
        if (!fp || fp < 0x10000 || fp >= 0x800000000000ULL) break;
        uint64_t saved_fp = *(volatile uint64_t *)(uintptr_t)fp;
        uint64_t saved_lr = *(volatile uint64_t *)(uintptr_t)(fp + 8);
        if (saved_lr < 0x180000000ULL || saved_lr >= 0x1e5934000ULL) {
            return saved_lr;
        }
        fp = saved_fp;
    }
    return 0;
}

#define IGAMECX_MALLOC_BUCKETS 65536
static uint32_t g_malloc_bucket[IGAMECX_MALLOC_BUCKETS];

static inline uint32_t igx_malloc_hash( uint64_t ptr )
{
    return (uint32_t)((ptr >> 4) & (IGAMECX_MALLOC_BUCKETS - 1));
}

static void igamecx_malloc_logger( uint32_t type, uintptr_t arg1,
                                   uintptr_t arg2, uintptr_t arg3,
                                   uintptr_t result, uint32_t skip )
{
    (void)skip; (void)arg1;
    if (!g_malloc_ring_enabled) return;
    uint32_t op = type & 0x6;
    uint32_t pc = g_syscall_count_for_malloc;
    if (op == 0x2 || op == 0x6 ) {
        uint64_t lr = igamecx_capture_user_lr();
        unsigned int rec_idx = g_malloc_recs_count % IGAMECX_MALLOC_REC_SZ;
        igamecx_malloc_rec_t *r = &g_malloc_recs[ rec_idx ];
        r->ptr = (uint64_t)result;
        r->size = (uint32_t)(op == 0x6 ? arg3 : arg2);
        r->alloc_post = pc;
        r->free_post = 0;
        r->flags = (op == 0x6) ? (1 | 4) : 1;
        r->alloc_lr = lr;
        r->free_lr = 0;
        g_malloc_recs_count++;
        if (r->ptr) g_malloc_bucket[ igx_malloc_hash(r->ptr) ] = rec_idx + 1;
        if (op == 0x6 && arg2) {
            uint32_t b = g_malloc_bucket[ igx_malloc_hash((uint64_t)arg2) ];
            if (b) {
                igamecx_malloc_rec_t *p = &g_malloc_recs[ b - 1 ];
                if (p->ptr == (uint64_t)arg2 && !p->free_post) {
                    p->free_post = pc;
                    p->free_lr = lr;
                    p->flags |= 2;
                }
            }
        }
    } else if (op == 0x4 ) {
        uint64_t lr = igamecx_capture_user_lr();
        uint32_t b = g_malloc_bucket[ igx_malloc_hash((uint64_t)arg2) ];
        if (b) {
            igamecx_malloc_rec_t *p = &g_malloc_recs[ b - 1 ];
            if (p->ptr == (uint64_t)arg2 && !p->free_post) {
                p->free_post = pc;
                p->free_lr = lr;
                p->flags |= 2;
            }
        }
    }
}

static void igamecx_print_malloc_rec( const igamecx_malloc_rec_t *r, const char *prefix )
{
    Dl_info ai = {0}; dladdr( (void *)(uintptr_t)r->alloc_lr, &ai );
    if (r->free_post) {
        Dl_info fi = {0}; dladdr( (void *)(uintptr_t)r->free_lr, &fi );
        fprintf( stderr,
                 "%s ptr=0x%llx sz=%u FREED alloc@post#%u(%s::%s lr=0x%llx) free@post#%u(%s::%s lr=0x%llx) flags=0x%x\n",
                 prefix,
                 (unsigned long long)r->ptr, r->size,
                 r->alloc_post,
                 ai.dli_fname ? ai.dli_fname : "?",
                 ai.dli_sname ? ai.dli_sname : "?",
                 (unsigned long long)r->alloc_lr,
                 r->free_post,
                 fi.dli_fname ? fi.dli_fname : "?",
                 fi.dli_sname ? fi.dli_sname : "?",
                 (unsigned long long)r->free_lr,
                 r->flags );
    } else {
        fprintf( stderr,
                 "%s ptr=0x%llx sz=%u LIVE alloc@post#%u(%s::%s lr=0x%llx) flags=0x%x\n",
                 prefix,
                 (unsigned long long)r->ptr, r->size,
                 r->alloc_post,
                 ai.dli_fname ? ai.dli_fname : "?",
                 ai.dli_sname ? ai.dli_sname : "?",
                 (unsigned long long)r->alloc_lr,
                 r->flags );
    }
}

void igamecx_dump_malloc_ring( const char *tag )
{
    unsigned int total = g_malloc_recs_count;
    unsigned int n = total < 64 ? total : 64;
    fprintf( stderr, "[iGameCX P4-6.3R2 MALLOC] tag=%s total_events=%u tail=%u\n",
             tag ? tag : "?", total, n );
    unsigned int start = total - n;
    for (unsigned int i = 0; i < n; ++i) {
        const igamecx_malloc_rec_t *r = &g_malloc_recs[ (start + i) % IGAMECX_MALLOC_REC_SZ ];
        igamecx_print_malloc_rec( r, "[iGameCX P4-6.3R2 MALLOC]" );
    }
    fprintf( stderr, "[iGameCX P4-6.3R2 MALLOC] end\n" );
}

void igamecx_dump_malloc_block_history( uint64_t target )
{
    fprintf( stderr,
             "[iGameCX P4-6.3R2 BLK] lookup target=0x%llx (recent-first, total_events=%u)\n",
             (unsigned long long)target, g_malloc_recs_count );
    unsigned int start = g_malloc_recs_count;
    unsigned int n = start < IGAMECX_MALLOC_REC_SZ ? start : IGAMECX_MALLOC_REC_SZ;
    int exact_hits = 0;
    int near_hits = 0;
    for (unsigned int i = 0; i < n && (exact_hits + near_hits) < 12; ++i) {
        const igamecx_malloc_rec_t *r = &g_malloc_recs[ (start - 1 - i) % IGAMECX_MALLOC_REC_SZ ];
        if (!r->ptr || !r->size) continue;
        uint64_t lo = r->ptr;
        uint64_t hi = r->ptr + r->size;
        if (target >= lo && target < hi) {
            char p[128];
            snprintf( p, sizeof(p),
                      "[iGameCX P4-6.3R2 BLK] EXACT offset=+%llu",
                      (unsigned long long)(target - lo) );
            igamecx_print_malloc_rec( r, p );
            exact_hits++;
        } else {
            uint64_t dist = (target >= hi) ? (target - hi) : (lo - target);
            if (dist <= 256) {
                char p[128];
                snprintf( p, sizeof(p),
                          "[iGameCX P4-6.3R2 BLK] NEAR  dist=%llu side=%s",
                          (unsigned long long)dist, (target >= hi) ? "after" : "before" );
                igamecx_print_malloc_rec( r, p );
                near_hits++;
            }
        }
    }
    fprintf( stderr,
             "[iGameCX P4-6.3R2 BLK] hits exact=%d near=%d end\n",
             exact_hits, near_hits );
}

static void igamecx_install_malloc_logger(void)
{
    extern void (*malloc_logger)(uint32_t, uintptr_t, uintptr_t,
                                 uintptr_t, uintptr_t, uint32_t);
    static int installed;
    if (installed) return;
    installed = 1;
    const char *e = getenv( "IGAMECX_P463R_MALLOC_LOG" );
    if (!e || *e != '1') return;
    malloc_logger = igamecx_malloc_logger;
    g_malloc_ring_enabled = 1;
    fprintf( stderr, "[iGameCX P4-6.3R2 MALLOC] logger installed (32K-entry ptr-keyed history)\n" );
}

void igamecx_dump_syscall_ring( const char *tag )
{
    unsigned int total = g_sysc_ring_count;
    unsigned int n = total < IGAMECX_SYSC_RING_SZ ? total : IGAMECX_SYSC_RING_SZ;
    fprintf( stderr,
             "[iGameCX P4-6.3R RING] tag=%s total_syscalls=%u dumping_last=%u%s\n",
             tag ? tag : "?", total, n, igamecx_sysc_records_on() ? "" : " (not kept in this run: IGAMECX_SYSCALL_RING=1)" );
    unsigned int start = total - n;
    for (unsigned int i = 0; i < n; ++i) {
        const igamecx_sysc_ent_t *e = &g_sysc_ring[ (start + i) % IGAMECX_SYSC_RING_SZ ];
        fprintf( stderr,
                 "[iGameCX P4-6.3R RING] post#%u sn=0x%llx %-32s args=%llx,%llx,%llx,%llx,%llx,%llx,%llx rip=0x%llx -> 0x%x\n",
                 e->post, (unsigned long long)e->sn,
                 igamecx_sysc_name( e->sn ),
                 (unsigned long long)e->args[0], (unsigned long long)e->args[1],
                 (unsigned long long)e->args[2], (unsigned long long)e->args[3],
                 (unsigned long long)e->args[4], (unsigned long long)e->args[5],
                 (unsigned long long)e->args[6],
                 (unsigned long long)e->rip, e->status );
    }
    if (g_sysc_inflight_valid) {
        const igamecx_sysc_ent_t *e = &g_sysc_inflight;
        fprintf( stderr,
                 "[iGameCX P4-6.3R RING] IN-FLIGHT post#%u sn=0x%llx %-32s args=%llx,%llx,%llx,%llx,%llx,%llx,%llx rip=0x%llx -> PENDING\n",
                 e->post, (unsigned long long)e->sn, igamecx_sysc_name( e->sn ),
                 (unsigned long long)e->args[0], (unsigned long long)e->args[1],
                 (unsigned long long)e->args[2], (unsigned long long)e->args[3],
                 (unsigned long long)e->args[4], (unsigned long long)e->args[5],
                 (unsigned long long)e->args[6], (unsigned long long)e->rip );
    }
    fprintf( stderr, "[iGameCX P4-6.3R RING] end\n" );
}

__thread uint64_t g_igx_last_syscall_rip = 0;
__thread uint64_t g_igx_last_syscall_rsp = 0;

#ifdef __APPLE__
static int igamecx_probe_guest_qword( uint64_t addr, uint64_t *value )
{
    vm_size_t copied = 0;
    if (!value || addr < 0x10000ULL || addr > 0x7fffffffffffULL - sizeof(*value)) return 0;
    return vm_read_overwrite( mach_task_self(), (vm_address_t)addr, sizeof(*value),
                              (vm_address_t)value, &copied ) == KERN_SUCCESS && copied == sizeof(*value);
}
#endif

static uint64_t igamecx_x64_syscall_hook_impl( void *user,
                                               const igamecx_fex_syscall_req_t *req )
{
    (void)user;
    uint64_t sn = req->rax;
    const BOOL records = igamecx_sysc_records_on();

    if (records)
    {
        g_igx_last_syscall_rip = req->rip;
        g_igx_last_syscall_rsp = req->guest_gregs[IGX_REG_RSP];
    }

    igamecx_replay_deferred_suspend();

    uint64_t guest_rsp = req->guest_gregs[IGX_REG_RSP];
    uint64_t args[16] = {
        req->guest_gregs[IGX_REG_R10],
        req->guest_gregs[IGX_REG_RDX],
        req->guest_gregs[IGX_REG_R8],
        req->guest_gregs[IGX_REG_R9],
        0,0,0,0,0,0,0,0,0,0,0,0
    };

    if (sn == 0x05 && g_igx_fex_cb_active_fn && g_igx_fex_cb_active_fn()
        && g_igx_fex_finish_cb_fn)
    {
        uint64_t r_ptr = args[0];
        uint32_t r_len = (uint32_t)args[1];
        uint32_t st    = (uint32_t)args[2];
        if (records)
            fprintf( stderr,
                     "[iGameCX FEX] NtCallbackReturn: ret_ptr=0x%llx ret_len=%u status=0x%x → siglongjmp\n",
                     (unsigned long long)r_ptr, r_len, st );
        { struct thread_data *cbd = get_thread_data(); if (cbd) cbd->igx_hook_zone = NULL; }
        g_igx_fex_finish_cb_fn( r_ptr, r_len, st );
        return 0;
    }
    if (sn == 0x05) {
        fprintf( stderr,
                 "[iGameCX FEX] NtCallbackReturn SPURIOUS (no armed cb): ret_ptr=0x%llx ret_len=%llu status=0x%llx rip=0x%llx rsp=0x%llx\n",
                 (unsigned long long)args[0], (unsigned long long)args[1],
                 (unsigned long long)args[2], (unsigned long long)req->rip,
                 (unsigned long long)req->guest_gregs[IGX_REG_RSP] );
    }

    if (sn == 0xFFFE)
    {
        const unixlib_entry_t *funcs = (const unixlib_entry_t *)(uintptr_t)args[0];
        unsigned int code = (unsigned int)args[1];
        void *call_args = (void *)(uintptr_t)args[2];
        if (!funcs)
        {
            ERR( "iGameCX FEX: unix_call dispatcher with NULL handle code=%u rip=0x%llx\n",
                 code, (unsigned long long)req->rip );
            return 0xC0000005ULL;
        }
        static unsigned int unix_call_count;
        if (unix_call_count < 40) {
            fprintf( stderr,
                     "[iGameCX FEX] unix_call dispatch #%u funcs=%p code=%u args=%p\n",
                     unix_call_count, (void *)funcs, code, call_args );
            unix_call_count++;
        }
        NTSTATUS st = funcs[code]( call_args );
        return (uint64_t)(uint32_t)st;
    }

    unsigned int tbl_idx = (unsigned int)((sn >> 12) & 0x3);
    unsigned int svc_num = (unsigned int)(sn & 0xfff);
    SYSTEM_SERVICE_TABLE *tbl = &KeServiceDescriptorTable[tbl_idx];
    unsigned int argbytes = 0;
    if (svc_num < tbl->ServiceLimit) argbytes = tbl->ArgumentTable[svc_num];
    unsigned int n_stack = (argbytes >= 32) ? (argbytes / 8 - 4) : 0;
    if (n_stack > 12) n_stack = 12;
    const uint64_t *stack_args = (const uint64_t *)(uintptr_t)(guest_rsp + 0x28);
    for (unsigned int i = 0; i < n_stack; ++i) args[4 + i] = stack_args[i];

    if (svc_num >= tbl->ServiceLimit || !tbl->ServiceTable)
    {
        ERR( "iGameCX FEX: unsupported syscall sn=0x%llx (tbl=%u num=0x%x limit=%lu) rip=0x%llx\n",
             (unsigned long long)sn, tbl_idx, svc_num,
             (unsigned long)(tbl->ServiceTable ? tbl->ServiceLimit : 0),
             (unsigned long long)req->rip );
        return 0xC0000002ULL;
    }

    sysfn16_t fn = (sysfn16_t)(uintptr_t)tbl->ServiceTable[svc_num];
    if (!fn)
    {
        ERR( "iGameCX FEX: null syscall slot sn=0x%llx (tbl=%u num=0x%x)\n",
             (unsigned long long)sn, tbl_idx, svc_num );
        return 0xC0000002ULL;
    }

    {
        static int s_abi_census = -1;
        if (s_abi_census < 0) { const char *e = getenv("IGAMECX_ABI_CENSUS"); s_abi_census = (e && e[0]=='1') ? 1 : 0; }
        if (s_abi_census && argbytes > 0x20) {
            static uint32_t census_seen[512];
            static unsigned  census_n;
            uint32_t key = (uint32_t)sn | ((uint32_t)tbl_idx << 24);
            int dup = 0;
            for (unsigned i = 0; i < census_n; ++i) if (census_seen[i] == key) { dup = 1; break; }
            if (!dup) {
                if (census_n < 512) census_seen[census_n++] = key;
                unsigned total_args = argbytes / 8;
                fprintf( stderr,
                         "[iGameCX ABI-CENSUS] sn=0x%llx tbl=%u argbytes=%u total_args=%u n_stack=%u%s rip=0x%llx\n",
                         (unsigned long long)sn, tbl_idx, argbytes, total_args, n_stack,
                         (total_args > 16) ? "  >>16-ARG-DROP(Bug3)" : "",
                         (unsigned long long)req->rip );
            }
        }
    }

    static unsigned int syscall_total;
    unsigned int syscall_count = 201;
    if (records || syscall_total < 200) syscall_count = ++syscall_total;
    if (syscall_count <= 200) {
        fprintf( stderr,
                 "[iGameCX FEX] svc#%u sn=0x%llx argbytes=%u fn=%p args=%llx,%llx,%llx,%llx,%llx,%llx rip=0x%llx\n",
                 syscall_count - 1, (unsigned long long)sn, argbytes, (void *)fn,
                 (unsigned long long)args[0], (unsigned long long)args[1],
                 (unsigned long long)args[2], (unsigned long long)args[3],
                 (unsigned long long)args[4], (unsigned long long)args[5],
                 (unsigned long long)req->rip );
    }

    igamecx_wait_obj_trace( sn, args, req->rip );

    if (records) igamecx_stageb_v2_detect( sn, args, guest_rsp );

    {
        static int igx_wct = -1;
        if (igx_wct < 0) { const char *e = getenv("IGAMECX_WAIT_CALLER_TRACE"); igx_wct = (e && *e == '1') ? 1 : 0; }
        if (igx_wct) {
            int is_wait = 0; uint64_t to_ptr = 1;
            if (sn == 0x004) { is_wait = 1; to_ptr = args[2]; }
            else if (sn == 0x05B) { is_wait = 1; to_ptr = args[4]; }
            else if (sn == 0x09A) { is_wait = 1; to_ptr = args[4]; }
            if (is_wait && to_ptr == 0 && guest_rsp >= 0x10000ULL && guest_rsp < 0x800000000000ULL) {
                uint64_t inner = 0;
                for (int i = 0; i < 160; ++i) {
                    uint64_t a = guest_rsp + (uint64_t)i * 8;
                    if (a < 0x10000ULL || a >= 0x800000000000ULL) break;
                    uint64_t v = *(const volatile uint64_t *)(uintptr_t)a;
                    if (v >= 0x6ffe00000000ULL && v < 0x700000000000ULL) { inner = v; break; }
                }
                static uint64_t seen[256]; static int nseen;
                int dup = 0;
                for (int i = 0; i < nseen; i++) if (seen[i] == inner) { dup = 1; break; }
                if (!dup && inner) {
                    if (nseen < 256) seen[nseen++] = inner;
                    char line[1024]; int n = 0;
                    for (int i = 0; i < 160; ++i) {
                        uint64_t a = guest_rsp + (uint64_t)i * 8;
                        if (a < 0x10000ULL || a >= 0x800000000000ULL) break;
                        uint64_t v = *(const volatile uint64_t *)(uintptr_t)a;
                        if ((v >= 0x6ffe00000000ULL && v < 0x700000000000ULL) ||
                            (v >= 0x140000000ULL && v < 0x150000000ULL)) {
                            int w = snprintf( line + n, sizeof(line) - n, " %llx", (unsigned long long)v );
                            if (w <= 0 || n + w >= (int)sizeof(line)) break;
                            n += w;
                        }
                    }
                    fprintf( stderr, "[iGameCX WAITWALK] t%04x sn=%llx code:%s\n",
                             (unsigned)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread,
                             (unsigned long long)sn, line );
                }
            }
        }
    }

    if (sn == 0x34 ) {
        static unsigned long igx_delay_count;
        static int igx_delay_trace = -1;
        if (igx_delay_trace < 0) { const char *e = getenv("IGAMECX_SLEEP_CALLER_TRACE"); igx_delay_trace = e && *e && *e != '0'; }
        if (igx_delay_trace && (igx_delay_count++ & 0x1ff) == 0) {
            long long interval = 0;
#ifdef __APPLE__
            uint64_t interval_bits = 0;
            if (igamecx_probe_guest_qword( args[1], &interval_bits ))
                memcpy( &interval, &interval_bits, sizeof(interval) );
#else
            if (args[1] >= 0x10000000ULL && args[1] < 0x800000000000ULL)
                interval = *(const volatile long long *)(uintptr_t)args[1];
#endif
            fprintf( stderr,
                     "[iGameCX P6-15] NtDelayExecution #%lu rip=0x%llx alertable=%llu interval=%lld\n",
                     igx_delay_count, (unsigned long long)req->rip,
                     (unsigned long long)args[0], interval );

            {
                static int g_p648_inited = 0;
                static int g_p648_enabled = 0;
                if (!g_p648_inited) {
                    const char *e = getenv("IGAMECX_SLEEP_CALLER_TRACE");
                    g_p648_enabled = (e && *e && *e != '0') ? 1 : 0;
                    if (g_p648_enabled)
                        fprintf(stderr,
                                "[iGameCX P6-48] sleep caller trace enabled (= IGAMECX_SLEEP_CALLER_TRACE=1)\n");
                    g_p648_inited = 1;
                }
                if (g_p648_enabled) {
                    uint64_t ret_addr = 0;
#ifdef __APPLE__
                    int ret_readable = igamecx_probe_guest_qword( guest_rsp, &ret_addr );
                    fprintf( stderr,
                             "[iGameCX P6-48 SLEEP] #%lu rsp=0x%llx ret=0x%llx readable=%d\n",
                             igx_delay_count, (unsigned long long)guest_rsp,
                             (unsigned long long)ret_addr, ret_readable );
                    if (guest_rsp >= 0x10000ULL && guest_rsp < 0x800000000000ULL) {
                        char line[1024];
                        int n = 0;
                        for (int i = 0; i < 128; ++i) {
                            uint64_t addr = guest_rsp + (uint64_t)i * 8;
                            if (addr < 0x10000ULL || addr >= 0x800000000000ULL) break;
                            uint64_t v = 0;
                            if (!igamecx_probe_guest_qword( addr, &v )) break;
                            if ((v >= 0x6ffe00000000ULL && v < 0x700000000000ULL) ||
                                (v >= 0x140000000ULL && v < 0x150000000ULL)) {
                                int w = snprintf( line + n, sizeof(line) - n, " %llx", (unsigned long long)v );
                                if (w <= 0 || n + w >= (int)sizeof(line)) break;
                                n += w;
                            }
                        }
                        fprintf( stderr, "[iGameCX P6-48 SLEEPWALK] #%lu code:%s\n",
                                 igx_delay_count, line );
                    }
#endif
                }
            }
            igamecx_tl_ring_dump( "pre-sleep", igx_delay_count );
        }
    }
    if (sn == 0x6 || sn == 0x4a ) {
        static unsigned long igx_io_count;
        if ((igx_io_count++ & 0xff) == 0)
            fprintf( stderr,
                     "[iGameCX P6-16] %s #%lu handle=0x%llx len=0x%llx rip=0x%llx\n",
                     sn == 0x6 ? "NtReadFile" : "NtCreateSection",
                     igx_io_count, (unsigned long long)args[0],
                     (unsigned long long)args[6], (unsigned long long)req->rip );
    }
    if (sn == 0x33 || sn == 0x55
        || sn == 0x3d
        || sn == 0x35
        || sn == 0x12
        || sn == 0xb0 ) {
        int is_regkey = (sn == 0x12 || sn == 0xb0);
        int do_log = 1;
        if (is_regkey) {
            static unsigned long igx_regkey_count;
            do_log = ((igx_regkey_count++ & 0x3f) == 0);
        }
        else {
            static int igx_open_trace = -1;
            if (igx_open_trace < 0) {
                const char *e = getenv( "IGAMECX_LOG_FILE_OPENS" );
                igx_open_trace = (e && *e == '1');
            }
            do_log = igx_open_trace;
        }
        if (do_log) {
        uintptr_t oa = (uintptr_t)((sn == 0x33 || sn == 0x55 || is_regkey) ? args[2] : args[0]);
        if (oa >= 0x10000000ULL && oa < 0x800000000000ULL) {
            const volatile uintptr_t *p_name = (const volatile uintptr_t *)(oa + 0x10);
            uintptr_t us = (uintptr_t)*p_name;
            if (us >= 0x10000000ULL && us < 0x800000000000ULL) {
                unsigned short len = *(const volatile unsigned short *)us;
                const volatile uint16_t *buf = (const volatile uint16_t *)(*(const volatile uintptr_t *)(us + 8));
                unsigned int nchars = len / 2;
                if (nchars > 200) nchars = 200;
                char ascii[256] = {0};
                for (unsigned int i = 0; i < nchars; ++i) {
                    uint16_t w = buf[i];
                    ascii[i] = (w < 0x80 && w >= 0x20) ? (char)w : '?';
                }
                const char *fname =
                    sn == 0x33 ? "NtOpenFile" :
                    sn == 0x55 ? "NtCreateFile" :
                    sn == 0x3d ? "NtQueryAttributesFile" :
                    sn == 0x12 ? "NtOpenKey" :
                    sn == 0xb0 ? "NtOpenKeyEx" : "NtQueryDirectoryFile";
                if (is_regkey) {
                    uintptr_t root = *(const volatile uintptr_t *)(oa + 0x08);
                    fprintf( stderr,
                             "[iGameCX FEX]   %s key=\"%s\" root=0x%llx\n",
                             fname, ascii, (unsigned long long)root );
                    igamecx_hid_poll_caller_trace( fname, (unsigned long long)root, guest_rsp );
                } else {
                    fprintf( stderr, "[iGameCX FEX]   %s path=\"%s\" (len=%u)\n",
                             fname, ascii, len );
                }
            }
        }
        }
    }
    if (sn == 0x16 || sn == 0x32
        || sn == 0xac || sn == 0x17 ) {
        static unsigned long igx_regop_count;
        if ((igx_regop_count++ & 0x3f) == 0) {
            const char *opname =
                sn == 0x16 ? "NtQueryKey" :
                sn == 0x32 ? "NtEnumerateKey" :
                sn == 0xac ? "NtNotifyChangeKey" : "NtQueryValueKey";
            fprintf( stderr,
                     "[iGameCX P6-17] %s #%lu keyhandle=0x%llx arg1=0x%llx rip=0x%llx\n",
                     opname, igx_regop_count, (unsigned long long)args[0],
                     (unsigned long long)args[1],
                     (unsigned long long)req->rip );
            igamecx_hid_poll_caller_trace( opname, (unsigned long long)args[0], guest_rsp );
        }
    }
    const BOOL special = !tbl_idx && ntdll_syscall_is_special( (const void *)(uintptr_t)fn );

    if (special && ntdll_syscall_is( (const void *)(uintptr_t)fn, NTDLL_SYSCALL_NT_RAISE_EXCEPTION ) &&
        main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64)
        return (UINT)igx_raise_exception_amd64( (const void *)(uintptr_t)args[0],
                                              (const void *)(uintptr_t)args[1], !!args[2] );

    if (special && (ntdll_syscall_is( (const void *)(uintptr_t)fn, NTDLL_SYSCALL_NT_CONTINUE ) ||
         (ntdll_syscall_is( (const void *)(uintptr_t)fn, NTDLL_SYSCALL_NT_CONTINUE_EX ) &&
          igx_user_apc_enabled())) &&
        g_igx_fex_apply_ctx_fn) {
        BOOL is_continue_ex = ntdll_syscall_is( (const void *)(uintptr_t)fn,
                                                NTDLL_SYSCALL_NT_CONTINUE_EX );
        uintptr_t pCtx = (uintptr_t)args[0];
        if (pCtx >= 0x10000000ULL && pCtx < 0x800000000000ULL) {
            BOOL igx_alertable, igx_have_ymm = FALSE;
            UINT64 igx_ymm[32];
            NTSTATUS igx_xst = igx_amd64_context_xstate_read( (const AMD64_CONTEXT *)pCtx, igx_ymm, &igx_have_ymm );
            if (igx_xst) return (uint64_t)(uint32_t)igx_xst;
            if (args[1] > 0xff) {
                ULONG igx_cflags = 0;
                if (args[1] >= 0x10000ULL && args[1] < 0x800000000000ULL)
                    igx_cflags = *(const volatile ULONG *)(uintptr_t)(args[1] + 4);
                igx_alertable = !!(igx_cflags & KCONTINUE_FLAG_TEST_ALERT);
            }
            else igx_alertable = !!args[1];
            if (igx_alertable && igx_user_apc_enabled()) {
                struct user_apc igx_apc;
                NTSTATUS igx_st = server_select( NULL, 0, SELECT_INTERRUPTIBLE | SELECT_ALERTABLE,
                                                 0, NULL, &igx_apc );
                if (igx_st == STATUS_USER_APC)
                {
                    if (igx_have_ymm) g_igx_set_ymm_high_fn( igx_ymm );
                    return (uint64_t)(uint32_t)igamecx_deliver_user_apc_amd64(
                        (const void *)pCtx, igx_have_ymm ? igx_ymm : NULL, &igx_apc, igx_st );
                }
            }
            static unsigned int continue_lines;
            const BOOL say = records || continue_lines < 40;
            if (say) continue_lines++;
            if (say) fprintf( stderr, "[iGameCX FEX] NtContinue%s: applying AMD64 CONTEXT at 0x%llx (alert=%llu)\n",
                     is_continue_ex ? "Ex" : "", (unsigned long long)pCtx, (unsigned long long)args[1] );
            if (say && pLdrSystemDllInitBlock && pLdrSystemDllInitBlock->ntdll_handle) {
                uint64_t pbtit_addr = (uint64_t)(uintptr_t)pLdrSystemDllInitBlock->ntdll_handle + 0x99200;
                uint64_t pbtit_val = *(volatile uint64_t *)(uintptr_t)pbtit_addr;
                fprintf( stderr, "[iGameCX FEX] pBaseThreadInitThunk @0x%llx = 0x%llx\n",
                         (unsigned long long)pbtit_addr, (unsigned long long)pbtit_val );
            }
            g_igx_fex_apply_ctx_fn( (const void *)pCtx );
            if (igx_have_ymm) g_igx_set_ymm_high_fn( igx_ymm );
            return 0;
        }
        ERR( "iGameCX: NtContinue with invalid CONTEXT ptr 0x%llx\n",
             (unsigned long long)pCtx );
        return 0xC0000005ULL;
    }

    if (special && ntdll_syscall_is( (const void *)(uintptr_t)fn, NTDLL_SYSCALL_NT_SET_CONTEXT_THREAD ) &&
        main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64 &&
        args[1] >= 0x10000000ULL && args[1] < 0x800000000000ULL)
    {
        const AMD64_CONTEXT *ctx = (const AMD64_CONTEXT *)(uintptr_t)args[1];
        if ((ctx->ContextFlags & CONTEXT_AMD64_DEBUG_REGISTERS) == CONTEXT_AMD64_DEBUG_REGISTERS)
        {
            if (ctx->Dr7 & 0xff)
            {
                ERR( "iGameCX: hardware breakpoints are not supported (Dr7 %llx)\n", (unsigned long long)ctx->Dr7 );
                return (uint64_t)(uint32_t)STATUS_NOT_SUPPORTED;
            }
            if ((HANDLE)(uintptr_t)args[0] == GetCurrentThread() &&
                !(ctx->ContextFlags & ~CONTEXT_AMD64_DEBUG_REGISTERS)) return STATUS_SUCCESS;
        }
    }

    if (special && (ntdll_syscall_is( (const void *)(uintptr_t)fn, NTDLL_SYSCALL_NT_GET_CONTEXT_THREAD ) ||
         ntdll_syscall_is( (const void *)(uintptr_t)fn, NTDLL_SYSCALL_NT_SET_CONTEXT_THREAD )) &&
        main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64) {
        HANDLE hthread = (HANDLE)(uintptr_t)args[0];
        uintptr_t pCtx = (uintptr_t)args[1];
        if (hthread != GetCurrentThread()
            && pCtx >= 0x10000000ULL && pCtx < 0x800000000000ULL) {
            BOOL self = FALSE;
            NTSTATUS st;
            if (ntdll_syscall_is( (const void *)(uintptr_t)fn,
                                  NTDLL_SYSCALL_NT_GET_CONTEXT_THREAD ))
                st = get_thread_context( hthread, (void *)pCtx, &self, IMAGE_FILE_MACHINE_AMD64 );
            else
                st = set_thread_context( hthread, (const void *)pCtx, &self, IMAGE_FILE_MACHINE_AMD64 );
            { static int t = -1; if (t < 0) { const char *e = getenv("IGAMECX_P6_119_REQ_TRACE"); t = (e && *e=='1'); }
              if (t) fprintf( stderr, "[iGameCX P6-119 ctx] %s(handle=%p ctx=0x%llx machine=AMD64) self=%d -> 0x%08x\n",
                              ntdll_syscall_is( (const void *)(uintptr_t)fn,
                                                NTDLL_SYSCALL_NT_GET_CONTEXT_THREAD ) ?
                              "NtGetContextThread" : "NtSetContextThread",
                              hthread, (unsigned long long)pCtx, self, (unsigned)st ); }
            return (uint64_t)(uint32_t)st;
        }
    }

    if (sn == 0x18) {
        uint64_t want_base = 0xDEADBEEFDEADBEEFULL, want_size = 0xDEADBEEFDEADBEEFULL;
        if (args[1] >= 0x10000000ULL && args[1] < 0x800000000000ULL)
            want_base = *(volatile uint64_t *)(uintptr_t)args[1];
        if (args[3] >= 0x10000000ULL && args[3] < 0x800000000000ULL)
            want_size = *(volatile uint64_t *)(uintptr_t)args[3];
        {
            static int log_allocvm = -1;
            if (log_allocvm == -1) { const char *e = getenv("IGAMECX_LOG_ALLOCVM"); log_allocvm = (e && e[0]=='1' && e[1]==0) ? 1 : 0; }
            if (log_allocvm)
                fprintf( stderr, "[iGameCX FEX] NtAllocVM probe: *base=0x%llx *size=0x%llx\n",
                         (unsigned long long)want_base, (unsigned long long)want_size );
        }
    }

    if (records) igamecx_sysc_inflight_set( syscall_count - 1, sn, args, req->rip );
    {
        extern NTSTATUS WINAPI NtAllocateVirtualMemory( HANDLE, PVOID *, ULONG_PTR, SIZE_T *, ULONG, ULONG );
        extern NTSTATUS WINAPI NtAllocateVirtualMemoryEx( HANDLE, PVOID *, SIZE_T *, ULONG, ULONG, MEM_EXTENDED_PARAMETER *, ULONG );
        if (fn == (sysfn16_t)(uintptr_t)NtAllocateVirtualMemory ||
            fn == (sysfn16_t)(uintptr_t)NtAllocateVirtualMemoryEx)
            g_igx_guest_valloc_active++;
    }
    uint64_t status;

    if (special && ntdll_syscall_is( (const void *)(uintptr_t)fn,
                          NTDLL_SYSCALL_NT_CREATE_NAMED_PIPE_FILE )) {
        status = (uint64_t)(uint32_t)NtCreateNamedPipeFile(
            (HANDLE *)         (uintptr_t)args[0],
            (ULONG)            args[1],
            (OBJECT_ATTRIBUTES*)(uintptr_t)args[2],
            (IO_STATUS_BLOCK *)(uintptr_t)args[3],
            (ULONG) args[4],  (ULONG) args[5],
            (ULONG) args[6],  (ULONG) args[7],
            (ULONG) args[8],  (ULONG) args[9],
            (ULONG) args[10], (ULONG) args[11],
            (ULONG) args[12],
            (LARGE_INTEGER *)(uintptr_t)args[13] );
        {
            OBJECT_ATTRIBUTES *oa = (OBJECT_ATTRIBUTES *)(uintptr_t)args[2];
            char ascii[256] = "<no-name>";
            HANDLE got_handle = 0;
            if ((uintptr_t)args[0] >= 0x10000000ULL
                && (uintptr_t)args[0] < 0x800000000000ULL)
                got_handle = *(HANDLE *)(uintptr_t)args[0];
            if (oa && oa->ObjectName) {
                const volatile uint16_t *buf =
                    (const volatile uint16_t *)oa->ObjectName->Buffer;
                unsigned int n = oa->ObjectName->Length / 2;
                if (n > 200) n = 200;
                for (unsigned i = 0; i < n; ++i) {
                    uint16_t w = buf[i];
                    ascii[i] = (w < 0x80 && w >= 0x20) ? (char)w : '?';
                }
                ascii[n] = 0;
            }
            fprintf( stderr,
                     "[iGameCX P6-13] NtCreateNamedPipeFile name=\"%s\" "
                     "share=0x%x dispo=0x%x options=0x%x pipe_type=0x%x "
                     "max_inst=%u -> 0x%lx handle=%p\n",
                     ascii,
                     (unsigned)args[4], (unsigned)args[5],
                     (unsigned)args[6], (unsigned)args[7],
                     (unsigned)args[10], (unsigned long)status,
                     (void *)got_handle );
        }
    } else if ((void *)(uintptr_t)fn == (void *)NtNotifyChangeKey) {
        status = (uint64_t)(uint32_t)NtNotifyChangeKey(
            (HANDLE)(uintptr_t)args[0], (HANDLE)(uintptr_t)args[1],
            (PIO_APC_ROUTINE)(uintptr_t)args[2], (void *)(uintptr_t)args[3],
            (IO_STATUS_BLOCK *)(uintptr_t)args[4], (ULONG)args[5],
            (BOOLEAN)args[6], (void *)(uintptr_t)args[7],
            (ULONG)args[8], (BOOLEAN)args[9] );
    } else if ((void *)(uintptr_t)fn == (void *)NtNotifyChangeMultipleKeys) {
        status = (uint64_t)(uint32_t)NtNotifyChangeMultipleKeys(
            (HANDLE)(uintptr_t)args[0], (ULONG)args[1],
            (OBJECT_ATTRIBUTES *)(uintptr_t)args[2], (HANDLE)(uintptr_t)args[3],
            (PIO_APC_ROUTINE)(uintptr_t)args[4], (void *)(uintptr_t)args[5],
            (IO_STATUS_BLOCK *)(uintptr_t)args[6], (ULONG)args[7],
            (BOOLEAN)args[8], (void *)(uintptr_t)args[9],
            (ULONG)args[10], (BOOLEAN)args[11] );
    } else if ((void *)(uintptr_t)fn == (void *)NtLockFile) {
        status = (uint64_t)(uint32_t)NtLockFile(
            (HANDLE)(uintptr_t)args[0], (HANDLE)(uintptr_t)args[1],
            (PIO_APC_ROUTINE)(uintptr_t)args[2], (void *)(uintptr_t)args[3],
            (IO_STATUS_BLOCK *)(uintptr_t)args[4],
            (LARGE_INTEGER *)(uintptr_t)args[5],
            (LARGE_INTEGER *)(uintptr_t)args[6], (ULONG *)(uintptr_t)args[7],
            (BOOLEAN)args[8], (BOOLEAN)args[9] );
    } else if (tbl_idx == 1 && svc_num == 0x36b && argbytes == 136) {
        uint64_t ansi = 0;
        uint64_t a17 = guest_rsp + 0x28 + 12 * 8;
        if (a17 >= 0x10000000ULL && a17 < 0x800000000000ULL)
            ansi = *(volatile uint64_t *)(uintptr_t)a17;
        { static int s_fix_trace = -1;
          if (s_fix_trace < 0) { const char *e = getenv("IGAMECX_ABI_CENSUS"); s_fix_trace = (e && e[0]=='1') ? 1 : 0; }
          if (s_fix_trace) fprintf( stderr,
              "[iGameCX ABI-FIX] NtUserCreateWindowEx typed-shim: ansi(arg17)=0x%llx (was DROPPED pre-fix) rip=0x%llx\n",
              (unsigned long long)ansi, (unsigned long long)req->rip ); }
        typedef void* (*pf_t)(unsigned int,void*,void*,void*,unsigned int,int,int,
                              int,int,void*,void*,void*,void*,unsigned int,void*,
                              const void*,int);
        status = (uint64_t)(uintptr_t)((pf_t)(uintptr_t)fn)(
            (unsigned int)args[0], (void*)(uintptr_t)args[1], (void*)(uintptr_t)args[2],
            (void*)(uintptr_t)args[3], (unsigned int)args[4], (int)args[5], (int)args[6],
            (int)args[7], (int)args[8], (void*)(uintptr_t)args[9], (void*)(uintptr_t)args[10],
            (void*)(uintptr_t)args[11], (void*)(uintptr_t)args[12], (unsigned int)args[13],
            (void*)(uintptr_t)args[14], (const void*)(uintptr_t)args[15], (int)ansi );
    } else {
        status = fn( args[0], args[1], args[2],  args[3],
                     args[4], args[5], args[6],  args[7],
                     args[8], args[9], args[10], args[11],
                     args[12], args[13], args[14], args[15] );
    }
    {
        extern NTSTATUS WINAPI NtAllocateVirtualMemory( HANDLE, PVOID *, ULONG_PTR, SIZE_T *, ULONG, ULONG );
        extern NTSTATUS WINAPI NtAllocateVirtualMemoryEx( HANDLE, PVOID *, SIZE_T *, ULONG, ULONG, MEM_EXTENDED_PARAMETER *, ULONG );
        if (fn == (sysfn16_t)(uintptr_t)NtAllocateVirtualMemory ||
            fn == (sysfn16_t)(uintptr_t)NtAllocateVirtualMemoryEx)
            g_igx_guest_valloc_active--;
    }
    if (records) igamecx_sysc_inflight_clear();
    if (sn == 0x1332) {
        static int igx_callhwnd_checked, igx_callhwnd_on;
        if (!igx_callhwnd_checked) {
            const char *e = getenv( "IGAMECX_NTUSERCALLHWND_TRACE" );
            igx_callhwnd_on = (e && *e == '1');
            igx_callhwnd_checked = 1;
        }
        if (igx_callhwnd_on)
            fprintf( stderr,
                     "[iGameCX FEX] NtUserCallHwnd hwnd=0x%llx code=%llu -> 0x%llx (rip=0x%llx)\n",
                     (unsigned long long)args[0], (unsigned long long)args[1],
                     (unsigned long long)status, (unsigned long long)req->rip );
    }
    if (syscall_count <= 200)
        fprintf( stderr, "[iGameCX FEX] svc#%u <- 0x%x\n", syscall_count - 1, (unsigned)status );
    else {
        static int igx_post_log_checked, igx_post_log_on = 0;
        if (!igx_post_log_checked) {
            const char *e = getenv( "IGAMECX_SYSCALL_POST_LOG" );
            if (e && *e == '1') igx_post_log_on = 1;
            igx_post_log_checked = 1;
        }
        if (igx_post_log_on)
            fprintf( stderr, "[iGameCX FEX] post#%u tbl=%u num=0x%x sn=0x%llx <- 0x%x\n",
                     syscall_count - 1, tbl_idx, svc_num, (unsigned long long)sn,
                     (unsigned)status );
    }

    if (records) {
        uint32_t post = syscall_count - 1;
        igamecx_sysc_ring_push( post, sn, args, req->rip, status );
        igamecx_tl_ring_push( sn, args, req->rip, (uint32_t)status );
        igamecx_stageb_v2_record_external( sn, status );
        igamecx_stageb_v2_sleep_tick( sn );
        g_syscall_count_for_malloc = syscall_count;
        igamecx_install_malloc_logger();
        static int verbose_checked, verbose_on;
        if (!verbose_checked) {
            const char *e = getenv( "IGAMECX_P463R_VERBOSE" );
            verbose_on = (e && *e == '1');
            verbose_checked = 1;
        }
        if (verbose_on && post >= 5500 && post <= 6500) {
            fprintf( stderr,
                     "[iGameCX P4-6.3R] post#%u sn=0x%llx %s args=%llx,%llx,%llx,%llx,%llx,%llx,%llx rip=0x%llx -> 0x%x\n",
                     post, (unsigned long long)sn, igamecx_sysc_name(sn),
                     (unsigned long long)args[0], (unsigned long long)args[1],
                     (unsigned long long)args[2], (unsigned long long)args[3],
                     (unsigned long long)args[4], (unsigned long long)args[5],
                     (unsigned long long)args[6],
                     (unsigned long long)req->rip, (unsigned)status );
        }
    }
    if (sn == 0x18 && !status) {
        uint64_t got_base = 0xDEADBEEFDEADBEEFULL, got_size = 0xDEADBEEFDEADBEEFULL;
        if (args[1] >= 0x10000000ULL && args[1] < 0x800000000000ULL)
            got_base = *(volatile uint64_t *)(uintptr_t)args[1];
        if (args[3] >= 0x10000000ULL && args[3] < 0x800000000000ULL)
            got_size = *(volatile uint64_t *)(uintptr_t)args[3];
        {
            static int log_allocvm = -1;
            if (log_allocvm == -1) { const char *e = getenv("IGAMECX_LOG_ALLOCVM"); log_allocvm = (e && e[0]=='1' && e[1]==0) ? 1 : 0; }
            if (log_allocvm)
                fprintf( stderr, "[iGameCX FEX] NtAllocVM post: *base=0x%llx *size=0x%llx\n",
                         (unsigned long long)got_base, (unsigned long long)got_size );
        }
        {
            static int p6_80_trace = -1;
            if (p6_80_trace == -1)
            {
                const char *e = getenv( "IGAMECX_P6_80_NTALLOC_TRACE" );
                p6_80_trace = (e && e[0] == '1' && e[1] == 0) ? 1 : 0;
            }
            if (p6_80_trace)
                fprintf( stderr, "[P6-80NF NTALLOC] rip=0x%llx type=0x%llx prot=0x%llx *base=0x%llx *size=0x%llx\n",
                         (unsigned long long)req->rip,
                         (unsigned long long)args[4], (unsigned long long)args[5],
                         (unsigned long long)got_base, (unsigned long long)got_size );
        }
        {
            static int p6_80sf_dump = -1, p6_80sf_verbose = -1;
            static uint64_t p6_80sf_count = 0, p6_80sf_last_size = 0;
            if (p6_80sf_dump == -1)
            {
                const char *e = getenv( "IGAMECX_P6_80_NTALLOC_CALLER_DUMP" );
                p6_80sf_dump = (e && e[0] == '1' && e[1] == 0) ? 1 : 0;
                const char *v = getenv( "IGAMECX_P6_80_NTALLOC_CALLER_VERBOSE" );
                p6_80sf_verbose = (v && v[0] == '1' && v[1] == 0) ? 1 : 0;
            }
            if (p6_80sf_dump)
            {
                p6_80sf_count++;
                int should_emit =
                    (p6_80sf_count <= 8) ||
                    (p6_80sf_count % 100 == 0) ||
                    (got_size > 0 && got_size > p6_80sf_last_size + 0x100000) ||
                    (p6_80sf_verbose);
                p6_80sf_last_size = got_size;
                if (should_emit)
                {
                    uint64_t guest_rsp = req->guest_gregs[IGX_REG_RSP];
                    fprintf( stderr, "[P6-80SF CALLER] #%llu rsp=0x%llx rip=0x%llx type=0x%x prot=0x%x size=0x%llx\n",
                             (unsigned long long)p6_80sf_count,
                             (unsigned long long)guest_rsp,
                             (unsigned long long)req->rip,
                             (unsigned)(args[4] & 0xFFFFFFFFu),
                             (unsigned)(args[5] & 0xFFFFFFFFu),
                             (unsigned long long)got_size );
                    if (guest_rsp >= 0x10000ULL && guest_rsp < 0x800000000000ULL)
                    {
                        const volatile uint64_t *sp =
                            (const volatile uint64_t *)(uintptr_t)guest_rsp;
                        static int p6_82_depth = -1;
                        if (p6_82_depth == -1)
                        {
                            const char *e = getenv( "IGAMECX_P6_82_HEAP_DEEP_STACK" );
                            if (e && e[0] == '1' && e[1] == 0)
                            {
                                const char *n = getenv( "IGAMECX_P6_82_HEAP_DEEP_STACK_QWORDS" );
                                int v = n ? atoi(n) : 128;
                                if (v < 16) v = 16;
                                if (v > 256) v = 256;
                                p6_82_depth = v;
                            }
                            else
                                p6_82_depth = 16;
                        }
                        unsigned i;
                        for (i = 0; i < (unsigned)p6_82_depth; i++)
                        {
                            uint64_t qw = sp[i];
                            if ((qw >= 0x10000000ULL && qw < 0x200000000ULL) ||
                                (qw >= 0x6FFF00000000ULL && qw < 0x700000000000ULL))
                            {
                                fprintf( stderr, "[P6-80SF RA] #%llu +%u 0x%llx\n",
                                         (unsigned long long)p6_80sf_count, i,
                                         (unsigned long long)qw );
                            }
                        }
                    }
                }
            }
        }
    }

    if (sn == 0x33 || sn == 0x55 ) {
        static int log_opens_checked, log_opens_on;
        if (!log_opens_checked) {
            const char *e = getenv( "IGAMECX_LOG_FILE_OPENS" );
            log_opens_on = (e && *e == '1');
            log_opens_checked = 1;
        }
        if (log_opens_on) {
            uintptr_t oa = (uintptr_t)args[2];
            char ascii[256] = "<no-path>";
            if (oa >= 0x10000000ULL && oa < 0x800000000000ULL) {
                const volatile uintptr_t *p_name = (const volatile uintptr_t *)(oa + 0x10);
                uintptr_t us = (uintptr_t)*p_name;
                if (us >= 0x10000000ULL && us < 0x800000000000ULL) {
                    unsigned short len = *(const volatile unsigned short *)us;
                    const volatile uint16_t *buf = (const volatile uint16_t *)
                        (*(const volatile uintptr_t *)(us + 8));
                    unsigned int nchars = len / 2;
                    if (nchars > 200) nchars = 200;
                    for (unsigned int i = 0; i < nchars; ++i) {
                        uint16_t w = buf[i];
                        ascii[i] = (w < 0x80 && w >= 0x20) ? (char)w : '?';
                    }
                    ascii[nchars] = 0;
                }
            }
            unsigned long long out_h = 0;
            if (args[0] >= 0x10000000ULL && args[0] < 0x800000000000ULL)
                out_h = *(const volatile unsigned long long *)(uintptr_t)args[0];
            fprintf( stderr, "[iGameCX file-open] %s path=\"%s\" -> 0x%x handle=0x%llx\n",
                     sn == 0x33 ? "NtOpenFile" : "NtCreateFile",
                     ascii, (unsigned)status, out_h );
        }
    }
    if (sn == 0x8 || sn == 0x39) {
        static int pt = -1;
        if (pt < 0) { const char *e = getenv( "IGAMECX_P6_119_PIPE_TRACE" ); pt = (e && *e == '1'); }
        if (pt) {
            unsigned long long h = args[0];
            unsigned long long len = (sn == 0x8) ? args[6] : args[7];
            unsigned long long buf = (sn == 0x8) ? args[5] : args[6];
            if (len <= 512) {
                char hex[80] = ""; unsigned n = (len < 24) ? (unsigned)len : 24;
                if (buf >= 0x10000000ULL && buf < 0x800000000000ULL)
                    for (unsigned i = 0; i < n; ++i)
                        snprintf( hex + i*3, 4, "%02x ", ((const volatile unsigned char *)(uintptr_t)buf)[i] );
                fprintf( stderr, "[iGameCX P6-119 pipe] %s h=0x%llx len=%llu code=0x%llx -> 0x%x data=[%s]\n",
                         sn == 0x8 ? "NtWriteFile" : "NtFsControlFile", h, len,
                         sn == 0x39 ? args[5] : 0ULL, (unsigned)status, hex );
            }
        }
    }
    if (sn == 0x28 && ((NTSTATUS)status >= 0)
        && g_igx_fex_ctx && g_igx_fex_register_fn)
    {
        uintptr_t pBase = (uintptr_t)args[2];
        uintptr_t pSize = (uintptr_t)args[6];
        if (pBase >= 0x10000000ULL && pBase < 0x800000000000ULL
            && pSize >= 0x10000000ULL && pSize < 0x800000000000ULL)
        {
            uint64_t view_base = *(volatile uint64_t *)pBase;
            uint64_t view_size = *(volatile uint64_t *)pSize;
            if (view_base && view_size) {
                g_igx_fex_register_fn( g_igx_fex_ctx, view_base, view_size, 0 );
                fprintf( stderr, "[iGameCX FEX] fex_register MapView base=0x%llx size=0x%llx\n",
                         (unsigned long long)view_base, (unsigned long long)view_size );
            }
        }
    }
    if (sn == 0x19 && args[1] == 37 ) {
        fprintf( stderr, "[iGameCX FEX] NtQIP(ProcessImage) <- 0x%x info=0x%llx size=%llu retlen_ptr=0x%llx\n",
                 (unsigned)status,
                 (unsigned long long)args[2], (unsigned long long)args[3],
                 (unsigned long long)args[4] );
        if (!status && args[2] >= 0x10000000ULL && args[2] < 0x800000000000ULL) {
            const volatile uint64_t *p = (const volatile uint64_t *)(uintptr_t)args[2];
            fprintf( stderr,
                     "[iGameCX FEX]   SECTION_IMAGE_INFORMATION: TransferAddr=0x%llx ZeroBits/StackMax=0x%llx StackCommit=0x%llx SubsysType/Ver=0x%llx OSVer/Char=0x%llx Machine/Flags=0x%llx LoaderFlags/FileSize=0x%llx CheckSum=0x%llx\n",
                     (unsigned long long)p[0], (unsigned long long)p[1],
                     (unsigned long long)p[2], (unsigned long long)p[3],
                     (unsigned long long)p[4], (unsigned long long)p[5],
                     (unsigned long long)p[6], (unsigned long long)p[7] );
        }
    }
    return status;
}

extern int g_igx_syscall_fault_en;

static uint64_t igamecx_x64_syscall_hook( void *user, const igamecx_fex_syscall_req_t *req )
{
    struct thread_data *data = get_thread_data();
    uint64_t ret;

    extern void igx_susp_apply_pending( void *pend );
    union { volatile int valid; UINT64 align; char body[IGX_PEND_CTX_SIZE]; } pend;
    void *outer_pend = NULL;

    pend.valid = 0;
    if (data) { outer_pend = data->igx_pend; data->igx_pend = &pend; }
    if (__builtin_expect( data && data->igx_susp_pending, 0 ))
    {
        extern void igx_suspend_at_syscall(void);
        igx_suspend_at_syscall();
    }
    if (__builtin_expect( data && g_igx_syscall_fault_en, 1 ))
    {
        struct igx_hook_zone zone;
        struct igx_hook_zone *outer = data->igx_hook_zone;
        void *outer_jmp = data->jmp_buf;
        const int held = igx_held_n, valloc = g_igx_guest_valloc_active;
        int status;

        if (!(status = _setjmp( zone.jb )))
        {
            data->igx_hook_zone = &zone;
            ret = igamecx_x64_syscall_hook_impl( user, req );
            data->igx_hook_zone = outer;
        }
        else
        {
            static unsigned int seen;
            data->igx_hook_zone = outer;
            data->jmp_buf = outer_jmp;
            g_igx_guest_valloc_active = valloc;
            if (igx_release_held_sections_above( held ) == 0)
                pthread_sigmask( SIG_UNBLOCK, &server_block_set, NULL );
            ret = (uint32_t)status;
            if (seen < 16)
            {
                seen++;
                fprintf( stderr, "[iGameCX SYSCALL-FAULT] #%u sn=0x%llx guest rip=0x%llx: host fault pc=0x%llx addr=0x%llx ended the syscall with status 0x%08x\n",
                         seen, (unsigned long long)req->rax, (unsigned long long)req->rip,
                         (unsigned long long)*(volatile ULONG_PTR *)&zone.fault_pc,
                         (unsigned long long)*(volatile ULONG_PTR *)&zone.fault_addr, (unsigned)ret );
            }
        }
    }
    else ret = igamecx_x64_syscall_hook_impl( user, req );
    if (data) data->igx_pend = outer_pend;
    if (__builtin_expect( data->igx_quit_pending, 0 )) igx_quit_abort_here();
    if (__builtin_expect( pend.valid, 0 )) igx_susp_apply_pending( &pend );
    return ret;
}

void (*g_fex_dump_guest_state_fn)(const char *) = NULL;

void (*g_fex_p6_86_segv_dump_fn)(unsigned long long) = NULL;

void (*g_fex_p6_89_dump_state_at_fn)(unsigned long long, unsigned) = NULL;

NTSTATUS WINAPI NtCreateNamedPipeFile( HANDLE *handle, ULONG access,
                                       OBJECT_ATTRIBUTES *attr,
                                       IO_STATUS_BLOCK *io,
                                       ULONG sharing, ULONG dispo,
                                       ULONG options, ULONG pipe_type,
                                       ULONG read_mode, ULONG completion_mode,
                                       ULONG max_inst, ULONG inbound_quota,
                                       ULONG outbound_quota,
                                       LARGE_INTEGER *timeout );

static void igamecx_bootstrap_rpcss_pipes(void)
{
    static const WCHAR pipe_epmapper_np[] = {
        '\\','?','?','\\','p','i','p','e','\\',
        'e','p','m','a','p','p','e','r', 0 };
    static const WCHAR pipe_epmapper_lrpc[] = {
        '\\','?','?','\\','p','i','p','e','\\','l','r','p','c','\\',
        'e','p','m','a','p','p','e','r', 0 };
    static const WCHAR pipe_irot[] = {
        '\\','?','?','\\','p','i','p','e','\\','l','r','p','c','\\',
        'i','r','o','t', 0 };
    static const WCHAR pipe_irpcss[] = {
        '\\','?','?','\\','p','i','p','e','\\','l','r','p','c','\\',
        'i','r','p','c','s','s', 0 };
    struct { const WCHAR *name; const char *label; } pipes[] = {
        { pipe_epmapper_np,   "ncacn_np:\\pipe\\epmapper" },
        { pipe_epmapper_lrpc, "ncalrpc:epmapper" },
        { pipe_irot,          "ncalrpc:irot" },
        { pipe_irpcss,        "ncalrpc:irpcss" },
    };
    int i;

    for (i = 0; i < (int)(sizeof(pipes)/sizeof(pipes[0])); i++)
    {
        HANDLE pipe_handle = NULL;
        UNICODE_STRING us;
        OBJECT_ATTRIBUTES attr;
        IO_STATUS_BLOCK io = {{0}};
        LARGE_INTEGER timeout;
        NTSTATUS status;

        RtlInitUnicodeString( &us, pipes[i].name );
        memset( &attr, 0, sizeof(attr) );
        attr.Length = sizeof(attr);
        attr.ObjectName = &us;
        attr.Attributes = OBJ_CASE_INSENSITIVE;

        timeout.QuadPart = -500000LL;

        status = NtCreateNamedPipeFile(
            &pipe_handle,
            0xc0000000u | 0x100000u,
            &attr,
            &io,
            3,
            3,
            0x20,
            1,
            1,
            0,
            0xff,
            4096, 4096,
            &timeout );

        if (status)
            fprintf( stderr, "[iGameCX RPCSS] %s create -> 0x%08x\n",
                     pipes[i].label, (unsigned)status );
        else
            fprintf( stderr, "[iGameCX RPCSS] %s created (handle=%p)\n",
                     pipes[i].label, pipe_handle );

        (void)pipe_handle;
    }
}


void igamecx_register_host_display_driver(void)
{
    const char *want = getenv( "IGAMECX_HOST_DISPLAY_DRIVER" );
    if (want && *want && strcmp( want, "ios" ))
    {
        fprintf( stderr,
                 "[iGameCX FEX] IGAMECX_HOST_DISPLAY_DRIVER=%s: NOT pre-registering "
                 "wineios.drv; win32u's normal lazy load path decides the driver\n",
                 want );
        return;
    }

    {
    const char *wineios_paths[] = {
        "wineios.so",
        "@rpath/wineios.so",
        "wineios.dylib",
        "@rpath/wineios.dylib",
        NULL
    };
    void *wineios_h = NULL;
    const char *wineios_err = NULL;
    int i;

    for (i = 0; wineios_paths[i] && !wineios_h; ++i) {
        (void)dlerror();
        wineios_h = igx_dlopen( wineios_paths[i], RTLD_NOW | RTLD_LOCAL );
        if (!wineios_h) wineios_err = dlerror();
    }
    if (wineios_h) {
        const unixlib_entry_t *wineios_funcs;
        (void)dlerror();
        wineios_funcs = (const unixlib_entry_t *)dlsym( wineios_h, "__wine_unix_call_funcs" );
        if (wineios_funcs) {
            NTSTATUS st = wineios_funcs[0]( NULL );
            fprintf( stderr,
                     "[iGameCX FEX] P4-6 wineios.so init() -> 0x%x (user_driver registered)\n",
                     (unsigned int)st );
        } else {
            fprintf( stderr,
                     "[iGameCX FEX] P4-6 WARN: wineios.so loaded but no __wine_unix_call_funcs\n" );
        }
    } else {
        fprintf( stderr,
                 "[iGameCX FEX] P4-6 WARN: failed to dlopen wineios (.so/.dylib): %s\n",
                 wineios_err ? wineios_err : "?" );
    }
    }
}


void igamecx_dispatch_x64_main_via_fex( void *entry )
{
    static const char *paths[] = {
        "@rpath/libigamecx-fex.dylib",
        "@executable_path/Frameworks/libigamecx-fex.dylib",
        "@executable_path/libigamecx-fex.dylib",
        NULL,
    };
    void *h = NULL;
    int i;
    for (i = 0; paths[i]; ++i) {
        h = igx_dlopen( paths[i], RTLD_NOW | RTLD_GLOBAL );
        if (h) {
            fprintf( stderr, "[iGameCX FEX] dlopen OK via %s\n", paths[i] );
            break;
        }
    }
    if (!h) {
        ERR( "iGameCX: bridge dlopen failed: %s\n", dlerror() );
        return;
    }

    int  (*fex_init)(const igamecx_fex_init_cfg_t *, igamecx_fex_ctx_t **) =
        dlsym( h, "igamecx_fex_init" );
    void (*fex_shutdown)(igamecx_fex_ctx_t *) = dlsym( h, "igamecx_fex_shutdown" );
    int  (*fex_ct)(igamecx_fex_ctx_t *, uint64_t, uint64_t, igamecx_fex_thread_t **) =
        dlsym( h, "igamecx_fex_create_thread" );
    int  (*fex_run)(igamecx_fex_thread_t *) = dlsym( h, "igamecx_fex_run" );
    void (*fex_dt)(igamecx_fex_thread_t *) = dlsym( h, "igamecx_fex_destroy_thread" );
    void (*fex_set_hook)(igamecx_fex_ctx_t *, void *, igamecx_fex_syscall_hook_t) =
        dlsym( h, "igamecx_fex_set_syscall_hook" );
    void (*fex_register)(igamecx_fex_ctx_t *, uint64_t, uint64_t, int) =
        dlsym( h, "igamecx_fex_register_executable_range" );
    g_igx_fex_register_fn = fex_register;
    g_igx_fex_invalidate_fn =
        (void (*)(igamecx_fex_ctx_t *, uint64_t, uint64_t))dlsym( h, "igamecx_fex_invalidate_code_range" );
    g_igx_wilds_map_retire_fn =
        (void (*)(uint64_t, uint64_t))dlsym( h, "igamecx_fex_wilds_map_retire_image" );
    g_igx_host_stack_watch_add_fn =
        (void (*)(uint64_t, uint64_t))dlsym( h, "igamecx_host_stack_watch_add" );
    g_igx_host_stack_watch_remove_fn =
        (void (*)(uint64_t, uint64_t))dlsym( h, "igamecx_host_stack_watch_remove" );
    g_igx_host_stack_watch_contains_fn =
        (int (*)(unsigned long long))dlsym( h, "igamecx_host_stack_watch_contains" );
    g_igx_fex_smc_write_fault_fn = dlsym( h, "igamecx_fex_smc_handle_write_fault" );
    g_igx_fex_smc_unaligned_write_fn = dlsym( h, "igamecx_fex_smc_prepare_unaligned_write" );
    g_igx_fex_smc_leave_unit_fn = dlsym( h, "igamecx_fex_smc_leave_unit" );
    {
        void (*set_policy)( int (*)( UINT64, UINT64, UINT64 *, UINT32 * ) ) =
            dlsym( h, "igamecx_fex_set_unaligned_write_policy" );
        if (set_policy) set_policy( igamecx_unaligned_write_policy );
    }
    {
        extern uint64_t (*g_igx_fex_hle_probe_fault_fn)(uint64_t);
        void (*probe_hook)(int) = dlsym( h, "igamecx_fex_hle_probe_hook" );
        g_igx_fex_hle_probe_fault_fn = dlsym( h, "igamecx_fex_hle_probe_fault" );
        if (probe_hook && g_igx_fex_hle_probe_fault_fn) probe_hook( 1 );
    }
    g_igx_fex_mprotect_fn = dlsym( h, "igamecx_fex_mprotect" );
    g_igx_txm_register_range_fn =
        (int (*)(UINT64, UINT64))dlsym( h, "igamecx_fex_txm_register_range" );
    g_igx_fex_smc_set_fault_pc_fn = dlsym( h, "igamecx_fex_smc_set_fault_pc" );
    void (*fex_set_gpr)(igamecx_fex_thread_t *, int, uint64_t) =
        dlsym( h, "igamecx_fex_set_gpr" );
    void (*fex_set_seg)(igamecx_fex_thread_t *, int, uint64_t) =
        dlsym( h, "igamecx_fex_set_segment_base" );
    extern void (*g_fex_dump_guest_state_fn)(const char *);
    (void)dlerror();
    g_fex_dump_guest_state_fn =
        (void (*)(const char *))dlsym( h, "igamecx_fex_dump_current_guest_state" );
    extern void (*g_fex_p6_86_segv_dump_fn)(unsigned long long);
    g_fex_p6_86_segv_dump_fn =
        (void (*)(unsigned long long))dlsym( h, "igamecx_fex_p6_86_segv_dump" );
    extern void (*g_fex_p6_89_dump_state_at_fn)(unsigned long long, unsigned);
    g_fex_p6_89_dump_state_at_fn =
        (void (*)(unsigned long long, unsigned))dlsym( h, "igamecx_fex_p6_89_dump_state_at" );
    g_igx_fex_apply_ctx_fn =
        (void (*)(const void *))dlsym( h, "igamecx_fex_apply_amd64_context_to_current" );
    g_igx_xstate_offered_fn = (int (*)(void))dlsym( h, "igamecx_fex_xstate_avx_offered" );
    g_igx_get_ymm_high_fn = (int (*)(UINT64 *))dlsym( h, "igamecx_fex_get_ymm_high_current" );
    g_igx_set_ymm_high_fn = (int (*)(const UINT64 *))dlsym( h, "igamecx_fex_set_ymm_high_current" );
    g_igx_fex_capture_ctx_fn =
        (int (*)(void *))dlsym( h, "igamecx_fex_capture_amd64_context_from_current" );
    g_igx_fex_capture_host_ctx_fn =
        (int (*)(void *, uint64_t, uint64_t, const uint64_t *, const void *))
        dlsym( h, "igamecx_fex_capture_amd64_context_at_host" );
    g_igx_fex_try_defer_signal_fn =
        (int (*)(void))dlsym( h, "igamecx_fex_try_defer_async_signal" );
    g_igx_fex_check_intr_fault_fn =
        (int (*)(void *))dlsym( h, "igamecx_fex_check_interrupt_fault" );
    {
        void (*set_deferred_replay)( void (*)(void) ) =
            (void (*)( void (*)(void) ))dlsym( h, "igamecx_fex_set_deferred_replay_fn" );
        if (set_deferred_replay) set_deferred_replay( igamecx_replay_deferred_suspend );
        fprintf( stderr, "[iGameCX P6-148] deferred-suspend scope-exit replay %s\n",
                 set_deferred_replay ? "armed" : "unavailable (older bridge)" );
    }
    {
        extern int (*g_igx_fex_pc_in_exec_fn)(void *, uint64_t);
        extern void (*g_igx_fex_quit_arm_fn)(void *);
        void (*set_quit_abort)( void (*)(void) ) = (void (*)( void (*)(void) ))dlsym( h, "igamecx_fex_set_quit_abort_fn" );
        void (*set_quit_attach)( volatile int *(*)( void *, void ** ) ) = (void (*)( volatile int *(*)( void *, void ** ) ))dlsym( h, "igamecx_fex_set_quit_attach_fn" );
        g_igx_fex_pc_in_exec_fn = (int (*)(void *, uint64_t))dlsym( h, "igamecx_fex_pc_in_guest_exec" );
        g_igx_fex_quit_arm_fn = (void (*)(void *))dlsym( h, "igamecx_fex_quit_arm" );
        if (set_quit_abort) set_quit_abort( igx_quit_abort_here );
        if (set_quit_attach) set_quit_attach( igx_quit_attach );
        {
            extern void igx_suspend_coop_register( void *set_fns, void *defer_fn );
            igx_suspend_coop_register( dlsym( h, "igamecx_fex_set_suspend_fns" ), dlsym( h, "igamecx_fex_suspend_defer" ) );
            g_igx_fex_set_ctx_exact_fn = (int (*)( const void *, const UINT64 * ))dlsym( h, "igamecx_fex_set_amd64_context_exact" );
            if (g_igx_fex_set_ctx_exact_fn && !(getenv( "IGAMECX_SUSPEND_COOP" ) && getenv( "IGAMECX_SUSPEND_COOP" )[0] == '0'))
                g_igx_fex_set_ctx_sysexit_fn = (int (*)( const void *, const UINT64 *, int ))dlsym( h, "igamecx_fex_set_amd64_context_sysexit" );
        }
    }
    g_igx_fex_handle_unaligned_fn =
        (int (*)(uint64_t, uint64_t, uint64_t, uint64_t *, int *))dlsym( h, "igamecx_fex_handle_unaligned" );
    g_igx_fex_query_unaligned_write_fn =
        (int (*)(uint64_t, const uint64_t *, uint64_t *, uint64_t *))dlsym( h, "igamecx_fex_query_unaligned_write" );
    fprintf( stderr, "[iGameCX WR-17] unaligned LSE write preflight %s\n",
             g_igx_fex_query_unaligned_write_fn ? "available" : "unavailable (older bridge)" );
    g_igx_fex_handle_scatter_fault_fn =
        (int (*)(uint64_t, uint64_t, uint64_t, uint64_t *, void *, int *))dlsym( h, "igamecx_fex_handle_scatter_fault" );
    g_igx_fex_dispatch_jit_data_av_fn =
        (int (*)(uint64_t, uint64_t, uint64_t, int, uint64_t, uint64_t *, void *, uint64_t *))dlsym( h, "igamecx_fex_dispatch_jit_data_av" );
    {
        extern int igamecx_query_range_writable( UINT64 base, UINT64 size );
        void (*set_range_writable)( int (*)(UINT64, UINT64) ) =
            (void (*)( int (*)(UINT64, UINT64) ))dlsym( h, "igx_set_wine_range_writable" );
        void *av2 = dlsym( h, "igamecx_fex_dispatch_jit_data_av2" );
        if (set_range_writable && av2)
        {
            set_range_writable( igamecx_query_range_writable );
            g_igx_fex_dispatch_jit_data_av2_fn =
                (int (*)(uint64_t, uint64_t, uint64_t, int, uint64_t, uint64_t *, void *, uint64_t *, unsigned int))av2;
        }
        fprintf( stderr, "[iGameCX P6-148] JIT-DATA-AV v2 %s (av2=%p oracle-setter=%p)\n",
                 (set_range_writable && av2) ? "armed" : "unavailable — v1 fallback",
                 av2, (void *)set_range_writable );
    }
    g_igx_fex_dispatch_guest_fault32_fn =
        (int (*)(uint64_t, uint64_t, uint64_t, int, uint64_t, uint64_t *, void *, uint64_t *, unsigned int))
        dlsym( h, "igamecx_fex_dispatch_guest_fault32" );
    {
        extern void *igamecx_get_user_shared_data_base(void);
        void (*fex_set_usd)(uint64_t) =
            (void (*)(uint64_t))dlsym( h, "igamecx_fex_set_usd_redirect_base" );
        void *usd = igamecx_get_user_shared_data_base();
        if (fex_set_usd && usd)
        {
            fex_set_usd( (uint64_t)(uintptr_t)usd );
            fprintf( stderr, "[iGameCX FEX] USD redirect base = %p\n", usd );
        }
    }
    g_igx_fex_cb_active_fn =
        (int (*)(void))dlsym( h, "igamecx_fex_amd64_callback_active" );
    g_igx_fex_call_cb_fn =
        (unsigned int (*)(unsigned int, const void *, unsigned int,
                          void **, unsigned int *, uint64_t))dlsym( h, "igamecx_fex_amd64_call_user_callback" );
    g_igx_fex_finish_cb_fn =
        (void (*)(uint64_t, unsigned int, unsigned int))dlsym( h, "igamecx_fex_amd64_finish_user_callback" );
    void (*fex_set_exc_disp_va)(uint64_t) =
        (void (*)(uint64_t))dlsym( h, "igamecx_fex_set_amd64_exception_dispatcher_va" );
    fprintf( stderr,
             "[iGameCX FEX] P4-6 cb dispatchers: active=%p call=%p finish=%p\n",
             (void *)g_igx_fex_cb_active_fn,
             (void *)g_igx_fex_call_cb_fn,
             (void *)g_igx_fex_finish_cb_fn );
    fprintf( stderr,
             "[iGameCX FEX] G-FIX-3b set_amd64_exception_dispatcher_va=%p\n",
             (void *)fex_set_exc_disp_va );
    const char *_de = dlerror();
    fprintf( stderr, "[iGameCX FEX] dump_guest_state_fn=%p dlerror=%s\n",
             (void *)g_fex_dump_guest_state_fn, _de ? _de : "(none)" );
    void *probe_sym = dlsym( h, "igamecx_fex_set_gpr" );
    const char *_de2 = dlerror();
    fprintf( stderr, "[iGameCX FEX] set_gpr probe=%p dlerror=%s\n",
             probe_sym, _de2 ? _de2 : "(none)" );
    if (!fex_init || !fex_shutdown || !fex_ct || !fex_run || !fex_dt
        || !fex_set_hook || !fex_register || !fex_set_gpr || !fex_set_seg
        || !g_igx_fex_smc_unaligned_write_fn) {
        ERR( "iGameCX: bridge missing symbols (fex_set_gpr/segment_base added in task C)\n" );
        return;
    }

    igamecx_fex_init_cfg_t cfg = { IGAMECX_FEX_API_VERSION, 1, 0, 1 };
    igamecx_fex_ctx_t *ctx = NULL;
    int r = fex_init( &cfg, &ctx );
    g_igx_fex_ctx = ctx;
    g_igx_fex_create_thread_fn  = fex_ct;
    g_igx_fex_run_fn            = fex_run;
    g_igx_fex_destroy_thread_fn = fex_dt;
    g_igx_fex_thread_exiting_fn = (void (*)(void *))dlsym( h, "igamecx_fex_thread_exiting" );
    g_igx_fex_get_gpr_fn = (uint64_t (*)(igamecx_fex_thread_t *, int))dlsym( h, "igamecx_fex_get_gpr" );
    g_igx_fex_warm_thread_fn = (int (*)(void))dlsym( h, "igamecx_fex_warm_thread" );
    g_igx_fex_set_rip_fn = (void (*)( igamecx_fex_thread_t *, uint64_t ))dlsym( h, "igamecx_fex_set_rip" );
    g_igx_fex_get_final_state_fn = dlsym( h, "igamecx_fex_get_thread_final_state" );
    g_igx_fex_dispatch_av_fn = dlsym( h, "igamecx_fex_dispatch_guest_av" );
    g_igx_fex_set_gpr_fn        = fex_set_gpr;
    g_igx_fex_set_seg_fn        = fex_set_seg;
    g_igx_fex_get_hlt_exit_va_fn = (uint64_t (*)(igamecx_fex_ctx_t *))dlsym( h, "igamecx_fex_get_hlt_exit_va" );
    fprintf( stderr, "[iGameCX FEX] get_hlt_exit_va dlsym=%p dlerror=%s\n",
             (void *)g_igx_fex_get_hlt_exit_va_fn,
             dlerror() ? dlerror() : "(none)" );
    {
        extern int igamecx_softmmu_query_committed( UINT64 ea );
        void (*set_wine_query)( int (*)(UINT64) ) = dlsym( h, "igx_softmmu_set_wine_query" );
        if (set_wine_query) set_wine_query( igamecx_softmmu_query_committed );
        {
            extern UINT32 igamecx_query_code_fetch_authority( UINT64 guest_ea );
            void (*set_code_fetch_query)( UINT32 (*)(UINT64) ) =
                dlsym( h, "igx_code_fetch_set_wine_query" );
            if (set_code_fetch_query) set_code_fetch_query( igamecx_query_code_fetch_authority );
        }
        {
            extern int igamecx_query_code_writable( UINT64 guest_ea );
            extern int igamecx_take_code_guard( UINT64 guest_ea );
            void (*set_writable)( int (*)(UINT64) ) = dlsym( h, "igx_code_fetch_set_wine_writable_query" );
            void (*set_guard)( int (*)(UINT64) ) = dlsym( h, "igx_code_fetch_set_wine_guard" );
            if (set_writable) set_writable( igamecx_query_code_writable );
            if (set_guard) set_guard( igamecx_take_code_guard );
        }
        g_igx_softmmu_scatter_fn = dlsym( h, "igx_softmmu_scatter_relocate" );
        g_igx_softmmu_enabled_fn = (int (*)(void))dlsym( h, "igx_softmmu_enabled" );
        g_igx_guest_pin_fn =
            (void *(*)(uint64_t, size_t, int, struct igx_guest_pin *))dlsym( h, "igx_guest_pin" );
        g_igx_guest_unpin_fn =
            (int (*)(struct igx_guest_pin *))dlsym( h, "igx_guest_unpin" );
        g_igx_softmmu_is_scattered_fn =
            (int (*)(uint64_t))dlsym( h, "igx_softmmu_is_scattered" );
        g_igx_guest_memmove_fn =
            (int (*)(uint64_t, uint64_t, size_t))dlsym( h, "igx_guest_memmove" );
    }
    if (r != 0 || !ctx) { ERR( "iGameCX: fex_init failed r=%d\n", r ); return; }

#if defined(__APPLE__) && TARGET_OS_SIMULATOR
    if (peb && peb->ProcessParameters &&
        igx_role_classify_image( (const uint16_t *)peb->ProcessParameters->ImagePathName.Buffer,
            peb->ProcessParameters->ImagePathName.Length / sizeof(WCHAR) ) == IGX_ROLE_IMAGE_WILDS_DEMO)
    {
        unsigned int (*effective)(void) = dlsym( h, "igamecx_fex_effective_config_v1" );
        unsigned int flags = effective ? effective() : 0;
        FILE *stream = igx_role_census_private_stream();
        if (stream && (flags & ~7u) == 8u)
            fprintf( stream, "[igx-role-v1] phase=fex-effective host-pid=%u wine-pid=%u image=wilds-demo avx=%u tso=%u smc=%s\n",
                     (unsigned int)getpid(),
                     (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                     !!(flags & 1), !!(flags & 2), flags & 4 ? "full" : "mtrack" );
    }
#endif

    uint64_t image_base = (uint64_t)(uintptr_t)NtCurrentTeb()->Peb->ImageBaseAddress;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)(uintptr_t)image_base;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)((char *)dos + dos->e_lfanew);
    uint64_t image_size = nt->OptionalHeader.SizeOfImage;
    if (!image_size) image_size = 0x100000;
    fex_register( ctx, image_base, image_size, 0 );
    fprintf( stderr, "[iGameCX FEX] registered main exe exec range base=0x%llx size=0x%llx\n",
             (unsigned long long)image_base, (unsigned long long)image_size );

    if (pLdrSystemDllInitBlock && pLdrSystemDllInitBlock->ntdll_handle) {
        uint64_t ntdll_base = (uint64_t)(uintptr_t)pLdrSystemDllInitBlock->ntdll_handle;
        IMAGE_DOS_HEADER *ndos = (IMAGE_DOS_HEADER *)(uintptr_t)ntdll_base;
        IMAGE_NT_HEADERS64 *nnt = (IMAGE_NT_HEADERS64 *)((char *)ndos + ndos->e_lfanew);
        uint64_t ntdll_size = nnt->OptionalHeader.SizeOfImage;
        fex_register( ctx, ntdll_base, ntdll_size, 0 );
        fprintf( stderr, "[iGameCX FEX] registered x86_64 ntdll exec range base=0x%llx size=0x%llx\n",
                 (unsigned long long)ntdll_base, (unsigned long long)ntdll_size );

        g_igx_fex_guest_dispatcher_va = (uint64_t)pLdrSystemDllInitBlock->pKiUserCallbackDispatcher;
        fprintf( stderr, "[iGameCX FEX] P4-6 guest KiUserCallbackDispatcher VA = 0x%llx\n",
                 (unsigned long long)g_igx_fex_guest_dispatcher_va );

        if (fex_set_exc_disp_va) {
            uint64_t exc_va = (uint64_t)pLdrSystemDllInitBlock->pKiUserExceptionDispatcher;
            fex_set_exc_disp_va( exc_va );
            fprintf( stderr, "[iGameCX FEX] G-FIX-3b guest KiUserExceptionDispatcher VA = 0x%llx\n",
                     (unsigned long long)exc_va );
        }

        {
            extern ULONG_PTR igx_amd64_raise_thunk;
            void (*set_raise)(uint64_t, int (*)(UINT64, UINT64)) =
                (void *)dlsym( h, "igamecx_fex_set_amd64_exception_raise_v1" );
            if (!set_raise || !igx_amd64_raise_thunk)
            {
                ERR( "AMD64 exception continuation input missing\n" );
                _exit(1);
            }
            igx_exception_identity_range( (void *)igx_amd64_raise_thunk, 1 );
            set_raise( igx_amd64_raise_thunk, igx_exception_frame_writable );
        }

        {
            IMAGE_DATA_DIRECTORY *exp_dir = &nnt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
            if (exp_dir->VirtualAddress && exp_dir->Size) {
                IMAGE_EXPORT_DIRECTORY *exports = (IMAGE_EXPORT_DIRECTORY *)(uintptr_t)(ntdll_base + exp_dir->VirtualAddress);
                DWORD *names      = (DWORD *)(uintptr_t)(ntdll_base + exports->AddressOfNames);
                DWORD *funcs      = (DWORD *)(uintptr_t)(ntdll_base + exports->AddressOfFunctions);
                WORD  *ordinals   = (WORD  *)(uintptr_t)(ntdll_base + exports->AddressOfNameOrdinals);
                void **p_dispatcher = NULL;
                for (DWORD i = 0; i < exports->NumberOfNames; ++i) {
                    const char *name = (const char *)(uintptr_t)(ntdll_base + names[i]);
                    if (!strcmp(name, "__wine_unix_call_dispatcher")) {
                        p_dispatcher = (void **)(uintptr_t)(ntdll_base + funcs[ordinals[i]]);
                        break;
                    }
                }
                if (p_dispatcher) {
                    void *stub_page = mmap( NULL, 0x1000, PROT_READ | PROT_WRITE,
                                            MAP_PRIVATE | MAP_ANON, -1, 0 );
                    if (stub_page != MAP_FAILED) {
                        static const unsigned char stub_bytes[] = {
                            0x49, 0x89, 0xca,
                            0xb8, 0xfe, 0xff, 0x00, 0x00,
                            0x0f, 0x05,
                            0xc3
                        };
                        memcpy( stub_page, stub_bytes, sizeof(stub_bytes) );
                        mprotect( stub_page, 0x1000, PROT_READ );
                        fex_register( ctx, (uint64_t)(uintptr_t)stub_page, 0x1000, 0 );
                        *p_dispatcher = stub_page;
                        fprintf( stderr,
                                 "[iGameCX FEX] __wine_unix_call_dispatcher pointer at %p patched to syscall-trampoline at %p (sn=0xfffe)\n",
                                 (void *)p_dispatcher, stub_page );
                    } else {
                        ERR( "iGameCX: unix_call stub mmap failed errno=%d\n", errno );
                    }
                } else {
                    ERR( "iGameCX: __wine_unix_call_dispatcher export not found in x86_64 ntdll\n" );
                }
            }
        }
    } else {
        ERR( "iGameCX: pLdrSystemDllInitBlock->ntdll_handle is NULL; load_wow64_ntdll did not run?\n" );
        fex_shutdown( ctx ); dlclose( h ); return;
    }

    size_t stack_size;
    {
        static const size_t IGX_MAIN_STACK_MIN = 0x100000;
        static const size_t IGX_MAIN_STACK_MAX = 0x10000000;
        const char *e = getenv( "IGAMECX_GUEST_MAIN_STACK_MB" );
        size_t want = (size_t)main_image_info.MaximumStackSize;
        const char *src = "PE MaximumStackSize";
        if (e && *e) { want = (size_t)atol( e ) * 1024 * 1024; src = "env IGAMECX_GUEST_MAIN_STACK_MB"; }
        else if (!want) { want = (size_t)main_image_info.CommittedStackSize; src = "PE CommittedStackSize"; }
        if (want < IGX_MAIN_STACK_MIN) { want = IGX_MAIN_STACK_MIN; src = "floor"; }
        if (want > IGX_MAIN_STACK_MAX) { want = IGX_MAIN_STACK_MAX; src = "cap"; }
        stack_size = (want + 0xffff) & ~(size_t)0xffff;
        fprintf( stderr, "[iGameCX P6-198] guest main stack = 0x%zx (%.1f MiB) from %s "
                 "(PE reserve=0x%llx commit=0x%llx)\n", stack_size,
                 (double)stack_size / 1048576.0, src,
                 (unsigned long long)main_image_info.MaximumStackSize,
                 (unsigned long long)main_image_info.CommittedStackSize );
    }
    void *stack_mem = NULL;
    int stack_is_vm = getenv( "IGAMECX_STACKMEM_VMALLOC" ) != NULL;
    if (stack_is_vm)
    {
        SIZE_T vsize = stack_size;
        if (NtAllocateVirtualMemory( GetCurrentProcess(), &stack_mem, 0, &vsize,
                                     MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE ))
        {
            ERR( "iGameCX: guest stack NtAllocateVirtualMemory failed, falling back to mmap\n" );
            stack_mem = NULL;
            stack_is_vm = 0;
        }
    }
    if (!stack_is_vm)
        stack_mem = mmap( NULL, stack_size, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANON, -1, 0 );
    if (stack_mem == MAP_FAILED || !stack_mem) {
        ERR( "iGameCX: stack alloc failed\n" );
        fex_shutdown( ctx ); dlclose( h ); return;
    }
    uintptr_t stack_top = ((uintptr_t)stack_mem + stack_size) & ~(uintptr_t)15;
    AMD64_CONTEXT *guest_ctx = (AMD64_CONTEXT *)stack_top - 1;
    memset( guest_ctx, 0, sizeof(*guest_ctx) );
    guest_ctx->ContextFlags = CONTEXT_AMD64_FULL | CONTEXT_AMD64_SEGMENTS;
    guest_ctx->MxCsr   = 0x1f80;
    guest_ctx->SegCs   = 0x33;
    guest_ctx->SegDs   = 0x2b;
    guest_ctx->SegEs   = 0x2b;
    guest_ctx->SegFs   = 0x53;
    guest_ctx->SegGs   = 0x2b;
    guest_ctx->SegSs   = 0x2b;
    guest_ctx->EFlags  = 0x202;
    guest_ctx->Rcx     = (DWORD64)(uintptr_t)entry;
    guest_ctx->Rdx     = (DWORD64)(uintptr_t)peb;
    {
        uint64_t rtl_rsp = ((uintptr_t)guest_ctx & ~(uint64_t)0xf) - 8;
        *(uint64_t *)(uintptr_t)rtl_rsp = 0xDEADBEEFDEADBEEFULL;
        guest_ctx->Rsp = (DWORD64)rtl_rsp;
    }
    guest_ctx->Rip     = pLdrSystemDllInitBlock->pRtlUserThreadStart;

    if (!pLdrSystemDllInitBlock->pLdrInitializeThunk
        || !pLdrSystemDllInitBlock->pRtlUserThreadStart) {
        ERR( "iGameCX: pLdrSystemDllInitBlock missing entries (LdrInitializeThunk=%llx RtlUserThreadStart=%llx)\n",
             (unsigned long long)pLdrSystemDllInitBlock->pLdrInitializeThunk,
             (unsigned long long)pLdrSystemDllInitBlock->pRtlUserThreadStart );
        if (stack_is_vm) { SIZE_T fsz = 0; NtFreeVirtualMemory( GetCurrentProcess(), &stack_mem, &fsz, MEM_RELEASE ); }
        else munmap( stack_mem, stack_size );
        fex_shutdown( ctx ); dlclose( h ); return;
    }

    uint64_t guest_rsp = ((uintptr_t)guest_ctx & ~(uintptr_t)15) - 8;
    *(uint64_t *)guest_rsp = 0xDEADBEEFDEADBEEFULL;

    {
        int sync_enabled = !getenv( "IGAMECX_DISABLE_TEB_RSP_SYNC" );
        if (getenv( "IGAMECX_P6_91_TEB_RSP_SYNC" )) sync_enabled = 1;
        if (sync_enabled)
        {
        TEB *cur_teb = NtCurrentTeb();
        void *old_base  = cur_teb->Tib.StackBase;
        void *old_limit = cur_teb->Tib.StackLimit;
        void *old_dealloc = cur_teb->DeallocationStack;
        cur_teb->Tib.StackBase     = (void *)stack_top;
        cur_teb->Tib.StackLimit    = stack_mem;
        cur_teb->DeallocationStack = stack_mem;
        if (getenv( "IGAMECX_P6_91_TEB_RSP_SYNC_TRACE" ))
            fprintf( stderr,
                     "[iGameCX P6-91SC] TEB/RSP sync: rsp=0x%llx stack=[%p..0x%llx] "
                     "TEB.Stack base %p->%p limit %p->%p dealloc %p->%p\n",
                     (unsigned long long)guest_rsp, stack_mem, (unsigned long long)stack_top,
                     old_base, cur_teb->Tib.StackBase,
                     old_limit, cur_teb->Tib.StackLimit,
                     old_dealloc, cur_teb->DeallocationStack );
        }
    }

    fex_set_hook( ctx, NULL, igamecx_x64_syscall_hook );

    igamecx_register_host_display_driver();

    {
        const char *bootstrap = getenv( "IGAMECX_RPCSS_BOOTSTRAP" );
        const char *defer     = getenv( "IGAMECX_DEFER_RPCSS" );
        if (defer && *defer && *defer != '0') {
            fprintf( stderr, "[iGameCX RPCSS] IGAMECX_DEFER_RPCSS=%s — skipping pipe pre-creation; "
                             "rpcss.exe defer-spawn will own the pipes\n", defer );
        } else if (bootstrap && *bootstrap == '1') {
            fprintf( stderr, "[iGameCX RPCSS] IGAMECX_RPCSS_BOOTSTRAP=1 — creating pipes\n" );
            igamecx_bootstrap_rpcss_pipes();
        }
    }

    igamecx_fex_thread_t *th = NULL;
    r = fex_ct( ctx, pLdrSystemDllInitBlock->pLdrInitializeThunk, guest_rsp, &th );
    if (r != 0 || !th) {
        ERR( "iGameCX: fex_create_thread failed r=%d\n", r );
        if (!stack_is_vm) munmap( stack_mem, stack_size );
        fex_shutdown( ctx ); dlclose( h ); return;
    }
    fex_set_gpr( th, IGX_REG_RCX, (uint64_t)(uintptr_t)guest_ctx );
    fex_set_gpr( th, IGX_REG_RDX, 0 );
    fex_set_gpr( th, IGX_REG_R8,  0 );
    fex_set_gpr( th, IGX_REG_R9,  0 );

    fex_set_seg( th, 1 , (uint64_t)(uintptr_t)NtCurrentTeb() );

    fprintf( stderr,
             "[iGameCX FEX] -> fex_run LdrInitializeThunk=0x%llx ctx=%p main_entry=0x%llx peb=%p guest_rsp=0x%llx gs_base=%p\n",
             (unsigned long long)pLdrSystemDllInitBlock->pLdrInitializeThunk,
             guest_ctx, (unsigned long long)(uintptr_t)entry, peb,
             (unsigned long long)guest_rsp, NtCurrentTeb() );
    if (g_igx_fex_warm_thread_fn) g_igx_fex_warm_thread_fn();
    pthread_sigmask( SIG_UNBLOCK, &server_block_set, NULL );
    fex_run( th );
    fprintf( stderr, "[iGameCX FEX] <- fex_run returned\n" );
    if (g_igx_fex_get_final_state_fn) {
        uint64_t frip = 0, frsp = 0;
        if (g_igx_fex_get_final_state_fn( th, &frip, &frsp ))
        {
            fprintf( stderr, "[iGameCX P6-121] main guest thread final_rip=0x%llx final_rsp=0x%llx\n",
                     (unsigned long long)frip, (unsigned long long)frsp );
            if (frip)
            {
                unsigned char dump[64];
                vm_size_t got = 0;
                if (vm_read_overwrite( mach_task_self(), (vm_address_t)(frip - 16),
                                       sizeof(dump), (vm_address_t)dump, &got ) == 0 && got == sizeof(dump))
                {
                    char hex[3 * sizeof(dump) + 8]; int i, n = 0;
                    for (i = 0; i < (int)sizeof(dump); i++)
                    {
                        if (i == 16) hex[n++] = '|';
                        n += snprintf( hex + n, sizeof(hex) - n, "%02x", dump[i] );
                    }
                    hex[n] = 0;
                    fprintf( stderr, "[iGameCX P6-122] bytes@rip-16..+48: %s\n", hex );
                }
                else fprintf( stderr, "[iGameCX P6-122] bytes@rip unreadable\n" );
                {
                    MEMORY_BASIC_INFORMATION mbi;
                    SIZE_T retlen = 0;
                    if (!NtQueryVirtualMemory( GetCurrentProcess(), (void *)(uintptr_t)frip,
                                               MemoryBasicInformation, &mbi, sizeof(mbi), &retlen ))
                        fprintf( stderr, "[iGameCX P6-122] rip region: base=%p alloc=%p size=0x%llx state=0x%x protect=0x%x type=0x%x\n",
                                 mbi.BaseAddress, mbi.AllocationBase, (unsigned long long)mbi.RegionSize,
                                 (unsigned int)mbi.State, (unsigned int)mbi.Protect, (unsigned int)mbi.Type );
                    else fprintf( stderr, "[iGameCX P6-122] rip region: NtQueryVirtualMemory failed\n" );
                }
            }
        }
    }

    _exit( 1 );
}


int igamecx_fex_spawn_pe_thread( uint64_t entry_rip, uint64_t guest_rsp,
                                 uint64_t rcx_arg, uint64_t rdx_arg,
                                 void *teb_for_gs, unsigned int *exit_code )
{
    if (!g_igx_fex_ctx || !g_igx_fex_create_thread_fn || !g_igx_fex_run_fn
        || !g_igx_fex_destroy_thread_fn || !g_igx_fex_set_gpr_fn
        || !g_igx_fex_set_seg_fn) {
        fprintf( stderr, "[iGameCX FEX] spawn_pe_thread: bridge not initialised\n" );
        return -1;
    }

    if (g_igx_fex_warm_thread_fn) g_igx_fex_warm_thread_fn();
    pthread_sigmask( SIG_UNBLOCK, &server_block_set, NULL );

    uint64_t hlt_va = 0;
    if (g_igx_fex_get_hlt_exit_va_fn)
        hlt_va = g_igx_fex_get_hlt_exit_va_fn( g_igx_fex_ctx );
    if (!hlt_va) {
        fprintf( stderr, "[iGameCX FEX] spawn_pe_thread: HLT exit page unavailable\n" );
        return -3;
    }

    if (!pLdrSystemDllInitBlock || !pLdrSystemDllInitBlock->pLdrInitializeThunk) {
        fprintf( stderr,
                 "[iGameCX FEX] spawn_pe_thread: pLdrInitializeThunk unavailable "
                 "(pLdrSystemDllInitBlock=%p) — falling back to direct-entry route\n",
                 pLdrSystemDllInitBlock );
        uint64_t pushed_rsp = (guest_rsp & ~(uint64_t)0xf) - 8;
        *(uint64_t *)(uintptr_t)pushed_rsp = hlt_va;
        igamecx_fex_thread_t *th_fb = NULL;
        int r_fb = g_igx_fex_create_thread_fn( g_igx_fex_ctx, entry_rip, pushed_rsp, &th_fb );
        if (r_fb != 0 || !th_fb) return r_fb ? r_fb : -2;
        g_igx_fex_set_gpr_fn( th_fb, IGX_REG_RCX, rcx_arg );
        g_igx_fex_set_gpr_fn( th_fb, IGX_REG_RDX, rdx_arg );
        g_igx_fex_set_gpr_fn( th_fb, IGX_REG_R8,  0 );
        g_igx_fex_set_gpr_fn( th_fb, IGX_REG_R9,  0 );
        g_igx_fex_set_seg_fn( th_fb, 1 , (uint64_t)(uintptr_t)teb_for_gs );
        (void)g_igx_fex_run_fn( th_fb );
        g_igx_fex_destroy_thread_fn( th_fb );
        return 0;
    }

    uint64_t user_rsp_top = (guest_rsp & ~(uint64_t)0xf) - 8;
    *(uint64_t *)(uintptr_t)user_rsp_top = hlt_va;

    uint64_t ctx_addr = (user_rsp_top - 0x10000 - sizeof(AMD64_CONTEXT)) & ~(uint64_t)0xf;
    AMD64_CONTEXT *guest_ctx = (AMD64_CONTEXT *)(uintptr_t)ctx_addr;
    memset( guest_ctx, 0, sizeof(*guest_ctx) );
    guest_ctx->ContextFlags = CONTEXT_AMD64_FULL | CONTEXT_AMD64_SEGMENTS;
    guest_ctx->MxCsr  = 0x1f80;
    guest_ctx->SegCs  = 0x33;
    guest_ctx->SegDs  = 0x2b;
    guest_ctx->SegEs  = 0x2b;
    guest_ctx->SegFs  = 0x53;
    guest_ctx->SegGs  = 0x2b;
    guest_ctx->SegSs  = 0x2b;
    guest_ctx->EFlags = 0x202;
    guest_ctx->Rcx = rcx_arg;
    guest_ctx->Rdx = rdx_arg;
    guest_ctx->Rsp = user_rsp_top;
    guest_ctx->Rip = entry_rip;

    uint64_t thunk_rsp = (ctx_addr & ~(uint64_t)0xf) - 8;
    *(uint64_t *)(uintptr_t)thunk_rsp = 0xDEADBEEFDEADBEEFULL;

    igamecx_fex_thread_t *th = NULL;
    int r = g_igx_fex_create_thread_fn( g_igx_fex_ctx,
                                        (uint64_t)pLdrSystemDllInitBlock->pLdrInitializeThunk,
                                        thunk_rsp, &th );
    if (r != 0 || !th) {
        fprintf( stderr, "[iGameCX FEX] spawn_pe_thread: fex_create_thread (LdrInitThunk) r=%d\n", r );
        return r ? r : -2;
    }
    g_igx_fex_set_gpr_fn( th, IGX_REG_RCX, ctx_addr );
    g_igx_fex_set_gpr_fn( th, IGX_REG_RDX, 0 );
    g_igx_fex_set_gpr_fn( th, IGX_REG_R8,  0 );
    g_igx_fex_set_gpr_fn( th, IGX_REG_R9,  0 );
    g_igx_fex_set_seg_fn( th, 1 , (uint64_t)(uintptr_t)teb_for_gs );

    fprintf( stderr,
             "[iGameCX FEX] spawn_pe_thread -> fex_run LdrInitThunk=0x%llx user_entry=0x%llx "
             "user_rsp=0x%llx ctx=0x%llx thunk_rsp=0x%llx rcx_arg=0x%llx hlt_va=0x%llx gs_base=%p\n",
             (unsigned long long)pLdrSystemDllInitBlock->pLdrInitializeThunk,
             (unsigned long long)entry_rip, (unsigned long long)user_rsp_top,
             (unsigned long long)ctx_addr, (unsigned long long)thunk_rsp,
             (unsigned long long)rcx_arg, (unsigned long long)hlt_va, teb_for_gs );
    int rr = g_igx_fex_run_fn( th );
    fprintf( stderr, "[iGameCX FEX] spawn_pe_thread <- fex_run returned r=%d (worker returned)\n", rr );

    int igx_detached = 0;
    for (;;)
    {
    if (g_igx_fex_get_final_state_fn)
        {
            const char *av_env = getenv( "IGAMECX_PREMATURE_AV" );
            int av_enabled = !(av_env && av_env[0] == '0');
            int av_dispatches = 0;
            uint64_t frip = 0, frsp = 0;
    
            while (g_igx_fex_get_final_state_fn( th, &frip, &frsp ))
            {
                int healthy = (frip == hlt_va && frsp == user_rsp_top + 8);
                if (healthy) break;
                fprintf( stderr,
                    "[iGameCX PREMATURE-HLT] worker exited abnormally: final_rip=0x%llx (hlt_va=0x%llx) "
                    "final_rsp=0x%llx (want=0x%llx) user_entry=0x%llx -- guest FAULTED\n",
                    (unsigned long long)frip, (unsigned long long)hlt_va,
                    (unsigned long long)frsp, (unsigned long long)(user_rsp_top + 8),
                    (unsigned long long)entry_rip );
                if (!av_enabled || !g_igx_fex_dispatch_av_fn) break;
                if (++av_dispatches > 8)
                {
                    fprintf( stderr,
                        "[iGameCX PREMATURE-AV] dispatch limit hit (%d) — guest SEH not making progress, "
                        "terminating worker (old behavior)\n", av_dispatches - 1 );
                    break;
                }
                if (!g_igx_fex_dispatch_av_fn( th, frip )) break;
                rr = g_igx_fex_run_fn( th );
                fprintf( stderr,
                    "[iGameCX PREMATURE-AV] fex_run re-entered after AV dispatch #%d, returned r=%d\n",
                    av_dispatches, rr );
            }
        }

        {
            extern ULONG_PTR igx_amd64_exit_user_thread;
            static int detach_en = -1;
            uint64_t frip = 0, frsp = 0;
            if (detach_en < 0) { const char *e = getenv( "IGAMECX_THREAD_DETACH" ); detach_en = !(e && e[0] == '0'); }
            if (igx_detached || rr < 0 || !exit_code || !detach_en || !igx_amd64_exit_user_thread || !g_igx_fex_set_rip_fn
                || !g_igx_fex_get_gpr_fn || !g_igx_fex_get_final_state_fn
                || !g_igx_fex_get_final_state_fn( th, &frip, &frsp ) || frip != hlt_va || frsp != user_rsp_top + 8) break;
            igx_detached = 1;
            *exit_code = (unsigned int)g_igx_fex_get_gpr_fn( th, IGX_REG_RAX );
            *(uint64_t *)(uintptr_t)user_rsp_top = hlt_va;
            g_igx_fex_set_gpr_fn( th, IGX_REG_RSP, user_rsp_top );
            g_igx_fex_set_gpr_fn( th, IGX_REG_RCX, *exit_code );
            g_igx_fex_set_rip_fn( th, igx_amd64_exit_user_thread );
            rr = g_igx_fex_run_fn( th );
            fprintf( stderr, "[iGameCX FEX] spawn_pe_thread: RtlExitUserThread came back to the host (r=%d)\n", rr );
        }
    }

    if (rr < 0)
    {
        g_igx_fex_destroy_thread_fn( th );
        return rr;
    }
    if (!igx_detached && exit_code && g_igx_fex_get_gpr_fn && g_igx_fex_get_final_state_fn)
    {
        uint64_t frip = 0, frsp = 0;
        if (g_igx_fex_get_final_state_fn( th, &frip, &frsp ) && frip == hlt_va && frsp == user_rsp_top + 8)
            *exit_code = (unsigned int)g_igx_fex_get_gpr_fn( th, IGX_REG_RAX );
    }
    g_igx_fex_destroy_thread_fn( th );
    return 0;
}
#endif


/***********************************************************************
 *           server_init_thread
 *
 * Send an init thread request.
 */
void server_init_thread( struct thread_data *data )
{
    int reply_pipe;
    TEB64 *teb64 = get_teb64( data->teb );

#ifdef __APPLE__
    igx_slot_thread_enter();
#endif
    data->pthread_id = pthread_self();
    pthread_setspecific( thread_data_key, data );

    reply_pipe = init_thread_pipe( data );
    close( reply_pipe );

    SERVER_START_REQ( init_thread )
    {
        req->unix_tid  = get_unix_tid();
        req->teb       = wine_server_client_ptr( teb64 ? (void *)teb64 : (void *)data->teb );
        req->reply_fd  = reply_pipe;
        req->wait_fd   = data->wait_fd[1];
        if (data->teb) req->entry = wine_server_client_ptr( data->start );
        wine_server_call( req );
        data->suspend = reply->suspend;
    }
    SERVER_END_REQ;

    if (data->teb)
    {
        init_teb_data( data );
        igamecx_start_thread( data );
    }
    else if (data->start)
    {
        void (*entry)(void *) = data->start;
        entry( data->param );
        PsTerminateSystemThread( 1 );
    }
}

NTSTATUS WINAPI NtAllocateReserveObject( HANDLE *handle, const OBJECT_ATTRIBUTES *attr,
                                         MEMORY_RESERVE_OBJECT_TYPE type )
{
    struct object_attributes *objattr;
    unsigned int ret;
    data_size_t len;

    TRACE("(%p, %p, %d)\n", handle, attr, type);

    *handle = 0;
    if ((ret = wine_server_alloc_object_attributes( attr, &objattr, &len ))) return ret;

    SERVER_START_REQ( allocate_reserve_object )
    {
        req->type = type;
        wine_server_add_data( req, objattr, len );
        if (!(ret = wine_server_call( req )))
            *handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;

    free( objattr );
    return ret;
}


/******************************************************************************
 *           NtDuplicateObject
 */
NTSTATUS WINAPI NtDuplicateObject( HANDLE source_process, HANDLE source, HANDLE dest_process, HANDLE *dest,
                                   ACCESS_MASK access, ULONG attributes, ULONG options )
{
    sigset_t sigset;
    unsigned int ret;
    int fd = -1;

    if (dest) *dest = 0;

    if ((options & DUPLICATE_CLOSE_SOURCE) && source_process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        memset( &call, 0, sizeof(call) );

        call.dup_handle.type        = APC_DUP_HANDLE;
        call.dup_handle.src_handle  = wine_server_obj_handle( source );
        call.dup_handle.dst_process = wine_server_obj_handle( dest_process );
        call.dup_handle.access      = access;
        call.dup_handle.attributes  = attributes;
        call.dup_handle.options     = options;
        ret = server_queue_process_apc( source_process, &call, &result );
        if (ret != STATUS_SUCCESS) return ret;

        if (!result.dup_handle.status)
            *dest = wine_server_ptr_handle( result.dup_handle.handle );
        return result.dup_handle.status;
    }

    /* hold fd_cache_mutex to prevent the fd from being added again between the
     * call to remove_fd_from_cache and close_handle */
    server_enter_uninterrupted_section( &fd_cache_mutex, &sigset );

    /* always remove the cached fd; if the server request fails we'll just
     * retrieve it again */
    if (options & DUPLICATE_CLOSE_SOURCE)
    {
        fd = remove_fd_from_cache( source );
        close_inproc_sync( source );
    }

    SERVER_START_REQ( dup_handle )
    {
        req->src_process = wine_server_obj_handle( source_process );
        req->src_handle  = wine_server_obj_handle( source );
        req->dst_process = wine_server_obj_handle( dest_process );
        req->access      = access;
        req->attributes  = attributes;
        req->options     = options;
        if (!(ret = wine_server_call( req )))
        {
            if (dest) *dest = wine_server_ptr_handle( reply->handle );
        }
    }
    SERVER_END_REQ;

    server_leave_uninterrupted_section( &fd_cache_mutex, &sigset );

    if (fd != -1) close( fd );
    return ret;
}


/**************************************************************************
 *           NtCompareObjects   (NTDLL.@)
 */
NTSTATUS WINAPI NtCompareObjects( HANDLE first, HANDLE second )
{
    unsigned int status;

    SERVER_START_REQ( compare_objects )
    {
        req->first = wine_server_obj_handle( first );
        req->second = wine_server_obj_handle( second );
        status = wine_server_call( req );
    }
    SERVER_END_REQ;

    return status;
}


/**************************************************************************
 *           NtCompareTokens   (NTDLL.@)
 */
NTSTATUS WINAPI NtCompareTokens( HANDLE first, HANDLE second, BOOLEAN *equal )
{
    FIXME( "%p,%p,%p: stub\n", first, second, equal );
    return STATUS_NOT_IMPLEMENTED;
}


/**************************************************************************
 *           NtClose
 */
NTSTATUS WINAPI NtClose( HANDLE handle )
{
    sigset_t sigset;
    HANDLE port;
    unsigned int ret;
    int fd;

    if (HandleToLong( handle ) >= ~5 && HandleToLong( handle ) <= ~0)
        return STATUS_SUCCESS;

    /* hold fd_cache_mutex to prevent the fd from being added again between the
     * call to remove_fd_from_cache and close_handle */
    server_enter_uninterrupted_section( &fd_cache_mutex, &sigset );

    /* always remove the cached fd; if the server request fails we'll just
     * retrieve it again */
    fd = remove_fd_from_cache( handle );
    close_inproc_sync( handle );

    SERVER_START_REQ( close_handle )
    {
        req->handle = wine_server_obj_handle( handle );
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;

    server_leave_uninterrupted_section( &fd_cache_mutex, &sigset );

    if (fd != -1) close( fd );

    if (ret != STATUS_INVALID_HANDLE || !handle) return ret;
    if (!peb || !peb->BeingDebugged) return ret;
    if (!NtQueryInformationProcess( NtCurrentProcess(), ProcessDebugPort, &port, sizeof(port), NULL) && port)
    {
        struct thread_data *data = get_thread_data();
        if (!data->teb) return ret;
        data->teb->ExceptionCode = ret;
        call_raise_user_exception_dispatcher( data );
    }
    return ret;
}

#ifdef _WIN64

struct __server_request_info32
{
    union
    {
        union generic_request req;
        union generic_reply   reply;
    } u;
    unsigned int            data_count;
    ULONG                   reply_data;
    struct { ULONG ptr; data_size_t size; } data[__SERVER_MAX_DATA];
};

/**********************************************************************
 *		wow64_wine_server_call
 */
NTSTATUS wow64_wine_server_call( void *args )
{
    struct __server_request_info32 *req32 = args;
    unsigned int i;
    NTSTATUS status;
    struct __server_request_info req;

    if (igamecx_sc_trace_on()
        && req32->u.req.request_header.req == REQ_create_device)
        IGAMECX_SC_LOG( "[reqthunk-trace] wow64_wine_server_call (32-bit WoW thunk) "
                        "create_device req32=%p data_count=%u "
                        "off_data32=%zu data32[0].ptr=0x%x data32[0].size=%u\n",
                        (void *)req32, req32->data_count,
                        (size_t)offsetof(struct __server_request_info32, data),
                        (unsigned int)req32->data[0].ptr,
                        (unsigned int)req32->data[0].size );

    req.u.req = req32->u.req;
    req.data_count = req32->data_count;
    for (i = 0; i < req.data_count; i++)
    {
        req.data[i].ptr = ULongToPtr( req32->data[i].ptr );
        req.data[i].size = req32->data[i].size;
    }
    req.reply_data = ULongToPtr( req32->reply_data );
    status = wine_server_call( &req );
    req32->u.reply = req.u.reply;
    return status;
}

/***********************************************************************
 *		wow64_wine_server_fd_to_handle
 */
NTSTATUS wow64_wine_server_fd_to_handle( void *args )
{
    struct
    {
        int          fd;
        unsigned int access;
        unsigned int attributes;
        ULONG        handle;
    } const *params32 = args;

    ULONG *handle32 = ULongToPtr( params32->handle );
    HANDLE handle;
    NTSTATUS ret;

    ret = wine_server_fd_to_handle( params32->fd, params32->access, params32->attributes, &handle );
    *handle32 = HandleToULong( handle );
    return ret;
}

/**********************************************************************
 *           wow64_wine_server_handle_to_fd
 */
NTSTATUS wow64_wine_server_handle_to_fd( void *args )
{
    struct
    {
        ULONG        handle;
        unsigned int access;
        ULONG        unix_fd;
        ULONG        options;
    } const *params32 = args;

    return wine_server_handle_to_fd( ULongToHandle( params32->handle ), params32->access,
                                     ULongToPtr( params32->unix_fd ), ULongToPtr( params32->options ));
}

#endif /* _WIN64 */
