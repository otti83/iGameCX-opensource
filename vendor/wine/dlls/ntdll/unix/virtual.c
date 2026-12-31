/*
 * Win32 virtual memory functions
 *
 * Copyright 1997, 2002, 2020 Alexandre Julliard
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
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#ifdef __APPLE__
# include <dirent.h>
# include <limits.h>
# include <sys/param.h>
# include <sys/mount.h>
#endif
#ifdef HAVE_SYS_SYSINFO_H
# include <sys/sysinfo.h>
#endif
#ifdef HAVE_SYS_SYSCALL_H
# include <sys/syscall.h>
#endif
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
#include <dlfcn.h>
#ifdef HAVE_VALGRIND_VALGRIND_H
# include <valgrind/valgrind.h>
#endif
#if defined(__APPLE__)
#define host_page_size mac_host_page_size
# include <mach/mach_init.h>
# if !TARGET_OS_IPHONE
#  include <mach/mach_vm.h>
# endif
# include <mach/task.h>
# include <mach/thread_state.h>
# include <mach/vm_map.h>
# if TARGET_OS_IPHONE
#  include <libkern/OSCacheControl.h>
#  include <mach-o/loader.h>
#  include <mach-o/getsect.h>
# endif
#undef host_page_size
#endif

#if defined(HAVE_LINUX_USERFAULTFD_H) && defined(HAVE_LINUX_FS_H) && !defined(__ANDROID__)
# include <linux/userfaultfd.h>
# include <linux/fs.h>
#if defined(UFFD_FEATURE_WP_ASYNC) && defined(PM_SCAN_WP_MATCHING)
#define USE_UFFD_WRITEWATCH
#endif
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winnt.h"
#include "winternl.h"
#include "ddk/wdm.h"
#include "wine/list.h"
#include "igx_guest_accessor_shim.h"
#include "wine/rbtree.h"
#include "unix_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(virtual);
WINE_DECLARE_DEBUG_CHANNEL(module);
WINE_DECLARE_DEBUG_CHANNEL(mem_areas);

struct preload_info
{
    void  *addr;
    size_t size;
};

struct builtin_module
{
    struct list  entry;
    unsigned int refcount;
    void        *handle;
    void        *module;
    char        *unix_path;
    void        *unix_handle;
};

static struct list builtin_modules = LIST_INIT( builtin_modules );

struct file_view
{
    struct wine_rb_entry entry;  /* entry in global view tree */
    void         *base;          /* base address */
    size_t        size;          /* size in bytes */
    unsigned int  protect;       /* protection for all pages at allocation time and SEC_* flags */
    USHORT        image_machine;
};

/* per-page protection flags */
#define VPROT_READ       0x01
#define VPROT_WRITE      0x02
#define VPROT_EXEC       0x04
#define VPROT_WRITECOPY  0x08
#define VPROT_GUARD      0x10
#define VPROT_COMMITTED  0x20
#define VPROT_WRITEWATCH 0x40
/* per-mapping protection flags */
#define VPROT_ARM64EC          0x0100  /* view may contain ARM64EC code */
#define VPROT_SYSTEM           0x0200  /* system view (underlying mmap not under our control) */
#define VPROT_PLACEHOLDER      0x0400
#define VPROT_FREE_PLACEHOLDER 0x0800

/* Conversion from VPROT_* to Win32 flags */
static const BYTE VIRTUAL_Win32Flags[16] =
{
    PAGE_NOACCESS,              /* 0 */
    PAGE_READONLY,              /* READ */
    PAGE_READWRITE,             /* WRITE */
    PAGE_READWRITE,             /* READ | WRITE */
    PAGE_EXECUTE,               /* EXEC */
    PAGE_EXECUTE_READ,          /* READ | EXEC */
    PAGE_EXECUTE_READWRITE,     /* WRITE | EXEC */
    PAGE_EXECUTE_READWRITE,     /* READ | WRITE | EXEC */
    PAGE_WRITECOPY,             /* WRITECOPY */
    PAGE_WRITECOPY,             /* READ | WRITECOPY */
    PAGE_WRITECOPY,             /* WRITE | WRITECOPY */
    PAGE_WRITECOPY,             /* READ | WRITE | WRITECOPY */
    PAGE_EXECUTE_WRITECOPY,     /* EXEC | WRITECOPY */
    PAGE_EXECUTE_WRITECOPY,     /* READ | EXEC | WRITECOPY */
    PAGE_EXECUTE_WRITECOPY,     /* WRITE | EXEC | WRITECOPY */
    PAGE_EXECUTE_WRITECOPY      /* READ | WRITE | EXEC | WRITECOPY */
};

static struct wine_rb_tree views_tree;
static pthread_mutex_t virtual_mutex;
pthread_key_t thread_data_key = 0;

static const UINT page_shift = 12;
static const UINT_PTR page_mask = 0xfff;
static const UINT_PTR granularity_mask = 0xffff;

#ifdef __aarch64__
static UINT_PTR host_page_size;
static UINT_PTR host_page_mask;
#else
static const UINT_PTR host_page_size = 0x1000;
static const UINT_PTR host_page_mask = 0xfff;
#endif

/* Note: these are Windows limits, you cannot change them. */
static void *dos_space_start     = (void *)0x10000;         /* start of available DOS space (between 0 and 64K) */
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static void *address_space_start = (void *)0x100000000UL;
static int igamecx_stack_alloc_trace;
static char  *igamecx_image_band_base;
static size_t igamecx_image_band_size;
static int  (*igamecx_image_band_claim)( int slot );
static void (*igamecx_image_band_release)( int slot );
static BOOL igamecx_image_band_wanted;

static BOOL igamecx_in_image_band( void *base, size_t size )
{
    char *s = base;
    if (!igamecx_image_band_base) return FALSE;
    return s >= igamecx_image_band_base && size <= igamecx_image_band_size &&
           s - igamecx_image_band_base <= igamecx_image_band_size - size;
}

#else
static void *address_space_start = (void *)0x10000;
#endif
#ifdef _WIN64
static void *address_space_limit = (void *)0x7fffffff0000;  /* top of the total available address space */
static void *user_space_limit    = (void *)0x7fffffff0000;  /* top of the user address space */
static void *working_set_limit   = (void *)0x7fffffff0000;  /* top of the current working set */
#else
static void *address_space_limit = (void *)0xc0000000;
static void *user_space_limit    = (void *)0x7fff0000;
static void *working_set_limit   = (void *)0x7fff0000;
#endif

static void *host_addr_space_limit;  /* top of the host virtual address space */
static ULONG_PTR top_down_wow_offset;  /* offset for top-down randomization in wow64 */

static struct file_view *arm64ec_view;

ULONG_PTR user_space_wow_limit = 0;
struct _KUSER_SHARED_DATA *user_shared_data = (void *)0x7ffe0000;

/* TEB allocation blocks */
static void *teb_block;
static void **next_free_teb;
static int teb_block_pos;
static size_t teb_block_size;
static struct list teb_list = LIST_INIT( teb_list );

#define ROUND_ADDR(addr,mask) ((void *)((UINT_PTR)(addr) & ~(UINT_PTR)(mask)))
#define ROUND_SIZE(addr,size,mask) (((SIZE_T)(size) + ((UINT_PTR)(addr) & (mask)) + (mask)) & ~(UINT_PTR)(mask))

#define VIRTUAL_DEBUG_DUMP_VIEW(view) do { if (TRACE_ON(virtual)) dump_view(view); } while (0)

#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif

#undef MAP_FIXED_NOREPLACE
#ifndef MAP_FIXED_NOREPLACE
# ifdef linux
#  define MAP_FIXED_NOREPLACE 0x100000
# elif defined MAP_TRYFIXED
#  define MAP_FIXED_NOREPLACE MAP_TRYFIXED
# else
#  define MAP_FIXED_NOREPLACE 0
# endif
#endif

#ifdef _WIN64  /* on 64-bit the page protection bytes use a 2-level table */
static const size_t pages_vprot_shift = 20;
static const size_t pages_vprot_mask = (1 << 20) - 1;
static size_t pages_vprot_size;
static BYTE **pages_vprot;
#else  /* on 32-bit we use a simple array with one byte per page */
static BYTE *pages_vprot;
#endif

static int use_kernel_writewatch;
#ifdef USE_UFFD_WRITEWATCH
static int uffd_fd, pagemap_fd;
#endif

static struct file_view *view_block_start, *view_block_end, *next_free_view;
static const size_t view_block_size = 0x100000;
static BOOL force_exec_prot;  /* whether to force PROT_EXEC on all PROT_READ mmaps */
static BOOL write_exec_disallowed;  /* whether PROT_WRITE | PROT_EXEC is disallowed by the OS */
static BOOL enable_write_exceptions;  /* raise exception on writes to executable memory */
extern int (*g_igx_fex_smc_write_fault_fn)(UINT_PTR);
extern int (*g_igx_fex_smc_unaligned_write_fn)(UINT_PTR);
extern int (*g_igx_fex_smc_leave_unit_fn)(uint64_t, uint64_t, const uint64_t *, const void *, uint64_t *);
extern int (*g_igx_fex_mprotect_fn)(void *, size_t, int);
struct igamecx_fex_ctx_opaque;
extern void (*g_igx_fex_register_fn)(struct igamecx_fex_ctx_opaque *, uint64_t, uint64_t, int);
extern int (*g_igx_txm_register_range_fn)(UINT64, UINT64);
extern void igamecx_register_exec_range_if_ready( UINT_PTR base, UINT_PTR size, int writable );
extern void igamecx_invalidate_code_range_if_ready( UINT_PTR base, UINT_PTR size );
extern void igamecx_retire_executable_image_if_ready( UINT_PTR base, UINT_PTR size );
#define IGX_PROT_IS_EXEC(p) ((p) & (PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))
#define IGX_PROT_IS_EXEC_WRITE(p) ((p) & (PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))

extern int (*g_igx_softmmu_scatter_fn)( UINT64, UINT64, unsigned int );
static int igx_scatter_trace_on(void)
{
    static int t = -1;
    if (t < 0) { const char *e = getenv( "IGAMECX_SOFTMMU_SCATTER_TRACE" ); t = (e && e[0] && e[0] != '0') ? 1 : 0; }
    return t;
}
#define IGX_SCT_LOG(...) do { if (igx_scatter_trace_on()) { fprintf( stderr, __VA_ARGS__ ); fflush( stderr ); } } while (0)

static void igamecx_softmmu_scatter_bulk( UINT64 base, UINT64 size, unsigned int type, int req_base_null )
{
    static int en = -1;
    static UINT64 min_size;
    if (en < 0)
    {
        const char *e = getenv( "IGAMECX_SOFTMMU_SCATTER_BULK" );
        const char *m = getenv( "IGAMECX_SOFTMMU_SCATTER_MIN" );
        en = (e && e[0] && e[0] != '0') ? 1 : 0;
        min_size = m ? strtoull( m, NULL, 0 ) : 0x100000;
        if (en) fprintf( stderr, "[iGameCX C-scatter BULK] tiering enabled, min=0x%llx\n",
                         (unsigned long long)min_size );
    }
    IGX_SCT_LOG( "[C-scatter TRACE] bulk entry base=0x%llx size=0x%llx type=0x%x req_base_null=%d en=%d\n",
                 (unsigned long long)base, (unsigned long long)size, type, req_base_null, en );
    if (!en || !base || !g_igx_softmmu_scatter_fn) { IGX_SCT_LOG( "[C-scatter TRACE] skip: en/base/fn null\n" ); return; }
    if (!req_base_null) { IGX_SCT_LOG( "[C-scatter TRACE] skip: req_base not null\n" ); return; }
    if (!(type & MEM_COMMIT)) { IGX_SCT_LOG( "[C-scatter TRACE] skip: not MEM_COMMIT\n" ); return; }
    if (size < min_size) { IGX_SCT_LOG( "[C-scatter TRACE] skip: size<min\n" ); return; }
    {
        extern int igamecx_in_guest_valloc(void);
        if (!igamecx_in_guest_valloc()) { IGX_SCT_LOG( "[C-scatter TRACE] skip: not in guest valloc\n" ); return; }
    }
    if (igx_hybrid_enabled() && !igx_hybrid_in_window( base ))
    {
        fprintf( stderr, "[iGameCX C-scatter BULK] SKIP non-window base=0x%llx under HYBRID — stays identity\n",
                 (unsigned long long)base );
        return;
    }
    {
        int r;
        IGX_SCT_LOG( "[C-scatter TRACE] BULK CALL bridge scatter_fn base=0x%llx size=0x%llx ...\n",
                     (unsigned long long)base, (unsigned long long)size );
        r = g_igx_softmmu_scatter_fn( base, size, 0 );
        IGX_SCT_LOG( "[C-scatter TRACE] BULK RET  bridge scatter_fn base=0x%llx r=%d\n",
                     (unsigned long long)base, r );
        fprintf( stderr, "[iGameCX C-scatter BULK] relocate base=0x%llx size=0x%llx r=%d\n",
                 (unsigned long long)base, (unsigned long long)size, r );
    }
}

static int igamecx_hybrid_window_candidate( PVOID req_base, ULONG_PTR zero_bits,
                                            SIZE_T size, ULONG type, ULONG protect )
{
    static int bulk_en = -1, s2_en;
    static UINT64 min_size;
    if (!igx_hybrid_enabled()) return 0;
    if (req_base || zero_bits) return 0;
    if (!(type & MEM_COMMIT)) return 0;
    if (IGX_PROT_IS_EXEC( protect )) return 0;
    if (bulk_en < 0)
    {
        const char *e = getenv( "IGAMECX_SOFTMMU_SCATTER_BULK" );
        const char *m = getenv( "IGAMECX_SOFTMMU_SCATTER_MIN" );
        const char *s = getenv( "IGAMECX_SOFTMMU_SCATTER" );
        min_size = m ? strtoull( m, NULL, 0 ) : 0x100000;
        s2_en = (s && s[0] && s[0] != '0') ? 1 : 0;
        bulk_en = (e && e[0] && e[0] != '0') ? 1 : 0;
    }
    if (!((bulk_en && (UINT64)size >= min_size) || (s2_en && size == 0x14000))) return 0;
    {
        extern int igamecx_in_guest_valloc(void);
        if (!igamecx_in_guest_valloc()) return 0;
    }
    return 1;
}

static UINT_PTR *mem_areas;
static const UINT_PTR initial_mem_areas[] = { 0, ~(UINT_PTR)0 };
static unsigned int mem_areas_size = 0x1000 << sizeof(void*);
static unsigned int mem_areas_count = ARRAY_SIZE(initial_mem_areas);

enum area_state
{
    AREA_FREE,      /* free (but may have been allocated by host) */
    AREA_RESERVED,  /* reserved, available for allocations */
    AREA_BLOCKED,   /* reserved, but blocked for allocations */
    AREA_ALLOCATED, /* reserved and allocated to a view */
};

/* reserved area allocation ranges */
struct alloc_range
{
    void *start;
    void *end;
};

#ifdef _WIN64
static struct alloc_range low_range  = { (void *)0x10000, (void *)0x200000000 };
static struct alloc_range high_range = { (void *)0x7ff600000000, (void *)0x7ff600000000 };
#else
static struct alloc_range low_range  = { (void *)0x10000, (void *)0x40000000 };
static struct alloc_range high_range = { (void *)0x7f000000, (void *)0x7fff0000 };
#endif


static inline BOOL is_beyond_limit( const void *addr, size_t size, const void *limit )
{
    return (addr >= limit || (const char *)addr + size > (const char *)limit);
}

static inline BOOL is_vprot_exec_write( BYTE vprot )
{
    return (vprot & VPROT_EXEC) && (vprot & (VPROT_WRITE | VPROT_WRITECOPY));
}

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static int igamecx_p6_65_upgrade_prot( int prot, const char *site, void *start, size_t size )
{
    static int g_init = 0, g_en = 0, g_tr = 0;
    if (!g_init)
    {
        const char *e1 = getenv( "IGAMECX_P6_65_RESERVE_RW_ON_DARWIN" );
        const char *e2 = getenv( "IGAMECX_P6_65_RESERVE_RW_TRACE" );
        g_en = (e1 && *e1 && *e1 != '0') ? 1 : 0;
        g_tr = (e2 && *e2 && *e2 != '0') ? 1 : 0;
        g_init = 1;
        if (g_en) fprintf( stderr, "[iGameCX P6-65] Darwin reserve-RW upgrade enabled\n" );
    }
    if (g_en && prot == PROT_NONE)
    {
        if (g_tr)
            fprintf( stderr,
                     "[iGameCX P6-65 RESERVE-RW] %s base=%p size=0x%zx orig=PROT_NONE -> PROT_RW\n",
                     site, start, size );
        return PROT_READ | PROT_WRITE;
    }
    return prot;
}

static int igamecx_p6_66_mprotect_trace_enabled( void )
{
    static int s_en = -1;
    if (s_en < 0)
    {
        const char *e = getenv( "IGAMECX_P6_66_MPROTECT_TRACE" );
        s_en = (e && *e && *e != '0') ? 1 : 0;
    }
    return s_en;
}
static void igamecx_p6_66_mprotect_trace( const char *site, const void *base, size_t size,
                                          int unix_prot, const char *extra )
{
    static int g_init = 0, g_en = 0, g_low_only = 1;
    uintptr_t s, e;
    char prot_str[5];

    if (!g_init)
    {
        const char *e1 = getenv( "IGAMECX_P6_66_MPROTECT_TRACE" );
        const char *e2 = getenv( "IGAMECX_P6_66_MPROTECT_TRACE_LOW_GUEST_ONLY" );
        g_en = (e1 && *e1 && *e1 != '0') ? 1 : 0;
        if (e2) g_low_only = (*e2 && *e2 != '0') ? 1 : 0;
        g_init = 1;
        if (g_en)
            fprintf( stderr, "[iGameCX P6-66] mprotect-reapply trace enabled (low_guest_only=%d)\n",
                     g_low_only );
    }
    if (!g_en) return;

    s = (uintptr_t)base;
    e = s + size;
    if (g_low_only)
    {
        if (e <= 0x100000000ULL || s >= 0x200000000ULL) return;
    }

    prot_str[0] = (unix_prot & PROT_READ)  ? 'r' : '-';
    prot_str[1] = (unix_prot & PROT_WRITE) ? 'w' : '-';
    prot_str[2] = (unix_prot & PROT_EXEC)  ? 'x' : '-';
    prot_str[3] = (unix_prot == PROT_NONE) ? '0' : ' ';
    prot_str[4] = 0;

    fprintf( stderr,
             "[iGameCX P6-66 MP] site=%s base=0x%lx end=0x%lx size=0x%lx prot=%s extra=%s tid=%lx\n",
             site, (unsigned long)s, (unsigned long)e, (unsigned long)size,
             prot_str, extra ? extra : "-",
             (unsigned long)(uintptr_t)pthread_self() );
}
#endif
static inline BOOL needs_force_exec( const void *addr )
{
    return force_exec_prot;
}

/* check if a write or exec fault can be caused by write+exec being disallowed */
static inline BOOL is_write_exec_fault( const void *addr, BYTE vprot )
{
    if (!write_exec_disallowed) return FALSE;
    if (!(vprot & (VPROT_WRITE | VPROT_WRITECOPY))) return FALSE;  /* not writable */
    if (vprot & VPROT_EXEC) return TRUE;  /* explicit exec */
    return needs_force_exec( addr ) && (vprot & VPROT_READ); /* forced exec */
}

/* mmap() anonymous memory at a fixed address */
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
#include <mach/mach.h>
static int igx_probe_live_stack_overlap_vc( const char *site, const void *base, size_t size )
{
    static int en = -1;
    thread_act_array_t threads = NULL;
    mach_msg_type_number_t count = 0, i;
    const char *tlo = (const char *)base, *thi;
    int hit = 0;
    if (en < 0) en = getenv( "IGAMECX_STACK_PROBE" ) ? 1 : 0;
    if (!en || !size) return 0;
    thi = tlo + size;
    if (task_threads( mach_task_self(), &threads, &count )) return 0;
    for (i = 0; i < count; i++)
    {
        pthread_t pt = pthread_from_mach_thread_np( threads[i] );
        if (pt)
        {
            void *top = pthread_get_stackaddr_np( pt );
            size_t ssz = pthread_get_stacksize_np( pt );
            if (top && ssz)
            {
                const char *slo = (const char *)top - ssz, *shi = (const char *)top;
                if (tlo < shi && thi > slo)
                {
                    char buf[256];
                    int n = snprintf( buf, sizeof(buf),
                        "[iGameCX LIVE-STACK-OVERLAP] %s target=[%p..%p) OVERLAPS live thread stack=[%p..%p) mach_tid=0x%x caller_sp=%p\n",
                        site, base, (const void *)thi, (const void *)slo, (const void *)shi,
                        (unsigned)threads[i], (void *)&threads );
                    (void)!write( 2, buf, n );
                    hit++;
                }
            }
        }
        mach_port_deallocate( mach_task_self(), threads[i] );
    }
    vm_deallocate( mach_task_self(), (vm_address_t)threads, count * sizeof(*threads) );
    return hit;
}
#endif

void *anon_mmap_fixed( void *start, size_t size, int prot, int flags )
{
    assert( !((UINT_PTR)start & host_page_mask) );
    assert( !(size & host_page_mask) );

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    prot = igamecx_p6_65_upgrade_prot( prot, "anon_mmap_fixed", start, size );
#endif
    return mmap( start, size, prot, MAP_PRIVATE | MAP_ANON | MAP_FIXED | flags, -1, 0 );
}

/* allocate anonymous mmap() memory at any address */
void *anon_mmap_alloc( size_t size, int prot )
{
    assert( !(size & host_page_mask) );

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    prot = igamecx_p6_65_upgrade_prot( prot, "anon_mmap_alloc", NULL, size );
#endif
    return mmap( NULL, size, prot, MAP_PRIVATE | MAP_ANON, -1, 0 );
}

static inline UINT_PTR make_mem_area( void *base, enum area_state state )
{
    return (UINT_PTR)base | state;
}

static inline void *mem_area_base( unsigned int pos )
{
    return (void *)(mem_areas[pos] & ~(UINT_PTR)0xff);
}

static inline void *mem_area_end( unsigned int pos )
{
    return mem_area_base( pos + 1 );
}

static inline enum area_state mem_area_state( unsigned int pos )
{
    return mem_areas[pos] & 0xff;
}

/* find the mem area containing the address */
static unsigned int find_mem_area( void *addr )
{
    int min = 0, max = mem_areas_count - 1;
    while (min <= max)
    {
        int pos = (min + max) / 2;
        if (mem_area_base( pos ) > addr) max = pos - 1;
        else if (mem_area_base( pos ) < addr) min = pos + 1;
        else return pos;
    }
    return max;
}

/* helper for set_mem_area_state */
static void move_mem_areas( unsigned int dst, unsigned int src )
{
    int diff = dst - src;

    assert( mem_areas_count + diff <= mem_areas_size );
    if (!diff) return;
    memmove( &mem_areas[dst], &mem_areas[src], (mem_areas_count - src) * sizeof(mem_areas[0]) );
    mem_areas_count += diff;
}

/* set the mem area state for the specified address range */
static void set_mem_area_state( void *addr, SIZE_T size, enum area_state state )
{
    void *end = (char *)addr + size;
    unsigned int start_pos, end_pos;

    assert( !((UINT_PTR)addr & granularity_mask) );
    assert( !(size & granularity_mask) );
    if (!end) end = (void *)~granularity_mask;  /* avoid wrap-around */

    start_pos = end_pos = find_mem_area( addr );
    while (end >= mem_area_base( end_pos + 1 )) end_pos++;

    if (mem_area_state( start_pos ) == state)
    {
        if (start_pos == end_pos) return;  /* nothing to do */
        addr = mem_area_base( start_pos );
    }
    else if (start_pos && mem_area_state( start_pos - 1 ) == state)
    {
        if (addr == mem_area_base( start_pos )) addr = mem_area_base( --start_pos );  /* merge with prev */
    }
    if (mem_area_state( end_pos ) == state) end = mem_area_base( ++end_pos );  /* merge with next */
    if (addr == mem_area_base( start_pos )) start_pos--;  /* reuse prev */

    move_mem_areas( start_pos + 2, end_pos );
    mem_areas[start_pos + 1] = make_mem_area( addr, state );
    mem_areas[start_pos + 2] = make_mem_area( end, mem_area_state( start_pos + 2 ) );
}

static void dump_mem_areas(void)
{
    static const char *states[] = { "free", "reserved", "blocked", "allocated" };

    TRACE_(mem_areas)( "%u memory areas:\n", mem_areas_count );
    for (UINT i = 0; i < mem_areas_count - 1; i++)
        TRACE_(mem_areas)( "    %p-%p: %s\n",
                           mem_area_base( i ), mem_area_base( i + 1 ), states[mem_area_state(i)] );
}

#ifdef USE_UFFD_WRITEWATCH
static void kernel_writewatch_init(void)
{
    struct uffdio_api uffdio_api;

    uffd_fd = syscall( __NR_userfaultfd, O_CLOEXEC | O_NONBLOCK | UFFD_USER_MODE_ONLY );
    if (uffd_fd == -1) return;

    uffdio_api.api = UFFD_API;
    uffdio_api.features = UFFD_FEATURE_WP_ASYNC | UFFD_FEATURE_WP_UNPOPULATED;
    if (ioctl( uffd_fd, UFFDIO_API, &uffdio_api ) || uffdio_api.api != UFFD_API)
    {
        close( uffd_fd );
        return;
    }
    pagemap_fd = open( "/proc/self/pagemap", O_CLOEXEC | O_RDONLY );
    if (pagemap_fd == -1)
    {
        ERR( "Error opening /proc/self/pagemap.\n" );
        close( uffd_fd );
        return;
    }
    use_kernel_writewatch = 1;
    TRACE( "Using kernel write watches.\n" );
}

static void kernel_writewatch_reset( void *start, SIZE_T len )
{
    struct pm_scan_arg arg = { 0 };

    len = ROUND_SIZE( start, len, host_page_mask );
    start = (char *)ROUND_ADDR( start, host_page_mask );

    arg.size = sizeof(arg);
    arg.start = (UINT_PTR)start;
    arg.end = arg.start + len;
    arg.flags = PM_SCAN_WP_MATCHING;
    arg.category_mask = PAGE_IS_WRITTEN;
    arg.return_mask = PAGE_IS_WRITTEN;
    if (ioctl( pagemap_fd, PAGEMAP_SCAN, &arg ) < 0)
        ERR( "ioctl(PAGEMAP_SCAN) failed, err %s.\n", strerror(errno) );
}

static void kernel_writewatch_register_range( struct file_view *view, void *base, size_t size )
{
    struct uffdio_register uffdio_register;
    struct uffdio_writeprotect wp;

    if (!(view->protect & VPROT_WRITEWATCH) || !use_kernel_writewatch) return;

    size = ROUND_SIZE( base, size, host_page_mask );
    base = (char *)ROUND_ADDR( base, host_page_mask );

    /* Transparent huge pages will result in larger areas reported as dirty. */
    madvise( base, size, MADV_NOHUGEPAGE );

    uffdio_register.range.start = (UINT_PTR)base;
    uffdio_register.range.len = size;
    uffdio_register.mode = UFFDIO_REGISTER_MODE_WP;
    if (ioctl( uffd_fd, UFFDIO_REGISTER, &uffdio_register ) == -1)
    {
        ERR( "ioctl( UFFDIO_REGISTER ) failed, %s.\n", strerror(errno) );
        return;
    }

    if (!(uffdio_register.ioctls & UFFDIO_WRITEPROTECT))
    {
        ERR( "uffdio_register.ioctls %s.\n", wine_dbgstr_longlong(uffdio_register.ioctls) );
        return;
    }
    wp.range.start = (UINT_PTR)base;
    wp.range.len = size;
    wp.mode = UFFDIO_WRITEPROTECT_MODE_WP;

    if (ioctl( uffd_fd, UFFDIO_WRITEPROTECT, &wp ) == -1)
        ERR( "ioctl( UFFDIO_WRITEPROTECT ) failed, %s.\n", strerror(errno) );
}

static void kernel_get_write_watches( void *base, SIZE_T size, void **buffer, ULONG_PTR *count, BOOL reset )
{
    struct pm_scan_arg arg = { 0 };
    struct page_region rgns[256];
    SIZE_T buffer_len = *count;
    char *addr, *next_addr;
    int rgn_count, i;
    size_t end, granularity = host_page_size / page_size;

    assert( !(size & page_mask) );

    end = (size_t)((char *)base + size);
    size = ROUND_SIZE( base, size, host_page_mask );
    addr = (char *)ROUND_ADDR( base, host_page_mask );

    arg.size = sizeof(arg);
    arg.vec = (ULONG_PTR)rgns;
    arg.vec_len = ARRAY_SIZE(rgns);
    if (reset) arg.flags |= PM_SCAN_WP_MATCHING;
    arg.category_mask = PAGE_IS_WRITTEN;
    arg.return_mask = PAGE_IS_WRITTEN;

    *count = 0;
    while (1)
    {
        arg.start = (UINT_PTR)addr;
        arg.end = arg.start + size;
        arg.max_pages = (buffer_len + granularity - 1) / granularity;

        if ((rgn_count = ioctl( pagemap_fd, PAGEMAP_SCAN, &arg )) < 0)
        {
            ERR( "ioctl( PAGEMAP_SCAN ) failed, error %s.\n", strerror(errno) );
            return;
        }
        if (!rgn_count) break;

        assert( rgn_count <= ARRAY_SIZE(rgns) );
        for (i = 0; i < rgn_count; ++i)
        {
            size_t c_addr = max( rgns[i].start, (size_t)base );

            rgns[i].end = min( rgns[i].end, end );
            assert( rgns[i].categories == PAGE_IS_WRITTEN );
            while (buffer_len && c_addr < rgns[i].end)
            {
                buffer[(*count)++] = (void *)c_addr;
                --buffer_len;
                c_addr += page_size;
            }
            if (!buffer_len) break;
        }
        if (!buffer_len || rgn_count < arg.vec_len) break;
        next_addr = (char *)(ULONG_PTR)arg.walk_end;
        assert( size >= next_addr - addr );
        if (!(size -= next_addr - addr)) break;
        addr = next_addr;
    }
}
#else
static void kernel_writewatch_init(void)
{
}

static void kernel_writewatch_reset( void *start, SIZE_T len )
{
}

static void kernel_writewatch_register_range( struct file_view *view, void *base, size_t size )
{
}

static void kernel_get_write_watches( void *base, SIZE_T size, void **buffer, ULONG_PTR *count, BOOL reset )
{
    assert( 0 );
}
#endif

static void mem_area_add_view( struct file_view *view )
{
    size_t size = ROUND_SIZE( view->base, view->size, granularity_mask );
    void *base = ROUND_ADDR( view->base, granularity_mask );
    void *end = (char *)base + size;
    unsigned int area = find_mem_area( base );

    if (mem_area_end( area ) >= end && mem_area_state( area ) == AREA_FREE) return;
    set_mem_area_state( base, size, AREA_ALLOCATED );
}

static void mem_area_remove_view( struct file_view *view )
{
    struct file_view *prev, *next;
    void *base = ROUND_ADDR( view->base, granularity_mask );
    void *end = (char *)base + ROUND_SIZE( view->base, view->size, granularity_mask );
    unsigned int area = find_mem_area( base );

    if (mem_area_state( area ) == AREA_FREE) return;

    if ((prev = RB_ENTRY_VALUE( rb_prev( &view->entry ), struct file_view, entry )))
    {
        void *prev_base = ROUND_ADDR( prev->base, granularity_mask );
        void *prev_end = (char *)prev_base + ROUND_SIZE( prev->base, prev->size, granularity_mask );
        if (prev_end > base) base = prev_end;
    }
    if ((next = RB_ENTRY_VALUE( rb_next( &view->entry ), struct file_view, entry )))
    {
        void *next_base = ROUND_ADDR( next->base, granularity_mask );
        if (next_base < end) end = next_base;
    }
    if (base < end) set_mem_area_state( base, (char *)end - (char *)base, AREA_RESERVED );
}

static void *anon_mmap_tryfixed( void *start, size_t size, int prot, int flags )
{
    void *ptr;

#if defined(__FreeBSD__) || defined(__FreeBSD_kernel__)
    ptr = mmap( start, size, prot, MAP_FIXED | MAP_EXCL | MAP_PRIVATE | MAP_ANON | flags, -1, 0 );
    if (ptr == MAP_FAILED && errno == EINVAL) errno = EEXIST;
#elif defined(__APPLE__) && !TARGET_OS_IPHONE
    mach_vm_address_t result = (mach_vm_address_t)start;
    kern_return_t ret = mach_vm_map( mach_task_self(), &result, size, 0, VM_FLAGS_FIXED,
                                     MEMORY_OBJECT_NULL, 0, 0, prot, VM_PROT_ALL, VM_INHERIT_COPY );

    if (!ret)
    {
        if ((ptr = anon_mmap_fixed( start, size, prot, flags )) == MAP_FAILED)
            mach_vm_deallocate( mach_task_self(), result, size );
    }
    else
    {
        errno = (ret == KERN_NO_SPACE ? EEXIST : ENOMEM);
        ptr = MAP_FAILED;
    }
#else
    ptr = mmap( start, size, prot, MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANON | flags, -1, 0 );
#endif
    if (ptr != MAP_FAILED && ptr != start)
    {
        munmap( ptr, size );
        ptr = MAP_FAILED;
        errno = EEXIST;
    }
    return ptr;
}

static void reserve_area( void *addr, void *end )
{
    /* use a larger alignment for 64-bit space, we don't need to reserve every single block */
    size_t align_mask = ((ULONGLONG)(UINT_PTR)addr >> 32) ? 0xffffff : granularity_mask;
#if defined(__APPLE__) && !TARGET_OS_IPHONE
    mach_vm_address_t address = (mach_vm_address_t)addr;
    mach_vm_address_t end_address = (mach_vm_address_t)end;

    while (address < end_address)
    {
        mach_vm_address_t hole_address = address;
        size_t hole_size;
        kern_return_t ret;
        mach_vm_size_t size;
        vm_region_basic_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t dummy_object_name = MACH_PORT_NULL;

        /* find the mapped region at or above the current address. */
        ret = mach_vm_region(mach_task_self(), &address, &size, VM_REGION_BASIC_INFO_64,
                             (vm_region_info_t)&info, &count, &dummy_object_name);
        if (ret != KERN_SUCCESS)
        {
            address = end_address;
            size = 0;
        }

        if (end_address < address)
            address = end_address;

        if (hole_address < address && (hole_size = (address - hole_address) & ~align_mask))
        {
            /* found a hole, attempt to reserve it. */
            mach_vm_address_t alloc_address = hole_address;

            ret = mach_vm_map( mach_task_self(), &alloc_address, hole_size, 0, VM_FLAGS_FIXED,
                               MEMORY_OBJECT_NULL, 0, 0, PROT_NONE, VM_PROT_ALL, VM_INHERIT_COPY );
            if (!ret) set_mem_area_state( (void*)hole_address, hole_size, AREA_RESERVED );
            else if (ret == KERN_NO_SPACE)
            {
                /* something filled (part of) the hole before we could.
                   go back and look again. */
                address = hole_address;
                continue;
            }
        }
        address = (address + size + align_mask) & ~align_mask;
    }
#else
    size_t size = (char *)end - (char *)addr;

    if (!size) return;
    if (addr >= host_addr_space_limit) return;

    if (anon_mmap_tryfixed( addr, size, PROT_NONE, MAP_NORESERVE ) != MAP_FAILED)
    {
        set_mem_area_state( addr, size, AREA_RESERVED );
        return;
    }
    size = (size / 2) & ~align_mask;
    if (size)
    {
        reserve_area( addr, (char *)addr + size );
        reserve_area( (char *)addr + size, end );
    }
#endif /* __APPLE__ */
}


static void *igamecx_guest_window_base = NULL;
static SIZE_T igamecx_guest_window_size = 0;

#define IGX_GUEST_LOW_RESERVED 0x10000ull

#define IGX_GUEST_USD_ADDR 0x7ffe0000ull
static void *igamecx_guest_usd;

static void igamecx_reserve_image_base_band(void)
{
    const char *env = getenv( "IGAMECX_IMAGE_BASE_RESERVE" );
    unsigned long long base, mb;
    char *colon;
    void *got;

    {
        int (*range)( void **, size_t * ) = (int (*)( void **, size_t * ))dlsym( RTLD_DEFAULT, "igx_host_image_band_range" );
        void *held;
        size_t held_size;
        if (range && range( &held, &held_size ))
        {
            igamecx_image_band_base = held;
            igamecx_image_band_size = held_size;
            igamecx_image_band_claim = (int (*)( int ))dlsym( RTLD_DEFAULT, "igx_host_image_band_claim" );
            igamecx_image_band_release = (void (*)( int ))dlsym( RTLD_DEFAULT, "igx_host_image_band_release" );
            return;
        }
    }

    {
        const char *done = getenv( "IGAMECX_IMAGE_BASE_RESERVED" );
        if (done && *done)
        {
            char *c2;
            unsigned long long b2 = strtoull( done, &c2, 16 );
            unsigned long long m2 = (c2 && *c2 == ':') ? strtoull( c2 + 1, NULL, 0 ) : 0;
            if (b2 && m2)
            {
                igamecx_image_band_base = (char *)(UINT_PTR)b2;
                igamecx_image_band_size = (size_t)m2 << 20;
                fprintf( stderr, "[iGameCX P6-198 IMAGEBAND] band %llx+%lluMB is held by the host; "
                         "only a fixed-base image map may claim it (it is NOT a Wine reserved "
                         "area, on purpose)\n", b2, m2 );
                return;
            }
        }
    }
    if (!env || !*env) return;
    fprintf( stderr, "[iGameCX P6-198 IMAGEBAND] request='%s' (no early reservation was "
             "published; trying here, which is usually too late)\n", env );
    base = strtoull( env, &colon, 0 );
    if (!colon || *colon != ':') {
        fprintf( stderr, "[iGameCX P6-198 IMAGEBAND] malformed (want base:MB)\n" );
        return;
    }
    mb = strtoull( colon + 1, NULL, 0 );
    if (!base || !mb) {
        fprintf( stderr, "[iGameCX P6-198 IMAGEBAND] base or size is zero\n" );
        return;
    }

    got = anon_mmap_tryfixed( (void *)(UINT_PTR)base, mb << 20, PROT_NONE, 0 );
    if (got == MAP_FAILED)
    {
        fprintf( stderr, "[iGameCX P6-198 IMAGEBAND] RESERVE FAILED %llx+%lluMB (%s) -- something "
                 "already owns it, so a non-relocatable image at that base will still fail. "
                 "This point is TOO LATE; reserve earlier.\n", base, mb, strerror(errno) );
        return;
    }
    set_mem_area_state( got, mb << 20, AREA_RESERVED );
    fprintf( stderr, "[iGameCX P6-198 IMAGEBAND] reserved %p + %lluMB PROT_NONE and registered "
             "it as a Wine reserved area\n", got, mb );
}

static void *igx_bridge_sym( const char *name )
{
    void *fn = dlsym( RTLD_DEFAULT, name );
    if (!fn)
    {
        static const char *paths[] = { "libigamecx-fex.dylib",
                                       "@rpath/libigamecx-fex.dylib",
                                       "@executable_path/Frameworks/libigamecx-fex.dylib",
                                       "@executable_path/libigamecx-fex.dylib", NULL };
        int i;
        for (i = 0; paths[i] && !fn; ++i)
        {
            void *h = igx_dlopen( paths[i], RTLD_NOW | RTLD_GLOBAL );
            if (h) fn = dlsym( h, name );
        }
        if (fn) TRACE( "iGameCX: resolved %s after dlopen'ing the bridge\n", name );
    }
    return fn;
}

static char *igamecx_find_band( unsigned long long *size, unsigned long long least )
{
    const size_t align = 0x1000000;
    unsigned long long want;

    for (want = *size; want >= least;)
    {
        size_t leave = want > 0x100000000ull ? want / 2 : 0;
        char *band, *raw;
#if defined(__APPLE__) && !TARGET_OS_IPHONE
        const char *low = getenv( "IGAMECX_WINE_LOW_VA" );
        void *hint = low ? (void *)(UINT_PTR)strtoull( low, NULL, 0 ) : NULL;
        raw = mmap( hint, want + align + leave, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0 );
#else
        raw = anon_mmap_alloc( want + align + leave, PROT_NONE );
#endif
        if (raw != MAP_FAILED)
        {
            band = (char *)(((UINT_PTR)raw + align - 1) & ~(UINT_PTR)(align - 1));
            if (want >= 0x1000000000ull)
                band = (char *)((((UINT_PTR)raw + 0x3ffffffffull) & ~(UINT_PTR)0x7ffffffffull) + 0x400000000ull);
            if (band != raw) munmap( raw, band - raw );
            if (band + want != raw + want + align + leave) munmap( band + want, (raw + want + align + leave) - (band + want) );
            *size = want;
            return band;
        }
        if (want > 0x400000000ull) want /= 2;
        else want = (want & (want - 1)) ? want / 3 * 2 : want / 4 * 3;
        want &= ~0xffffffull;
    }
    return NULL;
}

#define IGAMECX_HOME_LEAST 0x200000000ull
static char *igamecx_home_base;
static size_t igamecx_home_size;

static void igamecx_take_home(void)
{
#ifdef _WIN64
    int (*get)( int, void **, size_t * );
    void (*set)( int, void *, size_t );
    const char *env = getenv( "IGAMECX_SLOT_VA_BAND" );
    unsigned long long size = env ? strtoull( env, NULL, 0 ) & ~0xffffffull : 0;
    int slot = igx_self_slot();
    size_t kept = 0;
    void *base = NULL;

    if (slot <= 0 || size < IGAMECX_HOME_LEAST) return;
    get = (int (*)( int, void **, size_t * ))dlsym( RTLD_DEFAULT, "igx_host_slot_home" );
    set = (void (*)( int, void *, size_t ))dlsym( RTLD_DEFAULT, "igx_host_slot_set_home" );
    if (!get || !set) return;
    if (get( slot, &base, &kept )) size = kept;
    else if ((base = igamecx_find_band( &size, IGAMECX_HOME_LEAST ))) set( slot, base, size );
    igamecx_home_base = base;
    igamecx_home_size = base ? size : 0;
#endif
}

static char *igamecx_home_window( char **band, size_t *size )
{
    const size_t window = 0x100000000ull, guard = 0x1000000;
    char *end = igamecx_home_base + igamecx_home_size;
    char *base = (char *)(((UINT_PTR)igamecx_home_base + window - 1) & ~(UINT_PTR)(window - 1));
    size_t below, above;

    if (!igamecx_home_base || base + window + guard > end) return NULL;
    below = base - igamecx_home_base;
    if (below) below -= guard;
    above = end - (base + window + guard);
    *band = below > above ? igamecx_home_base : base + window + guard;
    *size = max( below, above );
    return *size >= 0x40000000 ? base : NULL;
}

static BOOL igamecx_slot_band;

static BOOL igamecx_reserve_slot_band(void)
{
#ifdef _WIN64
    const char *env = getenv( "IGAMECX_SLOT_VA_BAND" );
    unsigned long long size;
    char *band;

    if (!env || !*env) return FALSE;
    size = strtoull( env, NULL, 0 ) & ~0xffffffull;
    if (!size)
    {
        ERR( "iGameCX slot: invalid IGAMECX_SLOT_VA_BAND=%s\n", env );
        exit(1);
    }
    if (igamecx_home_base)
    {
        size_t left;
        if (igamecx_guest_window_base && igamecx_home_window( &band, &left ) == igamecx_guest_window_base) size = left;
        else
        {
            band = igamecx_home_base;
            size = igamecx_home_size;
        }
    }
    else
    {
        unsigned long long want = size;
        if (igamecx_guest_window_base && size > 0x40000000) size = 0x40000000;
        if (!(band = igamecx_find_band( &size, 0x40000000 )))
        {
            ERR( "iGameCX slot: cannot reserve an address band (asked %llx, tried down to 1GB): %s\n",
                 want, strerror(errno) );
            exit(1);
        }
    }
    address_space_start = band;
    address_space_limit = user_space_limit = working_set_limit = host_addr_space_limit = band + size;
    if (igamecx_guest_window_base &&
        (char *)igamecx_guest_window_base + igamecx_guest_window_size > (char *)user_space_limit)
    {
        address_space_limit = user_space_limit = working_set_limit = host_addr_space_limit =
            (char *)igamecx_guest_window_base + igamecx_guest_window_size;
    }
    igamecx_slot_band = TRUE;
    set_mem_area_state( band, size, AREA_RESERVED );
    fprintf( stderr, "[iGameCX slot] 64-bit address band %p-%p, 32-bit window %p\n", band, band + size, igamecx_guest_window_base );
    {
        void (*report)( int, void *, size_t ) =
            (void (*)( int, void *, size_t ))dlsym( RTLD_DEFAULT, "igx_host_slot_set_band" );
        if (report && !igamecx_home_base) report( igx_self_slot(), band, size );
    }
    return TRUE;
#else
    return FALSE;
#endif
}

static void igamecx_reserve_guest_window(void)
{
    const char *env = getenv( "IGAMECX_GUEST_BASE" );
    char *raw, *aligned;
    char buf[32];

    if (!env || !*env) return;
    if (igamecx_guest_window_base) return;

    {
        char *band;
        size_t size;
        if ((aligned = igamecx_home_window( &band, &size ))) goto reserved;
    }

    {
        static const unsigned long long attempts[] = { 0x200000000ull, 0x180000000ull, 0x100000000ull };
        unsigned int i;
        SIZE_T raw_size = 0;

        raw = MAP_FAILED;
        aligned = NULL;
        for (i = 0; i < ARRAY_SIZE(attempts); i++)
        {
            raw = anon_mmap_alloc( attempts[i], PROT_NONE );
            if (raw == MAP_FAILED) continue;
            aligned = (char *)(((UINT_PTR)raw + 0xffffffffull) & ~0xffffffffull);
            if (aligned + 0x100000000ull <= raw + attempts[i]) { raw_size = attempts[i]; break; }
            munmap( raw, attempts[i] );
            raw = MAP_FAILED;
        }
        if (raw == MAP_FAILED)
        {
            ERR( "iGameCX: could not reserve the 32-bit guest window (%s); "
                 "32-bit guests cannot run in this process\n", strerror(errno) );
            return;
        }
        if (aligned != raw) munmap( raw, aligned - raw );
        {
            char *wend = aligned + 0x100000000ull, *rend = raw + raw_size;
            const SIZE_T guard = 0x10000;
            BOOL guarded = TRUE;
            if ((SIZE_T)(rend - wend) >= guard)
            {
                if (rend - wend > guard) munmap( wend + guard, rend - (wend + guard) );
            }
            else
            {
                if (rend != wend) munmap( wend, rend - wend );
                if (anon_mmap_tryfixed( wend, guard, PROT_NONE, MAP_NORESERVE ) == MAP_FAILED)
                {
                    guarded = FALSE;
                    WARN( "iGameCX: no guard above the 32-bit guest window at %p\n", wend );
                }
            }
            if (igx_self_slot() > 0)
            {
                void (*report)( int, void *, size_t ) =
                    (void (*)( int, void *, size_t ))dlsym( RTLD_DEFAULT, "igx_host_slot_set_window" );
                if (report) report( igx_self_slot(), aligned, 0x100000000ull + (guarded ? guard : 0) );
            }
        }
    }

reserved:
    igamecx_guest_window_base = aligned;
    igamecx_guest_window_size = 0x100000000ull;
    set_mem_area_state( aligned, 0x100000000ull, AREA_RESERVED );

#ifdef _WIN64
    {
        char *wend = aligned + 0x100000000ull;
        if ((char *)user_space_limit < wend)
        {
            TRACE( "iGameCX: guest window end %p is above user limit %p; extending the limits\n",
                   wend, user_space_limit );
            if ((char *)address_space_limit < wend) address_space_limit = wend;
            if ((char *)working_set_limit < wend) working_set_limit = wend;
            if ((char *)host_addr_space_limit < wend) host_addr_space_limit = wend;
            user_space_limit = wend;
        }
    }
#endif

    snprintf( buf, sizeof(buf), "%llx", (unsigned long long)(UINT_PTR)aligned );
    setenv( "IGAMECX_GUEST_BASE", buf, 1 );

    {
        extern UINT32 igamecx_query_code_fetch_authority( UINT64 guest_ea );
        void (*set_query)( UINT32 (*)(UINT64) ) =
            igx_bridge_sym( "igx_code_fetch_set_wine_query" );
        if (set_query) set_query( igamecx_query_code_fetch_authority );
    }
    {
        extern int igamecx_query_code_writable( UINT64 guest_ea );
        extern int igamecx_take_code_guard( UINT64 guest_ea );
        void (*set_writable)( int (*)(UINT64) ) = igx_bridge_sym( "igx_code_fetch_set_wine_writable_query" );
        void (*set_guard)( int (*)(UINT64) ) = igx_bridge_sym( "igx_code_fetch_set_wine_guard" );
        if (set_writable) set_writable( igamecx_query_code_writable );
        if (set_guard) set_guard( igamecx_take_code_guard );
    }

    *(void **)&g_igx_fex_register_fn =
        igx_bridge_sym( "igamecx_fex_register_executable_range" );
    *(void **)&g_igx_fex_smc_write_fault_fn =
        igx_bridge_sym( "igamecx_fex_smc_handle_write_fault" );
    *(void **)&g_igx_fex_mprotect_fn =
        igx_bridge_sym( "igamecx_fex_mprotect" );
    {
        extern void (*g_igx_fex_invalidate_fn)(struct igamecx_fex_ctx_opaque *, uint64_t, uint64_t);
        if (!g_igx_fex_invalidate_fn)
            *(void **)&g_igx_fex_invalidate_fn = igx_bridge_sym( "igamecx_fex_invalidate_code_range" );
    }
    if (!g_igx_fex_register_fn || !g_igx_fex_smc_write_fault_fn || !g_igx_fex_mprotect_fn)
    {
        ERR( "iGameCX: bridge lacks required WoW64 SMC registration/fault/protection entries\n" );
        _exit(1);
    }

    {
        extern int (*g_igx_fex_dispatch_guest_fault32_fn)( UINT64, UINT64, UINT64, int, UINT64,
                                                           UINT64 *, void *, UINT64 *, unsigned int );
        *(void **)&g_igx_fex_dispatch_guest_fault32_fn =
            igx_bridge_sym( "igamecx_fex_dispatch_guest_fault32" );
        if (!g_igx_fex_dispatch_guest_fault32_fn)
            ERR( "iGameCX: bridge lacks igamecx_fex_dispatch_guest_fault32 — a 32-bit guest "
                 "memory fault cannot be delivered to the guest\n" );
    }
    {
        extern int g_igx_fault32_before_syscall;
        int (*first)(void) = igx_bridge_sym( "igamecx_fex_guest_faults_first" );
        g_igx_fault32_before_syscall = first && first();
    }

    {
        extern int (*g_igx_fex_handle_unaligned_fn)( UINT64, UINT64, UINT64, UINT64 *, int * );
        *(void **)&g_igx_fex_handle_unaligned_fn =
            igx_bridge_sym( "igamecx_fex_handle_unaligned" );
        extern int (*g_igx_fex_query_unaligned_write_fn)( UINT64, const UINT64 *, UINT64 *, UINT64 * );
        *(void **)&g_igx_fex_query_unaligned_write_fn =
            igx_bridge_sym( "igamecx_fex_query_unaligned_write" );
        *(void **)&g_igx_fex_smc_unaligned_write_fn =
            igx_bridge_sym( "igamecx_fex_smc_prepare_unaligned_write" );
        *(void **)&g_igx_fex_smc_leave_unit_fn = igx_bridge_sym( "igamecx_fex_smc_leave_unit" );
        if (!g_igx_fex_smc_unaligned_write_fn)
        {
            ERR( "iGameCX: bridge lacks required unaligned SMC preflight\n" );
            _exit(1);
        }
        {
            void (*set_policy)( int (*)( UINT64, UINT64, UINT64 *, UINT32 * ) ) =
                igx_bridge_sym( "igamecx_fex_set_unaligned_write_policy" );
            if (set_policy && igamecx_guest_window_base) set_policy( igamecx_unaligned_write_policy32 );
        }
        {
            extern uint64_t (*g_igx_fex_hle_probe_fault_fn)(uint64_t);
            void (*probe_hook)(int) = igx_bridge_sym( "igamecx_fex_hle_probe_hook" );
            *(void **)&g_igx_fex_hle_probe_fault_fn = igx_bridge_sym( "igamecx_fex_hle_probe_fault" );
            if (probe_hook && g_igx_fex_hle_probe_fault_fn) probe_hook( 1 );
        }
        {
            const char *backend = getenv( "IGAMECX_CPU_BACKEND" );
            if (!g_igx_fex_handle_unaligned_fn && !(backend && !strcmp( backend, "box64" )))
                ERR( "iGameCX: bridge lacks igamecx_fex_handle_unaligned — IGAMECX_FEX_TSO=1 "
                     "will turn every unaligned ordered store into a guest AV\n" );
        }
    }

    TRACE( "iGameCX: reserved 32-bit guest window %p-%p (published IGAMECX_GUEST_BASE=%s)\n",
           aligned, aligned + 0x100000000ull, buf );
}

ULONG igamecx_host_to_guest32( const void *ptr, const char *site )
{
    ULONG64 off;

    if (!ptr) return 0;
    if (igamecx_guest_window_base)
    {
        off = (ULONG64)(ULONG_PTR)ptr - (ULONG64)(ULONG_PTR)igamecx_guest_window_base;
        if (off >= 0x100000000ull)
            ERR( "iGameCX P6-155: guest pointer ESCAPE at %s: host %p is outside the "
                 "32-bit guest window %p-%p\n", site, ptr, igamecx_guest_window_base,
                 (char *)igamecx_guest_window_base + 0x100000000ull );
    }
    return PtrToUlong( ptr );
}

static inline void *igamecx_guest_to_host32( ULONG addr )
{
    if (!addr) return NULL;
    if (!igamecx_guest_window_base) return ULongToPtr( addr );
    return (char *)igamecx_guest_window_base + addr;
}

#if defined(__APPLE__) && TARGET_OS_SIMULATOR
C_ASSERT( sizeof(vm_address_t) >= sizeof(void *) );

static BOOL igx_role_copy_self( const void *src, void *dst, SIZE_T size )
{
    vm_size_t copied = 0;

    return src && dst && size &&
           vm_read_overwrite( mach_task_self(), (vm_address_t)(ULONG_PTR)src,
                              size, (vm_address_t)(ULONG_PTR)dst,
                              &copied ) == KERN_SUCCESS && copied == size;
}
#endif

BOOL igx_role_current_stdin_handle( HANDLE *handle )
{
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
    RTL_USER_PROCESS_PARAMETERS *params = NULL;

    if (!handle) return FALSE;
    if (is_wow64())
    {
        ULONG params32_addr, stdin32, field32;
        uint64_t field;

        if (!wow_peb || !igx_role_copy_self( (char *)wow_peb + offsetof(PEB32, ProcessParameters),
                                             &params32_addr, sizeof(params32_addr) ) || !params32_addr)
            return FALSE;
        field = (uint64_t)params32_addr + offsetof(RTL_USER_PROCESS_PARAMETERS32, hStdInput);
        if (field > UINT32_MAX || field + sizeof(stdin32) > UINT64_C(0x100000000)) return FALSE;
        field32 = (ULONG)field;
        if (!igx_role_copy_self( igamecx_guest_to_host32( field32 ), &stdin32, sizeof(stdin32) ))
            return FALSE;
        *handle = LongToHandle( stdin32 );
        return TRUE;
    }
    if (!peb || !igx_role_copy_self( (char *)peb + offsetof(PEB, ProcessParameters),
                                     &params, sizeof(params) ) || !params ||
        (ULONG_PTR)params > ~(ULONG_PTR)0 - offsetof(RTL_USER_PROCESS_PARAMETERS, hStdInput) -
                            sizeof(*handle) ||
        !igx_role_copy_self( (char *)params + offsetof(RTL_USER_PROCESS_PARAMETERS, hStdInput),
                             handle, sizeof(*handle) )) return FALSE;
    return TRUE;
#else
    return FALSE;
#endif
}

static inline BOOL igamecx_area_is_guest_window( const void *base )
{
    return igamecx_guest_window_base && base == igamecx_guest_window_base;
}

static void igamecx_invalidate_managed_code_range( UINT_PTR managed_base, UINT_PTR size )
{
    UINT_PTR window_base, offset;

    if (!size || managed_base > ~(UINT_PTR)0 - size) return;
    if (!igamecx_guest_window_base)
    {
        igamecx_invalidate_code_range_if_ready( managed_base, size );
        return;
    }
    window_base = (UINT_PTR)igamecx_guest_window_base;
    if (managed_base < window_base) return;
    offset = managed_base - window_base;
    if (offset >= igamecx_guest_window_size || size > igamecx_guest_window_size - offset) return;
    igamecx_invalidate_code_range_if_ready( offset, size );
}

static void igamecx_retire_managed_image_range( UINT_PTR managed_base, UINT_PTR size )
{
    UINT_PTR window_base, offset;

    if (!size || managed_base > ~(UINT_PTR)0 - size) return;
    if (!igamecx_guest_window_base)
    {
        igamecx_retire_executable_image_if_ready( managed_base, size );
        return;
    }
    window_base = (UINT_PTR)igamecx_guest_window_base;
    if (managed_base < window_base) return;
    offset = managed_base - window_base;
    if (offset >= igamecx_guest_window_size || size > igamecx_guest_window_size - offset) return;
    igamecx_retire_executable_image_if_ready( offset, size );
}

static inline BOOL igamecx_guest_window_usable( const void *area_base, const void *limit_low, const void *limit_high )
{
    const char *wb, *we;
    if (!igamecx_area_is_guest_window( area_base )) return TRUE;
    wb = igamecx_guest_window_base;
    we = wb + igamecx_guest_window_size;
    return (const char *)limit_low >= wb && (const char *)limit_high <= we;
}

static inline BOOL igamecx_guest_window_clip( void **start, void **end,
                                              const void *limit_low, const void *limit_high )
{
    char *wb = igamecx_guest_window_base, *we, *s = *start, *e = *end;

    if (!wb) return TRUE;
    we = wb + igamecx_guest_window_size;
    if ((char *)limit_low >= wb && (char *)limit_high <= we)
    {
        if (s < wb) s = wb;
        if (e > we) e = we;
        *start = s;
        *end = e;
        return s < e;
    }
    if (e <= wb || s >= we) return TRUE;
    if (s < wb) *end = wb;
    else if (e > we) *start = we;
    else return FALSE;
    return TRUE;
}


/***********************************************************************
 *           get_wow_user_space_limit
 */
static ULONG_PTR get_wow_user_space_limit(void)
{
#ifdef _WIN64
    return user_space_wow_limit & ~granularity_mask;
#endif
    return (ULONG_PTR)user_space_limit;
}


/***********************************************************************
 *           add_builtin_module
 */
static void add_builtin_module( void *module, void *handle )
{
    struct builtin_module *builtin;

    if (!(builtin = malloc( sizeof(*builtin) ))) return;
    builtin->handle      = handle;
    builtin->module      = module;
    builtin->refcount    = 1;
    builtin->unix_path   = NULL;
    builtin->unix_handle = NULL;
    list_add_tail( &builtin_modules, &builtin->entry );
}


/***********************************************************************
 *           get_builtin_module
 */
static struct builtin_module *get_builtin_module( void *module )
{
    struct builtin_module *builtin;

    LIST_FOR_EACH_ENTRY( builtin, &builtin_modules, struct builtin_module, entry )
        if (builtin->module == module) return builtin;

    return NULL;
}


/***********************************************************************
 *           release_builtin_module
 */
static void release_builtin_module( void *module )
{
    struct builtin_module *builtin = get_builtin_module( module );

    if (!builtin) return;
    if (--builtin->refcount) return;
    list_remove( &builtin->entry );
    if (builtin->handle) dlclose( builtin->handle );
    if (builtin->unix_handle) dlclose( builtin->unix_handle );
    free( builtin->unix_path );
    free( builtin );
}


/***********************************************************************
 *           get_builtin_so_handle
 */
void *get_builtin_so_handle( void *module )
{
    sigset_t sigset;
    void *ret = NULL;
    struct builtin_module *builtin;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if ((builtin = get_builtin_module( module )))
    {
        ret = builtin->handle;
        if (ret) builtin->refcount++;
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return ret;
}


/***********************************************************************
 *           get_unixlib_funcs
 */
static NTSTATUS get_unixlib_funcs( void *so_handle, BOOL wow, const void **funcs, NTSTATUS (**entry)(void) )
{
    *funcs = dlsym( so_handle, wow ? "__wine_unix_call_wow64_funcs" : "__wine_unix_call_funcs" );
    if (!*funcs) *entry = dlsym( so_handle, "__wine_unix_lib_init" );
    return *funcs || *entry ? STATUS_SUCCESS : STATUS_ENTRYPOINT_NOT_FOUND;
}


/***********************************************************************
 *           load_builtin_unixlib
 */
static NTSTATUS load_builtin_unixlib( void *module, BOOL wow, const void **funcs )
{
    NTSTATUS (*entry)(void) = NULL;
    sigset_t sigset;
    NTSTATUS status = STATUS_DLL_NOT_FOUND;
    struct builtin_module *builtin;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if ((builtin = get_builtin_module( module )))
    {
        if (builtin->unix_path && !builtin->unix_handle)
        {
            builtin->unix_handle = igx_dlopen( builtin->unix_path, RTLD_NOW );
            if (!builtin->unix_handle)
                WARN_(module)( "failed to load %s: %s\n", debugstr_a(builtin->unix_path), dlerror() );
        }
        if (builtin->unix_handle) status = get_unixlib_funcs( builtin->unix_handle, wow, funcs, &entry );
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    if (!status && entry) status = entry();
    return status;
}


/***********************************************************************
 *           set_builtin_unixlib_name
 */
NTSTATUS set_builtin_unixlib_name( void *module, const char *name )
{
    sigset_t sigset;
    NTSTATUS status = STATUS_SUCCESS;
    struct builtin_module *builtin;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if ((builtin = get_builtin_module( module )))
    {
        if (!builtin->unix_path) builtin->unix_path = strdup( name );
        else status = STATUS_IMAGE_ALREADY_LOADED;
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return status;
}


static inline int is_view_valloc( const struct file_view *view )
{
    return !(view->protect & (SEC_FILE | SEC_RESERVE | SEC_COMMIT));
}

/***********************************************************************
 *           get_page_vprot
 *
 * Return the page protection byte.
 */
static BYTE get_page_vprot( const void *addr )
{
    size_t idx = (size_t)addr >> page_shift;

#ifdef _WIN64
    if ((idx >> pages_vprot_shift) >= pages_vprot_size) return 0;
    if (!pages_vprot[idx >> pages_vprot_shift]) return 0;
    return pages_vprot[idx >> pages_vprot_shift][idx & pages_vprot_mask];
#else
    return pages_vprot[idx];
#endif
}

int igamecx_softmmu_query_committed( UINT64 ea )
{
    return (get_page_vprot( (const void *)(UINT_PTR)ea ) & VPROT_COMMITTED) ? 1 : 0;
}

/***********************************************************************
 *           get_host_page_vprot
 *
 * Return the union of the page protection bytes of all the pages making up the host page.
 */
static BYTE get_host_page_vprot( const void *addr )
{
    size_t i, idx = (size_t)ROUND_ADDR( addr, host_page_mask ) >> page_shift;
    const BYTE *vprot_ptr;
    BYTE vprot = 0;

#ifdef _WIN64
    if ((idx >> pages_vprot_shift) >= pages_vprot_size) return 0;
    if (!pages_vprot[idx >> pages_vprot_shift]) return 0;
    assert( host_page_mask >> page_shift <= pages_vprot_mask );
    vprot_ptr = pages_vprot[idx >> pages_vprot_shift] + (idx & pages_vprot_mask);
#else
    vprot_ptr = pages_vprot + idx;
#endif
    for (i = 0; i < host_page_size / page_size; i++) vprot |= vprot_ptr[i];
    return vprot;
}


int igamecx_query_range_writable( UINT64 base, UINT64 size )
{
    UINT64 first, last, a;
    int guard = 0;

    if (!size || base > (UINT64)-1 - (size - 1)) return 0;
    first = base & ~(UINT64)host_page_mask;
    last  = (base + size - 1) & ~(UINT64)host_page_mask;
    for (a = first; ; a += host_page_size)
    {
        BYTE v = get_host_page_vprot( (const void *)(UINT_PTR)a );
        if (v & VPROT_GUARD) guard = 1;
        else if (!(v & VPROT_COMMITTED) || (v & VPROT_WRITEWATCH) ||
                 !(v & (VPROT_WRITE | VPROT_WRITECOPY))) return 0;
        if (a == last) break;
    }
    return guard ? 2 : 1;
}

static int igamecx_code_managed_address( UINT64 guest_ea, UINT_PTR *managed )
{
    if (igamecx_guest_window_base)
    {
        UINT_PTR base = (UINT_PTR)igamecx_guest_window_base;
        if (igamecx_guest_window_size != 0x100000000ull || guest_ea > UINT32_MAX) return 0;
        *managed = base + (UINT32)guest_ea;
        if (*managed < base || *managed - base >= igamecx_guest_window_size) return 0;
    }
    else
    {
        *managed = (UINT_PTR)guest_ea;
        if ((UINT64)*managed != guest_ea) return 0;
    }
    return 1;
}

static BOOL igamecx_vprot_exec( BYTE vprot )
{
    return (vprot & VPROT_EXEC) || (force_exec_prot && (vprot & (VPROT_READ | VPROT_WRITECOPY | VPROT_WRITE)));
}

int igamecx_query_code_writable( UINT64 guest_ea )
{
    UINT_PTR managed;
    BYTE vprot;

    if (!igamecx_code_managed_address( guest_ea, &managed )) return 0;
    vprot = get_page_vprot( (const void *)managed );
    return (vprot & VPROT_COMMITTED) && igamecx_vprot_exec( vprot ) && (vprot & (VPROT_WRITE | VPROT_WRITECOPY));
}

UINT32 igamecx_query_code_fetch_authority( UINT64 guest_ea )
{
    enum { QUERY_ERROR = 1, UNMAPPED = 2, NONEXEC = 3, EXECUTABLE = 4, GUARDED = 5 };
    UINT_PTR managed;
    BYTE vprot;

    if (!igamecx_code_managed_address( guest_ea, &managed )) return QUERY_ERROR;
    vprot = get_page_vprot( (const void *)managed );
    if (!(vprot & VPROT_COMMITTED)) return UNMAPPED;
    if (vprot & VPROT_GUARD) return GUARDED;
    if (!igamecx_vprot_exec( vprot )) return NONEXEC;
    return EXECUTABLE;
}


/***********************************************************************
 *           get_vprot_range_size
 *
 * Return the size of the region with equal masked vprot byte.
 * Also return the protections for the first page.
 * The function assumes that base and size are page aligned.
 */
static SIZE_T get_vprot_range_size( char *base, SIZE_T size, BYTE mask, BYTE *vprot )
{
    static const UINT_PTR word_from_byte = (UINT_PTR)0x101010101010101;
    static const UINT_PTR index_align_mask = sizeof(UINT_PTR) - 1;
    SIZE_T curr_idx, start_idx, end_idx, aligned_start_idx;
    UINT_PTR vprot_word, mask_word;
    const BYTE *vprot_ptr;

    TRACE("base %p, size %p, mask %#x.\n", base, (void *)size, mask);

    curr_idx = start_idx = (size_t)base >> page_shift;
    end_idx = start_idx + (size >> page_shift);

    aligned_start_idx = ROUND_SIZE( 0, start_idx, index_align_mask );
    if (aligned_start_idx > end_idx) aligned_start_idx = end_idx;

#ifdef _WIN64
    if (!(vprot_ptr = pages_vprot[curr_idx >> pages_vprot_shift]))
    {
        *vprot = 0;
        curr_idx = (curr_idx & ~pages_vprot_mask) + pages_vprot_mask + 1;
    }
    else
    {
        vprot_ptr += curr_idx & pages_vprot_mask;
        *vprot = *vprot_ptr;
    }
#else
    vprot_ptr = pages_vprot + curr_idx;
    *vprot = *vprot_ptr;
#endif

    /* Page count page table is at least the multiples of sizeof(UINT_PTR)
     * so we don't have to worry about crossing the boundary on unaligned idx values. */

    for (; curr_idx < aligned_start_idx; ++curr_idx, ++vprot_ptr)
        if ((*vprot ^ *vprot_ptr) & mask) return (curr_idx - start_idx) << page_shift;

    vprot_word = word_from_byte * *vprot;
    mask_word = word_from_byte * mask;
    while (curr_idx < end_idx)
    {
#ifdef _WIN64
        if (!(curr_idx & pages_vprot_mask) && !(vprot_ptr = pages_vprot[curr_idx >> pages_vprot_shift]))
        {
            if (*vprot & mask) return (curr_idx - start_idx) << page_shift;
            curr_idx += pages_vprot_mask + 1;
            continue;
        }
#endif
        if ((vprot_word ^ *(UINT_PTR *)vprot_ptr) & mask_word)
        {
            for (; curr_idx < end_idx; ++curr_idx, ++vprot_ptr)
                if ((*vprot ^ *vprot_ptr) & mask) break;
            return (curr_idx - start_idx) << page_shift;
        }
        curr_idx += sizeof(UINT_PTR);
        vprot_ptr += sizeof(UINT_PTR);
    }
    return size;
}

static int igx_vprot_diag(void)
{
    static int v = -1;
    if (v < 0) { const char *e = getenv( "IGAMECX_VPROT_DIAG" ); v = (e && *e == '1'); }
    return v;
}

static int igx_vprot_ro_trap(void)
{
    static int v = -1;
    if (v < 0) { const char *e = getenv( "IGAMECX_VPROT_RO_TRAP" ); v = (e && *e == '1'); }
    return v;
}

#ifdef _WIN64
static inline int igx_l1_cell_implausible( const BYTE *cell )
{
    uintptr_t c = (uintptr_t)cell;
    if (!c) return 0;
    if (c >> 48) return 1;
    if (c < (uintptr_t)0x100000000ull) return 1;
    if (c & host_page_mask) return 1;
    return 0;
}

static void igx_vprot_check_l1( const char *who, const void *addr, size_t l1 )
{
    BYTE *cell;
    if (!igx_vprot_diag()) return;
    if (l1 >= pages_vprot_size)
    {
        fprintf( stderr, "[iGameCX vprot-diag] %s: addr=%p L1=%zu OUT OF RANGE (size=%zu)\n",
                 who, addr, l1, pages_vprot_size );
        return;
    }
    cell = pages_vprot[l1];
    if (igx_l1_cell_implausible( cell ))
    {
        size_t j;
        fprintf( stderr, "[iGameCX vprot-diag] %s: addr=%p L1=%zu cell=%p IMPLAUSIBLE; neighbors:\n",
                 who, addr, l1, cell );
        for (j = (l1 >= 2 ? l1 - 2 : 0); j <= l1 + 2 && j < pages_vprot_size; j++)
            fprintf( stderr, "[iGameCX vprot-diag]   L1[%zu] = %p\n", j, pages_vprot[j] );
    }
}

static void igx_vprot_scan_all( const char *who, const void *base, size_t size )
{
    static size_t last_bad = 0;
    size_t i, bad = 0;
    if (!igx_vprot_diag()) return;
    for (i = 0; i < pages_vprot_size; i++)
        if (igx_l1_cell_implausible( pages_vprot[i] )) bad++;
    if (bad != last_bad)
    {
        size_t printed = 0, j;
        fprintf( stderr, "[iGameCX vprot-diag] %s: CORRUPT L1 cells %zu->%zu at view base=%p size=0x%zx (L1 %zu..%zu)\n",
                 who, last_bad, bad, base, size,
                 ((size_t)base >> page_shift) >> pages_vprot_shift,
                 (((size_t)base + size) >> page_shift) >> pages_vprot_shift );
        for (j = 0; j < pages_vprot_size && printed < 8; j++)
            if (igx_l1_cell_implausible( pages_vprot[j] ))
            {
                fprintf( stderr, "[iGameCX vprot-diag]   bad L1[%zu] = %p (covers VA 0x%zx)\n",
                         j, pages_vprot[j], j << (page_shift + pages_vprot_shift) );
                printed++;
            }
        last_bad = bad;
    }
}

static void *igx_l1_ro_base;
static size_t igx_l1_ro_len;

static void igx_vprot_l1_set_writable( int writable )
{
    if (!igx_l1_ro_base) return;
    mprotect( igx_l1_ro_base, igx_l1_ro_len, writable ? (PROT_READ | PROT_WRITE) : PROT_READ );
}

static void igx_vprot_l1_arm_ro( void )
{
    if (!igx_vprot_ro_trap() || igx_l1_ro_base) return;
    igx_l1_ro_len = ROUND_SIZE( 0, pages_vprot_size * sizeof(*pages_vprot), host_page_mask );
    if (mprotect( pages_vprot, igx_l1_ro_len, PROT_READ ) != 0)
    {
        fprintf( stderr, "[iGameCX vprot-diag] L1 RO-arm FAILED: %s (base=%p len=0x%zx)\n",
                 strerror(errno), pages_vprot, igx_l1_ro_len );
        return;
    }
    igx_l1_ro_base = pages_vprot;
    fprintf( stderr, "[iGameCX vprot-diag] L1 directory write-protected: base=%p len=0x%zx (RO-trap armed; "
             "any non-alloc_pages_vprot store now faults at the corrupting PC)\n",
             igx_l1_ro_base, igx_l1_ro_len );
}
#endif

/***********************************************************************
 *           set_page_vprot
 *
 * Set a range of page protection bytes.
 */
static void set_page_vprot( const void *addr, size_t size, BYTE vprot )
{
    size_t idx = (size_t)addr >> page_shift;
    size_t end = ((size_t)addr + size + page_mask) >> page_shift;

#ifdef _WIN64
    while (idx >> pages_vprot_shift != end >> pages_vprot_shift)
    {
        size_t dir_size = pages_vprot_mask + 1 - (idx & pages_vprot_mask);
        igx_vprot_check_l1( "set_page_vprot", addr, idx >> pages_vprot_shift );
        memset( pages_vprot[idx >> pages_vprot_shift] + (idx & pages_vprot_mask), vprot, dir_size );
        idx += dir_size;
    }
    igx_vprot_check_l1( "set_page_vprot", addr, idx >> pages_vprot_shift );
    memset( pages_vprot[idx >> pages_vprot_shift] + (idx & pages_vprot_mask), vprot, end - idx );
#else
    memset( pages_vprot + idx, vprot, end - idx );
#endif
}


/***********************************************************************
 *           reset_page_vprot
 *
 * Reset a range of page protection bytes to zero.
 */
static void reset_page_vprot( const void *addr, size_t size )
{
    size_t idx = (size_t)addr >> page_shift;
    size_t end = ((size_t)addr + size + page_mask) >> page_shift;

#ifdef _WIN64
    while (idx >> pages_vprot_shift != end >> pages_vprot_shift)
    {
        size_t dir_size = pages_vprot_mask + 1 - (idx & pages_vprot_mask);
        if (pages_vprot[idx >> pages_vprot_shift])
            memset( pages_vprot[idx >> pages_vprot_shift] + (idx & pages_vprot_mask), 0, dir_size );
        idx += dir_size;
    }
    if (pages_vprot[idx >> pages_vprot_shift])
        memset( pages_vprot[idx >> pages_vprot_shift] + (idx & pages_vprot_mask), 0, end - idx );
#else
    memset( pages_vprot + idx, 0, end - idx );
#endif
}


/***********************************************************************
 *           set_page_vprot_bits
 *
 * Set or clear bits in a range of page protection bytes.
 */
static void set_page_vprot_bits( const void *addr, size_t size, BYTE set, BYTE clear )
{
    size_t idx = (size_t)addr >> page_shift;
    size_t end = ((size_t)addr + size + page_mask) >> page_shift;

#ifdef _WIN64
    for ( ; idx < end; idx++)
    {
        BYTE *ptr = pages_vprot[idx >> pages_vprot_shift];
        if (!ptr || !ptr[idx & pages_vprot_mask]) continue;
        ptr[idx & pages_vprot_mask] = (ptr[idx & pages_vprot_mask] & ~clear) | set;
    }
#else
    for ( ; idx < end; idx++) if (pages_vprot[idx]) pages_vprot[idx] = (pages_vprot[idx] & ~clear) | set;
#endif
}


/***********************************************************************
 *           set_page_vprot_default
 *
 * Set a default value for page protection bytes that are not set yet.
 */
static void set_page_vprot_default( const void *addr, size_t size, BYTE vprot )
{
    size_t idx = (size_t)addr >> page_shift;
    size_t end = ((size_t)addr + size + page_mask) >> page_shift;

#ifdef _WIN64
    for ( ; idx < end; idx++)
    {
        BYTE *ptr = pages_vprot[idx >> pages_vprot_shift] + (idx & pages_vprot_mask);
        if (!*ptr) *ptr = vprot;
    }
#else
    for ( ; idx < end; idx++) if (!pages_vprot[idx]) pages_vprot[idx] = vprot;
#endif
}


/***********************************************************************
 *           set_page_vprot_exec_write_protect
 *
 * Write protect pages that are executable.
 */
static BOOL set_page_vprot_exec_write_protect( const void *addr, size_t size )
{
    BOOL ret = FALSE;
#ifdef _WIN64 /* only supported on 64-bit so assume 2-level table */
    size_t idx = (size_t)addr >> page_shift;
    size_t end = ((size_t)addr + size + page_mask) >> page_shift;

    for ( ; idx < end; idx++)
    {
        BYTE *ptr = pages_vprot[idx >> pages_vprot_shift];
        if (!ptr || !is_vprot_exec_write( ptr[idx & pages_vprot_mask] )) continue;
        ptr[idx & pages_vprot_mask] |= VPROT_WRITEWATCH;
        ret = TRUE;
    }
#endif
    return ret;
}


/***********************************************************************
 *           alloc_pages_vprot
 *
 * Allocate the page protection bytes for a given range.
 */
extern void igamecx_vm_summary( const char *tag );
extern void igamecx_vm_window_report( const char *tag, unsigned long long win_start, unsigned long long win_end,
                                      unsigned long long want, unsigned long long align_mask );

static BOOL alloc_pages_vprot( const void *addr, size_t size )
{
#ifdef _WIN64
    size_t idx = (size_t)addr >> page_shift;
    size_t end = ((size_t)addr + size + page_mask) >> page_shift;
    size_t i;
    void *ptr;

    assert( end <= pages_vprot_size << pages_vprot_shift );
    for (i = idx >> pages_vprot_shift; i < (end + pages_vprot_mask) >> pages_vprot_shift; i++)
    {
        if (pages_vprot[i]) continue;
        if ((ptr = anon_mmap_alloc( pages_vprot_mask + 1, PROT_READ | PROT_WRITE )) == MAP_FAILED)
        {
            ERR( "anon mmap error %s for vprot table, size %08lx\n", strerror(errno), pages_vprot_mask + 1 );
            return FALSE;
        }
        igx_vprot_l1_set_writable( 1 );
        pages_vprot[i] = ptr;
        igx_vprot_l1_set_writable( 0 );
        if (igx_vprot_diag())
            fprintf( stderr, "[iGameCX vprot-diag] alloc_pages_vprot: L1[%zu] = %p (addr=%p size=0x%zx)\n",
                     i, ptr, addr, size );
    }
#endif
    return TRUE;
}


static inline UINT64 maskbits( size_t idx )
{
    return ~(UINT64)0 << (idx & 63);
}

/***********************************************************************
 *           set_arm64ec_range
 */
static void set_arm64ec_range( const void *addr, size_t size )
{
    UINT64 *map = arm64ec_view->base;
    size_t idx = (size_t)addr >> page_shift;
    size_t end = ((size_t)addr + size + page_mask) >> page_shift;
    size_t pos = idx / 64;
    size_t end_pos = end / 64;

    if (end_pos > pos)
    {
        map[pos++] |= maskbits( idx );
        while (pos < end_pos) map[pos++] = ~(UINT64)0;
        if (end & 63) map[pos] |= ~maskbits( end );
    }
    else map[pos] |= maskbits( idx ) & ~maskbits( end );
}


/***********************************************************************
 *           clear_arm64ec_range
 */
static void clear_arm64ec_range( const void *addr, size_t size )
{
    UINT64 *map = arm64ec_view->base;
    size_t idx = (size_t)addr >> page_shift;
    size_t end = ((size_t)addr + size + page_mask) >> page_shift;
    size_t pos = idx / 64;
    size_t end_pos = end / 64;

    if (end_pos > pos)
    {
        map[pos++] &= ~maskbits( idx );
        while (pos < end_pos) map[pos++] = 0;
        if (end & 63) map[pos] &= maskbits( end );
    }
    else map[pos] &= ~maskbits( idx ) | maskbits( end );
}


/***********************************************************************
 *           compare_view
 *
 * View comparison function used for the rb tree.
 */
static int compare_view( const void *addr, const struct wine_rb_entry *entry )
{
    struct file_view *view = WINE_RB_ENTRY_VALUE( entry, struct file_view, entry );

    if (addr < view->base) return -1;
    if (addr > view->base) return 1;
    return 0;
}


/***********************************************************************
 *           get_prot_str
 */
static const char *get_prot_str( BYTE prot )
{
    static char buffer[6];
    buffer[0] = (prot & VPROT_COMMITTED) ? 'c' : '-';
    buffer[1] = (prot & VPROT_GUARD) ? 'g' : ((prot & VPROT_WRITEWATCH) ? 'H' : '-');
    buffer[2] = (prot & VPROT_READ) ? 'r' : '-';
    buffer[3] = (prot & VPROT_WRITECOPY) ? 'W' : ((prot & VPROT_WRITE) ? 'w' : '-');
    buffer[4] = (prot & VPROT_EXEC) ? 'x' : '-';
    buffer[5] = 0;
    return buffer;
}


/***********************************************************************
 *           get_unix_prot
 *
 * Convert page protections to protection for mmap/mprotect.
 */
static int get_unix_prot( BYTE vprot )
{
    int prot = 0;
    if ((vprot & VPROT_COMMITTED) && !(vprot & VPROT_GUARD))
    {
        if (vprot & VPROT_READ) prot |= PROT_READ;
        if (vprot & VPROT_WRITE) prot |= PROT_WRITE | PROT_READ;
        if (vprot & VPROT_WRITECOPY) prot |= PROT_WRITE | PROT_READ;
        if (vprot & VPROT_EXEC) prot |= PROT_EXEC | PROT_READ;
        if (vprot & VPROT_WRITEWATCH) prot &= ~PROT_WRITE;
    }
    if (!prot) prot = PROT_NONE;
    return prot;
}


/***********************************************************************
 *           dump_view
 */
static void dump_view( struct file_view *view )
{
    UINT i, count;
    char *addr = view->base;
    BYTE prot = get_page_vprot( addr );

    TRACE( "View: %p - %p %s", addr, addr + view->size - 1, get_prot_str(view->protect) );
    if (view->protect & VPROT_SYSTEM)
        TRACE( " (builtin image)\n" );
    else if (view->protect & VPROT_FREE_PLACEHOLDER)
        TRACE( " (placeholder)\n" );
    else if (view->protect & SEC_IMAGE)
        TRACE( " (image)\n" );
    else if (view->protect & SEC_FILE)
        TRACE( " (file)\n" );
    else if (view->protect & (SEC_RESERVE | SEC_COMMIT))
        TRACE( " (anonymous)\n" );
    else
        TRACE( " (valloc)\n");

    for (count = i = 1; i < view->size >> page_shift; i++, count++)
    {
        BYTE next = get_page_vprot( addr + (count << page_shift) );
        if (next == prot) continue;
        TRACE( "      %p - %p %s\n",
                 addr, addr + (count << page_shift) - 1, get_prot_str(prot) );
        addr += (count << page_shift);
        prot = next;
        count = 0;
    }
    if (count)
        TRACE( "      %p - %p %s\n",
                 addr, addr + (count << page_shift) - 1, get_prot_str(prot) );

    if (TRACE_ON(mem_areas)) dump_mem_areas();
}


/***********************************************************************
 *           VIRTUAL_Dump
 */
#ifdef WINE_VM_DEBUG
static void VIRTUAL_Dump(void)
{
    sigset_t sigset;
    struct file_view *view;

    TRACE( "Dump of all virtual memory views:\n" );
    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    WINE_RB_FOR_EACH_ENTRY( view, &views_tree, struct file_view, entry )
    {
        dump_view( view );
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
}
#endif


/***********************************************************************
 *           find_view
 *
 * Find the view containing a given address. virtual_mutex must be held by caller.
 *
 * PARAMS
 *      addr  [I] Address
 *
 * RETURNS
 *	View: Success
 *	NULL: Failure
 */
static struct file_view *find_view( const void *addr, size_t size )
{
    struct wine_rb_entry *ptr = views_tree.root;

    if ((const char *)addr + size < (const char *)addr) return NULL; /* overflow */

    while (ptr)
    {
        struct file_view *view = WINE_RB_ENTRY_VALUE( ptr, struct file_view, entry );

        if (view->base > addr) ptr = ptr->left;
        else if ((const char *)view->base + view->size <= (const char *)addr) ptr = ptr->right;
        else if ((const char *)view->base + view->size < (const char *)addr + size) break;  /* size too large */
        else return view;
    }
    return NULL;
}


/***********************************************************************
 *           is_write_watch_range
 */
static inline BOOL is_write_watch_range( const void *addr, size_t size )
{
    struct file_view *view = find_view( addr, size );
    return view && (view->protect & VPROT_WRITEWATCH);
}


/***********************************************************************
 *           find_view_range
 *
 * Find the first view overlapping at least part of the specified range.
 * virtual_mutex must be held by caller.
 */
static struct file_view *find_view_range( const void *addr, size_t size )
{
    struct wine_rb_entry *ptr = views_tree.root;

    while (ptr)
    {
        struct file_view *view = WINE_RB_ENTRY_VALUE( ptr, struct file_view, entry );

        if ((const char *)view->base >= (const char *)addr + size) ptr = ptr->left;
        else if ((const char *)view->base + view->size <= (const char *)addr) ptr = ptr->right;
        else return view;
    }
    return NULL;
}


/***********************************************************************
 *           find_view_inside_range
 *
 * Find first (resp. last, if top_down) view inside a range.
 * virtual_mutex must be held by caller.
 */
static struct wine_rb_entry *find_view_inside_range( void **base_ptr, void **end_ptr, int top_down )
{
    struct wine_rb_entry *first = NULL, *ptr = views_tree.root;
    void *base = *base_ptr, *end = *end_ptr;

    /* find the first (resp. last) view inside the range */
    while (ptr)
    {
        struct file_view *view = WINE_RB_ENTRY_VALUE( ptr, struct file_view, entry );
        if ((char *)view->base + view->size >= (char *)end)
        {
            end = min( end, view->base );
            ptr = ptr->left;
        }
        else if (view->base <= base)
        {
            base = max( (char *)base, (char *)view->base + view->size );
            ptr = ptr->right;
        }
        else
        {
            first = ptr;
            ptr = top_down ? ptr->right : ptr->left;
        }
    }

    *base_ptr = base;
    *end_ptr = end;
    return first;
}


/***********************************************************************
 *           try_map_free_area
 *
 * Try mmaping some expected free memory region, eventually stepping and
 * retrying inside it, and return where it actually succeeded, or NULL.
 */
static void* try_map_free_area( void *base, void *end, ptrdiff_t step,
                                void *start, size_t size, int unix_prot )
{
    while (start && base <= start && (char*)start + size <= (char*)end)
    {
        if (anon_mmap_tryfixed( start, size, unix_prot, 0 ) != MAP_FAILED) return start;
        TRACE( "Found free area is already mapped, start %p.\n", start );
        if (errno != EEXIST)
        {
            ERR( "mmap() error %s, range %p-%p, unix_prot %#x.\n",
                 strerror(errno), start, (char *)start + size, unix_prot );
            return NULL;
        }
        if ((step > 0 && (char *)end - (char *)start < step) ||
            (step < 0 && (char *)start - (char *)base < -step) ||
            step == 0)
            break;
        start = (char *)start + step;
    }

    return NULL;
}


/***********************************************************************
 *           map_free_area
 *
 * Find a free area between views inside the specified range and map it.
 * virtual_mutex must be held by caller.
 */
static void *map_free_area( void *base, void *end, size_t size, int top_down, int unix_prot, size_t align_mask )
{
    struct wine_rb_entry *first = find_view_inside_range( &base, &end, top_down );
    ptrdiff_t step = top_down ? -(align_mask + 1) : (align_mask + 1);
    void *start;

    if (top_down)
    {
        start = ROUND_ADDR( (char *)end - size, align_mask );
        if (start >= end || start < base) return NULL;

        while (first)
        {
            struct file_view *view = WINE_RB_ENTRY_VALUE( first, struct file_view, entry );
            if ((start = try_map_free_area( max( (char *)base, (char *)view->base + view->size ),
                                            (char *)start + size, step, start, size, unix_prot )))
                return start;
            start = ROUND_ADDR( (char *)view->base - size, align_mask );
            /* stop if remaining space is not large enough */
            if (!start || start >= end || start < base) return NULL;
            first = rb_prev( first );
        }
    }
    else
    {
        start = ROUND_ADDR( (char *)base + align_mask, align_mask );
        if (!start || start >= end || (char *)end - (char *)start < size) return NULL;

        while (first)
        {
            struct file_view *view = WINE_RB_ENTRY_VALUE( first, struct file_view, entry );
            if ((start = try_map_free_area( start, min( end, view->base ), step, start, size, unix_prot )))
                return start;
            start = ROUND_ADDR( (char *)view->base + view->size + align_mask, align_mask );
            /* stop if remaining space is not large enough */
            if (!start || start >= end || (char *)end - (char *)start < size) return NULL;
            first = rb_next( first );
        }
    }
    return try_map_free_area( base, end, step, start, size, unix_prot );
}


/***********************************************************************
 *           alloc_free_area
 *
 * Alloc memory from a free area inside the specified range.
 * virtual_mutex must be held by caller.
 */
static void *alloc_free_area( void *limit_low, void *limit_high, size_t size, int top_down,
                              int unix_prot, size_t align_mask )
{
    void *start, *end, *ptr = NULL;
    unsigned int area;

    limit_low = (void *)ROUND_SIZE( 0, limit_low, align_mask );
    limit_high = ROUND_ADDR( limit_high, host_page_mask );

    if (top_down)
    {
        end = limit_high;
        for (area = find_mem_area( end ); end > limit_low; end = mem_area_end( --area ))
        {
            if (mem_area_state( area ) != AREA_FREE) continue;
            start = ROUND_ADDR( (char *)mem_area_base( area ) + align_mask, align_mask );
            if (start >= end || (char *)end - (char *)start < size) continue;
            if ((ptr = map_free_area( start, end, size, top_down, unix_prot, align_mask ))) return ptr;
        }
    }
    else
    {
        start = limit_low;
        for (area = find_mem_area( start ); start < limit_high; start = mem_area_base( ++area ))
        {
            if (mem_area_state( area ) != AREA_FREE) continue;
            start = ROUND_ADDR( (char *)start + align_mask, align_mask );
            end = min( limit_high, mem_area_end( area ));
            if (start >= end || (char *)end - (char *)start < size) continue;
            if ((ptr = map_free_area( start, end, size, top_down, unix_prot, align_mask ))) return ptr;
        }
    }
    return NULL;
}

#ifndef _WIN64

/***********************************************************************
 *           free_reserved_memory
 *
 * Free reserved areas within a given range.
 */
static void free_reserved_memory( void *start, void *end )
{
    unsigned int area;

    assert( !((UINT_PTR)start & granularity_mask) );
    assert( !((UINT_PTR)end & granularity_mask) );

    for (area = find_mem_area( start ); start < end; start = mem_area_base( ++area ))
    {
        if (mem_area_state( area ) == AREA_RESERVED)
        {
            size_t size = (char *)min( end, mem_area_end( area )) - (char *)start;
            munmap( start, size );
            set_mem_area_state( start, size, AREA_FREE );
            area = find_mem_area( start );  /* area offsets have changed */
        }
    }
}


/***********************************************************************
 *           virtual_release_address_space
 *
 * Release some address space once we have loaded and initialized the app.
 */
static void virtual_release_address_space(void)
{
    low_range.end = (void *)0x20000000;
    free_reserved_memory( low_range.end, high_range.start );
}

#endif  /* _WIN64 */


/***********************************************************************
 *           unmap_area
 *
 * Unmap an area, or simply replace it by an empty mapping if it is
 * in a reserved area. virtual_mutex must be held by caller.
 */
static void unmap_area( void *start, size_t size )
{
    unsigned int area;
    void *end;

    assert( !((UINT_PTR)start & host_page_mask) );
    size = ROUND_SIZE( 0, size, host_page_mask );

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igx_probe_live_stack_overlap_vc( "unmap_area", start, size ))
    {
        char b[128]; int n = snprintf( b, sizeof(b),
            "[iGameCX STACK-GUARD] BLOCKED unmap_area over live stack start=%p size=0x%zx\n",
            start, size );
        (void)!write( 2, b, n );
        return;
    }
#endif
    end = (char *)start + size;

    for (area = find_mem_area( start ); start < end; start = mem_area_base( ++area ))
    {
        size_t size = (char *)min( end, mem_area_end( area )) - (char *)start;

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
        if (mem_area_state( area ) == AREA_FREE && igamecx_in_image_band( start, size ))
            anon_mmap_fixed( start, size, PROT_NONE, MAP_NORESERVE );
        else
#endif
        if (mem_area_state( area ) == AREA_FREE) munmap( start, size );
        else anon_mmap_fixed( start, size, PROT_NONE, MAP_NORESERVE );
    }
}


/***********************************************************************
 *           alloc_view
 *
 * Allocate a new view. virtual_mutex must be held by caller.
 */
static struct file_view *alloc_view(void)
{
    if (next_free_view)
    {
        struct file_view *ret = next_free_view;
        next_free_view = *(struct file_view **)ret;
        return ret;
    }
    if (view_block_start == view_block_end)
    {
        void *ptr = anon_mmap_alloc( view_block_size, PROT_READ | PROT_WRITE );
        if (ptr == MAP_FAILED) return NULL;
        view_block_start = ptr;
        view_block_end = view_block_start + view_block_size / sizeof(*view_block_start);
    }
    return view_block_start++;
}


/***********************************************************************
 *           free_view
 *
 * Free memory for view structure. virtual_mutex must be held by caller.
 */
static void free_view( struct file_view *view )
{
    *(struct file_view **)view = next_free_view;
    next_free_view = view;
}


/***********************************************************************
 *           unregister_view
 *
 * Remove view from the tree and update mem areas. virtual_mutex must be held by caller.
 */
static void unregister_view( struct file_view *view )
{
    mem_area_remove_view( view );
    wine_rb_remove( &views_tree, &view->entry );
}


/***********************************************************************
 *           delete_view
 *
 * Deletes a view. virtual_mutex must be held by caller.
 */
static void delete_view( struct file_view *view ) /* [in] View */
{
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    BOOL lent = igamecx_image_band_release && igamecx_in_image_band( view->base, view->size );
#endif
    if (!(view->protect & VPROT_SYSTEM)) unmap_area( view->base, view->size );
    reset_page_vprot( view->base, view->size );
    if (view->protect & VPROT_ARM64EC) clear_arm64ec_range( view->base, view->size );
    unregister_view( view );
    free_view( view );
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (lent && !find_view_range( igamecx_image_band_base, igamecx_image_band_size )) igamecx_image_band_release( igx_self_slot() );
#endif
}


/***********************************************************************
 *           register_view
 *
 * Add view to the tree and update mem areas. virtual_mutex must be held by caller.
 */
static void register_view( struct file_view *view )
{
    wine_rb_put( &views_tree, view->base, &view->entry );
    mem_area_add_view( view );
}


/***********************************************************************
 *           create_view
 *
 * Create a view. virtual_mutex must be held by caller.
 */
static NTSTATUS create_view( struct file_view **view_ret, void *base, size_t size, unsigned int vprot )
{
    struct file_view *view;

    assert( !((UINT_PTR)base & host_page_mask) );
    assert( !(size & page_mask) );

    /* Check for overlapping views. This can happen if the previous view
     * was a system view that got unmapped behind our back. In that case
     * we recover by simply deleting it. */

    while ((view = find_view_range( base, size )))
    {
        TRACE( "overlapping view %p-%p for %p-%p\n",
               view->base, (char *)view->base + view->size, base, (char *)base + size );
        assert( view->protect & VPROT_SYSTEM );
        delete_view( view );
    }

#ifdef _WIN64
    if (size >= 0x10000000 && igx_vprot_diag())
        fprintf( stderr, "[iGameCX vprot-diag] create_view: base=%p size=0x%zx vprot=0x%x (L1 %zu..%zu)\n",
                 base, size, vprot, ((size_t)base >> page_shift) >> pages_vprot_shift,
                 (((size_t)base + size) >> page_shift) >> pages_vprot_shift );
    igx_vprot_scan_all( "create_view", base, size );
#endif

    if (!(view = alloc_view()))
    {
        FIXME( "out of memory for %p-%p\n", base, (char *)base + size );
        return STATUS_NO_MEMORY;
    }

    view->base    = base;
    view->size    = size;
    view->protect = vprot;
    view->image_machine = 0;
    if (use_kernel_writewatch) vprot &= ~VPROT_WRITEWATCH;

    if (vprot & VPROT_COMMITTED)
    {
        if (!alloc_pages_vprot( base, size ))
        {
            free_view( view );
            return STATUS_NO_MEMORY;
        }
        set_page_vprot( base, size, vprot );
    }

    register_view( view );
    kernel_writewatch_register_range( view, view->base, view->size );

    *view_ret = view;
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           get_win32_prot
 *
 * Convert page protections to Win32 flags.
 */
static DWORD get_win32_prot( BYTE vprot, unsigned int map_prot )
{
    DWORD ret = VIRTUAL_Win32Flags[vprot & 0x0f];
    if (vprot & VPROT_GUARD) ret |= PAGE_GUARD;
    if (map_prot & SEC_NOCACHE) ret |= PAGE_NOCACHE;
    return ret;
}


/***********************************************************************
 *           get_vprot_flags
 *
 * Build page protections from Win32 flags.
 */
static NTSTATUS get_vprot_flags( DWORD protect, unsigned int *vprot, BOOL image )
{
    switch(protect & 0xff)
    {
    case PAGE_READONLY:
        *vprot = VPROT_READ;
        break;
    case PAGE_READWRITE:
        if (image)
            *vprot = VPROT_READ | VPROT_WRITECOPY;
        else
            *vprot = VPROT_READ | VPROT_WRITE;
        break;
    case PAGE_WRITECOPY:
        *vprot = VPROT_READ | VPROT_WRITECOPY;
        break;
    case PAGE_EXECUTE:
        *vprot = VPROT_EXEC;
        break;
    case PAGE_EXECUTE_READ:
        *vprot = VPROT_EXEC | VPROT_READ;
        break;
    case PAGE_EXECUTE_READWRITE:
        if (image)
            *vprot = VPROT_EXEC | VPROT_READ | VPROT_WRITECOPY;
        else
            *vprot = VPROT_EXEC | VPROT_READ | VPROT_WRITE;
        break;
    case PAGE_EXECUTE_WRITECOPY:
        *vprot = VPROT_EXEC | VPROT_READ | VPROT_WRITECOPY;
        break;
    case PAGE_NOACCESS:
        *vprot = 0;
        break;
    default:
        return STATUS_INVALID_PAGE_PROTECTION;
    }
    if (protect & PAGE_GUARD) *vprot |= VPROT_GUARD;
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           mprotect_exec
 *
 * Wrapper for mprotect, adds PROT_EXEC if forced by force_exec_prot
 */
static int igamecx_guest_mprotect( void *base, size_t size, int prot )
{
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    extern int (*g_igx_fex_mprotect_fn)(void *, size_t, int);
    if (g_igx_fex_mprotect_fn) return g_igx_fex_mprotect_fn( base, size, prot );
#endif
    return mprotect( base, size, prot );
}

static const struct file_view *igamecx_host_nx_view( const void *base, size_t size )
{
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    const struct file_view *view;
    if (!size || ((UINT_PTR)base & host_page_mask) || (size & host_page_mask)) return NULL;
    view = find_view_range( base, size );
    if (!view || (view->protect & VPROT_ARM64EC)) return NULL;
    if ((UINT_PTR)base + size > (((UINT_PTR)view->base + view->size + host_page_mask) & ~host_page_mask)) return NULL;
    if (view->protect & SEC_IMAGE)
        return view->image_machine == IMAGE_FILE_MACHINE_I386 || view->image_machine == IMAGE_FILE_MACHINE_AMD64 ? view : NULL;
#if TARGET_OS_IPHONE && !TARGET_OS_SIMULATOR
    return view;
#endif
#endif
    return NULL;
}

static inline int mprotect_exec( void *base, size_t size, int unix_prot )
{
    int r;
    BOOL host_nx = igamecx_host_nx_view( base, size ) != NULL;
    if (host_nx) unix_prot &= ~PROT_EXEC;
    if (write_exec_disallowed && (unix_prot & PROT_WRITE)) unix_prot &= ~PROT_EXEC;
#if defined(__APPLE__) && TARGET_OS_IPHONE
    if ((unix_prot & PROT_EXEC) && (unix_prot & PROT_WRITE))
        unix_prot &= ~PROT_EXEC;
#endif
    if (!host_nx && force_exec_prot && (unix_prot & PROT_READ) && !(unix_prot & PROT_EXEC))
    {
        TRACE( "forcing exec permission on %p-%p\n", base, (char *)base + size - 1 );
        if (!igamecx_guest_mprotect( base, size, unix_prot | PROT_EXEC )) return 0;
        /* exec + write may legitimately fail, in that case fall back to write only */
#if defined(__APPLE__) && defined(IGAMECX_MACOS_NATIVE)
#else
        if (!(unix_prot & PROT_WRITE)) return -1;
#endif
    }

    r = igamecx_guest_mprotect( base, size, unix_prot );
#if defined(__APPLE__) && defined(IGAMECX_MACOS_NATIVE)
    if (r && errno == EACCES && (unix_prot & PROT_EXEC))
    {
        r = igamecx_guest_mprotect( base, size, unix_prot & ~PROT_EXEC );
        igamecx_p6_66_mprotect_trace( "mprotect_exec.drop_exec", base, size,
                                      unix_prot & ~PROT_EXEC, r ? "FAIL" : "ok" );
    }
#endif
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    igamecx_p6_66_mprotect_trace( "mprotect_exec", base, size, unix_prot,
                                  r ? "FAIL" : "ok" );
#endif
    return r;
}


#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static int g_p6_68_init = 0, g_p6_68_en = 0, g_p6_68_tr = 0;
static void igamecx_p6_68_init( void )
{
    const char *e1 = getenv( "IGAMECX_P6_68_SKIP_UNCOMMITTED_PROT_NONE" );
    const char *e2 = getenv( "IGAMECX_P6_68_SKIP_UNCOMMITTED_PROT_NONE_TRACE" );
    g_p6_68_en = (e1 && *e1 && *e1 != '0') ? 1 : 0;
    g_p6_68_tr = (e2 && *e2 && *e2 != '0') ? 1 : 0;
    g_p6_68_init = 1;
    if (g_p6_68_en)
        fprintf( stderr, "[iGameCX P6-68] skip-uncommitted-PROT_NONE enabled (trace=%d)\n",
                 g_p6_68_tr );
}

static int igamecx_p6_68_page_skippable( char *page, BYTE vprot )
{
    struct file_view *view;

    if (vprot & VPROT_COMMITTED) return 0;
    if (vprot & VPROT_GUARD)     return 0;
    view = find_view( page, host_page_size );
    if (!view) return 0;
    if (view->protect & VPROT_SYSTEM) return 0;
    if (!is_view_valloc( view )) return 0;
    return 1;
}

static int igx_stack_canary_env(void);
static void igamecx_txm_diag_region( const char *where, const void *page, int want_prot, int saved_errno );
static int igamecx_txm_pe_is_installed( const char *addr );
static int mprotect_exec_or_skip( char *base, size_t size, int unix_prot,
                                  BYTE set, BYTE clear )
{
    char *p, *run_base;
    size_t pages, i, run_pages;
    int sub_skip;

    if (!g_p6_68_init) igamecx_p6_68_init();
    if (!g_p6_68_en)              return mprotect_exec( base, size, unix_prot );
    if (unix_prot != PROT_NONE)   return mprotect_exec( base, size, unix_prot );
    if (set != 0 || clear != 0)   return mprotect_exec( base, size, unix_prot );

    pages = size / host_page_size;
    if (!pages) return mprotect_exec( base, size, unix_prot );

    p = base;
    i = 0;
    while (i < pages)
    {
        run_base = p + i * host_page_size;
        sub_skip = igamecx_p6_68_page_skippable( run_base, get_host_page_vprot( run_base ) );
        run_pages = 1;
        while (i + run_pages < pages)
        {
            char *next_page = p + (i + run_pages) * host_page_size;
            int next_skip = igamecx_p6_68_page_skippable( next_page,
                                                          get_host_page_vprot( next_page ) );
            if (next_skip != sub_skip) break;
            run_pages++;
        }
        if (sub_skip)
        {
            if (g_p6_68_tr)
            {
                char *re = run_base + run_pages * host_page_size;
                BYTE vp0 = get_host_page_vprot( run_base );
                fprintf( stderr,
                         "[iGameCX P6-68 SKIP] base=0x%lx end=0x%lx size=0x%lx vprot=0x%x"
                         " view=valloc reason=uncommitted_reserve\n",
                         (unsigned long)(uintptr_t)run_base,
                         (unsigned long)(uintptr_t)re,
                         (unsigned long)(run_pages * host_page_size),
                         (unsigned)vp0 );
            }
        }
        else
        {
            if (igx_stack_canary_env())
            {
                volatile uint64_t *sp_now;
                uint64_t snap[64];
                unsigned k;
                __asm__ volatile("mov %0, sp" : "=r"(sp_now));
                for (k = 0; k < 64; k++) snap[k] = sp_now[k];
                if (mprotect_exec( run_base, run_pages * host_page_size, unix_prot ))
                    return -1;
                for (k = 0; k < 64; k++)
                {
                    if (sp_now[k] != snap[k])
                    {
                        char b[220];
                        int nn = snprintf( b, sizeof(b),
                            "[iGameCX DEEP-CANARY] CORRUPT sp=%p +0x%x before=0x%llx after=0x%llx "
                            "(zero=%d) run_base=%p size=0x%lx tid=%p\n",
                            (void *)sp_now, k * 8,
                            (unsigned long long)snap[k], (unsigned long long)sp_now[k],
                            (int)(sp_now[k] == 0), run_base,
                            (unsigned long)(run_pages * host_page_size),
                            (void *)(uintptr_t)pthread_self() );
                        if (nn > 0) (void)!write( 2, b, nn );
                    }
                }
            }
            else if (mprotect_exec( run_base, run_pages * host_page_size, unix_prot ))
                return -1;
        }
        i += run_pages;
    }
    return 0;
}
#endif


#define IGX_SAVED_LR() (((void *volatile *)__builtin_frame_address(0))[1])
static int igx_stack_canary_env(void)
{
    static int v = -1;
    if (v < 0) { const char *e = getenv( "IGAMECX_STACK_CANARY" ); v = (e && *e == '1'); }
    return v;
}
static void igx_stack_canary_report( const char *site, void *ra0, void *ra1, void *fp,
                                     const void *base, size_t size, unsigned int extra )
{
    char b[200];
    uint64_t *w;
    int i, n;
    n = snprintf( b, sizeof(b),
        "[iGameCX STACK-CANARY] CORRUPT %s ra_entry=%p ra_exit=%p fp=%p target=[%p..%p) extra=0x%x\n",
        site, ra0, ra1, fp, base, (const char *)base + size, extra );
    if (n > 0) (void)!write( 2, b, n );
    w = (uint64_t *)((uintptr_t)fp & ~7ULL);
    for (i = -8; i < 16; i++)
    {
        n = snprintf( b, sizeof(b), "[iGameCX STACK-CANARY]   fp%+d=0x%llx\n",
                      i * 8, (unsigned long long)w[i] );
        if (n > 0) (void)!write( 2, b, n );
    }
}

/***********************************************************************
 *           mprotect_range
 *
 * Call mprotect on a page range, applying the protections from the per-page byte.
 */
#define IGX_CANARY_RET( site, val, b, s, x ) \
    do { \
        if (igx_ra0_ && igx_ra0_ != IGX_SAVED_LR()) \
            igx_stack_canary_report( (site), igx_ra0_, IGX_SAVED_LR(), \
                                     __builtin_frame_address(0), (b), (s), (x) ); \
        return (val); \
    } while (0)

#if defined(__APPLE__) && TARGET_OS_IPHONE
static void (*igx_victim_enter_fn)(unsigned long long);
static void (*igx_victim_exit_fn)(unsigned long long);
static int  igx_victim_resolved;
static void igx_victim_resolve(void)
{
    if (igx_victim_resolved) return;
    igx_victim_resolved = 1;
    igx_victim_enter_fn = dlsym( RTLD_DEFAULT, "igamecx_hwwatch_victim_enter" );
    igx_victim_exit_fn  = dlsym( RTLD_DEFAULT, "igamecx_hwwatch_victim_exit" );
}
static void igx_victim_cleanup( void **fp )
{
    if (igx_victim_exit_fn) igx_victim_exit_fn( (unsigned long long)(uintptr_t)*fp );
}
#define IGX_VICTIM_TRACK() \
    void *igx_vfp_ __attribute__((cleanup(igx_victim_cleanup))) = __builtin_frame_address(0); \
    do { igx_victim_resolve(); \
         if (igx_victim_enter_fn) igx_victim_enter_fn( (unsigned long long)(uintptr_t)igx_vfp_ ); \
    } while (0)
#else
#define IGX_VICTIM_TRACK() do { } while (0)
#endif

static int mprotect_range_body( void *base, size_t size, BYTE set, BYTE clear )
{
    size_t i, count;
    char *addr = ROUND_ADDR( base, host_page_mask );
    int prot, next;
    BYTE vprot;
    const struct file_view *nx_view, *next_nx_view;
    void *igx_ra0_ = igx_stack_canary_env() ? IGX_SAVED_LR() : NULL;

    size = ROUND_SIZE( base, size, host_page_mask );
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_p6_66_mprotect_trace_enabled())
    {
        char e[64];
        snprintf( e, sizeof(e), "set=0x%x clear=0x%x", (unsigned)set, (unsigned)clear );
        igamecx_p6_66_mprotect_trace( "mprotect_range", addr, size, -1, e );
    }
#define IGX_FLUSH(a, s, pr) mprotect_exec_or_skip( (a), (s), (pr), set, clear )
#else
#define IGX_FLUSH(a, s, pr) mprotect_exec( (a), (s), (pr) )
#endif

    vprot = get_host_page_vprot( addr );
    prot = get_unix_prot( (vprot & ~clear) | set );
    nx_view = igamecx_host_nx_view( addr, host_page_size );
    for (count = i = 1; i < size / host_page_size; i++, count++)
    {
        vprot = get_host_page_vprot( addr + count * host_page_size );
        next = get_unix_prot( (vprot & ~clear) | set );
        next_nx_view = igamecx_host_nx_view( addr + count * host_page_size, host_page_size );
        if (next == prot && next_nx_view == nx_view) continue;
        if (IGX_FLUSH( addr, count * host_page_size, prot ))
            IGX_CANARY_RET( "mprotect_range_body", -1, base, size, ((unsigned int)set << 8) | clear );
        addr += count * host_page_size;
        prot = next;
        nx_view = next_nx_view;
        count = 0;
    }
    {
        int igx_r_ = IGX_FLUSH( addr, count * host_page_size, prot );
        IGX_CANARY_RET( "mprotect_range_body", igx_r_, base, size, ((unsigned int)set << 8) | clear );
    }
#undef IGX_FLUSH
}

static int mprotect_range( void *base, size_t size, BYTE set, BYTE clear )
{
    int ret;
    void *ra0, *ra1;
    if (!igx_stack_canary_env()) return mprotect_range_body( base, size, set, clear );
    ra0 = IGX_SAVED_LR();
    ret = mprotect_range_body( base, size, set, clear );
    ra1 = IGX_SAVED_LR();
    if (ra0 != ra1)
        igx_stack_canary_report( "mprotect_range", ra0, ra1, __builtin_frame_address(0),
                                 base, size, ((unsigned int)set << 8) | clear );
    return ret;
}


/***********************************************************************
 *           set_vprot
 *
 * Change the protection of a range of pages.
 */
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static int igx_probe_stack_overlap( const char *site, const void *base, size_t size )
{
    if (!getenv( "IGAMECX_STACK_PROBE" )) return 0;
    void *top = pthread_get_stackaddr_np( pthread_self() );
    size_t ssz = pthread_get_stacksize_np( pthread_self() );
    if (!top || !ssz) return 0;
    const char *slo = (const char *)top - ssz, *shi = (const char *)top;
    const char *tlo = (const char *)base, *thi = (const char *)base + size;
    if (tlo < shi && thi > slo)
    {
        char onstack; void *cursp = &onstack;
        char buf[256];
        int n = snprintf( buf, sizeof(buf),
                          "[iGameCX STACK-OVERLAP] %s target=[%p..%p) OVERLAPS live pthread stack=[%p..%p) sp=%p tid=%p\n",
                          site, base, (const void *)thi, (const void *)slo, (const void *)shi, cursp,
                          (void *)pthread_self() );
        (void)!write( 2, buf, n );
        return 1;
    }
    return 0;
}
#endif

static BOOL set_vprot_body( struct file_view *view, void *base, size_t size, BYTE vprot )
{
    void *igx_ra0_ = igx_stack_canary_env() ? IGX_SAVED_LR() : NULL;
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    static int igx_stack_probe = -1;
    if (igx_stack_probe < 0) igx_stack_probe = getenv( "IGAMECX_STACK_PROBE" ) != NULL;
    if (igx_stack_probe)
        igx_probe_stack_overlap( "set_vprot", base, size );
#endif
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_p6_66_mprotect_trace_enabled())
    {
        char e[96];
        snprintf( e, sizeof(e), "vprot=0x%x view_prot=0x%x committed=%d",
                  (unsigned)vprot, (unsigned)view->protect,
                  (vprot & VPROT_COMMITTED) ? 1 : 0 );
        igamecx_p6_66_mprotect_trace( "set_vprot.enter", base, size, -1, e );
    }
#endif
    if (!use_kernel_writewatch && view->protect & VPROT_WRITEWATCH)
    {
        set_page_vprot_default( base, size, vprot | VPROT_WRITEWATCH );
        /* each page may need different protections depending on write watch flag */
        set_page_vprot_bits( base, size, vprot & ~VPROT_WRITEWATCH, ~vprot & ~VPROT_WRITEWATCH );
    }
    else
    {
        if (enable_write_exceptions && is_vprot_exec_write( vprot )) vprot |= VPROT_WRITEWATCH;
        else if (use_kernel_writewatch && view->protect & VPROT_WRITEWATCH) vprot &= ~VPROT_WRITEWATCH;
        set_page_vprot( base, size, vprot );
    }
#if defined(__APPLE__) && TARGET_OS_IPHONE
    {
        char *p = ROUND_ADDR( base, host_page_mask );
        SIZE_T s = ROUND_SIZE( base, size, host_page_mask );
        SIZE_T i;
        for (i = 0; i < s / host_page_size; i++)
        {
            char *page = p + i * host_page_size;
            BYTE host_vprot;
            int prot;
            if (igamecx_txm_pe_is_installed( page )) continue;
            host_vprot = get_host_page_vprot( page );
            prot = get_unix_prot( host_vprot );
            if (igamecx_host_nx_view( page, host_page_size )) prot &= ~PROT_EXEC;
            if ((prot & PROT_WRITE) && (prot & PROT_EXEC))
            {
                if (vprot & (VPROT_WRITE | VPROT_WRITECOPY))
                    prot &= ~PROT_EXEC;
                else if (vprot & VPROT_EXEC)
                    prot &= ~PROT_WRITE;
                else
                    prot &= ~PROT_EXEC;
            }
            {
                int r = igamecx_guest_mprotect( page, host_page_size, prot );
                {
                    char e[64];
                    snprintf( e, sizeof(e), "host_vprot=0x%x %s",
                              (unsigned)host_vprot, r ? "FAIL" : "ok" );
                    igamecx_p6_66_mprotect_trace( "set_vprot.ios_page", page,
                                                  host_page_size, prot, e );
                }
                if (r)
                {
                    int saved_errno = errno;
                    if (prot & PROT_EXEC)
                    {
                        static unsigned long igx_svf;
                        if (++igx_svf <= 16)
                            igamecx_txm_diag_region( "set_vprot-exec-fail", page, prot, saved_errno );
                    }
                    IGX_CANARY_RET( "set_vprot_body", FALSE, base, size, vprot );
                }
            }
        }
        IGX_CANARY_RET( "set_vprot_body", TRUE, base, size, vprot );
    }
#else
    {
        BOOL igx_r_ = !mprotect_range( base, size, 0, 0 );
        IGX_CANARY_RET( "set_vprot_body", igx_r_, base, size, vprot );
    }
#endif
}

static BOOL set_vprot( struct file_view *view, void *base, size_t size, BYTE vprot )
{
    BOOL ret;
    void *ra0, *ra1;
    if (!igx_stack_canary_env()) return set_vprot_body( view, base, size, vprot );
    ra0 = IGX_SAVED_LR();
    ret = set_vprot_body( view, base, size, vprot );
    ra1 = IGX_SAVED_LR();
    if (ra0 != ra1)
        igx_stack_canary_report( "set_vprot", ra0, ra1, __builtin_frame_address(0),
                                 base, size, vprot );
    return ret;
}


/***********************************************************************
 *           set_protection
 *
 * Set page protections on a range of pages
 */
static NTSTATUS set_protection( struct file_view *view, void *base, SIZE_T size, ULONG protect )
{
    unsigned int vprot;
    NTSTATUS status;

    if ((status = get_vprot_flags( protect, &vprot, view->protect & SEC_IMAGE ))) return status;
    if (is_view_valloc( view ))
    {
        if (vprot & VPROT_WRITECOPY) return STATUS_INVALID_PAGE_PROTECTION;
    }
    else
    {
        BYTE access = vprot & (VPROT_READ | VPROT_WRITE | VPROT_EXEC);
        if ((view->protect & access) != access) return STATUS_INVALID_PAGE_PROTECTION;
    }

    if (!alloc_pages_vprot( base, size )) return STATUS_NO_MEMORY;
    if (!set_vprot( view, base, size, vprot | VPROT_COMMITTED ))
    {
#if defined(__APPLE__) && defined(IGAMECX_MACOS_NATIVE)
        ERR( "igamecx-setprot: ACCESS_DENIED base=%p size=%zx view{base=%p size=%zx protect=%x} req_vprot=%x errno=%d(%s)\n",
             base, size, view->base, view->size, view->protect, vprot, errno, strerror(errno) );
#endif
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           commit_arm64ec_map
 *
 * Make sure that the pages corresponding to the address range of the view
 * are committed in the ARM64EC code map.
 */
static void commit_arm64ec_map( struct file_view *view )
{
    size_t start = ((size_t)view->base >> page_shift) / 8;
    size_t end = (((size_t)view->base + view->size) >> page_shift) / 8;
    size_t size = ROUND_SIZE( start, end + 1 - start, page_mask );
    void *base = ROUND_ADDR( (char *)arm64ec_view->base + start, page_mask );

    view->protect |= VPROT_ARM64EC;
    set_vprot( arm64ec_view, base, size, VPROT_READ | VPROT_WRITE | VPROT_COMMITTED );
}


/***********************************************************************
 *           update_write_watches
 */
static void update_write_watches( void *base, size_t size, size_t accessed_size )
{
    TRACE( "updating watch %p-%p-%p\n", base, (char *)base + accessed_size, (char *)base + size );
    /* clear write watch flag on accessed pages */
    set_page_vprot_bits( base, accessed_size, 0, VPROT_WRITEWATCH );
    /* restore page protections on the entire range */
    mprotect_range( base, size, 0, 0 );
}


/***********************************************************************
 *           reset_write_watches
 *
 * Reset write watches in a memory range.
 */
static void reset_write_watches( void *base, SIZE_T size )
{
    if (use_kernel_writewatch)
    {
        kernel_writewatch_reset( base, size );
        if (!enable_write_exceptions) return;
        if (!set_page_vprot_exec_write_protect( base, size )) return;
    }
    else set_page_vprot_bits( base, size, VPROT_WRITEWATCH, 0 );

    mprotect_range( base, size, 0, 0 );
}


/***********************************************************************
 *           map_anon_area
 *
 * Try to map some space with an anon mmap.
 * virtual_mutex must be held by caller.
 */
static void *map_anon_area( size_t size, int unix_prot, size_t align_mask )
{
    size_t total_size = size + align_mask + 1;
    void *ptr = anon_mmap_alloc( total_size, unix_prot );

    if (ptr == MAP_FAILED) return ptr;
    if ((ULONG_PTR)ptr & align_mask)
    {
        size_t extra = align_mask + 1 - ((ULONG_PTR)ptr & align_mask);
        munmap( ptr, extra );
        ptr = (char *)ptr + extra;
        total_size -= extra;
    }
    if (total_size > size) munmap( (char *)ptr + size, total_size - size );
    return ptr;
}

static int igamecx_probe_region( char *addr, char **rbase, char **rend )
{
#ifdef __APPLE__
    vm_address_t a = (vm_address_t)(uintptr_t)addr;
    vm_size_t sz = 0;
    vm_region_basic_info_data_64_t bi;
    mach_msg_type_number_t cnt = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t obj = MACH_PORT_NULL;
    kern_return_t kr = vm_region_64( mach_task_self(), &a, &sz, VM_REGION_BASIC_INFO_64,
                                     (vm_region_info_t)&bi, &cnt, &obj );
    if (kr == KERN_INVALID_ADDRESS) return 0;
    if (kr != KERN_SUCCESS || !sz || a + sz < a) return -1;
    *rbase = (char *)(uintptr_t)a;
    *rend = (char *)(uintptr_t)(a + sz);
    return 1;
#else
    return -1;
#endif
}

static void *igamecx_probe_alloc( void *start, void *end, size_t size, int unix_prot,
                                  size_t align_mask, int top_down )
{
    static char *cursor;
    const size_t step = align_mask + 1;
    char *lo = ROUND_ADDR( (char *)start + align_mask, align_mask );
    char *hi = ROUND_ADDR( end, align_mask ), *cand;
    int pass;

    if (hi <= lo || (size_t)(hi - lo) < size) return MAP_FAILED;
    for (pass = 0; pass < 2; pass++)
    {
        if (top_down)
        {
            char *from = (pass || !cursor || cursor > hi || cursor < lo + size) ? hi : cursor;
            for (cand = from - size; cand >= lo && (char *)cand + size <= hi; )
            {
                size_t dec = step;
                char *rbase, *rend;
                void *p = mmap( cand, size, unix_prot, MAP_PRIVATE | MAP_ANON, -1, 0 );
                if (p == cand) { cursor = cand; return p; }
                if (p != MAP_FAILED) munmap( p, size );
                if (igamecx_probe_region( cand, &rbase, &rend ) > 0 && rbase < cand + size)
                {
                    size_t need = (size_t)(cand + size - rbase);
                    dec = (need + step - 1) / step * step;
                }
                if ((size_t)(cand - lo) < dec) break;
                cand -= dec;
            }
        }
        else
        {
            char *from = (pass || !cursor || cursor < lo || cursor > hi) ? lo : cursor;
            char *free_below = NULL;
            int none_above = 0;
            for (cand = from; cand + size <= hi; )
            {
                size_t inc = step;
                char *rbase, *rend;
                int rc;
                void *p = mmap( cand, size, unix_prot, MAP_PRIVATE | MAP_ANON, -1, 0 );
                if (p == cand) { cursor = cand + size; return p; }
                if (p != MAP_FAILED) munmap( p, size );
                if (none_above || (free_below && cand + size <= free_below)) rc = -1;
                else
                {
                    rc = igamecx_probe_region( cand, &rbase, &rend );
                    if (!rc) none_above = 1;
                    else if (rc > 0 && rbase >= cand + size) free_below = rbase;
                }
                if (rc > 0 && rbase < cand + size)
                {
                    size_t need = (size_t)(rend - cand);
                    inc = (need + step - 1) / step * step;
                    if ((size_t)(hi - cand) < inc) break;
                }
                cand += inc;
            }
        }
        if (!cursor) break;
    }
    return MAP_FAILED;
}

static void igamecx_report_anon_failure( size_t view_size, int unix_prot, void *start, void *end,
                                         size_t align_mask, int top_down )
{
    static unsigned igx_fail_n;
    unsigned n = ++igx_fail_n;

    if (n <= 8 || (n % 100000) == 0)
    {
        ERR( "anon mmap error %s, size %p, unix_prot %#x  [#%u]"
             " window=[%p,%p) align_mask=%p top_down=%d\n",
             strerror(errno), (void *)view_size, unix_prot, n,
             start, end, (void *)align_mask, top_down );
        if (n == 1 || (n % 100000) == 0)
            igamecx_vm_window_report( "map_view-ENOMEM",
                                      (unsigned long long)(uintptr_t)start,
                                      (unsigned long long)(uintptr_t)end,
                                      (unsigned long long)view_size,
                                      (unsigned long long)align_mask );
    }
}


/***********************************************************************
 *           map_reserved_area
 *
 * Try to map some space inside a reserved area.
 * virtual_mutex must be held by caller.
 */
static void *map_reserved_area( void *limit_low, void *limit_high, size_t size, int top_down,
                                int unix_prot, size_t align_mask )
{
    void *start, *end, *ptr = NULL;
    unsigned int area;

    limit_low = (void *)ROUND_SIZE( 0, limit_low, align_mask );
    limit_high = ROUND_ADDR( limit_high, host_page_mask );

    if (top_down)
    {
        end = limit_high;
        for (area = find_mem_area( end ); end > limit_low; end = mem_area_end( --area ))
        {
            if (mem_area_state( area ) != AREA_RESERVED) continue;
            start = ROUND_ADDR( (char *)mem_area_base( area ) + align_mask, align_mask );
            if (!igamecx_guest_window_clip( &start, &end, limit_low, limit_high )) continue;
            if (start >= end || (char *)end - (char *)start < size) continue;
            ptr = ROUND_ADDR( (char *)end - size, align_mask );
            break;
        }
    }
    else
    {
        start = limit_low;
        for (area = find_mem_area( start ); start < limit_high; start = mem_area_base( ++area ))
        {
            if (mem_area_state( area ) != AREA_RESERVED) continue;
            start = ROUND_ADDR( (char *)start + align_mask, align_mask );
            end = min( limit_high, mem_area_end( area ));
            if (!igamecx_guest_window_clip( &start, &end, limit_low, limit_high )) continue;
            if (start >= end || (char *)end - (char *)start < size) continue;
            ptr = start;
            break;
        }
    }
    if (ptr && anon_mmap_fixed( ptr, size, unix_prot, 0 ) != ptr) ptr = NULL;
    return ptr;
}

/***********************************************************************
 *           alloc_reserved_area
 *
 * Allocate memory from a reserved area.
 * virtual_mutex must be held by caller.
 */
static void *alloc_reserved_area( void *limit_low, void *limit_high, size_t size, int top_down,
                                  int unix_prot, size_t align_mask )
{
#ifdef _WIN64
    const size_t reserve_size = limit_4g;
    void *ret;
    unsigned int area;

    if (size >= reserve_size) return NULL;

    if (top_down) for (;;)
    {
        static void *hint = (void *)~0ul;
        void *low = max( limit_low, high_range.start );
        void *high = min( limit_high, high_range.end );

        if (high <= low_range.end) break;
        if (high <= limit_low) break;

        if ((ret = map_reserved_area( low, min( high, hint ), size, top_down, unix_prot, align_mask )))
            return ret;
        if (high_range.end > hint &&
            (ret = map_reserved_area( low, high, size, top_down, unix_prot, align_mask )))
            return ret;

        if (limit_high < high_range.start) return NULL;
        if (limit_low >= high_range.start) return NULL;
        if ((UINT_PTR)high_range.start <= (UINT_PTR)host_addr_space_limit / 2) return NULL;

        TRACE( "reserving %p-%p\n", (char *)high_range.start - reserve_size, high_range.start );
        reserve_area( (char *)high_range.start - reserve_size, high_range.start );
        area = find_mem_area( high_range.start );
        hint = mem_area_end( area );
        high_range.start = (char *)high_range.start - reserve_size;
    }
    else for (;;)
    {
        static void *hint;
        void *low = max( limit_low, low_range.start );
        void *high = min( limit_high, low_range.end );

        if (low >= high_range.start) break;
        if (low >= limit_high) break;

        if ((ret = map_reserved_area( max( low, hint), high, size, top_down, unix_prot, align_mask )))
            return ret;
        if (low_range.start < hint &&
            (ret = map_reserved_area( low, high, size, top_down, unix_prot, align_mask )))
            return ret;

        if (limit_low > low_range.end) return NULL;
        if (limit_high <= low_range.end) return NULL;
        if ((UINT_PTR)low_range.end >= (UINT_PTR)host_addr_space_limit / 2) return NULL;

        TRACE( "reserving %p-%p\n", low_range.end, (char *)low_range.end + reserve_size );
        reserve_area( low_range.end, (char *)low_range.end + reserve_size );
        area = find_mem_area( low_range.end );
        hint = mem_area_base( area );
        low_range.end = (char *)low_range.end + reserve_size;
    }
#else
    if (top_down)
    {
        if (limit_high == user_space_limit) limit_high = high_range.end;
    }
    else
    {
        if (limit_low == address_space_start) limit_low = low_range.start;
    }
#endif
    return map_reserved_area( limit_low, limit_high, size, top_down, unix_prot, align_mask );
}


/***********************************************************************
 *           map_fixed_area
 *
 * Map a memory area at a fixed address.
 * virtual_mutex must be held by caller.
 */
static int igamecx_fixed_map_trace(void)
{
    static int t = -1;
    if (t < 0) t = getenv( "IGAMECX_FIXED_MAP_TRACE" ) ? 1 : 0;
    return t;
}

#if defined(__APPLE__) && !TARGET_OS_IPHONE
static void igamecx_dump_host_range( const char *why, void *base, size_t size )
{
    mach_vm_address_t addr = (mach_vm_address_t)(uintptr_t)base;
    const mach_vm_address_t end = addr + size;
    int printed = 0;

    fprintf( stderr, "[iGameCX P6-198 FIXEDMAP] host range census for %s %p-%p:\n",
             why, base, (char *)base + size );
    while (addr < end && printed < 24)
    {
        mach_vm_size_t vmsize = 0;
        vm_region_submap_short_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_SUBMAP_SHORT_INFO_COUNT_64;
        natural_t depth = 0;
        kern_return_t kr = mach_vm_region_recurse( mach_task_self(), &addr, &vmsize, &depth,
                                                   (vm_region_recurse_info_t)&info, &count );
        if (kr != KERN_SUCCESS) break;
        if (addr >= end) break;
        fprintf( stderr, "    %016llx-%016llx prot=%c%c%c max=%c%c%c tag=%u share=%u\n",
                 (unsigned long long)addr, (unsigned long long)(addr + vmsize),
                 (info.protection & VM_PROT_READ) ? 'r' : '-',
                 (info.protection & VM_PROT_WRITE) ? 'w' : '-',
                 (info.protection & VM_PROT_EXECUTE) ? 'x' : '-',
                 (info.max_protection & VM_PROT_READ) ? 'r' : '-',
                 (info.max_protection & VM_PROT_WRITE) ? 'w' : '-',
                 (info.max_protection & VM_PROT_EXECUTE) ? 'x' : '-',
                 (unsigned)info.user_tag, (unsigned)info.share_mode );
        ++printed;
        addr += vmsize;
    }
    if (!printed)
        fprintf( stderr, "    (no host region inside the interval -- the refusal did not come "
                 "from an existing host mapping)\n" );
}
#else
static void igamecx_dump_host_range( const char *why, void *base, size_t size )
{
    (void)why; (void)base; (void)size;
}
#endif

static NTSTATUS map_fixed_area( void *base, size_t size, int unix_prot )
{
    unsigned int area, start_area;
    NTSTATUS status;
    char *start, *end = (char *)base + ROUND_SIZE( 0, size, host_page_mask );

    if ((UINT_PTR)base & host_page_mask)
    {
        if (igamecx_fixed_map_trace())
            fprintf( stderr, "[iGameCX P6-198 FIXEDMAP] REFUSED base=%p size=%zx reason=UNALIGNED "
                     "(host_page_mask=%zx)\n", base, size, (size_t)host_page_mask );
        return STATUS_CONFLICTING_ADDRESSES;
    }
    if (igamecx_in_image_band( base, size ) && !find_view_range( base, size ))
    {
        if (igamecx_image_band_claim &&
            (!igamecx_image_band_wanted || !igamecx_image_band_claim( igx_self_slot() ))) return STATUS_CONFLICTING_ADDRESSES;
        start = base;
        if (anon_mmap_fixed( start, end - start, unix_prot, 0 ) == MAP_FAILED) goto failed;
        if (igamecx_fixed_map_trace())
            fprintf( stderr, "[iGameCX P6-198 FIXEDMAP] granted %p+%zx from the host-held "
                     "image band\n", base, size );
        return STATUS_SUCCESS;
    }

    start_area = find_mem_area( base );
    for (start = base, area = start_area; start < end; start = mem_area_base( ++area ))
        if (mem_area_state( area ) == AREA_BLOCKED) return STATUS_CONFLICTING_ADDRESSES;

    for (area = start_area; (char *)mem_area_base(area) < end; area++)
    {
        if (mem_area_state( area ) != AREA_ALLOCATED) continue;
        /* if any part of the range is allocated, we need a (slower) explicit check for views */
        if (find_view_range( base, size )) return STATUS_CONFLICTING_ADDRESSES;
        break;
    }

    for (start = base, area = start_area; start < end; start = mem_area_base( ++area ))
    {
        size_t size = min( end, (char *)mem_area_end( area )) - start;

        if ((mem_area_state( area ) != AREA_FREE ?
             anon_mmap_fixed( start, size, unix_prot, 0 ) :
             anon_mmap_tryfixed( start, size, unix_prot, 0 )) == MAP_FAILED)
            goto failed;
    }
    return STATUS_SUCCESS;

failed:
    if (igamecx_fixed_map_trace())
    {
        fprintf( stderr, "[iGameCX P6-198 FIXEDMAP] REFUSED base=%p size=%zx reason=MMAP "
                 "failing_chunk=%p-%p errno=%d (%s) -- no Wine view is in the way, so the HOST "
                 "address space owns it\n", base, size, start, end, errno, strerror(errno) );
        igamecx_dump_host_range( "MMAP-refusal", base, size );
    }
    if (errno == ENOMEM)
    {
        ERR( "out of memory for %p-%p\n", base, (char *)base + size );
        status = STATUS_NO_MEMORY;
    }
    else if (errno == EEXIST) status = STATUS_CONFLICTING_ADDRESSES;
    else
    {
        ERR( "mmap error %s for %p-%p, unix_prot %#x\n",
             strerror(errno), base, (char *)base + size, unix_prot );
        status = STATUS_INVALID_PARAMETER;
    }
    unmap_area( base, start - (char *)base );
    return status;
}

/***********************************************************************
 *           map_view
 *
 * Create a view and mmap the corresponding memory area.
 * virtual_mutex must be held by caller.
 */
static NTSTATUS map_view( struct file_view **view_ret, void *base, size_t size,
                          unsigned int alloc_type, unsigned int vprot,
                          ULONG_PTR limit_low, ULONG_PTR limit_high, size_t align_mask )
{
    int top_down = alloc_type & MEM_TOP_DOWN;
    void *ptr;
    int unix_prot = get_unix_prot( vprot );
    NTSTATUS status;

    if (!align_mask) align_mask = granularity_mask;
    assert( align_mask >= granularity_mask );

    if (igamecx_guest_window_base && limit_high && limit_high <= 0xffffffffull)
    {
        if (base && (ULONG_PTR)base < 0x100000000ull)
            base = (char *)igamecx_guest_window_base + (ULONG_PTR)base;
        if (limit_low < IGX_GUEST_LOW_RESERVED) limit_low = IGX_GUEST_LOW_RESERVED;
        limit_low  = (ULONG_PTR)igamecx_guest_window_base + limit_low;
        limit_high = (ULONG_PTR)igamecx_guest_window_base + limit_high;
    }

    if (alloc_type & MEM_REPLACE_PLACEHOLDER)
    {
        struct file_view *view;

        if (!(view = find_view( base, 0 ))) return STATUS_INVALID_PARAMETER;
        if (view->base != base || view->size != size) return STATUS_CONFLICTING_ADDRESSES;
        if (!(view->protect & VPROT_FREE_PLACEHOLDER)) return STATUS_INVALID_PARAMETER;

        TRACE( "found view %p, size %p, protect %#x.\n", view->base, (void *)view->size, view->protect );

        if (vprot & VPROT_COMMITTED)
        {
            if (!alloc_pages_vprot( base, size )) return STATUS_NO_MEMORY;
            set_vprot( view, base, size, vprot );
        }
        view->protect = vprot | VPROT_PLACEHOLDER;
        view->image_machine = 0;
        if (vprot & VPROT_WRITEWATCH)
        {
            kernel_writewatch_register_range( view, base, size );
            reset_write_watches( base, size );
        }
        *view_ret = view;
        return STATUS_SUCCESS;
    }

    if (limit_high && limit_low >= limit_high) return STATUS_INVALID_PARAMETER;

    if (use_kernel_writewatch && vprot & VPROT_WRITEWATCH)
        unix_prot = get_unix_prot( vprot & ~VPROT_WRITEWATCH );

    unix_prot &= ~PROT_EXEC;

    if (base)
    {
        if (is_beyond_limit( base, size, user_space_limit )) return STATUS_INVALID_PARAMETER;
        if (limit_low && base < (void *)limit_low) return STATUS_CONFLICTING_ADDRESSES;
        if (limit_high && is_beyond_limit( base, size, (void *)limit_high )) return STATUS_CONFLICTING_ADDRESSES;
        if (is_beyond_limit( base, size, host_addr_space_limit )) return STATUS_CONFLICTING_ADDRESSES;
        if ((status = map_fixed_area( base, size, unix_prot ))) return status;
        if (is_beyond_limit( base, size, working_set_limit )) working_set_limit = address_space_limit;
        ptr = base;
    }
    else
    {
        void *start = address_space_start;
        void *end = min( user_space_limit, host_addr_space_limit );
        size_t host_size = ROUND_SIZE( 0, size, host_page_mask );

        if (limit_low && (void *)limit_low > start) start = (void *)limit_low;
        if (limit_high && (void *)limit_high < end) end = (char *)limit_high + 1;
        if (igamecx_guest_window_base && limit_low && limit_high && (void *)limit_low < start &&
            igamecx_guest_window_usable( igamecx_guest_window_base, (void *)limit_low, (void *)limit_high ))
            start = (void *)limit_low;
        if (top_down && limit_high == user_space_wow_limit) end = (char *)end - top_down_wow_offset;

        if ((ptr = alloc_reserved_area( start, end, host_size, top_down, unix_prot, align_mask )))
        {
            TRACE( "got mem in reserved area %p-%p\n", ptr, (char *)ptr + size );
        }
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
        else if ((ptr = map_reserved_area( start, end, host_size, top_down, unix_prot, align_mask )))
        {
            TRACE( "got mem in reserved area (direct) %p-%p\n", ptr, (char *)ptr + size );
        }
#endif
        else if (
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
                 FALSE
#else
                 start > address_space_start || end < host_addr_space_limit || top_down
#endif
                 )
        {
            if (!(ptr = alloc_free_area( start, end, host_size, top_down, unix_prot, align_mask )))
                return STATUS_NO_MEMORY;
            TRACE( "got mem in free area %p-%p\n", ptr, (char *)ptr + size );
        }
        else
        {
            if ((ptr = map_anon_area( host_size, unix_prot, align_mask )) == MAP_FAILED)
            {
                status = (errno == ENOMEM) ? STATUS_NO_MEMORY : STATUS_INVALID_PARAMETER;
                igamecx_report_anon_failure( host_size, unix_prot, start, end, align_mask, top_down );
                return status;
            }
            if (igamecx_slot_band && !igamecx_guest_window_base &&
                !(limit_high && limit_high <= (ULONG_PTR)address_space_start) &&
                ((char *)ptr < (char *)address_space_start || is_beyond_limit( ptr, host_size, user_space_limit )))
            {
                munmap( ptr, host_size );
                errno = ENOMEM;
                igamecx_report_anon_failure( host_size, unix_prot, start, end, align_mask, top_down );
                return STATUS_NO_MEMORY;
            }
            if (is_beyond_limit( ptr, host_size, user_space_limit ))
            {
                munmap( ptr, host_size );
                if ((ptr = igamecx_probe_alloc( start, end, host_size, unix_prot, align_mask, top_down )) == MAP_FAILED)
                {
                    errno = ENOMEM;
                    igamecx_report_anon_failure( host_size, unix_prot, start, end, align_mask, top_down );
                    return STATUS_NO_MEMORY;
                }
            }
            TRACE( "got mem with anon mmap %p-%p\n", ptr, (char *)ptr + size );
            if (igamecx_guest_window_base && (limit_low || limit_high) &&
                igamecx_guest_window_usable( igamecx_guest_window_base, (void *)limit_low, (void *)limit_high ) &&
                (ptr < start || is_beyond_limit( ptr, host_size, end )))
            {
                munmap( ptr, host_size );
                WARN( "no memory satisfying guest-window limits %p-%p\n", start, end );
                return STATUS_NO_MEMORY;
            }
        }
    }
    status = create_view( view_ret, ptr, size, vprot );
    if (status != STATUS_SUCCESS) unmap_area( ptr, size );
    return status;
}


/***********************************************************************
 *           map_file_into_view
 *
 * Wrapper for mmap() to map a file into a view, falling back to read if mmap fails.
 * virtual_mutex must be held by caller.
 */
static NTSTATUS map_file_into_view( struct file_view *view, int fd, size_t start, size_t size,
                                    off_t offset, unsigned int vprot, BOOL removable )
{
    char *map_addr, *host_addr;
    size_t map_size, host_size;
    int prot = PROT_READ | PROT_WRITE;
    unsigned int flags = MAP_FIXED;

    assert( start < view->size );
    assert( start + size <= view->size );

    if (vprot & VPROT_WRITE) flags |= MAP_SHARED;
    else if (vprot & VPROT_WRITECOPY) flags |= MAP_PRIVATE;
    else
    {
        /* changes to the file are not guaranteed to be visible in read-only MAP_PRIVATE mappings,
         * but they are on Linux so we take advantage of it */
#ifdef __linux__
        flags |= MAP_PRIVATE;
#else
        flags |= MAP_SHARED;
        prot &= ~PROT_WRITE;
#endif
    }

    map_size = ROUND_SIZE( start, size, page_mask );
    map_addr = ROUND_ADDR( (char *)view->base + start, page_mask );
    host_addr = ROUND_ADDR( (char *)view->base + start, host_page_mask );
    /* last page doesn't need to be a full page */
    if (map_addr + map_size >= (char *)view->base + view->size) host_size = map_size;
    else host_size = ROUND_SIZE( 0, map_size, host_page_mask );

    /* only try mmap if media is not removable (or if we require write access),
       and if alignment is correct */
    if ((!removable || (flags & MAP_SHARED)) && host_addr == map_addr && host_size == map_size)
    {
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
        if (!(flags & MAP_SHARED))
            goto fallback;
#endif
        if (mmap( host_addr, host_size, prot, flags, fd, offset ) != MAP_FAILED)
            return STATUS_SUCCESS;

        switch (errno)
        {
        case EINVAL:  /* file offset is not page-aligned, fall back to read() */
            break;
        case ENOEXEC:
        case ENODEV:  /* filesystem doesn't support mmap(), fall back to read() */
            if (vprot & VPROT_WRITE)
            {
                ERR( "shared writable mmap not supported, broken filesystem?\n" );
                return STATUS_NOT_SUPPORTED;
            }
            break;
        case EACCES:
        case EPERM:  /* access error, fall back to read() */
            if (vprot & VPROT_WRITE) return STATUS_ACCESS_DENIED;
            break;
        default:
            ERR( "mmap error %s, range %p-%p, unix_prot %#x\n",
                 strerror(errno), map_addr, map_addr + map_size, prot );
            return STATUS_NO_MEMORY;
        }
    }

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
fallback:
#endif
    if (vprot & VPROT_WRITE)
    {
        ERR( "unaligned shared mapping %p-%p not supported\n", map_addr, map_addr + map_size );
        return STATUS_INVALID_PARAMETER;
    }

    mprotect( map_addr, map_size, PROT_READ | PROT_WRITE );
#ifdef __APPLE__
    while (size)
    {
        ssize_t ret = pread( fd, map_addr, min( size, 0x40000000 ), offset );
        if (!ret) break;
        if (ret < 0)
        {
            if (errno == EINTR) continue;
            ERR( "read error %s, range %p-%p\n", strerror(errno), map_addr, map_addr + size );
            return STATUS_IN_PAGE_ERROR;
        }
        map_addr += ret;
        offset += ret;
        size -= ret;
    }
#else
    pread( fd, map_addr, size, offset );
#endif
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           get_committed_size
 *
 * Get the size of the committed range with equal masked vprot bytes starting at base.
 * Also return the protections for the first page.
 */
static SIZE_T get_committed_size( struct file_view *view, void *base, size_t max_size, BYTE *vprot, BYTE vprot_mask )
{
    SIZE_T offset, size;

    base = ROUND_ADDR( base, page_mask );
    offset = (char *)base - (char *)view->base;

    if (view->protect & SEC_RESERVE)
    {
        size = 0;

        SERVER_START_REQ( get_mapping_committed_range )
        {
            req->base   = wine_server_client_ptr( view->base );
            req->offset = offset;
            if (!wine_server_call( req ))
            {
                size = min( reply->size, max_size );
                if (reply->committed && alloc_pages_vprot( base, size ))
                    set_page_vprot_default( base, size, view->protect | VPROT_COMMITTED );
            }
        }
        SERVER_END_REQ;

        *vprot = get_page_vprot( base );
        if (!size || !(vprot_mask & ~VPROT_COMMITTED)) return size;
    }
    else size = min( view->size - offset, max_size );

    return get_vprot_range_size( base, size, vprot_mask, vprot );
}


/***********************************************************************
 *           decommit_pages
 *
 * Decommit some pages of a given view.
 * virtual_mutex must be held by caller.
 */
static NTSTATUS decommit_pages( struct file_view *view, char *base, size_t size )
{
    char *host_end, *host_start = (char *)ROUND_SIZE( 0, base, host_page_mask );

    if (!size)
    {
        size = view->size;
        host_end = host_start + view->size;
    }
    else host_end = ROUND_ADDR( base + size, host_page_mask );

    if (host_start < host_end) anon_mmap_fixed( host_start, host_end - host_start, PROT_NONE, 0 );
    reset_page_vprot( base, size );
    if (host_start < host_end) kernel_writewatch_register_range( view, host_start, host_end - host_start );
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           remove_pages_from_view
 *
 * Remove some pages of a given view.
 * virtual_mutex must be held by caller.
 */
static NTSTATUS remove_pages_from_view( struct file_view *view, char *base, size_t size )
{
    assert( size < view->size );

    if (view->base != base && base + size != (char *)view->base + view->size)
    {
        struct file_view *new_view = alloc_view();

        if (!new_view)
        {
            ERR( "out of memory for %p-%p\n", base, base + size );
            return STATUS_NO_MEMORY;
        }
        new_view->base    = base + size;
        new_view->size    = (char *)view->base + view->size - (char *)new_view->base;
        new_view->protect = view->protect;
        new_view->image_machine = view->image_machine;

        unregister_view( view );
        view->size = base - (char *)view->base;
        register_view( view );
        register_view( new_view );

        VIRTUAL_DEBUG_DUMP_VIEW( view );
        VIRTUAL_DEBUG_DUMP_VIEW( new_view );
    }
    else
    {
        unregister_view( view );
        if (view->base == base)
        {
            view->base = base + size;
            view->size -= size;
        }
        else view->size = base - (char *)view->base;

        register_view( view );
        VIRTUAL_DEBUG_DUMP_VIEW( view );
    }
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           free_pages_preserve_placeholder
 *
 * Turn pages of a given view into a placeholder.
 * virtual_mutex must be held by caller.
 */
static NTSTATUS free_pages_preserve_placeholder( struct file_view *view, char *base, size_t size )
{
    NTSTATUS status;

    if (!size) return STATUS_INVALID_PARAMETER_3;
    if (!(view->protect & VPROT_PLACEHOLDER)) return STATUS_CONFLICTING_ADDRESSES;
    if (view->protect & VPROT_FREE_PLACEHOLDER && size == view->size) return STATUS_CONFLICTING_ADDRESSES;

    if (size < view->size)
    {
        if ((UINT_PTR)base & host_page_mask ||
            ((size & host_page_mask) && base + size != (char *)view->base + view->size))
        {
            ERR( "unaligned partial free %p-%p\n", base, base + size );
            return STATUS_CONFLICTING_ADDRESSES;
        }

        status = remove_pages_from_view( view, base, size );
        if (status) return status;

        status = create_view( &view, base, size, VPROT_PLACEHOLDER | VPROT_FREE_PLACEHOLDER );
        if (status) return status;
    }

    view->protect = VPROT_PLACEHOLDER | VPROT_FREE_PLACEHOLDER;
    view->image_machine = 0;
    reset_page_vprot( view->base, view->size );
    anon_mmap_fixed( view->base, ROUND_SIZE( 0, view->size, host_page_mask ), PROT_NONE, 0 );
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           free_pages
 *
 * Free some pages of a given view.
 * virtual_mutex must be held by caller.
 */
static NTSTATUS free_pages( struct file_view *view, char *base, size_t size )
{
    char *host_base = (char *)ROUND_SIZE( 0, base, host_page_mask );
    char *host_end = base + size;
    NTSTATUS status;

    if (size == view->size)
    {
        assert( base == view->base );
        delete_view( view );
        return STATUS_SUCCESS;
    }

    /* new view needs to start on page boundary */

    if (view->base == base)  /* shrink from the start */
    {
        if (size & host_page_mask)
        {
            ERR( "unaligned partial free %p-%p\n", base, base + size );
            return STATUS_CONFLICTING_ADDRESSES;
        }
    }
    else if (base + size < (char *)view->base + view->size)  /* create a hole */
    {
        if ((UINT_PTR)(base + size) & host_page_mask)
        {
            ERR( "unaligned partial free %p-%p\n", base, base + size );
            return STATUS_CONFLICTING_ADDRESSES;
        }
    }

    status = remove_pages_from_view( view, base, size );
    if (!status)
    {
        reset_page_vprot( base, size );
        if (view->protect & VPROT_ARM64EC) clear_arm64ec_range( base, size );
        if (host_base < host_end) unmap_area( host_base, host_end - host_base );
    }
    return status;
}


/***********************************************************************
 *           coalesce_placeholders
 *
 * Coalesce placeholder views.
 * virtual_mutex must be held by caller.
 */
static NTSTATUS coalesce_placeholders( struct file_view *view, char *base, size_t size )
{
    struct rb_entry *next;
    struct file_view *curr_view, *next_view;
    unsigned int i, view_count = 0;
    size_t views_size = 0;

    if (!size) return STATUS_INVALID_PARAMETER_3;
    if (base != view->base) return STATUS_CONFLICTING_ADDRESSES;

    curr_view = view;
    while (curr_view->protect & VPROT_FREE_PLACEHOLDER)
    {
        ++view_count;
        views_size += curr_view->size;
        if (views_size >= size) break;
        if (!(next = rb_next( &curr_view->entry ))) break;
        next_view = RB_ENTRY_VALUE( next, struct file_view, entry );
        if ((char *)curr_view->base + curr_view->size != next_view->base) break;
        curr_view = next_view;
    }

    if (view_count < 2 || size != views_size) return STATUS_CONFLICTING_ADDRESSES;

    for (i = 1; i < view_count; ++i)
    {
        curr_view = RB_ENTRY_VALUE( rb_next( &view->entry ), struct file_view, entry );
        unregister_view( curr_view );
        free_view( curr_view );
    }

    unregister_view( view );
    view->size = views_size;
    register_view( view );

    VIRTUAL_DEBUG_DUMP_VIEW( view );

    return STATUS_SUCCESS;
}


/***********************************************************************
 *           allocate_dos_memory
 *
 * Allocate the DOS memory range.
 */
static NTSTATUS allocate_dos_memory( struct file_view **view, unsigned int vprot )
{
    size_t size;
    void *addr = NULL;
    void * const low_64k = (void *)0x10000;
    const size_t dosmem_size = 0x110000;
    int unix_prot = get_unix_prot( vprot ) & ~PROT_EXEC;

    /* check without the first 64K */

    if (map_fixed_area( low_64k, dosmem_size - 0x10000, unix_prot ))
    {
        TRACE( "failed to allocate DOS area at 64K\n" );
        return map_view( view, NULL, dosmem_size, 0, vprot, 0, 0, 0 );
    }

    /* now try to allocate the low 64K too */

    if (dos_space_start == low_64k)
    {
        addr = anon_mmap_tryfixed( (void *)host_page_size, 0x10000 - host_page_size, unix_prot, 0 );
        if (addr != MAP_FAILED) dos_space_start = addr;
        else TRACE( "failed to map low 64K range\n" );
    }
    if (dos_space_start == (void *)host_page_size)
    {
        if (!anon_mmap_fixed( NULL, host_page_size, unix_prot, 0 )) dos_space_start = NULL;
        else TRACE( "failed to map page 0\n" );
    }
    if (!dos_space_start) TRACE( "successfully mapped low 64K range\n" );

    /* now reserve the whole range */

    size = (char *)dosmem_size - (char *)dos_space_start;
    anon_mmap_fixed( dos_space_start, size, unix_prot, 0 );
    return create_view( view, dos_space_start, size, vprot );
}


/***********************************************************************
 *           map_pe_header
 *
 * Map the header of a PE file into memory.
 */
static NTSTATUS map_pe_header( void *ptr, size_t size, size_t map_size, int fd, BOOL *removable )
{
    if (!size) return STATUS_INVALID_IMAGE_FORMAT;

    map_size &= ~host_page_mask;

    if (!*removable && map_size)
    {
        if (mmap( ptr, map_size, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE, fd, 0 ) != MAP_FAILED)
        {
            if (size > map_size) pread( fd, (char *)ptr + map_size, size - map_size, map_size );
            return STATUS_SUCCESS;
        }
        switch (errno)
        {
        case EPERM:
        case EACCES:
            WARN( "noexec file system, falling back to read\n" );
            break;
        case ENOEXEC:
        case ENODEV:
            WARN( "file system doesn't support mmap, falling back to read\n" );
            break;
        default:
            ERR( "mmap error %s, range %p-%p\n", strerror(errno), ptr, (char *)ptr + size );
            return STATUS_NO_MEMORY;
        }
        *removable = TRUE;
    }
    pread( fd, ptr, size, 0 );
    return STATUS_SUCCESS;  /* page protections will be updated later */
}

/***********************************************************************
 *           get_host_addr_space_limit
 */
static void *get_host_addr_space_limit(void)
{
#ifdef __APPLE__
    /* See MACH_VM_MAX_ADDRESS_RAW in xnu osfmk/mach/arm/vm_param.h */
    return (void *)0x7ffffe000000;
#elif defined _WIN64
    UINT_PTR addr = (UINT_PTR)1 << 63;

    while (addr >> 32)
    {
        void *ret = mmap( (void *)addr, host_page_size, PROT_NONE,
                          MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANON, -1, 0 );
        if (ret != MAP_FAILED)
        {
            munmap( ret, host_page_size );
            if (ret >= (void *)addr) break;
        }
        else if (errno == EEXIST) break;
        addr >>= 1;
    }
    return (void *)((addr << 1) - (granularity_mask + 1));
#else
    if (__builtin_frame_address(0) < address_space_limit)
    {
        void *ret = anon_mmap_tryfixed( address_space_limit, host_page_size, PROT_NONE, MAP_NORESERVE );
        if (ret == MAP_FAILED && errno != EEXIST) return address_space_limit;
    }
    /* assume 4G space (and make sure that the last block is not available) */
    address_space_limit = (void *)0xffff0000;
    anon_mmap_tryfixed( address_space_limit, host_page_size, PROT_NONE, MAP_NORESERVE );
    return address_space_limit;
#endif
}

/***********************************************************************
 *           is_write_exec_disallowed
 */
static BOOL is_write_exec_disallowed( void *addr )
{
    if (mprotect( addr, host_page_size, PROT_READ | PROT_WRITE | PROT_EXEC ))
    {
        if (errno != EACCES) return FALSE;
        TRACE( "W^X detected, enabling workarounds\n" );
        return TRUE;
    }
    mprotect( addr, host_page_size, PROT_READ | PROT_WRITE );
    return FALSE;
}

#ifdef __aarch64__

/***********************************************************************
 *           is_emulated_code
 */
BOOL is_emulated_code( ULONG_PTR ptr )
{
    const UINT64 *map;
    ULONG_PTR page = ptr / page_size;
    if (!is_arm64ec() || ptr >= (ULONG_PTR)user_space_limit) return FALSE;
    map = arm64ec_view->base;
    return !((map[page / 64] >> (page & 63)) & 1);
}


/***********************************************************************
 *           alloc_arm64ec_map
 */
static void alloc_arm64ec_map(void)
{
    unsigned int status;
    SIZE_T size = ((ULONG_PTR)address_space_limit + page_size) >> (page_shift + 3);  /* one bit per page */

    size = ROUND_SIZE( 0, size, host_page_mask );
    status = map_view( &arm64ec_view, NULL, size, MEM_TOP_DOWN, VPROT_READ | VPROT_COMMITTED, 0, 0, 0 );
    if (status)
    {
        ERR( "failed to allocate ARM64EC map: %08x\n", status );
        exit(1);
    }
    if (peb) peb->EcCodeBitMap = arm64ec_view->base;
}


/***********************************************************************
 *           update_arm64ec_ranges
 */
static void update_arm64ec_ranges( struct file_view *view, IMAGE_NT_HEADERS *nt,
                                   const IMAGE_DATA_DIRECTORY *dir, UINT *entry_point )
{
    const IMAGE_ARM64EC_METADATA *metadata;
    const IMAGE_CHPE_RANGE_ENTRY *map;
    char *base = view->base;
    const IMAGE_LOAD_CONFIG_DIRECTORY *cfg = (void *)(base + dir->VirtualAddress);
    ULONG i, size = min( dir->Size, cfg->Size );

    if (size <= offsetof( IMAGE_LOAD_CONFIG_DIRECTORY, CHPEMetadataPointer )) return;
    if (!cfg->CHPEMetadataPointer) return;
    if (!arm64ec_view) alloc_arm64ec_map();
    commit_arm64ec_map( view );
    metadata = (void *)(base + (cfg->CHPEMetadataPointer - nt->OptionalHeader.ImageBase));
    *entry_point = redirect_arm64ec_rva( base, nt->OptionalHeader.AddressOfEntryPoint, metadata );
    if (!metadata->CodeMap) return;
    map = (void *)(base + metadata->CodeMap);

    for (i = 0; i < metadata->CodeMapCount; i++)
    {
        if ((map[i].StartOffset & 0x3) != 1 /* arm64ec */) continue;
        set_arm64ec_range( base + (map[i].StartOffset & ~3), map[i].Length );
    }
}


/***********************************************************************
 *           apply_arm64x_relocations
 */
static void apply_arm64x_relocations( char *base, const IMAGE_BASE_RELOCATION *reloc, size_t size )
{
    const IMAGE_BASE_RELOCATION *reloc_end = (const IMAGE_BASE_RELOCATION *)((const char *)reloc + size);

    while (reloc < reloc_end - 1 && reloc->SizeOfBlock)
    {
        const USHORT *rel = (const USHORT *)(reloc + 1);
        const USHORT *rel_end = (const USHORT *)reloc + reloc->SizeOfBlock / sizeof(USHORT);
        char *page = base + reloc->VirtualAddress;

        while (rel < rel_end && *rel)
        {
            USHORT offset = *rel & 0xfff;
            USHORT type = (*rel >> 12) & 3;
            USHORT arg = *rel >> 14;
            int val;
            rel++;
            switch (type)
            {
            case IMAGE_DVRT_ARM64X_FIXUP_TYPE_ZEROFILL:
                memset( page + offset, 0, 1 << arg );
                break;
            case IMAGE_DVRT_ARM64X_FIXUP_TYPE_VALUE:
                memcpy( page + offset, rel, 1 << arg );
                rel += (1 << arg) / sizeof(USHORT);
                break;
            case IMAGE_DVRT_ARM64X_FIXUP_TYPE_DELTA:
                val = (unsigned int)*rel++ * ((arg & 2) ? 8 : 4);
                if (arg & 1) val = -val;
                *(int *)(page + offset) += val;
                break;
            }
        }
        reloc = (const IMAGE_BASE_RELOCATION *)rel_end;
    }
}


/***********************************************************************
 *           update_arm64x_mapping
 */
static void update_arm64x_mapping( struct file_view *view, IMAGE_NT_HEADERS *nt,
                                   const IMAGE_DATA_DIRECTORY *dir, IMAGE_SECTION_HEADER *sections )
{
    const IMAGE_DYNAMIC_RELOCATION_TABLE *table;
    const char *ptr, *end;
    char *base = view->base;
    const IMAGE_LOAD_CONFIG_DIRECTORY *cfg = (void *)(base + dir->VirtualAddress);
    ULONG sec, offset, size = min( dir->Size, cfg->Size );

    if (size <= offsetof( IMAGE_LOAD_CONFIG_DIRECTORY, DynamicValueRelocTableSection )) return;
    offset = cfg->DynamicValueRelocTableOffset;
    sec = cfg->DynamicValueRelocTableSection;
    if (!sec || sec > nt->FileHeader.NumberOfSections) return;
    if (offset >= sections[sec - 1].Misc.VirtualSize) return;
    table = (const IMAGE_DYNAMIC_RELOCATION_TABLE *)(base + sections[sec - 1].VirtualAddress + offset);
    ptr = (const char *)(table + 1);
    end = ptr + table->Size;
    switch (table->Version)
    {
    case 1:
        while (ptr < end)
        {
            const IMAGE_DYNAMIC_RELOCATION64 *dyn = (const IMAGE_DYNAMIC_RELOCATION64 *)ptr;
            if (dyn->Symbol == IMAGE_DYNAMIC_RELOCATION_ARM64X)
            {
                apply_arm64x_relocations( base, (const IMAGE_BASE_RELOCATION *)(dyn + 1),
                                          dyn->BaseRelocSize );
                break;
            }
            ptr += sizeof(*dyn) + dyn->BaseRelocSize;
        }
        break;
    case 2:
        while (ptr < end)
        {
            const IMAGE_DYNAMIC_RELOCATION64_V2 *dyn = (const IMAGE_DYNAMIC_RELOCATION64_V2 *)ptr;
            if (dyn->Symbol == IMAGE_DYNAMIC_RELOCATION_ARM64X)
            {
                apply_arm64x_relocations( base, (const IMAGE_BASE_RELOCATION *)(dyn + 1),
                                          dyn->FixupInfoSize );
                break;
            }
            ptr += dyn->HeaderSize + dyn->FixupInfoSize;
        }
        break;
    default:
        FIXME( "unsupported version %u\n", table->Version );
        break;
    }
}

#endif  /* __aarch64__ */

/***********************************************************************
 *           get_data_dir
 */
static IMAGE_DATA_DIRECTORY *get_data_dir( IMAGE_NT_HEADERS *nt, SIZE_T total_size, ULONG dir )
{
    IMAGE_DATA_DIRECTORY *data;

    switch (nt->OptionalHeader.Magic)
    {
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        if (dir >= ((IMAGE_NT_HEADERS64 *)nt)->OptionalHeader.NumberOfRvaAndSizes) return NULL;
        data = &((IMAGE_NT_HEADERS64 *)nt)->OptionalHeader.DataDirectory[dir];
        break;
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        if (dir >= ((IMAGE_NT_HEADERS32 *)nt)->OptionalHeader.NumberOfRvaAndSizes) return NULL;
        data = &((IMAGE_NT_HEADERS32 *)nt)->OptionalHeader.DataDirectory[dir];
        break;
    default:
        return NULL;
    }
    if (!data->Size) return NULL;
    if (!data->VirtualAddress) return NULL;
    if (data->VirtualAddress >= total_size) return NULL;
    if (data->Size > total_size - data->VirtualAddress) return NULL;
    return data;
}


/***********************************************************************
 *           process_relocation_block
 *
 * Reimplementation of LdrProcessRelocationBlock.
 */
static IMAGE_BASE_RELOCATION *process_relocation_block( char *page, IMAGE_BASE_RELOCATION *rel,
                                                        INT_PTR delta )
{
    USHORT *reloc = (USHORT *)(rel + 1);
    unsigned int count;

    for (count = (rel->SizeOfBlock - sizeof(*rel)) / sizeof(USHORT); count; count--, reloc++)
    {
        USHORT offset = *reloc & 0xfff;
        switch (*reloc >> 12)
        {
        case IMAGE_REL_BASED_ABSOLUTE:
            break;
        case IMAGE_REL_BASED_HIGH:
            *(short *)(page + offset) += HIWORD(delta);
            break;
        case IMAGE_REL_BASED_LOW:
            *(short *)(page + offset) += LOWORD(delta);
            break;
        case IMAGE_REL_BASED_HIGHLOW:
            *(int *)(page + offset) += delta;
            break;
        case IMAGE_REL_BASED_DIR64:
            *(INT64 *)(page + offset) += delta;
            break;
        case IMAGE_REL_BASED_THUMB_MOV32:
        {
            DWORD *inst = (DWORD *)(page + offset);
            WORD lo = ((inst[0] << 1) & 0x0800) + ((inst[0] << 12) & 0xf000) +
                      ((inst[0] >> 20) & 0x0700) + ((inst[0] >> 16) & 0x00ff);
            WORD hi = ((inst[1] << 1) & 0x0800) + ((inst[1] << 12) & 0xf000) +
                      ((inst[1] >> 20) & 0x0700) + ((inst[1] >> 16) & 0x00ff);
            DWORD imm = MAKELONG( lo, hi ) + delta;

            lo = LOWORD( imm );
            hi = HIWORD( imm );
            inst[0] = (inst[0] & 0x8f00fbf0) + ((lo >> 1) & 0x0400) + ((lo >> 12) & 0x000f) +
                                               ((lo << 20) & 0x70000000) + ((lo << 16) & 0xff0000);
            inst[1] = (inst[1] & 0x8f00fbf0) + ((hi >> 1) & 0x0400) + ((hi >> 12) & 0x000f) +
                                               ((hi << 20) & 0x70000000) + ((hi << 16) & 0xff0000);
            break;
        }
        default:
            FIXME( "Unknown/unsupported relocation %x\n", *reloc );
            return NULL;
        }
    }
    return (IMAGE_BASE_RELOCATION *)reloc;  /* return address of next block */
}


#if defined(__APPLE__) && TARGET_OS_IPHONE
static int g_igx_txm_pe_installed_n = 0;
static struct { char *base; size_t size; } g_igx_txm_pe_installed[64];

static int igamecx_txm_pe_dualview_enabled( void )
{
    static int v = -1;
    if (v < 0) { const char *e = getenv( "IGAMECX_TXM_PE_DUALVIEW" ); v = (e && *e == '0') ? 0 : 1; }
    return v;
}

static int igamecx_txm_pe_is_installed( const char *addr )
{
    int i;
    for (i = 0; i < g_igx_txm_pe_installed_n; i++)
        if (addr >= g_igx_txm_pe_installed[i].base &&
            addr < g_igx_txm_pe_installed[i].base + g_igx_txm_pe_installed[i].size)
            return 1;
    return 0;
}

static int igamecx_txm_pe_verify_exec( const char *va )
{
    vm_address_t a = (vm_address_t)(uintptr_t)va;
    vm_size_t s = 0;
    vm_region_basic_info_data_64_t bi;
    mach_msg_type_number_t c = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t o = MACH_PORT_NULL;
    if (vm_region_64( mach_task_self(), &a, &s, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&bi, &c, &o ) != KERN_SUCCESS)
        return 0;
    return (bi.protection & VM_PROT_EXECUTE) != 0;
}

static int igamecx_signed_text_enabled( void )
{
    static int v = -1;
    if (v < 0) { const char *e = getenv( "IGAMECX_SIGNED_PE_TEXT" ); v = (e && *e == '0') ? 0 : 1; }
    return v;
}

static int igamecx_macho_section( const void *mh_base, const char *seg, const char *sect,
                                  const void **addr, uint64_t *fileoff, uint64_t *secsize )
{
    const struct mach_header_64 *mh = mh_base;
    const struct load_command *lc;
    uint64_t slide = 0;
    unsigned int i, j;

    if (!mh || mh->magic != MH_MAGIC_64) return 0;
    lc = (const struct load_command *)(mh + 1);
    for (i = 0; i < mh->ncmds; i++, lc = (const struct load_command *)((const char *)lc + lc->cmdsize))
    {
        const struct segment_command_64 *sc = (const struct segment_command_64 *)lc;
        if (lc->cmd != LC_SEGMENT_64) continue;
        if (!sc->fileoff && sc->filesize) slide = (uint64_t)(uintptr_t)mh - sc->vmaddr;
    }
    lc = (const struct load_command *)(mh + 1);
    for (i = 0; i < mh->ncmds; i++, lc = (const struct load_command *)((const char *)lc + lc->cmdsize))
    {
        const struct segment_command_64 *sc = (const struct segment_command_64 *)lc;
        const struct section_64 *s;
        if (lc->cmd != LC_SEGMENT_64) continue;
        if (strncmp( sc->segname, seg, 16 )) continue;
        s = (const struct section_64 *)(sc + 1);
        for (j = 0; j < sc->nsects; j++, s++)
        {
            if (strncmp( s->sectname, sect, 16 )) continue;
            *addr    = (const void *)(uintptr_t)(s->addr + slide);
            *fileoff = s->offset;
            *secsize = s->size;
            return 1;
        }
    }
    return 0;
}

static int igamecx_signed_text_install( int fd, char *va, size_t size, const UNICODE_STRING *nt_name )
{
    char pepath[1024], blobpath[1040];
    const void *blob = NULL;
    uint64_t blob_off = 0, blob_size = 0;
    void *handle, *marker;
    Dl_info dli;
    int blobfd, mapped = 0;
    size_t i;

    if (!igamecx_signed_text_enabled()) return 0;
    if (ROUND_ADDR( va, host_page_mask ) != va || ROUND_SIZE( va, size, host_page_mask ) != size)
    {
        fprintf( stderr, "[iGameCX SIGNED-PE] section not host-page aligned va=%p size=0x%zx — skipping\n", va, size );
        return 0;
    }
    if (fcntl( fd, F_GETPATH, pepath ) == -1)
    {
        fprintf( stderr, "[iGameCX SIGNED-PE] F_GETPATH failed errno=%d — skipping\n", errno );
        return 0;
    }
    snprintf( blobpath, sizeof(blobpath), "%s.text.dylib", pepath );
    {
        char fwbuf[PATH_MAX];
        const char *fw = igx_fw_resolve( blobpath, fwbuf, sizeof(fwbuf) );
        if (fw) snprintf( blobpath, sizeof(blobpath), "%s", fw );
    }

    if (!(handle = igx_dlopen( blobpath, RTLD_NOW | RTLD_LOCAL )))
    {
        fprintf( stderr, "[iGameCX SIGNED-PE] no signed .text for %s: %s\n",
                 debugstr_us(nt_name), dlerror() );
        return 0;
    }
    if (!(marker = dlsym( handle, "igx_signed_text_marker" )) || !dladdr( marker, &dli ) ||
        !igamecx_macho_section( dli.dli_fbase, "__TEXT", "__igxtext", &blob, &blob_off, &blob_size ))
    {
        fprintf( stderr, "[iGameCX SIGNED-PE] %s has no __TEXT,__igxtext section\n", blobpath );
        return 0;
    }
    if (blob_size < size)
    {
        fprintf( stderr, "[iGameCX SIGNED-PE] blob too small for %s: 0x%llx < 0x%zx\n",
                 debugstr_us(nt_name), (unsigned long long)blob_size, size );
        return 0;
    }
    if (memcmp( blob, va, size ))
    {
        for (i = 0; i < size && ((const char *)blob)[i] == va[i]; i++) ;
        fprintf( stderr, "[iGameCX SIGNED-PE] REFUSING %s: signed .text differs from the mapped image "
                 "at +0x%zx (a base relocation in .text? regenerate the blob) — falling back to TXM\n",
                 debugstr_us(nt_name), i );
        return 0;
    }
    if ((blobfd = open( blobpath, O_RDONLY )) == -1)
    {
        fprintf( stderr, "[iGameCX SIGNED-PE] open(%s) failed errno=%d\n", blobpath, errno );
        return 0;
    }
    if (mmap( va, size, PROT_READ | PROT_EXEC, MAP_FIXED | MAP_PRIVATE, blobfd, blob_off ) == va)
        mapped = 1;
    else
        fprintf( stderr, "[iGameCX SIGNED-PE] mmap RX from signed file failed va=%p off=0x%llx errno=%d — trying vm_remap\n",
                 va, (unsigned long long)blob_off, errno );
    close( blobfd );

    if (!mapped)
    {
        vm_address_t t = (vm_address_t)(uintptr_t)va;
        vm_prot_t cur = 0, max = 0;
        kern_return_t kr = vm_remap( mach_task_self(), &t, size, 0,
                                     VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, mach_task_self(),
                                     (vm_address_t)(uintptr_t)blob, FALSE, &cur, &max, VM_INHERIT_NONE );
        if (kr != KERN_SUCCESS || t != (vm_address_t)(uintptr_t)va)
        {
            fprintf( stderr, "[iGameCX SIGNED-PE] vm_remap onto final VA failed kr=%d va=%p\n", kr, va );
            return 0;
        }
        mapped = 1;
        fprintf( stderr, "[iGameCX SIGNED-PE] vm_remap alias installed cur=%x max=%x\n", cur, max );
    }

    if (!igamecx_txm_pe_verify_exec( va ))
    {
        fprintf( stderr, "[iGameCX SIGNED-PE] installed but NOT executable va=%p — falling back to TXM\n", va );
        return 0;
    }
    if (memcmp( blob, va, size ))
    {
        fprintf( stderr, "[iGameCX SIGNED-PE] post-install content mismatch va=%p — falling back to TXM\n", va );
        return 0;
    }
    sys_icache_invalidate( va, size );

    if (g_igx_txm_pe_installed_n < (int)(sizeof(g_igx_txm_pe_installed)/sizeof(g_igx_txm_pe_installed[0])))
    {
        g_igx_txm_pe_installed[g_igx_txm_pe_installed_n].base = va;
        g_igx_txm_pe_installed[g_igx_txm_pe_installed_n].size = size;
        g_igx_txm_pe_installed_n++;
    }
    fprintf( stderr, "[iGameCX SIGNED-PE] installed %s .text from signed Mach-O va=%p size=0x%zx (no JIT entitlement)\n",
             debugstr_us(nt_name), va, size );
    return 1;
}

static int (*igamecx_txm_reg_fn( void ))( UINT64, UINT64 )
{
    static int (*fn)( UINT64, UINT64 );
    static int tried;
    if (!fn) {
        fn = (int (*)( UINT64, UINT64 ))dlsym( RTLD_DEFAULT, "igamecx_fex_txm_register_range" );
        if (!fn) {
            void *h = igx_dlopen( "libigamecx-fex.dylib", RTLD_NOW | RTLD_GLOBAL );
            if (h) fn = (int (*)( UINT64, UINT64 ))dlsym( h, "igamecx_fex_txm_register_range" );
        }
        if (!fn && !tried) { tried = 1; fprintf( stderr, "[iGameCX TXM-PE] resolver failed: %s\n", dlerror() ); }
    }
    return fn;
}

static int igamecx_txm_install_exec_section( char *va, size_t size )
{
    char *hva = ROUND_ADDR( va, host_page_mask );
    size_t hsize = ROUND_SIZE( va, size, host_page_mask );
    size_t content = (va + size) - hva;
    int (*reg_fn)( UINT64, UINT64 ) = igamecx_txm_reg_fn();
    void *tmp, *rx;
    vm_address_t w = 0;
    vm_prot_t cur = 0, max = 0;

    if (!reg_fn) {
        fprintf( stderr, "[iGameCX TXM-PE] no register fn (bridge not loaded?) va=%p\n", hva );
        return 0;
    }
    if (g_igx_txm_pe_installed_n >= (int)(sizeof(g_igx_txm_pe_installed)/sizeof(g_igx_txm_pe_installed[0]))) {
        fprintf( stderr, "[iGameCX TXM-PE] install table full\n" );
        return 0;
    }
    if (!(tmp = malloc( hsize ))) return 0;
    memcpy( tmp, hva, content );
    rx = mmap( hva, hsize, PROT_READ | PROT_EXEC, MAP_FIXED | MAP_PRIVATE | MAP_ANON, -1, 0 );
    if (rx != (void *)hva) {
        fprintf( stderr, "[iGameCX TXM-PE] mmap RX MAP_FIXED failed va=%p errno=%d\n", hva, errno );
        free( tmp ); return 0;
    }
    if (!reg_fn( (UINT64)(uintptr_t)hva, (UINT64)hsize )) {
        fprintf( stderr, "[iGameCX TXM-PE] brk#0x69 register FAILED va=%p size=0x%zx\n", hva, hsize );
        free( tmp ); return 0;
    }
    if (vm_remap( mach_task_self(), &w, hsize, 0, VM_FLAGS_ANYWHERE, mach_task_self(),
                  (vm_address_t)(uintptr_t)hva, FALSE, &cur, &max, VM_INHERIT_DEFAULT ) != KERN_SUCCESS) {
        fprintf( stderr, "[iGameCX TXM-PE] vm_remap W alias failed va=%p\n", hva );
        free( tmp ); return 0;
    }
    if (mprotect( (void *)w, hsize, PROT_READ | PROT_WRITE )) {
        fprintf( stderr, "[iGameCX TXM-PE] mprotect W alias RW failed errno=%d\n", errno );
        munmap( (void *)w, hsize ); free( tmp ); return 0;
    }
    memcpy( (void *)w, tmp, content );
    sys_dcache_flush( (void *)w, content );
    sys_icache_invalidate( hva, content );
    munmap( (void *)w, hsize );
    free( tmp );
    if (!igamecx_txm_pe_verify_exec( hva )) {
        fprintf( stderr, "[iGameCX TXM-PE] verify FAILED (not executable) va=%p\n", hva );
        return 0;
    }
    g_igx_txm_pe_installed[g_igx_txm_pe_installed_n].base = hva;
    g_igx_txm_pe_installed[g_igx_txm_pe_installed_n].size = hsize;
    g_igx_txm_pe_installed_n++;
    fprintf( stderr, "[iGameCX TXM-PE] installed exec section va=%p size=0x%zx (registered+RX)\n", hva, hsize );
    return 1;
}
#endif



#ifdef __APPLE__

#define IGX_IMAGE_PAGES_MAGIC    0x3230736567617078ull
#define IGX_IMAGE_PAGES_MIN      (512 * 1024)
#define IGX_IMAGE_PAGES_MAX      ((off_t)1 << 30)
#define IGX_IMAGE_PAGES_KEEP     ((off_t)2 << 30)
#define IGX_IMAGE_PAGES_FREE     ((off_t)1 << 30)
#define IGX_IMAGE_PAGES_AGE      (30 * 24 * 3600)
#define IGX_IMAGE_PAGES_CHUNK    (1024 * 1024)

struct igx_image_pages
{
    int  count;
    int  fd;
    struct { SIZE_T start, end; off_t offset; } run[32];
};

struct igx_image_pages_header
{
    UINT64 magic;
    UINT64 hash;
};

static BOOL igx_image_pages_add( struct igx_image_pages *pages, SIZE_T start, SIZE_T end, off_t delta )
{
    start = ROUND_SIZE( 0, start, host_page_mask );
    end &= ~host_page_mask;
    if (end <= start) return TRUE;
    if (!start || pages->count == ARRAY_SIZE(pages->run)) return FALSE;
    pages->run[pages->count].start  = start;
    pages->run[pages->count].end    = end;
    pages->run[pages->count].offset = start + delta;
    pages->count++;
    return TRUE;
}

static BOOL igx_in_app( int fd )
{
    static char app[PATH_MAX];
    char path[PATH_MAX], *p;

    if (!app[0])
    {
        const char *dirs = getenv( "WINEDLLPATH" );
        char first[PATH_MAX];

        if (!dirs || strcspn( dirs, ":" ) >= sizeof(first)) return FALSE;
        memcpy( first, dirs, strcspn( dirs, ":" ));
        first[strcspn( dirs, ":" )] = 0;
        if (!realpath( first, path ) || !(p = strrchr( path, '/' )) || p == path) return FALSE;
        p[1] = 0;
        strcpy( app, path );
    }
    return fcntl( fd, F_GETPATH, path ) != -1 && !strncmp( path, app, strlen( app ));
}

static UINT64 igx_image_pages_hash_block( UINT64 hash, const UINT64 *data, SIZE_T size )
{
    static const UINT64 mul = 0x9e3779b97f4a7c15ull;
    UINT64 a = hash, b = hash + 1, c = hash + 2, d = hash + 3;

    for (size /= 32; size; size--, data += 4)
    {
        a = (a ^ data[0]) * mul; a ^= a >> 32;
        b = (b ^ data[1]) * mul; b ^= b >> 32;
        c = (c ^ data[2]) * mul; c ^= c >> 32;
        d = (d ^ data[3]) * mul; d ^= d >> 32;
    }
    return (((((a * mul) ^ b) * mul) ^ c) * mul) ^ d;
}

static BOOL igx_image_pages_hash( const struct igx_image_pages *pages, int fd, void *buffer, UINT64 *hash )
{
    int i;

    *hash = IGX_IMAGE_PAGES_MAGIC;
    for (i = 0; i < pages->count; i++)
    {
        SIZE_T pos = pages->run[i].start, size;

        *hash = (*hash ^ pos) * 31 + pages->run[i].end;
        for ( ; pos < pages->run[i].end; pos += size)
        {
            size = min( pages->run[i].end - pos, IGX_IMAGE_PAGES_CHUNK );
            if (pread( fd, buffer, size, pos ) != size) return FALSE;
            *hash = igx_image_pages_hash_block( *hash, buffer, size );
        }
    }
    return TRUE;
}

static BOOL igx_image_pages_room( const char *name, off_t need )
{
    struct entry { char name[128]; off_t size; time_t used; } *entries = NULL;
    size_t i, oldest, count = 0, capacity = 0, len = strrchr( name, '/' ) - name;
    char path[PATH_MAX];
    struct statfs fs;
    struct dirent *de;
    off_t total = 0;
    BOOL ret = TRUE;
    DIR *dir;

    memcpy( path, name, len );
    path[len] = 0;
    if (!(dir = opendir( path )))
    {
        if (mkdir( path, 0700 ) || !(dir = opendir( path ))) return FALSE;
    }
    while ((de = readdir( dir )))
    {
        struct stat st;
        if (de->d_name[0] == '.' || strlen( de->d_name ) >= sizeof(entries->name)) continue;
        if (fstatat( dirfd( dir ), de->d_name, &st, AT_SYMLINK_NOFOLLOW ) || !S_ISREG( st.st_mode )) continue;
        if (count == capacity)
        {
            struct entry *new_entries = realloc( entries, (capacity + 64) * sizeof(*entries) );
            if (!new_entries) break;
            entries = new_entries;
            capacity += 64;
        }
        strcpy( entries[count].name, de->d_name );
        entries[count].size = (off_t)st.st_blocks * 512;
        entries[count].used = st.st_mtime;
        total += entries[count++].size;
    }
    while (count && ret)
    {
        for (i = oldest = 0; i < count; i++) if (entries[i].used < entries[oldest].used) oldest = i;
        if (total + need <= IGX_IMAGE_PAGES_KEEP && entries[oldest].used + IGX_IMAGE_PAGES_AGE > time( NULL )) break;
        if (unlinkat( dirfd( dir ), entries[oldest].name, 0 ) && errno != ENOENT) ret = FALSE;
        total -= entries[oldest].size;
        entries[oldest] = entries[--count];
    }
    free( entries );
    closedir( dir );
    return ret && !statfs( path, &fs ) && (off_t)fs.f_bavail * fs.f_bsize > need + IGX_IMAGE_PAGES_FREE;
}

static int igx_image_pages_create( const struct igx_image_pages *pages, const char *name, int image_fd, const struct stat *st,
                                   const IMAGE_SECTION_HEADER *sec, int sections, SIZE_T total_size, SIZE_T align_mask, void *buffer )
{
    static const SIZE_T sector_align = 0x1ff;
    struct igx_image_pages_header header = { IGX_IMAGE_PAGES_MAGIC };
    char temp[PATH_MAX];
    struct stat now;
    off_t bytes = 0;
    int i, j, fd;

    for (i = 0; i < pages->count; i++) bytes += pages->run[i].end - pages->run[i].start;
    if (bytes > IGX_IMAGE_PAGES_MAX || !igx_image_pages_room( name, bytes )) return -1;
    if (snprintf( temp, sizeof(temp), "%s.%x.%lx", name, getpid(), (ULONG_PTR)pages ) >= sizeof(temp)) return -1;
    if ((fd = open( temp, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600 )) == -1) return -1;
    if (ftruncate( fd, total_size )) goto failed;

    for (i = 0; i < sections; i++)
    {
        SIZE_T size = ROUND_SIZE( 0, sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData, align_mask );
        SIZE_T file_size = ROUND_SIZE( sec[i].PointerToRawData, sec[i].SizeOfRawData, sector_align );
        off_t offset = sec[i].PointerToRawData & ~sector_align;

        if (!sec[i].PointerToRawData || !file_size || offset >= st->st_size) continue;
        size = min( min( size, file_size ), st->st_size - offset );
        for (j = 0; j < pages->count; j++)
        {
            SIZE_T pos = max( pages->run[j].start, sec[i].VirtualAddress ), end = min( pages->run[j].end, sec[i].VirtualAddress + size );
            while (pos < end)
            {
                SIZE_T count = min( end - pos, IGX_IMAGE_PAGES_CHUNK );
                if (pread( image_fd, buffer, count, offset + (pos - sec[i].VirtualAddress) ) != count) goto failed;
                if (pwrite( fd, buffer, count, pos ) != count) goto failed;
                pos += count;
            }
        }
    }
    if (!igx_image_pages_hash( pages, fd, buffer, &header.hash )) goto failed;
    if (pwrite( fd, &header, sizeof(header), 0 ) != sizeof(header)) goto failed;
    if (fstat( image_fd, &now ) || now.st_size != st->st_size || memcmp( &now.st_mtimespec, &st->st_mtimespec, sizeof(now.st_mtimespec) ) ||
        memcmp( &now.st_ctimespec, &st->st_ctimespec, sizeof(now.st_ctimespec) )) goto failed;
    if (rename( temp, name )) goto failed;
    return fd;

failed:
    WARN_(module)( "cannot make %s: %s\n", debugstr_a(temp), strerror(errno) );
    unlink( temp );
    close( fd );
    return -1;
}

static void igx_image_pages_init( struct igx_image_pages *pages, const struct pe_image_info *info, const IMAGE_NT_HEADERS *nt,
                                  const IMAGE_SECTION_HEADER *sec, int image_fd, const struct stat *st, SIZE_T total_size, SIZE_T align_mask )
{
    static const SIZE_T sector_align = 0x1ff;
    const char *dir = getenv( "IGAMECX_IMAGE_PAGES" );
    SIZE_T start = 0, end = 0, last = 0, bytes = 0;
    struct igx_image_pages_header header;
    char name[PATH_MAX];
    off_t delta = 0;
    struct stat file;
    void *buffer;
    UINT64 hash;
    BOOL in_app;
    int i;

    pages->count = 0;
    pages->fd = -1;
    if (!dir || dir[0] != '/' || !S_ISREG( st->st_mode )) return;
    if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 && nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) return;
    in_app = info->wine_builtin && igx_in_app( image_fd );

    for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        SIZE_T size = ROUND_SIZE( 0, sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData, align_mask );
        SIZE_T file_size = ROUND_SIZE( sec[i].PointerToRawData, sec[i].SizeOfRawData, sector_align );
        off_t offset = 0;

        if (sec[i].VirtualAddress < last || sec[i].VirtualAddress > total_size || size > total_size - sec[i].VirtualAddress) goto failed;
        last = sec[i].VirtualAddress + size;
        if (!sec[i].PointerToRawData || !file_size) continue;
        if (sec[i].Characteristics & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_SHARED)) continue;
        if (in_app)
        {
            offset = (off_t)(sec[i].PointerToRawData & ~sector_align) - (off_t)sec[i].VirtualAddress;
            if (offset & host_page_mask) continue;
            size = min( size, file_size ) & ~align_mask;
        }
        if (end != sec[i].VirtualAddress || delta != offset)
        {
            if (end && !igx_image_pages_add( pages, start, end, delta )) goto failed;
            start = sec[i].VirtualAddress;
            delta = offset;
        }
        end = sec[i].VirtualAddress + size;
    }
    if (end && !igx_image_pages_add( pages, start, end, delta )) goto failed;
    if (in_app) return;

    for (i = 0; i < pages->count; i++) bytes += pages->run[i].end - pages->run[i].start;
    if (bytes < IGX_IMAGE_PAGES_MIN) goto failed;
    if (time( NULL ) - st->st_ctimespec.tv_sec < 600 && fcntl( image_fd, F_GETPATH, name ) != -1 && strcasestr( name, "/temp/" )) goto failed;
    if (snprintf( name, sizeof(name), "%s/%x-%llx-%llx-%llx.%lx-%llx.%lx", dir, st->st_dev, (long long)st->st_ino,
                  (long long)st->st_size, (long long)st->st_mtimespec.tv_sec, st->st_mtimespec.tv_nsec,
                  (long long)st->st_ctimespec.tv_sec, st->st_ctimespec.tv_nsec ) >= sizeof(name)) goto failed;
    if (!(buffer = malloc( IGX_IMAGE_PAGES_CHUNK ))) goto failed;
    if ((pages->fd = open( name, O_RDONLY | O_CLOEXEC )) != -1)
    {
        if (!fstat( pages->fd, &file ) && file.st_size == total_size &&
            pread( pages->fd, &header, sizeof(header), 0 ) == sizeof(header) && header.magic == IGX_IMAGE_PAGES_MAGIC &&
            igx_image_pages_hash( pages, pages->fd, buffer, &hash ) && hash == header.hash)
            futimens( pages->fd, NULL );
        else
        {
            WARN_(module)( "%s is damaged\n", debugstr_a(name) );
            close( pages->fd );
            pages->fd = -1;
        }
    }
    if (pages->fd == -1)
        pages->fd = igx_image_pages_create( pages, name, image_fd, st, sec, nt->FileHeader.NumberOfSections, total_size, align_mask, buffer );
    free( buffer );
    if (pages->fd != -1) return;

failed:
    pages->count = 0;
}

static NTSTATUS igx_image_pages_read( const struct igx_image_pages *pages, struct file_view *view, int fd, SIZE_T start,
                                      SIZE_T size, off_t offset, BOOL removable )
{
    SIZE_T pos = start, end = start + size;
    int i;

    for (i = 0; i <= pages->count && pos < end; i++)
    {
        SIZE_T next = i < pages->count ? pages->run[i].start : end;
        NTSTATUS status;

        if (next > end) next = end;
        if (next > pos && (status = map_file_into_view( view, fd, pos, next - pos, offset + (pos - start),
                                                        VPROT_COMMITTED | VPROT_READ | VPROT_WRITECOPY, removable )))
            return status;
        if (i < pages->count && pages->run[i].end > pos) pos = pages->run[i].end;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS igx_image_pages_map( struct igx_image_pages *pages, struct file_view *view, int image_fd )
{
    int i, fd = pages->fd != -1 ? pages->fd : image_fd;
    NTSTATUS status = STATUS_SUCCESS;

    for (i = 0; i < pages->count && !status; i++)
    {
        char *addr = (char *)view->base + pages->run[i].start;
        SIZE_T size = pages->run[i].end - pages->run[i].start;

        if (mmap( addr, size, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE, fd, pages->run[i].offset ) == addr) continue;
        WARN_(module)( "cannot map %lx bytes at %p: %s\n", size, addr, strerror(errno) );
        if (anon_mmap_fixed( addr, size, PROT_READ | PROT_WRITE, 0 ) == MAP_FAILED) status = STATUS_NO_MEMORY;
        else status = map_file_into_view( view, fd, pages->run[i].start, size, pages->run[i].offset,
                                          VPROT_COMMITTED | VPROT_READ | VPROT_WRITECOPY, TRUE );
    }
    if (pages->fd != -1) close( pages->fd );
    pages->fd = -1;
    return status;
}
#endif  /* __APPLE__ */

/***********************************************************************
 *           map_image_into_view
 *
 * Map an executable (PE format) image into an existing view.
 * virtual_mutex must be held by caller.
 */
static NTSTATUS map_image_into_view( struct file_view *view, const UNICODE_STRING *nt_name, int fd,
                                     struct pe_image_info *image_info, USHORT machine,
                                     int shared_fd, BOOL removable )
{
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    IMAGE_SECTION_HEADER *sections = NULL, *sec;
    IMAGE_DATA_DIRECTORY *imports, *dir;
    NTSTATUS status = STATUS_CONFLICTING_ADDRESSES;
    int i;
    off_t pos;
    struct stat st;
    char *header_end;
    char *ptr = view->base;
    SIZE_T header_size, header_map_size, total_size = view->size;
    SIZE_T align_mask = max( image_info->alignment - 1, page_mask );
    INT_PTR delta;
#ifdef __APPLE__
    struct igx_image_pages *pages = NULL;
#endif

    TRACE_(module)( "mapping PE file %s at %p-%p\n", debugstr_us(nt_name), ptr, ptr + total_size );

    /* map the header */

    fstat( fd, &st );
    header_size = min( image_info->header_size, st.st_size );
    header_map_size = min( image_info->header_map_size, ROUND_SIZE( 0, st.st_size, host_page_mask ));
    if ((status = map_pe_header( view->base, header_size, header_map_size, fd, &removable )))
        return status;

    status = STATUS_INVALID_IMAGE_FORMAT;  /* generic error */
    dos = (IMAGE_DOS_HEADER *)ptr;
    nt = (IMAGE_NT_HEADERS *)(ptr + dos->e_lfanew);
    header_end = ptr + ROUND_SIZE( 0, header_size, align_mask );
    memset( ptr + header_size, 0, header_end - (ptr + header_size) );
    if ((char *)(nt + 1) > header_end) return status;
    sec = IMAGE_FIRST_SECTION( nt );
    if ((char *)(sec + nt->FileHeader.NumberOfSections) > header_end) return status;
    if ((char *)(sec + nt->FileHeader.NumberOfSections) > ptr + image_info->header_map_size)
    {
        /* copy section data since it will get overwritten by a section mapping */
        if (!(sections = malloc( sizeof(*sections) * nt->FileHeader.NumberOfSections )))
            return STATUS_NO_MEMORY;
        memcpy( sections, sec, sizeof(*sections) * nt->FileHeader.NumberOfSections );
        sec = sections;
    }
    imports = get_data_dir( nt, total_size, IMAGE_DIRECTORY_ENTRY_IMPORT );

    /* check for non page-aligned binary */

    if (image_info->image_flags & IMAGE_FLAGS_ImageMappedFlat)
    {
        /* unaligned sections, this happens for native subsystem binaries */
        /* in that case Windows simply maps in the whole file */

        total_size = min( total_size, ROUND_SIZE( 0, st.st_size, page_mask ));
        if (map_file_into_view( view, fd, 0, total_size, 0, VPROT_COMMITTED | VPROT_READ | VPROT_WRITECOPY,
                                removable ) != STATUS_SUCCESS) goto done;

        /* check that all sections are loaded at the right offset */
        if (nt->OptionalHeader.FileAlignment != nt->OptionalHeader.SectionAlignment) goto done;
        for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
        {
            if (sec[i].VirtualAddress != sec[i].PointerToRawData)
                goto done;  /* Windows refuses to load in that case too */
        }

        view->image_machine = nt->FileHeader.Machine;

        /* set the image protections */
        set_vprot( view, ptr, total_size, VPROT_COMMITTED | VPROT_READ | VPROT_WRITECOPY | VPROT_EXEC );

        /* no relocations are performed on non page-aligned binaries */
        status = STATUS_SUCCESS;
        goto done;
    }


    /* map all the sections */

#ifdef __APPLE__
    if ((pages = malloc( sizeof(*pages) ))) igx_image_pages_init( pages, image_info, nt, sec, fd, &st, total_size, align_mask );
#endif

    for (i = pos = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        static const SIZE_T sector_align = 0x1ff;
        SIZE_T map_size, file_start, file_size, end;

        if (!sec[i].Misc.VirtualSize)
            map_size = ROUND_SIZE( 0, sec[i].SizeOfRawData, align_mask );
        else
            map_size = ROUND_SIZE( 0, sec[i].Misc.VirtualSize, align_mask );

        /* file positions are rounded to sector boundaries regardless of OptionalHeader.FileAlignment */
        file_start = sec[i].PointerToRawData & ~sector_align;
        file_size = ROUND_SIZE( sec[i].PointerToRawData, sec[i].SizeOfRawData, sector_align );
        if (file_size > map_size) file_size = map_size;

        /* a few sanity checks */
        end = sec[i].VirtualAddress + ROUND_SIZE( sec[i].VirtualAddress, map_size, align_mask );
        if (sec[i].VirtualAddress > total_size || end > total_size || end < sec[i].VirtualAddress)
        {
            WARN_(module)( "%s section %.8s too large (%x+%lx/%lx)\n",
                           debugstr_us(nt_name), sec[i].Name, sec[i].VirtualAddress, map_size, total_size );
            goto done;
        }

        if ((sec[i].Characteristics & IMAGE_SCN_MEM_SHARED) &&
            (sec[i].Characteristics & IMAGE_SCN_MEM_WRITE))
        {
            TRACE_(module)( "%s mapping shared section %.8s at %p off %x (%x) size %lx (%lx) flags %x\n",
                            debugstr_us(nt_name), sec[i].Name, ptr + sec[i].VirtualAddress,
                            sec[i].PointerToRawData, (int)pos, file_size, map_size,
                            sec[i].Characteristics );
            if (map_file_into_view( view, shared_fd, sec[i].VirtualAddress, map_size, pos,
                                    VPROT_COMMITTED | VPROT_READ | VPROT_WRITE, FALSE ) != STATUS_SUCCESS)
            {
                ERR_(module)( "Could not map %s shared section %.8s\n", debugstr_us(nt_name), sec[i].Name );
                goto done;
            }

            /* check if the import directory falls inside this section */
            if (imports && imports->VirtualAddress >= sec[i].VirtualAddress &&
                imports->VirtualAddress < sec[i].VirtualAddress + map_size)
            {
                UINT_PTR base = imports->VirtualAddress & ~host_page_mask;
                UINT_PTR end = base + ROUND_SIZE( imports->VirtualAddress, imports->Size, host_page_mask );
                if (end > sec[i].VirtualAddress + map_size) end = sec[i].VirtualAddress + map_size;
                if (end > base)
                    map_file_into_view( view, shared_fd, base, end - base,
                                        pos + (base - sec[i].VirtualAddress),
                                        VPROT_COMMITTED | VPROT_READ | VPROT_WRITECOPY, FALSE );
            }
            pos += map_size;
            continue;
        }

        TRACE_(module)( "mapping %s section %.8s at %p off %x size %x virt %x flags %x\n",
                        debugstr_us(nt_name), sec[i].Name, ptr + sec[i].VirtualAddress,
                        sec[i].PointerToRawData, sec[i].SizeOfRawData,
                        sec[i].Misc.VirtualSize, sec[i].Characteristics );

        if (!sec[i].PointerToRawData || !file_size) continue;

        /* Note: if the section is not aligned properly map_file_into_view will magically
         *       fall back to read(), so we don't need to check anything here.
         */
        end = file_start + file_size;
        if (sec[i].PointerToRawData >= st.st_size ||
            end > ((st.st_size + sector_align) & ~sector_align) ||
            end < file_start ||
#ifdef __APPLE__
            (pages && pages->count ?
                igx_image_pages_read( pages, view, fd, sec[i].VirtualAddress, file_size, file_start, removable ) :
#endif
            map_file_into_view( view, fd, sec[i].VirtualAddress, file_size, file_start,
                                VPROT_COMMITTED | VPROT_READ | VPROT_WRITECOPY,
                                removable )
#ifdef __APPLE__
            )
#endif
            != STATUS_SUCCESS)
        {
            ERR_(module)( "Could not map %s section %.8s, file probably truncated\n",
                          debugstr_us(nt_name), sec[i].Name );
            goto done;
        }

        if (file_size & align_mask)
        {
            end = ROUND_SIZE( 0, file_size, align_mask );
            if (end > map_size) end = map_size;
            TRACE_(module)("clearing %p - %p\n",
                           ptr + sec[i].VirtualAddress + file_size,
                           ptr + sec[i].VirtualAddress + end );
            memset( ptr + sec[i].VirtualAddress + file_size, 0, end - file_size );
        }
    }
#ifdef __APPLE__
    if (pages && pages->count && (status = igx_image_pages_map( pages, view, fd )))
    {
        ERR_(module)( "Could not map the pages of %s, status %x\n", debugstr_us(nt_name), status );
        goto done;
    }
    status = STATUS_INVALID_IMAGE_FORMAT;
#endif

#ifdef __aarch64__
    if ((dir = get_data_dir( nt, total_size, IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG )))
    {
        if (image_info->machine == IMAGE_FILE_MACHINE_ARM64 &&
            (machine == IMAGE_FILE_MACHINE_AMD64 ||
             (!machine && main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64)))
        {
            update_arm64x_mapping( view, nt, dir, sec );
            /* reload changed machine from NT header */
            image_info->machine = nt->FileHeader.Machine;
        }
        if (image_info->machine == IMAGE_FILE_MACHINE_AMD64)
            update_arm64ec_ranges( view, nt, dir, &image_info->entry_point );
    }
#endif
    if (machine && machine != nt->FileHeader.Machine)
    {
        status = STATUS_NOT_SUPPORTED;
        goto done;
    }

    view->image_machine = nt->FileHeader.Machine;

    /* relocate to dynamic base */

    if (image_info->map_addr && (delta = image_info->map_addr - image_info->base))
    {
        TRACE_(module)( "relocating %s dynamic base %lx -> %lx mapped at %p\n", debugstr_us(nt_name),
                        (ULONG_PTR)image_info->base, (ULONG_PTR)image_info->map_addr, ptr );

        if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
            ((IMAGE_NT_HEADERS64 *)nt)->OptionalHeader.ImageBase = image_info->map_addr;
        else
            ((IMAGE_NT_HEADERS32 *)nt)->OptionalHeader.ImageBase = image_info->map_addr;

        if ((dir = get_data_dir( nt, total_size, IMAGE_DIRECTORY_ENTRY_BASERELOC )))
        {
            IMAGE_BASE_RELOCATION *rel = (IMAGE_BASE_RELOCATION *)(ptr + dir->VirtualAddress);
            IMAGE_BASE_RELOCATION *end = (IMAGE_BASE_RELOCATION *)((char *)rel + dir->Size);

            while (rel && rel < end - 1 && rel->SizeOfBlock && rel->VirtualAddress < total_size)
                rel = process_relocation_block( ptr + rel->VirtualAddress, rel, delta );
        }
    }

    /* set the image protections */

    set_vprot( view, ptr, ROUND_SIZE( 0, header_size, align_mask ), VPROT_COMMITTED | VPROT_READ );

#if defined(__APPLE__) && TARGET_OS_IPHONE
    {
        SIZE_T head = ROUND_SIZE( 0, header_size, align_mask );
        if (total_size > head)
            set_page_vprot( ptr + head, total_size - head, VPROT_COMMITTED | VPROT_READ );
    }
#endif

    for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        SIZE_T size;
        BYTE vprot = VPROT_COMMITTED;

        if (sec[i].Misc.VirtualSize)
            size = ROUND_SIZE( sec[i].VirtualAddress, sec[i].Misc.VirtualSize, align_mask );
        else
            size = ROUND_SIZE( sec[i].VirtualAddress, sec[i].SizeOfRawData, align_mask );

        if (sec[i].Characteristics & IMAGE_SCN_MEM_READ)    vprot |= VPROT_READ;
        if (sec[i].Characteristics & IMAGE_SCN_MEM_WRITE)   vprot |= VPROT_WRITECOPY;
        if (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) vprot |= VPROT_EXEC;

#if defined(__APPLE__) && TARGET_OS_IPHONE
        if (igamecx_txm_pe_dualview_enabled() && (vprot & VPROT_EXEC) &&
            nt->FileHeader.Machine == IMAGE_FILE_MACHINE_ARM64)
        {
            if (!igamecx_signed_text_install( fd, ptr + sec[i].VirtualAddress, size, nt_name ) &&
                !igamecx_txm_install_exec_section( ptr + sec[i].VirtualAddress, size ))
            {
                ERR( "iGameCX TXM-PE: could not install exec section %.8s of %s — failing load\n",
                     sec[i].Name, debugstr_us(nt_name) );
                status = STATUS_INVALID_IMAGE_FORMAT;
                goto done;
            }
        }
#endif
        if (!set_vprot( view, ptr + sec[i].VirtualAddress, size, vprot ) && (vprot & VPROT_EXEC))
            ERR( "failed to set %08x protection on %s section %.8s, noexec filesystem?\n",
                 sec[i].Characteristics, debugstr_us(nt_name), sec[i].Name );
#if defined(__APPLE__) && TARGET_OS_IPHONE
        if ((vprot & VPROT_EXEC) && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_ARM64)
        {
            static unsigned long igx_pl;
            if (++igx_pl <= 24)
                igamecx_txm_diag_region( "postload-native-exec", ptr + sec[i].VirtualAddress, -1, 0 );
        }
#endif
    }

#ifdef VALGRIND_LOAD_PDB_DEBUGINFO
    VALGRIND_LOAD_PDB_DEBUGINFO(fd, ptr, total_size, ptr - (char *)wine_server_get_ptr( image_info->base ));
#endif
    status = STATUS_SUCCESS;

done:
#ifdef __APPLE__
    if (pages && pages->fd != -1) close( pages->fd );
    free( pages );
#endif
    free( sections );
    return status;
}


/***********************************************************************
 *             free_pe_mapping_info
 */
static void free_pe_mapping_info( struct pe_mapping_info *info )
{
    if (info->shared_file) NtClose( info->shared_file );
    free( info );
}


/***********************************************************************
 *             get_mapping_info
 */
static unsigned int get_mapping_info( HANDLE handle, ACCESS_MASK access, unsigned int *sec_flags,
                                      mem_size_t *full_size, struct pe_mapping_info **info_ret )
{
    struct pe_mapping_info *info;
    SIZE_T total, size = 2048;
    unsigned int status;

    *info_ret = NULL;
    for (;;)
    {
        if (!(info = malloc( offsetof(struct pe_mapping_info, image) + size ))) return STATUS_NO_MEMORY;

        SERVER_START_REQ( get_mapping_info )
        {
            req->handle = wine_server_obj_handle( handle );
            req->access = access;
            wine_server_set_reply( req, &info->image, size );
            status = wine_server_call( req );
            *sec_flags   = reply->flags;
            *full_size   = reply->size;
            total        = reply->total;
            info->shared_file = wine_server_ptr_handle( reply->shared_file );
            info->version_len = reply->ver_len;
            info->nt_name.Length = info->nt_name.MaximumLength = reply->name_len;
        }
        SERVER_END_REQ;
        if (!status && total <= size) break;
        free_pe_mapping_info( info );
        if (status) return status;
        size = total;
    }

    if (total)
    {
        info->version_res     = info->data;
        info->nt_name.Buffer  = (WCHAR *)(info->data + info->version_len);
        info->exp_name.Buffer = info->data + info->version_len + info->nt_name.Length;
        info->exp_name.Length = total - sizeof(info->image) - info->version_len - info->nt_name.Length;
        info->exp_name.MaximumLength = info->exp_name.Length;
        *info_ret = info;
    }
    else free_pe_mapping_info( info );

    return STATUS_SUCCESS;
}


static BOOL igamecx_pe32_preferred_base( const struct pe_image_info *image_info )
{
    static int on = -1;
    if (image_info->machine != IMAGE_FILE_MACHINE_I386) return FALSE;
    if (image_info->wine_builtin && (image_info->image_charact & IMAGE_FILE_DLL)) return FALSE;
    if (on < 0)
    {
        const char *aslr = getenv( "IGAMECX_GUEST_ASLR" );
        on = !(aslr && aslr[0] == '1');
    }
    return on;
}


/***********************************************************************
 *             map_image_view
 *
 * Map a view for a PE image at an appropriate address.
 */
static NTSTATUS map_image_view( struct file_view **view_ret, struct pe_image_info *image_info, SIZE_T size,
                                ULONG_PTR limit_low, ULONG_PTR limit_high, ULONG alloc_type )
{
    unsigned int vprot = SEC_IMAGE | SEC_FILE | VPROT_COMMITTED | VPROT_READ | VPROT_EXEC | VPROT_WRITECOPY;
    client_ptr_t base;
    NTSTATUS status;
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    BOOL fixed = igamecx_slot_band && igamecx_image_band_wanted && (image_info->image_charact & IMAGE_FILE_RELOCS_STRIPPED) &&
                 igamecx_in_image_band( wine_server_get_ptr( image_info->base ), size );

    if (igamecx_slot_band && !limit_high && image_info->machine == IMAGE_FILE_MACHINE_ARM64 && image_info->wine_builtin)
    {
        size_t host_size = ROUND_SIZE( 0, size, host_page_mask );
        void *ptr = MAP_FAILED;

        if (getenv( "IGAMECX_TEST_RUNTIME_ABOVE" ))
        {
            char *above = (char *)user_space_limit + 0x40000000;
            int i;
            for (i = 0; i < 128 && ptr == MAP_FAILED; i++, above += 0x40000000)
            {
                ptr = mmap( above, host_size, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANON, -1, 0 );
                if (ptr == MAP_FAILED || ptr == above) continue;
                munmap( ptr, host_size );
                ptr = MAP_FAILED;
            }
            fprintf( stderr, "[iGameCX slot] test: the runtime's code at %p, above the limit %p\n", ptr, user_space_limit );
        }
        if (ptr == MAP_FAILED) ptr = map_anon_area( host_size, get_unix_prot( vprot ), granularity_mask );
        if (ptr != MAP_FAILED)
        {
            if ((status = create_view( view_ret, ptr, size, vprot ))) unmap_area( ptr, host_size );
            return status;
        }
        WARN( "no place outside the band for %#lx bytes of the runtime's code: %s\n", size, strerror( errno ) );
    }
#endif

    limit_low = max( limit_low, (ULONG_PTR)address_space_start );  /* make sure the DOS area remains free */
    if (!limit_high) limit_high = (ULONG_PTR)user_space_limit;

    if (igamecx_guest_window_base && image_info->machine == IMAGE_FILE_MACHINE_I386)
    {
        limit_low  = 0x10000;
        limit_high = 0xffffffffull;
    }

    /* first try the specified base */

    if (!(base = image_info->map_addr))
    {
        switch (mitigation_options[0] & PROCESS_CREATION_MITIGATION_POLICY_FORCE_RELOCATE_IMAGES_MASK)
        {
        case PROCESS_CREATION_MITIGATION_POLICY_FORCE_RELOCATE_IMAGES_ALWAYS_ON:
            if ((image_info->image_charact & IMAGE_FILE_RELOCS_STRIPPED) &&
                (image_info->contains_code ||
                 !(main_image_info.ImageFlags & IMAGE_FLAGS_ImageDynamicallyRelocated)))
                base = image_info->base;
            break;
        case PROCESS_CREATION_MITIGATION_POLICY_FORCE_RELOCATE_IMAGES_ALWAYS_ON_REQ_RELOCS:
            if (image_info->image_charact & IMAGE_FILE_RELOCS_STRIPPED)
                return STATUS_ILLEGAL_DLL_RELOCATION;
            break;
        case PROCESS_CREATION_MITIGATION_POLICY_FORCE_RELOCATE_IMAGES_ALWAYS_OFF:
            base = image_info->base;
            break;
        default:
            if ((image_info->image_charact & IMAGE_FILE_RELOCS_STRIPPED) ||
                !(image_info->dll_charact & IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE) ||
                igamecx_pe32_preferred_base( image_info ) ||
                image_info->contains_code ||
                !(main_image_info.ImageFlags & IMAGE_FLAGS_ImageDynamicallyRelocated))
                base = image_info->base;
            break;
        }
    }
    if (base && (ULONG_PTR)base == base)
    {
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
        if (fixed) status = map_view( view_ret, wine_server_get_ptr( base ), size, alloc_type, vprot, 0, 0, 0 );
        else
#endif
        status = map_view( view_ret, wine_server_get_ptr( base ), size,
                           alloc_type, vprot, limit_low, limit_high, 0 );
        if (!status) return status;
        if (igamecx_fixed_map_trace())
            fprintf( stderr, "[iGameCX P6-198 FIXEDMAP] preferred base REFUSED base=%p size=%zx "
                     "status=%08x limit_low=%llx limit_high=%llx address_space_start=%p "
                     "address_space_limit=%p host_addr_space_limit=%p user_space_limit=%p "
                     "charact=%04x -> falling back to a free search\n",
                     base, (size_t)size, (unsigned)status,
                     (unsigned long long)limit_low, (unsigned long long)limit_high,
                     address_space_start, address_space_limit, host_addr_space_limit,
                     user_space_limit, (unsigned)image_info->image_charact );
    }

    /* then some appropriate address range */

    if (image_info->base < limit_4g)
    {
        ULONG_PTR end = min( limit_4g - 1, get_wow_user_space_limit() );
        if (limit_low < end && end < limit_high)
        {
            status = map_view( view_ret, NULL, size, 0, vprot, limit_low, end, 0 );
            if (!status) return status;
        }
    }

    /* then any suitable address */

    return map_view( view_ret, NULL, size, 0, vprot, limit_low, limit_high, 0 );
}


static struct { client_ptr_t server, here; } igamecx_image_bases[512];
static unsigned int igamecx_image_base_count;

static BOOL igamecx_image_base_out_of_reach( const struct pe_image_info *image_info, SIZE_T size )
{
    client_ptr_t start = wine_server_client_ptr( address_space_start ), end = wine_server_client_ptr( user_space_limit );

    return image_info->map_addr && (image_info->map_addr < start || image_info->map_addr >= end || size > end - image_info->map_addr);
}

static client_ptr_t *igamecx_find_image_base( client_ptr_t server )
{
    unsigned int i;

    for (i = 0; i < igamecx_image_base_count; i++)
        if (igamecx_image_bases[i].server == server) return &igamecx_image_bases[i].here;
    return NULL;
}


/***********************************************************************
 *             virtual_map_image
 *
 * Map a PE image section into memory.
 */
static NTSTATUS virtual_map_image( HANDLE mapping, void **addr_ptr, SIZE_T *size_ptr,
                                   ULONG_PTR limit_low, ULONG_PTR limit_high, ULONG alloc_type,
                                   struct pe_mapping_info *pe_mapping, USHORT machine,
                                   BOOL is_builtin, off_t offset)
{
    int unix_fd = -1, needs_close;
    int shared_fd = -1, shared_needs_close = 0;
    SIZE_T size = pe_mapping->image.map_size;
    struct file_view *view;
    unsigned int status;
    BOOL own_base = FALSE;
    sigset_t sigset;

    if (offset >= size)
        return STATUS_INVALID_PARAMETER;

    if ((status = server_get_unix_fd( mapping, 0, &unix_fd, &needs_close, NULL, NULL )))
        return status;

    if (pe_mapping->shared_file &&
        ((status = server_get_unix_fd( pe_mapping->shared_file, FILE_READ_DATA|FILE_WRITE_DATA,
                                       &shared_fd, &shared_needs_close, NULL, NULL ))))
    {
        if (needs_close) close( unix_fd );
        return status;
    }

    if (!pe_mapping->image.map_addr &&
        (pe_mapping->image.image_flags & IMAGE_FLAGS_ImageDynamicallyRelocated) &&
        !igamecx_pe32_preferred_base( &pe_mapping->image ))
    {
        SERVER_START_REQ( get_image_map_address )
        {
            req->handle = wine_server_obj_handle( mapping );
            if (!wine_server_call( req )) pe_mapping->image.map_addr = reply->addr;
        }
        SERVER_END_REQ;
    }

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );

    if (igamecx_image_base_out_of_reach( &pe_mapping->image, size ))
    {
        client_ptr_t server = pe_mapping->image.map_addr, *here = igamecx_find_image_base( server );

        if (here) pe_mapping->image.map_addr = *here;
        status = map_image_view( &view, &pe_mapping->image, size, limit_low, limit_high, alloc_type );
        if (status) goto done;
        if (!here && igamecx_image_base_count < ARRAY_SIZE( igamecx_image_bases ))
        {
            pe_mapping->image.map_addr = wine_server_client_ptr( view->base );
            igamecx_image_bases[igamecx_image_base_count].server = server;
            igamecx_image_bases[igamecx_image_base_count++].here = pe_mapping->image.map_addr;
        }
        own_base = TRUE;
    }
    else status = map_image_view( &view, &pe_mapping->image, size, limit_low, limit_high, alloc_type );
    if (status) goto done;
    {
        static int trace = -1;
        if (trace < 0) trace = getenv( "IGAMECX_IMAGE_MAP_TRACE" ) ? 1 : 0;
        if (trace)
        {
            const char *wb = igamecx_guest_window_base;
            BOOL in_win = wb && (const char *)view->base >= wb &&
                          (const char *)view->base < wb + igamecx_guest_window_size;
            fprintf( stderr, "[iGameCX P6-155] image map machine=%04x base=%p size=%08lx -> guest %08lx %s\n",
                     (unsigned)pe_mapping->image.machine, view->base, (unsigned long)size,
                     (unsigned long)(ULONG_PTR)view->base,
                     wb ? (in_win ? "IN-WINDOW" : "*** OUTSIDE WINDOW ***") : "(no window)" );
        }
    }

    status = map_image_into_view( view, &pe_mapping->nt_name, unix_fd, &pe_mapping->image,
                                  machine, shared_fd, needs_close );
    if (status == STATUS_SUCCESS)
    {
        if (offset)
        {
            free_pages( view, view->base, offset );
            size -= offset;
        }

        pe_mapping->image.base = wine_server_client_ptr( view->base );
        SERVER_START_REQ( map_image_view )
        {
            req->mapping = wine_server_obj_handle( mapping );
            req->base    = pe_mapping->image.base;
            req->size    = size;
            req->entry   = pe_mapping->image.entry_point;
            req->machine = pe_mapping->image.machine;
            req->offset  = offset;
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        if (own_base && status == STATUS_IMAGE_NOT_AT_BASE && pe_mapping->image.base == pe_mapping->image.map_addr + offset)
            status = STATUS_SUCCESS;
    }
    if (NT_SUCCESS(status))
    {
        if (is_builtin && !offset) add_builtin_module( view->base, NULL );
        *addr_ptr = view->base;
        *size_ptr = size;
        VIRTUAL_DEBUG_DUMP_VIEW( view );
    }
    else delete_view( view );

done:
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    if (needs_close) close( unix_fd );
    if (shared_needs_close) close( shared_fd );
    return status;
}


/***********************************************************************
 *             virtual_map_section
 *
 * Map a file section into memory.
 */
static unsigned int virtual_map_section( HANDLE handle, PVOID *addr_ptr, ULONG_PTR limit_low,
                                         ULONG_PTR limit_high, SIZE_T commit_size,
                                         const LARGE_INTEGER *offset_ptr, SIZE_T *size_ptr,
                                         ULONG alloc_type, ULONG protect, USHORT machine )
{
    unsigned int res;
    mem_size_t full_size;
    ACCESS_MASK access;
    SIZE_T size;
    struct pe_mapping_info *pe_mapping;
    void *base;
    int unix_handle = -1, needs_close;
    unsigned int vprot, sec_flags;
    struct file_view *view;
    LARGE_INTEGER offset;
    sigset_t sigset;
    static int igx_dib_trace_on = -1;
    BOOL igx_dib_trace;

    if (igx_dib_trace_on < 0)
    {
        const char *e = getenv( "IGAMECX_DIBSECTION_TRACE" );
        igx_dib_trace_on = e && e[0] == '1' && !e[1];
    }
    igx_dib_trace = igx_dib_trace_on && size_ptr && *size_ptr == 4 && protect == PAGE_READWRITE;

    if (igx_dib_trace)
        fprintf( stderr, "[iGameCX P6-206 MAP] p%04x t%04x stage=entry handle=%p protect=%#x offset=%s size=%zu\n",
                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread,
                 handle, protect, wine_dbgstr_longlong( offset_ptr ? offset_ptr->QuadPart : 0 ), *size_ptr );

    switch(protect)
    {
    case PAGE_NOACCESS:
    case PAGE_READONLY:
    case PAGE_WRITECOPY:
        access = SECTION_MAP_READ;
        break;
    case PAGE_READWRITE:
        access = SECTION_MAP_WRITE;
        break;
    case PAGE_EXECUTE:
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_WRITECOPY:
        access = SECTION_MAP_READ | SECTION_MAP_EXECUTE;
        break;
    case PAGE_EXECUTE_READWRITE:
        access = SECTION_MAP_WRITE | SECTION_MAP_EXECUTE;
        break;
    default:
        if (igx_dib_trace) fprintf( stderr, "[iGameCX P6-206 MAP] stage=protect-switch status=%#x protect=%#x\n",
                                    STATUS_INVALID_PAGE_PROTECTION, protect );
        return STATUS_INVALID_PAGE_PROTECTION;
    }

    res = get_mapping_info( handle, access, &sec_flags, &full_size, &pe_mapping );
    if (res)
    {
        if (igx_dib_trace) fprintf( stderr, "[iGameCX P6-206 MAP] stage=get-mapping-info status=%#x access=%#x\n", res, access );
        return res;
    }
    if (igx_dib_trace) fprintf( stderr, "[iGameCX P6-206 MAP] stage=get-mapping-info status=0 access=%#x sec_flags=%#x full_size=%s pe=%d\n",
                                access, sec_flags, wine_dbgstr_longlong( full_size ), !!pe_mapping );

    offset.QuadPart = offset_ptr ? offset_ptr->QuadPart : 0;

    if (pe_mapping)
    {
        SECTION_IMAGE_INFORMATION info;
        ULONG64 prev = 0;
        struct thread_data *data = get_thread_data();
        TEB64 *teb64 = get_teb64( data->teb );

        if (teb64)
        {
            prev = teb64->Tib.ArbitraryUserPointer;
            teb64->Tib.ArbitraryUserPointer = PtrToUlong(data->teb->Tib.ArbitraryUserPointer);
        }
        /* check if we can replace that mapping with the builtin */
        res = load_builtin( pe_mapping, machine, &info, addr_ptr, size_ptr,
                            limit_low, limit_high, offset.QuadPart );
        if (res == STATUS_IMAGE_ALREADY_LOADED)
            res = virtual_map_image( handle, addr_ptr, size_ptr, limit_low, limit_high,
                                     alloc_type, pe_mapping, machine, FALSE, offset.QuadPart );
        free_pe_mapping_info( pe_mapping );
        if (teb64) teb64->Tib.ArbitraryUserPointer = prev;
        return res;
    }

    base = *addr_ptr;
    if (offset.QuadPart >= full_size) return STATUS_INVALID_PARAMETER;
    if (*size_ptr)
    {
        size = *size_ptr;
        if (size > full_size - offset.QuadPart) return STATUS_INVALID_VIEW_SIZE;
    }
    else
    {
        size = full_size - offset.QuadPart;
        if (size != full_size - offset.QuadPart)  /* truncated */
        {
            WARN( "Files larger than 4Gb (%s) not supported on this platform\n",
                  wine_dbgstr_longlong(full_size) );
            return STATUS_INVALID_PARAMETER;
        }
    }
    if (!(size = ROUND_SIZE( 0, size, page_mask ))) return STATUS_INVALID_PARAMETER;  /* wrap-around */

    get_vprot_flags( protect, &vprot, FALSE );
    vprot |= sec_flags;
    if (!(sec_flags & SEC_RESERVE)) vprot |= VPROT_COMMITTED;

    if ((res = server_get_unix_fd( handle, 0, &unix_handle, &needs_close, NULL, NULL )))
    {
        if (igx_dib_trace) fprintf( stderr, "[iGameCX P6-206 MAP] stage=get-unix-fd status=%#x\n", res );
        return res;
    }
    if (igx_dib_trace) fprintf( stderr, "[iGameCX P6-206 MAP] stage=get-unix-fd status=0 fd=%d needs_close=%d vprot=%#x\n",
                                unix_handle, needs_close, vprot );

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );

    res = map_view( &view, base, size, alloc_type, vprot, limit_low, limit_high, 0 );
    if (res)
    {
        if (igx_dib_trace) fprintf( stderr, "[iGameCX P6-206 MAP] stage=map-view status=%#x size=%zu vprot=%#x\n", res, size, vprot );
        goto done;
    }

    TRACE( "handle=%p size=%lx offset=%s\n", handle, size, wine_dbgstr_longlong(offset.QuadPart) );
    res = map_file_into_view( view, unix_handle, 0, size, offset.QuadPart, vprot, needs_close );
    if (igx_dib_trace) fprintf( stderr, "[iGameCX P6-206 MAP] stage=map-file status=%#x errno=%d size=%zu vprot=%#x view_protect=%#x\n",
                                res, errno, size, vprot, view->protect );
    if (res == STATUS_SUCCESS)
    {
        /* file mappings must always be accessible */
        mprotect_range( view->base, view->size, vprot | VPROT_COMMITTED, 0 );

        SERVER_START_REQ( map_view )
        {
            req->mapping = wine_server_obj_handle( handle );
            req->access  = access;
            req->base    = wine_server_client_ptr( view->base );
            req->size    = size;
            req->start   = offset.QuadPart;
            res = wine_server_call( req );
        }
        SERVER_END_REQ;
        if (igx_dib_trace) fprintf( stderr, "[iGameCX P6-206 MAP] stage=server-map-view status=%#x access=%#x\n", res, access );
    }
    else ERR( "mapping %p %lx %s failed\n", view->base, size, wine_dbgstr_longlong(offset.QuadPart) );

    if (NT_SUCCESS(res))
    {
        *addr_ptr = view->base;
        *size_ptr = size;
        VIRTUAL_DEBUG_DUMP_VIEW( view );
    }
    else delete_view( view );

done:
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    if (needs_close) close( unix_handle );
    return res;
}


/***********************************************************************
 *           virtual_init
 */
void virtual_init(void)
{
    void * const low_64k = (void *)0x10000;
    const struct preload_info **preload_info_ptr = dlsym( RTLD_DEFAULT, "wine_main_preload_info" );
    const struct preload_info *preload_info = preload_info_ptr ? *preload_info_ptr : NULL;
    pthread_mutexattr_t attr;
    BOOL slot_band;

    pthread_key_create( &thread_data_key, NULL );
    pthread_mutexattr_init( &attr );
    pthread_mutexattr_settype( &attr, PTHREAD_MUTEX_RECURSIVE );
    pthread_mutex_init( &virtual_mutex, &attr );
    pthread_mutexattr_destroy( &attr );

#ifdef __aarch64__
    host_page_size = sysconf( _SC_PAGESIZE );
    host_page_mask = host_page_size - 1;
    TRACE( "host page size: %uk\n", (UINT)host_page_size / 1024 );
#endif
    host_addr_space_limit = get_host_addr_space_limit();
    TRACE( "host addr space limit: %p\n", host_addr_space_limit );

    mem_areas = anon_mmap_alloc( mem_areas_size * sizeof(*mem_areas), PROT_READ | PROT_WRITE );
    memcpy( mem_areas, initial_mem_areas, mem_areas_count * sizeof(*mem_areas) );

#ifdef _WIN64
    {
        const char *low_va = getenv( "IGAMECX_WINE_LOW_VA" );
        if (low_va && *low_va)
        {
            unsigned long long ceiling = strtoull( low_va, NULL, 0 );
            if (ceiling > (unsigned long long)(ULONG_PTR)address_space_start)
            {
                address_space_limit = (void *)(ULONG_PTR)ceiling;
                user_space_limit    = (void *)(ULONG_PTR)ceiling;
                working_set_limit   = (void *)(ULONG_PTR)ceiling;
                if ((ULONG_PTR)host_addr_space_limit > ceiling)
                    host_addr_space_limit = (void *)(ULONG_PTR)ceiling;
                fprintf( stderr, "[iGameCX P6-138 wine-low] user/address/working_set limit -> %p\n",
                         (void *)(ULONG_PTR)ceiling );
            }
        }
    }
#endif

    if (getenv( "IGAMECX_SLOT_VA_BAND" ))
    {
        igamecx_take_home();
        igamecx_reserve_guest_window();
    }
    slot_band = igamecx_reserve_slot_band();

    if (slot_band) { }
    else if (preload_info) for (int i = 0; preload_info[i].size; i++)
    {
        void *addr = preload_info[i].addr;
        size_t size = preload_info[i].size;

        dos_space_start = min( dos_space_start, addr );
        if (addr < low_64k)
        {
            size -= (char *)low_64k - (char *)addr;
            addr = low_64k;
        }
        set_mem_area_state( addr, size, AREA_RESERVED );

        if (addr < high_range.start) low_range.end = max( (char *)low_range.end, (char *)addr + size );
    }
    else
    {
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
        low_range.start = max( low_range.start, address_space_start );
#endif
        reserve_area( low_range.start, low_range.end );
        if (!is_win64) reserve_area( high_range.start, high_range.end );
    }

    if (high_range.start > host_addr_space_limit)
        high_range.start = high_range.end = ROUND_ADDR( host_addr_space_limit, limit_4g - 1 );

    igamecx_reserve_image_base_band();
    igamecx_reserve_guest_window();

#ifdef _WIN64
    pages_vprot_size = ((size_t)host_addr_space_limit >> page_shift >> pages_vprot_shift) + 1;
#ifdef __APPLE__
    {
        for (unsigned int i = 0; i < mem_areas_count - 1; i++)
        {
            size_t end = (size_t)mem_area_end( i );

            if (mem_area_state( i ) == AREA_FREE) continue;
            pages_vprot_size = max( pages_vprot_size, (end >> page_shift >> pages_vprot_shift) + 1 );
        }
        pages_vprot_size = max( pages_vprot_size, (((size_t)1 << 47) >> page_shift >> pages_vprot_shift) );
    }
#endif
    if (igx_vprot_ro_trap())
        pages_vprot = anon_mmap_alloc( pages_vprot_size * sizeof(*pages_vprot), PROT_READ | PROT_WRITE );
    else
        pages_vprot = calloc( pages_vprot_size, sizeof(*pages_vprot) );
    assert( pages_vprot != NULL && pages_vprot != MAP_FAILED );
#else
    pages_vprot = anon_mmap_alloc( 1U << (32 - page_shift), PROT_READ | PROT_WRITE );
    assert( pages_vprot != MAP_FAILED );
#endif
    view_block_start = anon_mmap_alloc( view_block_size, PROT_READ | PROT_WRITE );
    view_block_end = view_block_start + view_block_size / sizeof(*view_block_start);
    assert( view_block_start != MAP_FAILED );

    write_exec_disallowed = is_write_exec_disallowed( view_block_start );
    wine_rb_init( &views_tree, compare_view );
    kernel_writewatch_init();

#ifdef _WIN64
    igx_vprot_l1_arm_ro();
#endif
}


/***********************************************************************
 *           get_host_page_size
 */
UINT_PTR get_host_page_size(void)
{
    return host_page_size;
}


/***********************************************************************
 *           virtual_get_system_info
 */
void virtual_get_system_info( SYSTEM_BASIC_INFORMATION *info, BOOL wow64 )
{
#if defined(HAVE_SYSINFO) \
    && defined(HAVE_STRUCT_SYSINFO_TOTALRAM) && defined(HAVE_STRUCT_SYSINFO_MEM_UNIT)
    struct sysinfo sinfo;

    if (!sysinfo(&sinfo))
    {
        ULONG64 total = (ULONG64)sinfo.totalram * sinfo.mem_unit;
        info->MmHighestPhysicalPage = max(1, total / page_size);
    }
#elif defined(_SC_PHYS_PAGES)
    LONG64 phys_pages = sysconf( _SC_PHYS_PAGES );

#ifdef __APPLE__
    phys_pages *= host_page_size / page_size;
    {
        ULONGLONG limit, available;
        if (igamecx_memory_limit( &limit, &available )) phys_pages = min( phys_pages, limit / page_size );
    }
#endif
    info->MmHighestPhysicalPage = max(1, phys_pages);
#else
    info->MmHighestPhysicalPage = 0x7fffffff / page_size;
#endif

    info->unknown                 = 0;
    info->KeMaximumIncrement      = 0;  /* FIXME */
    info->PageSize                = page_size;
    info->MmLowestPhysicalPage    = 1;
    info->MmNumberOfPhysicalPages = info->MmHighestPhysicalPage - info->MmLowestPhysicalPage;
    info->AllocationGranularity   = granularity_mask + 1;
    info->LowestUserAddress       = (void *)0x10000;
    if (igamecx_slot_band && !wow64 && !igamecx_guest_window_base) info->LowestUserAddress = address_space_start;
    info->ActiveProcessorsAffinityMask = get_system_affinity_mask();
    info->NumberOfProcessors      = cpu_count;
    if (wow64) info->HighestUserAddress = (char *)get_wow_user_space_limit() - 1;
    else info->HighestUserAddress = (char *)user_space_limit - 1;
}


/***********************************************************************
 *           virtual_map_builtin_module
 */
NTSTATUS virtual_map_builtin_module( HANDLE mapping, void **module, SIZE_T *size,
                                     SECTION_IMAGE_INFORMATION *info, ULONG_PTR limit_low,
                                     ULONG_PTR limit_high, WORD machine, BOOL prefer_native, off_t offset )
{
    mem_size_t full_size;
    unsigned int sec_flags;
    struct pe_mapping_info *pe_mapping;
    NTSTATUS status;

    if ((status = get_mapping_info( mapping, SECTION_MAP_READ, &sec_flags, &full_size, &pe_mapping )))
        return status;

    if (!pe_mapping) return STATUS_INVALID_PARAMETER;

    *module = NULL;
    *size = 0;

    if (!pe_mapping->image.wine_builtin) /* ignore non-builtins */
    {
        if (!pe_mapping->image.wine_fakedll)
            WARN_(module)( "%s found in WINEDLLPATH but not a builtin, ignoring\n",
                           debugstr_us(&pe_mapping->nt_name) );
        status = STATUS_DLL_NOT_FOUND;
    }
    else if (prefer_native && (pe_mapping->image.dll_charact & IMAGE_DLLCHARACTERISTICS_PREFER_NATIVE))
    {
        TRACE_(module)( "%s has prefer-native flag, ignoring builtin\n",
                        debugstr_us(&pe_mapping->nt_name) );
        status = STATUS_IMAGE_ALREADY_LOADED;
    }
    else
    {
        status = virtual_map_image( mapping, module, size, limit_low, limit_high, 0,
                                    pe_mapping, machine, TRUE, offset );
        virtual_fill_image_information( &pe_mapping->image, info );
        if (NT_SUCCESS(status) && *module)
        {
            char *actual = *module;
            if (igamecx_guest_window_base && !is_machine_64bit( pe_mapping->image.machine ))
                actual -= (ULONG_PTR)igamecx_guest_window_base;
            info->TransferAddress = actual + pe_mapping->image.entry_point;
        }
    }

    free_pe_mapping_info( pe_mapping );
    return status;
}


/***********************************************************************
 *           virtual_map_main_module
 */
NTSTATUS virtual_map_main_module( HANDLE mapping, USHORT machine )
{
    unsigned int status;
    mem_size_t full_size;
    unsigned int sec_flags;
    struct pe_mapping_info *pe_mapping;
    SIZE_T size = 0;
    ULONG_PTR limit_high = 0;

    if ((status = get_mapping_info( mapping, SECTION_MAP_READ, &sec_flags, &full_size, &pe_mapping )))
        return status;

    if (!pe_mapping) return STATUS_INVALID_PARAMETER;

    if (!is_machine_64bit( pe_mapping->image.machine )) limit_high = (limit_2g - 1) & ~granularity_mask;
    main_module = NULL;

    /* check if we can replace that mapping with the builtin */
    status = load_builtin( pe_mapping, machine, &main_image_info, &main_module, &size, 0, limit_high, 0 );
    if (status == STATUS_IMAGE_ALREADY_LOADED)
    {
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
        igamecx_image_band_wanted = TRUE;
#endif
        status = virtual_map_image( mapping, &main_module, &size, 0, limit_high, 0,
                                    pe_mapping, machine, FALSE, 0 );
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
        igamecx_image_band_wanted = FALSE;
        if (igamecx_image_band_release)
        {
            sigset_t sigset;
            server_enter_uninterrupted_section( &virtual_mutex, &sigset );
            if (!find_view_range( igamecx_image_band_base, igamecx_image_band_size )) igamecx_image_band_release( igx_self_slot() );
            server_leave_uninterrupted_section( &virtual_mutex, &sigset );
        }
#endif
        virtual_fill_image_information( &pe_mapping->image, &main_image_info );
        if (NT_SUCCESS(status) && main_module)
        {
            char *actual = main_module;
            if (igamecx_guest_window_base && !is_machine_64bit( pe_mapping->image.machine ))
                actual -= (ULONG_PTR)igamecx_guest_window_base;
            main_image_info.TransferAddress = actual + pe_mapping->image.entry_point;
        }
    }
    free_pe_mapping_info( pe_mapping );
    return status;
}


/***********************************************************************
 *           virtual_create_builtin_view
 */
NTSTATUS virtual_create_builtin_view( void *module, const UNICODE_STRING *nt_name,
                                      struct pe_image_info *info, void *so_handle )
{
    NTSTATUS status;
    sigset_t sigset;
    IMAGE_DOS_HEADER *dos = module;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((char *)dos + dos->e_lfanew);
    SIZE_T size = info->map_size;
    IMAGE_SECTION_HEADER *sec;
    struct file_view *view;
    void *base = wine_server_get_ptr( info->base );
    int i;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    status = create_view( &view, base, size, SEC_IMAGE | SEC_FILE | VPROT_SYSTEM |
                          VPROT_COMMITTED | VPROT_READ | VPROT_WRITECOPY | VPROT_EXEC );
    if (!status)
    {
        TRACE( "created %p-%p for %s\n", base, (char *)base + size, debugstr_us(nt_name) );

        /* The PE header is always read-only, no write, no execute. */
        set_page_vprot( base, page_size, VPROT_COMMITTED | VPROT_READ );

        sec = IMAGE_FIRST_SECTION( nt );
        for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
        {
            BYTE flags = VPROT_COMMITTED;

            if (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) flags |= VPROT_EXEC;
            if (sec[i].Characteristics & IMAGE_SCN_MEM_READ) flags |= VPROT_READ;
            if (sec[i].Characteristics & IMAGE_SCN_MEM_WRITE) flags |= VPROT_WRITE;
            set_page_vprot( (char *)base + sec[i].VirtualAddress, sec[i].Misc.VirtualSize, flags );
        }

        SERVER_START_REQ( map_builtin_view )
        {
            wine_server_add_data( req, info, sizeof(*info) );
            wine_server_add_data( req, nt_name->Buffer, nt_name->Length );
            status = wine_server_call( req );
        }
        SERVER_END_REQ;

        if (!status)
        {
            add_builtin_module( view->base, so_handle );
            VIRTUAL_DEBUG_DUMP_VIEW( view );
            if (is_beyond_limit( base, size, working_set_limit )) working_set_limit = address_space_limit;
        }
        else delete_view( view );
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );

    return status;
}


/***********************************************************************
 *           virtual_relocate_module
 */
NTSTATUS virtual_relocate_module( void *module )
{
    char *ptr = module;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(ptr + ((IMAGE_DOS_HEADER *)module)->e_lfanew);
    IMAGE_DATA_DIRECTORY *relocs;
    IMAGE_BASE_RELOCATION *rel, *end;
    IMAGE_SECTION_HEADER *sec;
    ULONG total_size = ROUND_SIZE( 0, nt->OptionalHeader.SizeOfImage, page_mask );
    ULONG *protect_old, i;
    ULONG_PTR image_base;
    INT_PTR delta;

    if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        image_base = ((const IMAGE_NT_HEADERS64 *)nt)->OptionalHeader.ImageBase;
    else
        image_base = ((const IMAGE_NT_HEADERS32 *)nt)->OptionalHeader.ImageBase;


    if (!(delta = (ULONG_PTR)module - image_base)) return STATUS_SUCCESS;

    if (nt->FileHeader.Characteristics & IMAGE_FILE_RELOCS_STRIPPED)
    {
        ERR( "Need to relocate module from %p to %p, but relocation records are stripped\n",
             (void *)image_base, module );
        return STATUS_CONFLICTING_ADDRESSES;
    }

    TRACE( "%p -> %p\n", (void *)image_base, module );

    if (!(relocs = get_data_dir( nt, total_size, IMAGE_DIRECTORY_ENTRY_BASERELOC ))) return STATUS_SUCCESS;

    if (!(protect_old = malloc( nt->FileHeader.NumberOfSections * sizeof(*protect_old ))))
        return STATUS_NO_MEMORY;

    sec = IMAGE_FIRST_SECTION( nt );
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        void *addr = (char *)module + sec[i].VirtualAddress;
        SIZE_T size = sec[i].SizeOfRawData;
        NtProtectVirtualMemory( NtCurrentProcess(), &addr, &size, PAGE_READWRITE, &protect_old[i] );
    }


    rel = (IMAGE_BASE_RELOCATION *)((char *)module + relocs->VirtualAddress);
    end = (IMAGE_BASE_RELOCATION *)((char *)rel + relocs->Size);

    while (rel && rel < end - 1 && rel->SizeOfBlock && rel->VirtualAddress < total_size)
        rel = process_relocation_block( (char *)module + rel->VirtualAddress, rel, delta );

    for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        void *addr = (char *)module + sec[i].VirtualAddress;
        SIZE_T size = sec[i].SizeOfRawData;
        NtProtectVirtualMemory( NtCurrentProcess(), &addr, &size, protect_old[i], &protect_old[i] );
    }
    free( protect_old );
    return STATUS_SUCCESS;
}


/* set some initial values in a new TEB */
static void init_teb( struct thread_data *data, void *ptr )
{
    TEB *teb = ptr;

#ifdef _WIN64
    if (wow_peb)
    {
        TEB32 *teb32 = (TEB32 *)((char *)ptr + teb_offset);

        teb32->Peb = PtrToUlong( wow_peb );
        teb32->Tib.Self = PtrToUlong( teb32 );
        teb32->Tib.ExceptionList = ~0u;
        teb32->Tib.FiberData = 0x1e00;
        teb32->ClientId.UniqueProcess = pid;
        teb32->ClientId.UniqueThread  = data->tid;
        teb32->ActivationContextStackPointer = PtrToUlong( &teb32->ActivationContextStack );
        teb32->ActivationContextStack.FrameListCache.Flink =
            teb32->ActivationContextStack.FrameListCache.Blink =
                PtrToUlong( &teb32->ActivationContextStack.FrameListCache );
        teb32->StaticUnicodeString.Buffer = PtrToUlong( teb32->StaticUnicodeBuffer );
        teb32->StaticUnicodeString.MaximumLength = sizeof( teb32->StaticUnicodeBuffer );
        teb32->RealClientId  = teb32->ClientId;
        teb32->GdiBatchCount = PtrToUlong( teb );
        teb32->WowTebOffset  = -teb_offset;
        teb->Tib.ExceptionList = (void *)teb32;
        teb->WowTebOffset = teb_offset;
    }
#else
    if (wow_peb)
    {
        TEB64 *teb64 = ptr;

        teb = (TEB *)((char *)ptr + teb_offset);
        teb64->Peb = PtrToUlong( wow_peb );
        teb64->Tib.Self = PtrToUlong( teb64 );
        teb64->Tib.ExceptionList = PtrToUlong( teb );
        teb64->Tib.FiberData = 0x1e00;
        teb64->ClientId.UniqueProcess = pid;
        teb64->ClientId.UniqueThread  = data->tid;
        teb64->ActivationContextStackPointer = PtrToUlong( &teb64->ActivationContextStack );
        teb64->ActivationContextStack.FrameListCache.Flink =
            teb64->ActivationContextStack.FrameListCache.Blink =
                PtrToUlong( &teb64->ActivationContextStack.FrameListCache );
        teb64->StaticUnicodeString.Buffer = PtrToUlong( teb64->StaticUnicodeBuffer );
        teb64->StaticUnicodeString.MaximumLength = sizeof( teb64->StaticUnicodeBuffer );
        teb64->TlsSlots[WOW64_TLS_FILESYSREDIR] = data->filesys_redir;
        teb64->RealClientId = teb64->ClientId;
        teb64->WowTebOffset = teb_offset;
        teb->GdiBatchCount = PtrToUlong( teb64 );
        teb->WowTebOffset  = -teb_offset;
    }
    teb->Tib.ExceptionList = (void *)~0u;
#endif
    teb->Peb = peb;
    teb->Tib.Self = &teb->Tib;
    teb->Tib.StackBase = (void *)~0ul;
    teb->Tib.FiberData = (void *)0x1e00;
    teb->ClientId = make_client_id( pid, data->tid );
    teb->ActivationContextStackPointer = &teb->ActivationContextStack;
    InitializeListHead( &teb->ActivationContextStack.FrameListCache );
    teb->StaticUnicodeString.Buffer = teb->StaticUnicodeBuffer;
    teb->StaticUnicodeString.MaximumLength = sizeof(teb->StaticUnicodeBuffer);
    teb->RealClientId = teb->ClientId;
    data->teb = teb;
    list_add_head( &teb_list, &data->entry );
}

static struct thread_data *init_thread_data( void *ptr )
{
    struct thread_data *data = ptr;
    data->request_fd = -1;
    data->reply_fd   = -1;
    data->wait_fd[0] = -1;
    data->wait_fd[1] = -1;
    data->alert_fd   = -1;
#ifdef VALGRIND_STACK_REGISTER
    VALGRIND_STACK_REGISTER( (char *)data + signal_stack_mask + 1, (char *)data + kernel_stack_size );
#endif
    return data;
}

/* enable use of a large address space when allowed by the application */
static void set_large_address_space(void)
{
    if (is_machine_64bit( main_image_info.Machine )) return;

#if !(defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE)))
    if (main_image_info.Machine == IMAGE_FILE_MACHINE_I386)
    {
        /* reserve the DOS area, and make it accessible (except the low 64K)
         * to hide bugs in broken apps like Excel 2003 */
        char *end, *start = address_space_start;  /* low 64K */
        address_space_start = (void *)0x110000;
        end = min( address_space_start, main_module );
        if (end > start) map_fixed_area( start, end - start, PROT_READ | PROT_WRITE );
    }
#endif

    if (is_win64)
    {
        if (main_image_info.ImageCharacteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE)
        {
            user_space_wow_limit = limit_4g - 1;
            /* block a bit of top memory: some apps break if the entire high 2G is available */
            set_mem_area_state( (char *)igamecx_guest_window_base + 0xfffe0000, 0x20000, AREA_BLOCKED );
        }
        else
        {
            user_space_wow_limit = limit_2g - 1;
            set_mem_area_state( (char *)igamecx_guest_window_base + 0x7fff0000, 0x10000, AREA_BLOCKED );
        }
    }
    else if (!(main_image_info.ImageCharacteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE))
    {
        reserve_area( (void *)limit_2g, host_addr_space_limit );
        return;
    }
    user_space_limit = working_set_limit = address_space_limit;
}

/* initialize DEP flags */
static void set_data_execution_prevention(void)
{
    ULONG flags = MEM_EXECUTE_OPTION_DISABLE | MEM_EXECUTE_OPTION_PERMANENT;

    if (is_machine_64bit( main_image_info.Machine )) return;  /* DEP is always enabled on 64-bit */

    if (!(mitigation_options[0] & PROCESS_CREATION_MITIGATION_POLICY_DEP_ENABLE)) return;
    if (!(mitigation_options[0] & PROCESS_CREATION_MITIGATION_POLICY_DEP_ATL_THUNK_ENABLE))
        flags |= MEM_EXECUTE_OPTION_DISABLE_THUNK_EMULATION;

    NtSetInformationProcess( GetCurrentProcess(), ProcessExecuteFlags, &flags, sizeof(flags) );
}

/* randomize address space layout after the main exe is loaded */
static void randomize_address_space(void)
{
    UINT random[2];
    UINT_PTR offset;

    switch (mitigation_options[0] & PROCESS_CREATION_MITIGATION_POLICY_BOTTOM_UP_ASLR_MASK)
    {
    case PROCESS_CREATION_MITIGATION_POLICY_BOTTOM_UP_ASLR_ALWAYS_OFF:
        return;
    case PROCESS_CREATION_MITIGATION_POLICY_BOTTOM_UP_ASLR_ALWAYS_ON:
        break;
    default:
        if (main_image_info.ImageCharacteristics & IMAGE_FILE_RELOCS_STRIPPED) return;
        if (!(main_image_info.DllCharacteristics & IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE)) return;
        break;
    }

    get_random( random, sizeof(random) );

    /* randomize low range */

    offset = random[0] >> 8;
    switch (mitigation_options[0] & PROCESS_CREATION_MITIGATION_POLICY_HIGH_ENTROPY_ASLR_MASK)
    {
    default:
        if (!(main_image_info.DllCharacteristics & IMAGE_DLLCHARACTERISTICS_HIGH_ENTROPY_VA)) break;
        /* fall through */
    case PROCESS_CREATION_MITIGATION_POLICY_HIGH_ENTROPY_ASLR_ALWAYS_ON:
        if (is_machine_64bit( main_image_info.Machine )) offset = limit_4g + ((ULONG_PTR)random[0] << 8);
        break;
    case PROCESS_CREATION_MITIGATION_POLICY_HIGH_ENTROPY_ASLR_ALWAYS_OFF:
        break;
    }
    offset &= (ULONG_PTR)host_addr_space_limit >> 2;
    low_range.start = (char *)address_space_start + (offset & ~granularity_mask);
    low_range.end = max( low_range.start, low_range.end );

    /* randomize high range */

    if (is_win64)
    {
        offset = random[1];
        top_down_wow_offset = (random[1] >> 8) & ~granularity_mask;
    }
    else offset = random[1] >> 8;

    high_range.end = (char *)high_range.end - (offset & ~granularity_mask);
    high_range.start = min( high_range.start, high_range.end );
    TRACE( "low %p high %p\n", low_range.start, high_range.end );
}


#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
void igamecx_register_host_stack( void )
{
    pthread_t self = pthread_self();
    void *stack_top = pthread_get_stackaddr_np( self );
    size_t stack_size = pthread_get_stacksize_np( self );
    if (!stack_top || !stack_size) return;
    char *stack_base = (char *)stack_top - stack_size;
    char *aligned_base = (char *)((uintptr_t)stack_base & ~host_page_mask);
    size_t aligned_size = ROUND_SIZE( stack_base, stack_size, host_page_mask );
    sigset_t sigset;
    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (alloc_pages_vprot( aligned_base, aligned_size ))
    {
        set_page_vprot( aligned_base, aligned_size,
                        VPROT_READ | VPROT_WRITE | VPROT_COMMITTED );
        if (getenv( "IGAMECX_LOG_STACK_REGISTER" ))
            fprintf( stderr,
                     "[iGameCX P6-15] registered host stack: %p..%p "
                     "(top=%p size=%lu) tid=%p\n",
                     aligned_base, aligned_base + aligned_size,
                     stack_top, (unsigned long)aligned_size, (void *)self );
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
}
#endif


/***********************************************************************
 *           virtual_alloc_first_thread_data
 */
struct thread_data *virtual_alloc_first_thread_data(void)
{
    unsigned int status;
    struct thread_data *thread_data;
    struct file_view *view;
    size_t size = signal_stack_mask + 1 + kernel_stack_size;
    void *ptr;

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    user_shared_data = NULL;
#endif

    /* reserve space for shared user data */
    status = map_view( &view, user_shared_data, page_size, 0, VPROT_READ | VPROT_COMMITTED, 0, 0, 0 );
    if (status)
    {
        ERR( "wine: failed to map the shared user data: %08x\n", status );
        exit(1);
    }
    if (!user_shared_data) user_shared_data = view->base;

    ptr = map_anon_area( size, PROT_READ | PROT_WRITE, granularity_mask );
    assert( ptr != MAP_FAILED );
    status = create_view( &view, ptr, size, VPROT_READ | VPROT_WRITE | VPROT_COMMITTED );
    assert( !status );
    VIRTUAL_DEBUG_DUMP_VIEW( view );

    thread_data = init_thread_data( view->base );
    pthread_setspecific( thread_data_key, thread_data );
    return thread_data;
}


static void igamecx_claim_guest_usd(void)
{
    unsigned int status;
    if (igamecx_guest_window_base && !igamecx_guest_usd)
    {
        void *usd32 = (char *)igamecx_guest_window_base + IGX_GUEST_USD_ADDR;
        SIZE_T usd32_size = 0x10000;
        struct file_view *usd_view;

        status = map_view( &usd_view, usd32, usd32_size, 0, VPROT_READ | VPROT_COMMITTED, 0, 0, 0 );
        if (!status && usd_view->base == usd32)
            igamecx_guest_usd = usd32;
        else
            ERR( "iGameCX P6-155: could not claim guest USD at %#llx (status %08x, got %p); "
                 "the 32-bit guest will read a zeroed page as KUSER_SHARED_DATA and every "
                 "GetTickCount() will return 0\n",
                 (unsigned long long)IGX_GUEST_USD_ADDR, status, status ? NULL : usd_view->base );
    }
}

/***********************************************************************
 *           virtual_alloc_first_teb
 */
void virtual_alloc_first_teb(void)
{
    void *ptr;
    unsigned int status;
    struct file_view *view;
    struct thread_data *data = get_thread_data();

    set_large_address_space();
    set_data_execution_prevention();
    randomize_address_space();

    igamecx_claim_guest_usd();

    teb_block_size = ROUND_SIZE( 0, sizeof(TEB), page_mask );
    if (is_wow64()) teb_block_size += ROUND_SIZE( 0, sizeof(WOW_TEB), page_mask );
    teb_block_size += page_size;  /* for debug info */

    status = map_view( &view, NULL, 16 * teb_block_size, 0, VPROT_READ | VPROT_WRITE,
                       0, user_space_wow_limit & ~granularity_mask, 0 );
    if (status)
        fprintf( stderr, "[iGameCX] virtual_alloc_first_teb: map_view of %#lx bytes below %#lx failed with status %08x "
                 "(wow64 %d, guest window base %p)\n", (unsigned long)(16 * teb_block_size),
                 (unsigned long)(user_space_wow_limit & ~granularity_mask), status, is_wow64(), igamecx_guest_window_base );
    assert( !status );
    teb_block = view->base;
    teb_block_pos = 14;
    ptr = (char *)teb_block + 14 * teb_block_size;
    peb = (PEB *)((char *)ptr + teb_block_size);
    if (is_wow64())
    {
#ifdef _WIN64
        wow_peb = (PEB32 *)((char *)peb + page_size);
#else
        wow_peb = (PEB64 *)peb;
        peb = (PEB *)((char *)peb + page_size);
#endif
    }
    set_protection( view, ptr, 2 * teb_block_size, PAGE_READWRITE );

    if (arm64ec_view) peb->EcCodeBitMap = arm64ec_view->base;
    init_teb( data, ptr );
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    __asm__ __volatile__("mov x18, %0" : : "r"(data->teb) : "x18");
#endif
    VIRTUAL_DEBUG_DUMP_VIEW( view );
}


/***********************************************************************
 *           virtual_alloc_teb
 */
NTSTATUS virtual_alloc_teb( struct thread_data *data )
{
    sigset_t sigset;
    void *ptr;
    SIZE_T size;
    NTSTATUS status = STATUS_SUCCESS;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (next_free_teb)
    {
        ptr = next_free_teb;
        next_free_teb = *(void **)ptr;
        memset( ptr, 0, teb_block_size );
    }
    else
    {
        if (!teb_block_pos)
        {
            struct file_view *view;

            if ((status = map_view( &view, NULL, 32 * teb_block_size, 0, VPROT_READ | VPROT_WRITE,
                                    0, user_space_wow_limit & ~granularity_mask, 0 )))
            {
                server_leave_uninterrupted_section( &virtual_mutex, &sigset );
                return status;
            }
            teb_block = view->base;
            teb_block_pos = 32;
        }
        ptr = ((char *)teb_block + --teb_block_pos * teb_block_size);
        size = teb_block_size;
        NtAllocateVirtualMemory( NtCurrentProcess(), (void **)&ptr, 0, &size,
                                 MEM_COMMIT, PAGE_READWRITE );
    }
    init_teb( data, ptr );

    if ((status = signal_alloc_thread( data->teb )))
    {
        *(void **)ptr = next_free_teb;
        next_free_teb = ptr;
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return status;
}


/***********************************************************************
 *           virtual_alloc_thread_data
 */
struct thread_data *virtual_alloc_thread_data(void)
{
    NTSTATUS status;
    sigset_t sigset;
    struct file_view *view;
    struct thread_data *data = NULL;
    SIZE_T size = signal_stack_mask + 1 + kernel_stack_size;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    status = map_view( &view, NULL, size, 0, VPROT_READ | VPROT_WRITE | VPROT_COMMITTED, limit_4g, 0, 0 );
    if (!status)
    {
        data = init_thread_data( view->base );
        VIRTUAL_DEBUG_DUMP_VIEW( view );
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return data;
}


/***********************************************************************
 *           virtual_free_thread_data
 */
void virtual_free_thread_data( struct thread_data *data )
{
    TEB *teb;
    void *ptr;
    SIZE_T size;
    sigset_t sigset;
    WOW_TEB *wow_teb;

    if (process_exiting) return;

    if (!(teb = data->teb)) goto done;
    wow_teb = get_wow_teb( teb );

    if (teb->DeallocationStack)
    {
        size = 0;
        NtFreeVirtualMemory( GetCurrentProcess(), &teb->DeallocationStack, &size, MEM_RELEASE );
    }
#ifdef __aarch64__
    if (teb->ChpeV2CpuAreaInfo)
    {
        size = 0;
        NtFreeVirtualMemory( GetCurrentProcess(), (void **)&teb->ChpeV2CpuAreaInfo, &size, MEM_RELEASE );
    }
#endif
    if (wow_teb && (ptr = igamecx_guest_to_host32( wow_teb->DeallocationStack )))
    {
        size = 0;
        NtFreeVirtualMemory( GetCurrentProcess(), &ptr, &size, MEM_RELEASE );
    }

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    signal_free_thread( teb );
    list_remove( &data->entry );
    ptr = teb;
    if (is_old_wow64()) ptr = (char *)ptr - teb_offset;
    *(void **)ptr = next_free_teb;
    next_free_teb = ptr;
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );

 done:
    if (data->igx_alt_region) munmap( data->igx_alt_region, 0x100000 );
    if (data->igx_frame_region) munmap( data->igx_frame_region, 0x20000 );
    size = 0;
    ptr = data;
    NtFreeVirtualMemory( GetCurrentProcess(), &ptr, &size, MEM_RELEASE );
}


#define IGX_KILLED_STACK_KEEP 0x100000
static struct { void *base; SIZE_T size; } igx_stack_holes[256];
static unsigned int igx_stack_hole_count;
static struct { void *base; SIZE_T size; } igx_wow_stack_holes[128];
static unsigned int igx_wow_stack_hole_count;
#define IGX_WOW_HOLE_MIN 0x1000000
void igx_virtual_free_killed_thread_data( struct thread_data *data )
{
    TEB *teb;
    WOW_TEB *wow_teb;
    void *ptr, *hole_base = NULL, *wow_hole_base = NULL;
    SIZE_T size, hole_size = 0, wow_hole_size = 0;
    sigset_t sigset;

    if (process_exiting) return;

    if ((teb = data->teb))
    {
        char *low = data->igx_stack_low, *high = data->igx_stack_high;

        wow_teb = get_wow_teb( teb );
        if (low && high && high > low + IGX_KILLED_STACK_KEEP + 0x10000)
        {
            ptr = low;
            size = (high - low) - IGX_KILLED_STACK_KEEP;
            if (!NtFreeVirtualMemory( GetCurrentProcess(), &ptr, &size, MEM_RELEASE ))
            {
                if (teb->DeallocationStack == low) teb->DeallocationStack = low + size;
                hole_base = low; hole_size = size;
            }
        }
        if (wow_teb && data->igx_wow_stack_low)
        {
            ULONG wlow = data->igx_wow_stack_low;
            SIZE_T wtotal = (ULONG)(data->igx_wow_stack_high - wlow);

            if (wtotal > IGX_KILLED_STACK_KEEP + 0x10000 && (ptr = igamecx_guest_to_host32( wlow )))
            {
                void *wbase = ptr;

                size = wtotal - IGX_KILLED_STACK_KEEP;
                if (!NtFreeVirtualMemory( GetCurrentProcess(), &ptr, &size, MEM_RELEASE ))
                {
                    if (wow_teb->DeallocationStack == wlow) wow_teb->DeallocationStack = wlow + (ULONG)size;
                    if (size >= IGX_WOW_HOLE_MIN) { wow_hole_base = wbase; wow_hole_size = size; }
                }
            }
        }
        server_enter_uninterrupted_section( &virtual_mutex, &sigset );
        if (hole_base && igx_stack_hole_count < ARRAY_SIZE(igx_stack_holes))
        {
            igx_stack_holes[igx_stack_hole_count].base = hole_base;
            igx_stack_holes[igx_stack_hole_count++].size = hole_size;
        }
        if (wow_hole_base && igx_wow_stack_hole_count < ARRAY_SIZE(igx_wow_stack_holes))
        {
            igx_wow_stack_holes[igx_wow_stack_hole_count].base = wow_hole_base;
            igx_wow_stack_holes[igx_wow_stack_hole_count++].size = wow_hole_size;
        }
        signal_free_thread( teb );
        list_remove( &data->entry );
        server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    }
    if (data->igx_alt_region) munmap( data->igx_alt_region, 0x100000 );
    if (data->igx_frame_region) munmap( data->igx_frame_region, 0x20000 );
    size = 0;
    ptr = data;
    NtFreeVirtualMemory( GetCurrentProcess(), &ptr, &size, MEM_RELEASE );
}


NTSTATUS igx_virtual_alloc_wow_stack_hole( INITIAL_TEB *stack, ULONG_PTR limit_high, SIZE_T reserve_size, SIZE_T commit_size )
{
    struct file_view *view;
    NTSTATUS status = STATUS_NO_MEMORY;
    sigset_t sigset;
    SIZE_T want;
    unsigned int i;

    if (!igx_wow_stack_hole_count) return status;

    if (!reserve_size) reserve_size = main_image_info.MaximumStackSize;
    if (!commit_size) commit_size = main_image_info.CommittedStackSize;
    want = ROUND_SIZE( 0, max( max( reserve_size, commit_size ), (SIZE_T)8 * 1024 * 1024 ), granularity_mask );

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    for (i = igx_wow_stack_hole_count; i--;)
    {
        char *hole_base = igx_wow_stack_holes[i].base;
        SIZE_T hole_size = igx_wow_stack_holes[i].size;
        ULONG_PTR hole_last = (ULONG_PTR)hole_base + hole_size - (ULONG_PTR)igamecx_guest_window_base - 1;

        if (hole_size < want || hole_size < IGX_WOW_HOLE_MIN) continue;
        if (limit_high && hole_last > limit_high) continue;
        igx_wow_stack_holes[i] = igx_wow_stack_holes[--igx_wow_stack_hole_count];
        status = map_view( &view, hole_base, hole_size, 0, VPROT_READ | VPROT_WRITE | VPROT_COMMITTED, 0, 0, 0 );
        if (status != STATUS_SUCCESS) continue;

        set_page_vprot( view->base, host_page_size, 0 );
        set_page_vprot( (char *)view->base + host_page_size, host_page_size,
                        VPROT_READ | VPROT_WRITE | VPROT_COMMITTED | VPROT_GUARD );
        mprotect_range( view->base, 2 * host_page_size, 0, 0 );
        VIRTUAL_DEBUG_DUMP_VIEW( view );
        stack->OldStackBase = 0;
        stack->OldStackLimit = 0;
        stack->DeallocationStack = view->base;
        stack->StackBase = (char *)view->base + view->size;
        stack->StackLimit = (char *)view->base + 2 * host_page_size;
        break;
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return status;
}


/* LDT support */

#if defined(__i386__) || defined(__x86_64__)

static struct ldt_bits *ldt_copy;

UINT ldt_bitmap[LDT_SIZE / 32] = { ~0u };

/***********************************************************************
 *           ldt_update_entry
 */
WORD ldt_update_entry( WORD sel, LDT_ENTRY entry )
{
    unsigned int index = sel >> 3;

    if (!ldt_copy)
    {
        struct file_view *view;

        if (map_view( &view, NULL, sizeof(ldt_copy[0]) * LDT_SIZE, MEM_TOP_DOWN,
                      VPROT_COMMITTED | VPROT_READ | VPROT_WRITE,
                      is_win64 ? limit_2g : 0, limit_4g, 0 )) return 0;
        ldt_copy = view->base;
        if (is_win64) wow_peb->SpareUlongs[0] = PtrToUlong( ldt_copy );
        else peb->SpareUlongs[0] = PtrToUlong( ldt_copy );
    }

    ldt_set_entry( sel, entry );
    ldt_copy[index].base        = ldt_get_base( entry );
    ldt_copy[index].limit       = entry.LimitLow | (entry.HighWord.Bits.LimitHi << 16);
    ldt_copy[index].type        = entry.HighWord.Bits.Type;
    ldt_copy[index].granularity = entry.HighWord.Bits.Granularity;
    ldt_copy[index].default_big = entry.HighWord.Bits.Default_Big;
    ldt_bitmap[index / 32] |= 1u << (index & 31);
    return sel;
}

/***********************************************************************
 *           ldt_get_entry
 */
NTSTATUS ldt_get_entry( WORD sel, CLIENT_ID client_id, LDT_ENTRY *entry )
{
    NTSTATUS status = STATUS_SUCCESS;
    struct ldt_bits bits = { 0 };
    unsigned int idx = sel >> 3;

    if (HandleToULong(client_id.UniqueProcess) == pid)
    {
        if (ldt_copy) bits = ldt_copy[idx];
    }
    else
    {
        HANDLE process;
        ULONG ptr = 0;
        PEB32 *peb32 = NULL;

        if ((status = NtOpenProcess( &process, PROCESS_ALL_ACCESS, NULL, &client_id ))) return status;

        if (!is_win64)
        {
            PROCESS_BASIC_INFORMATION pbi;

            NtQueryInformationProcess( process, ProcessBasicInformation, &pbi, sizeof(pbi), NULL );
            peb32 = (PEB32 *)pbi.PebBaseAddress;
        }
        else NtQueryInformationProcess( process, ProcessWow64Information, &peb32, sizeof(peb32), NULL );

        if (!NtReadVirtualMemory( process, &peb32->SpareUlongs[0], &ptr, sizeof(ptr), NULL ) && ptr)
        {
            struct ldt_bits *ldt = ULongToPtr( ptr );
            NtReadVirtualMemory( process, &ldt[idx], &bits, sizeof(bits), NULL );
        }
        NtClose( process );
    }

    if (bits.base || bits.limit || bits.type) *entry = ldt_make_entry( bits );
    else status = STATUS_UNSUCCESSFUL;

    return status;
}

/******************************************************************************
 *           NtSetLdtEntries   (NTDLL.@)
 *           ZwSetLdtEntries   (NTDLL.@)
 */
NTSTATUS WINAPI NtSetLdtEntries( ULONG sel1, ULONG entry1_low, ULONG entry1_high, ULONG sel2, ULONG entry2_low, ULONG entry2_high )
{
    sigset_t sigset;
    union { LDT_ENTRY entry; ULONG ul[2]; } entry;

    if (is_win64 && !is_wow64()) return STATUS_NOT_IMPLEMENTED;
    if (sel1 >> 16 || sel2 >> 16) return STATUS_INVALID_LDT_DESCRIPTOR;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (sel1)
    {
        entry.ul[0] = entry1_low;
        entry.ul[1] = entry1_high;
        ldt_update_entry( sel1, entry.entry );
    }
    if (sel2)
    {
        entry.ul[0] = entry2_low;
        entry.ul[1] = entry2_high;
        ldt_update_entry( sel2, entry.entry );
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return STATUS_SUCCESS;
}

#else /* defined(__i386__) || defined(__x86_64__) */

/******************************************************************************
 *           NtSetLdtEntries   (NTDLL.@)
 *           ZwSetLdtEntries   (NTDLL.@)
 */
NTSTATUS WINAPI NtSetLdtEntries( ULONG sel1, ULONG entry1_low, ULONG entry1_high, ULONG sel2, ULONG entry2_low, ULONG entry2_high )
{
    return STATUS_NOT_IMPLEMENTED;
}

#endif /* defined(__i386__) || defined(__x86_64__) */


/***********************************************************************
 *           virtual_clear_tls_index
 */
NTSTATUS virtual_clear_tls_index( ULONG index )
{
    struct thread_data *data;
    sigset_t sigset;

    if (index < TLS_MINIMUM_AVAILABLE)
    {
        server_enter_uninterrupted_section( &virtual_mutex, &sigset );
        LIST_FOR_EACH_ENTRY( data, &teb_list, struct thread_data, entry )
        {
            TEB *teb = data->teb;
#ifdef _WIN64
            WOW_TEB *wow_teb = get_wow_teb( teb );
            if (wow_teb) wow_teb->TlsSlots[index] = 0;
            else
#endif
            teb->TlsSlots[index] = 0;
        }
        server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    }
    else
    {
        index -= TLS_MINIMUM_AVAILABLE;
        if (index >= 8 * sizeof(peb->TlsExpansionBitmapBits)) return STATUS_INVALID_PARAMETER;

        server_enter_uninterrupted_section( &virtual_mutex, &sigset );
        LIST_FOR_EACH_ENTRY( data, &teb_list, struct thread_data, entry )
        {
            TEB *teb = data->teb;
#ifdef _WIN64
            WOW_TEB *wow_teb = get_wow_teb( teb );
            if (wow_teb)
            {
                if (wow_teb->TlsExpansionSlots)
                    ((ULONG *)igamecx_guest_to_host32( wow_teb->TlsExpansionSlots ))[index] = 0;
            }
            else
#endif
            if (teb->TlsExpansionSlots) teb->TlsExpansionSlots[index] = 0;
        }
        server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    }
    return STATUS_SUCCESS;
}


BOOL igx_virtual_release_after_fault(void)
{
    extern int igx_unix_mutex_held( pthread_mutex_t *mutex );

    if (!igx_unix_mutex_held( &virtual_mutex )) return FALSE;
    while (igx_unix_mutex_held( &virtual_mutex )) mutex_unlock( &virtual_mutex );
    return TRUE;
}


/***********************************************************************
 *           virtual_alloc_thread_stack
 */
NTSTATUS virtual_alloc_thread_stack( INITIAL_TEB *stack, ULONG_PTR limit_low, ULONG_PTR limit_high,
                                     SIZE_T reserve_size, SIZE_T commit_size, BOOL guard_page )
{
    struct file_view *view;
    NTSTATUS status;
    sigset_t sigset;
    SIZE_T size;

    if (!reserve_size) reserve_size = main_image_info.MaximumStackSize;
    if (!commit_size) commit_size = main_image_info.CommittedStackSize;

    size = max( reserve_size, commit_size );
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    {
        static long s_floor_mb = -1;
        if (s_floor_mb < 0) {
            const char *e = getenv( "IGAMECX_GUEST_STACK_MB" );
            long v = (e && *e) ? atol( e ) : 32;
            if (v < 8) v = 8;
            if (v > 256) v = 256;
            s_floor_mb = v;
            fprintf( stderr, "[iGameCX] guest thread stack floor = %ld MB (%s)\n",
                     s_floor_mb, (e && *e) ? "env IGAMECX_GUEST_STACK_MB" : "default" );
        }
        SIZE_T floor = (SIZE_T)s_floor_mb * 1024 * 1024;
        if (!guard_page) floor = 8 * 1024 * 1024;
        if (size < floor) size = floor;
        {
            static int s_alloc_trace = -1;
            if (s_alloc_trace < 0)
            {
                const char *t = getenv( "IGAMECX_STACK_ALLOC_TRACE" );
                s_alloc_trace = (t && *t && *t != '0') ? 1 : 0;
            }
            if (s_alloc_trace)
                fprintf( stderr, "[iGameCX] stack alloc: guard=%d req=0x%zx eff=0x%zx\n",
                         guard_page, (size_t)max( reserve_size, commit_size ), (size_t)size );
            igamecx_stack_alloc_trace = s_alloc_trace;
        }
    }
#else
    if (size < 1024 * 1024) size = 1024 * 1024;  /* Xlib needs a large stack */
#endif
    size = ROUND_SIZE( 0, size, granularity_mask );

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );

    status = STATUS_NO_MEMORY;
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (guard_page)
    {
        SIZE_T want = ROUND_SIZE( 0, max( max( reserve_size, commit_size ), (SIZE_T)8 * 1024 * 1024 ), granularity_mask );
        unsigned int i = igx_stack_hole_count;

        while (i--)
        {
            void *hole_base = igx_stack_holes[i].base;
            SIZE_T hole_size = igx_stack_holes[i].size;

            if (hole_size < want || hole_size < size / 2) continue;
            if (limit_high && (ULONG_PTR)hole_base + hole_size > limit_high) continue;
            if ((ULONG_PTR)hole_base < limit_low) continue;
            status = map_view( &view, hole_base, hole_size, 0, VPROT_READ | VPROT_WRITE | VPROT_COMMITTED,
                               limit_low, limit_high, 0 );
            memmove( &igx_stack_holes[i], &igx_stack_holes[i + 1], (igx_stack_hole_count - i - 1) * sizeof(igx_stack_holes[0]) );
            igx_stack_hole_count--;
            if (status == STATUS_SUCCESS) { size = hole_size; break; }
        }
    }
#endif
    if (status != STATUS_SUCCESS)
        status = map_view( &view, NULL, size, 0, VPROT_READ | VPROT_WRITE | VPROT_COMMITTED,
                           limit_low, limit_high, 0 );
    if (status != STATUS_SUCCESS) goto done;

#ifdef VALGRIND_STACK_REGISTER
    VALGRIND_STACK_REGISTER( view->base, (char *)view->base + view->size );
#endif

    /* setup no access guard page */
    if (guard_page)
    {
        reset_page_vprot( view->base, host_page_size );
        set_page_vprot( (char *)view->base + host_page_size, host_page_size,
                        VPROT_READ | VPROT_WRITE | VPROT_COMMITTED | VPROT_GUARD );
        mprotect_range( view->base, 2 * host_page_size , 0, 0 );
    }
    VIRTUAL_DEBUG_DUMP_VIEW( view );

    /* note: limit is lower than base since the stack grows down */
    stack->OldStackBase = 0;
    stack->OldStackLimit = 0;
    stack->DeallocationStack = view->base;
    stack->StackBase = (char *)view->base + view->size;
    stack->StackLimit = (char *)view->base + (guard_page ? 2 * host_page_size : 0);
    if (igamecx_stack_alloc_trace)
        fprintf( stderr, "[iGameCX P6-198 STACK] guard=%d base=%p-%p size=0x%zx "
                 "StackBase=%p StackLimit=%p\n", guard_page, view->base,
                 (char *)view->base + view->size, (size_t)view->size,
                 stack->StackBase, stack->StackLimit );
done:
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return status;
}


static const WCHAR shared_data_nameW[] = {'\\','K','e','r','n','e','l','O','b','j','e','c','t','s',
                                          '\\','_','_','w','i','n','e','_','u','s','e','r','_','s','h','a','r','e','d','_','d','a','t','a',0};

__attribute__((visibility("default")))
void *igamecx_get_user_shared_data_base(void)
{
    return user_shared_data;
}

/***********************************************************************
 *           virtual_map_user_shared_data
 */
void virtual_map_user_shared_data(void)
{
    UNICODE_STRING name_str = RTL_CONSTANT_STRING( shared_data_nameW );
    OBJECT_ATTRIBUTES attr = { sizeof(attr), 0, &name_str };
    unsigned int status;
    HANDLE section;
    int res, fd, needs_close;

    if ((status = NtOpenSection( &section, SECTION_ALL_ACCESS, &attr )))
    {
        ERR( "failed to open the USD section: %08x\n", status );
        exit(1);
    }
    if ((res = server_get_unix_fd( section, 0, &fd, &needs_close, NULL, NULL )) ||
        (user_shared_data != mmap( user_shared_data, page_size, PROT_READ, MAP_SHARED|MAP_FIXED, fd, 0 )))
    {
        ERR( "failed to remap the process USD: %d\n", res );
        exit(1);
    }
    igamecx_claim_guest_usd();
    if (igamecx_guest_usd &&
        igamecx_guest_usd != mmap( igamecx_guest_usd, page_size, PROT_READ,
                                   MAP_SHARED | MAP_FIXED, fd, 0 ))
        ERR( "iGameCX P6-155: failed to map the guest USD at %p: %s\n",
             igamecx_guest_usd, strerror(errno) );

    if (needs_close) close( fd );
    NtClose( section );
}


static ULONG get_version_value( HANDLE key, const char *name, ULONG missing )
{
    char buffer[offsetof(KEY_VALUE_PARTIAL_INFORMATION, Data) + 32 * sizeof(WCHAR)];
    KEY_VALUE_PARTIAL_INFORMATION *info = (KEY_VALUE_PARTIAL_INFORMATION *)buffer;
    const WCHAR *str = (const WCHAR *)info->Data;
    UNICODE_STRING nameW;
    WCHAR bufferW[32];
    ULONG i, ret = 0, len;

    ascii_to_unicode( bufferW, name, strlen(name) + 1 );
    init_unicode_string( &nameW, bufferW );
    if (!key || NtQueryValueKey( key, &nameW, KeyValuePartialInformation, buffer, sizeof(buffer), &len )) return missing;
    if (info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG)) return *(ULONG *)info->Data;
    if (info->Type != REG_SZ) return missing;
    for (i = 0; i < info->DataLength / sizeof(WCHAR) && str[i] >= '0' && str[i] <= '9'; i++) ret = ret * 10 + str[i] - '0';
    return i ? ret : missing;
}

static void init_shared_data_version( KUSER_SHARED_DATA *data )
{
    static const char root[] = "C:\\windows";
    static const char version[] = "\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion";
    WCHAR bufferW[80];
    UNICODE_STRING nameW;
    OBJECT_ATTRIBUTES attr = { sizeof(attr), 0, &nameW, OBJ_CASE_INSENSITIVE };
    HANDLE key;

    ascii_to_unicode( bufferW, version, sizeof(version) );
    init_unicode_string( &nameW, bufferW );
    if (NtOpenKey( &key, KEY_READ, &attr )) key = 0;
    data->NtMajorVersion     = get_version_value( key, "CurrentMajorVersionNumber", 10 );
    data->NtMinorVersion     = get_version_value( key, "CurrentMinorVersionNumber", 0 );
    data->NtBuildNumber      = get_version_value( key, "CurrentBuildNumber", 19045 );
    data->NtProductType      = NtProductWinNt;
    data->ProductTypeIsValid = TRUE;
    data->SuiteMask          = VER_SUITE_SINGLEUSERTS;
    data->QpcFrequency       = 10000000;
    ascii_to_unicode( data->NtSystemRoot, root, sizeof(root) );
    if (key) NtClose( key );
}


/******************************************************************
 *		virtual_init_user_shared_data
 *
 * Initialize user shared data before running wineboot.
 */
void virtual_init_user_shared_data(void)
{
    UNICODE_STRING name_str = RTL_CONSTANT_STRING( shared_data_nameW );
    OBJECT_ATTRIBUTES attr = { sizeof(attr), 0, &name_str };
    SYSTEM_BASIC_INFORMATION info;
    KUSER_SHARED_DATA *data;
    unsigned int status;
    HANDLE section;
    int res, fd, needs_close;

    if ((status = NtOpenSection( &section, SECTION_ALL_ACCESS, &attr )))
    {
        ERR( "failed to open the USD section: %08x\n", status );
        exit(1);
    }
    if ((res = server_get_unix_fd( section, 0, &fd, &needs_close, NULL, NULL )) ||
        (data = mmap( NULL, sizeof(*data), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0 )) == MAP_FAILED)
    {
        ERR( "failed to remap the process USD: %d\n", res );
        exit(1);
    }
    if (needs_close) close( fd );
    NtClose( section );

    virtual_get_system_info( &info, FALSE );

    data->TickCountMultiplier   = 1 << 24;
    data->LargePageMinimum      = 2 * 1024 * 1024;
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    data->SystemCall            = 0;
#else
    data->SystemCall            = 1;
#endif
    data->NumberOfPhysicalPages = info.MmNumberOfPhysicalPages;
    data->NXSupportPolicy       = NX_SUPPORT_POLICY_OPTIN;
    data->ActiveProcessorCount  = cpu_count;
    data->ActiveGroupCount      = 1;

    switch (native_machine)
    {
    case IMAGE_FILE_MACHINE_I386:  data->NativeProcessorArchitecture = PROCESSOR_ARCHITECTURE_INTEL; break;
    case IMAGE_FILE_MACHINE_AMD64: data->NativeProcessorArchitecture = PROCESSOR_ARCHITECTURE_AMD64; break;
    case IMAGE_FILE_MACHINE_ARMNT: data->NativeProcessorArchitecture = PROCESSOR_ARCHITECTURE_ARM; break;
    case IMAGE_FILE_MACHINE_ARM64: data->NativeProcessorArchitecture = PROCESSOR_ARCHITECTURE_ARM64; break;
    }

    init_shared_data_cpuinfo( data );
    init_shared_data_version( data );
    munmap( data, sizeof(*data) );
}


struct thread_stack_info
{
    char  *start;
    char  *limit;
    char  *end;
    SIZE_T guaranteed;
    BOOL   is_wow;
};

/***********************************************************************
 *           is_inside_thread_stack
 */
static BOOL is_inside_thread_stack( struct thread_data *data, void *ptr, struct thread_stack_info *stack )
{
    TEB *teb;
    WOW_TEB *wow_teb;
    size_t min_guaranteed = max( page_size * (is_win64 ? 2 : 1), host_page_size );

    if (!(teb = data->teb)) return FALSE;
    stack->start = teb->DeallocationStack;
    stack->limit = teb->Tib.StackLimit;
    stack->end   = teb->Tib.StackBase;
    stack->guaranteed = max( teb->GuaranteedStackBytes, min_guaranteed );
    stack->is_wow = FALSE;
    if ((char *)ptr >= stack->start && (char *)ptr < stack->end) return TRUE;

    if (!(wow_teb = get_wow_teb( teb ))) return FALSE;
    stack->start = igamecx_guest_to_host32( wow_teb->DeallocationStack );
    stack->limit = igamecx_guest_to_host32( wow_teb->Tib.StackLimit );
    stack->end   = igamecx_guest_to_host32( wow_teb->Tib.StackBase );
    stack->guaranteed = max( wow_teb->GuaranteedStackBytes, min_guaranteed );
    stack->is_wow = TRUE;
    return ((char *)ptr >= stack->start && (char *)ptr < stack->end);
}


/***********************************************************************
 *           grow_thread_stack
 */
static NTSTATUS grow_thread_stack( struct thread_data *data, char *page, struct thread_stack_info *stack_info )
{
    NTSTATUS ret = 0;
    BYTE vprot = VPROT_READ | VPROT_WRITE | VPROT_COMMITTED;

    alloc_pages_vprot( stack_info->start, page - stack_info->start );
    if (page >= stack_info->start + host_page_size + stack_info->guaranteed)
    {
        set_page_vprot( page, host_page_size, vprot );
        set_page_vprot( page - host_page_size, host_page_size, vprot | VPROT_GUARD );
        mprotect_range( page - host_page_size, host_page_size * 2, 0, 0 );
    }
    else  /* inside guaranteed space -> overflow exception */
    {
        page = stack_info->start + host_page_size;
        set_page_vprot( page, stack_info->guaranteed, vprot );
        mprotect_range( page, stack_info->guaranteed, 0, 0 );
        ret = STATUS_STACK_OVERFLOW;
    }
    if (stack_info->is_wow)
    {
        WOW_TEB *wow_teb = get_wow_teb( NtCurrentTeb() );
        wow_teb->Tib.StackLimit = igamecx_host_to_guest32( page, "grow_thread_stack StackLimit" );
    }
    else data->teb->Tib.StackLimit = page;
    return ret;
}


int igamecx_take_code_guard( UINT64 guest_ea )
{
    UINT_PTR managed;
    sigset_t sigset;
    char *page;
    int ret = 0;

    if (!igamecx_code_managed_address( guest_ea, &managed )) return 0;
    page = ROUND_ADDR( (char *)managed, host_page_mask );
    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if ((get_page_vprot( (void *)managed ) & (VPROT_COMMITTED | VPROT_GUARD)) == (VPROT_COMMITTED | VPROT_GUARD))
    {
        set_page_vprot_bits( page, host_page_size, 0, VPROT_GUARD );
        mprotect_range( page, host_page_size, 0, 0 );
        ret = 1;
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    if (ret) igamecx_invalidate_managed_code_range( (UINT_PTR)page, host_page_size );
    return ret;
}


/***********************************************************************
 *           virtual_handle_fault
 */
#if defined(__APPLE__) && TARGET_OS_IPHONE
static int igamecx_wx_osc_enabled( void )
{
    static int v = -1;
    if (v < 0) { const char *e = getenv( "IGAMECX_WX_OSC" ); v = (e && *e && *e != '0') ? 1 : 0; }
    return v;
}

static void igamecx_txm_diag_region( const char *where, const void *page,
                                     int want_prot, int saved_errno )
{
    vm_address_t a = (vm_address_t)(uintptr_t)page;
    vm_size_t sz = 0;
    vm_region_basic_info_data_64_t bi;
    mach_msg_type_number_t cnt = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t obj = MACH_PORT_NULL;
    kern_return_t kr = vm_region_64( mach_task_self(), &a, &sz, VM_REGION_BASIC_INFO_64,
                                     (vm_region_info_t)&bi, &cnt, &obj );
    if (kr == KERN_SUCCESS)
        fprintf( stderr,
                 "[iGameCX TXM-DIAG] %s page=%p want=0x%x errno=%d(%s) | region base=0x%llx size=0x%llx "
                 "cur=%c%c%c max=%c%c%c shared=%u\n",
                 where, page, want_prot, saved_errno, saved_errno ? strerror( saved_errno ) : "-",
                 (unsigned long long)a, (unsigned long long)sz,
                 (bi.protection & VM_PROT_READ) ? 'r' : '-',
                 (bi.protection & VM_PROT_WRITE) ? 'w' : '-',
                 (bi.protection & VM_PROT_EXECUTE) ? 'x' : '-',
                 (bi.max_protection & VM_PROT_READ) ? 'r' : '-',
                 (bi.max_protection & VM_PROT_WRITE) ? 'w' : '-',
                 (bi.max_protection & VM_PROT_EXECUTE) ? 'x' : '-',
                 (unsigned)bi.shared );
    else
        fprintf( stderr,
                 "[iGameCX TXM-DIAG] %s page=%p want=0x%x errno=%d(%s) | mach_vm_region kr=%d\n",
                 where, page, want_prot, saved_errno, saved_errno ? strerror( saved_errno ) : "-",
                 (int)kr );
}

static int igamecx_wx_oscillation_recover( char *page, const void *addr, ULONG_PTR err )
{
    BYTE gv, hv;
    int base, want;

    if (!igamecx_wx_osc_enabled()) return 0;
    gv = get_page_vprot( addr );
    hv = get_host_page_vprot( page );
    {
        static unsigned long igx_wxe;
        if (++igx_wxe <= 24)
            fprintf( stderr, "[iGameCX WXOSC-ENTRY] n=%lu err=%lu addr=%p gv=0x%x hv=0x%x\n",
                     igx_wxe, (unsigned long)err, addr, (unsigned)gv, (unsigned)hv );
    }
    if (!(gv & VPROT_COMMITTED)) return 0;
    base = get_unix_prot( hv );
    if (err == EXCEPTION_WRITE_FAULT)
    {
        if (!(gv & (VPROT_WRITE | VPROT_WRITECOPY))) return 0;
        want = PROT_READ | PROT_WRITE;
    }
    else if (err == EXCEPTION_EXECUTE_FAULT)
    {
        if (!(gv & VPROT_EXEC)) return 0;
        want = PROT_READ | PROT_EXEC;
    }
    else return 0;
    if (mprotect( page, host_page_size, want ))
    {
        int saved_errno = errno;
        static unsigned long igx_wxf;
        int rwx_r = -1, rwx_errno = 0;
        if (want == (PROT_READ | PROT_EXEC))
        {
            rwx_r = mprotect( page, host_page_size, PROT_READ | PROT_WRITE | PROT_EXEC );
            rwx_errno = errno;
        }
        if (++igx_wxf <= 16)
        {
            igamecx_txm_diag_region( "WXOSC-mprotect-fail", page, want, saved_errno );
            fprintf( stderr, "[iGameCX TXM-DIAG] WXOSC-rwx-retry page=%p r=%d errno=%d(%s)\n",
                     page, rwx_r, rwx_errno, rwx_r ? strerror( rwx_errno ) : "-" );
        }
        if (rwx_r == 0)
        {
            static int rec = -1;
            if (rec < 0) { const char *e = getenv( "IGAMECX_TXM_RWX_RECOVER" ); rec = (e && *e == '0') ? 0 : 1; }
            if (rec) return 1;
        }
        return 0;
    }
    {
        static int tr = -1;
        static unsigned long n;
        if (tr < 0) { const char *e = getenv( "IGAMECX_WX_OSC_TRACE" ); tr = (e && *e && *e != '0') ? 1 : 0; }
        if (++n <= 20 || tr)
            fprintf( stderr,
                     "[iGameCX P6-120 WXOSC] %s-flip n=%lu addr=%p page=%p gv=0x%x hv=0x%x -> prot=0x%x resume\n",
                     err == EXCEPTION_WRITE_FAULT ? "W" : "X",
                     n, addr, page, (unsigned)gv, (unsigned)hv, (unsigned)want );
    }
    return 1;
}
#endif

NTSTATUS igamecx_prepare_unaligned_write( UINT64 base, UINT64 size, EXCEPTION_RECORD *rec, void *stack )
{
    UINT64 page, last;
    void *service = NULL;
    NTSTATUS ret;

    rec->ExceptionCode = STATUS_ACCESS_VIOLATION;
    rec->NumberParameters = 2;
    rec->ExceptionInformation[0] = EXCEPTION_WRITE_FAULT;
    if (!size || base > (UINT64)-1 - (size - 1)) return rec->ExceptionCode;
    page = base & ~(UINT64)page_mask;
    last = (base + size - 1) & ~(UINT64)page_mask;
    mutex_lock( &virtual_mutex );
    for (;; page += page_size)
    {
        BYTE v = get_page_vprot( (void *)(UINT_PTR)page );
        if (!(v & VPROT_COMMITTED) || (!(v & VPROT_GUARD) && !(v & (VPROT_WRITE | VPROT_WRITECOPY))))
        {
            mutex_unlock( &virtual_mutex );
            return rec->ExceptionCode;
        }
        if (!service && (v & (VPROT_GUARD | VPROT_WRITEWATCH)))
            service = (void *)(UINT_PTR)(page < base ? base : page);
        if (page == last) break;
    }
    mutex_unlock( &virtual_mutex );
    if (service)
    {
        rec->ExceptionInformation[1] = (ULONG_PTR)service;
        ret = virtual_handle_fault( get_thread_data(), rec, stack );
        return ret == STATUS_SUCCESS ? STATUS_RETRY : ret;
    }
    if (g_igx_fex_smc_unaligned_write_fn)
    {
        for (page = base; ; page = (page & ~(UINT64)host_page_mask) + host_page_size)
        {
            if (g_igx_fex_smc_unaligned_write_fn( (UINT_PTR)page )) return STATUS_RETRY;
            if ((page & ~(UINT64)host_page_mask) == ((base + size - 1) & ~(UINT64)host_page_mask)) break;
        }
    }
    rec->ExceptionCode = STATUS_SUCCESS;
    return STATUS_SUCCESS;
}

int igamecx_unaligned_write_policy( UINT64 base, UINT64 size, UINT64 *fault_addr, UINT32 *status )
{
    EXCEPTION_RECORD rec = { 0 };
    sigset_t old;
    NTSTATUS ret;
    char marker;

    rec.ExceptionInformation[1] = (ULONG_PTR)base;
    pthread_sigmask( SIG_BLOCK, &server_block_set, &old );
    ret = igamecx_prepare_unaligned_write( base, size, &rec, &marker );
    if (ret == STATUS_ACCESS_VIOLATION && size && base <= (UINT64)-1 - (size - 1))
    {
        UINT64 page = base & ~(UINT64)page_mask, last = (base + size - 1) & ~(UINT64)page_mask;
        mutex_lock( &virtual_mutex );
        for (;; page += page_size)
        {
            BYTE v = get_page_vprot( (void *)(UINT_PTR)page );
            if (!(v & VPROT_COMMITTED) || !(v & (VPROT_GUARD | VPROT_WRITE | VPROT_WRITECOPY)))
            {
                rec.ExceptionInformation[1] = (ULONG_PTR)(page < base ? base : page);
                break;
            }
            if (page == last) break;
        }
        mutex_unlock( &virtual_mutex );
    }
    pthread_sigmask( SIG_SETMASK, &old, NULL );
    if (ret == STATUS_SUCCESS) return 0;
    if (ret == STATUS_RETRY) return 1;
    *fault_addr = rec.ExceptionInformation[1];
    *status = ret;
    return 2;
}

int igamecx_unaligned_write_policy32( UINT64 base, UINT64 size, UINT64 *fault_addr, UINT32 *status )
{
    UINT64 gb = (UINT64)(UINT_PTR)igamecx_guest_window_base, fa = 0;
    int ret = igamecx_unaligned_write_policy( gb + (UINT32)base, size, &fa, status );
    if (ret == 2) *fault_addr = (UINT32)(fa - gb);
    return ret;
}

NTSTATUS virtual_handle_fault( struct thread_data *data, EXCEPTION_RECORD *rec, void *stack )
{
    NTSTATUS ret = STATUS_ACCESS_VIOLATION;
    ULONG_PTR err = rec->ExceptionInformation[0];
    void *addr = (void *)rec->ExceptionInformation[1];
    char *page = ROUND_ADDR( addr, host_page_mask );
    BYTE vprot;

    if (err == EXCEPTION_EXECUTE_FAULT)
    {
        static unsigned long igx_vhfx;
        if (++igx_vhfx <= 24)
            fprintf( stderr, "[iGameCX VHF-EXEC] n=%lu addr=%p page=%p\n", igx_vhfx, addr, page );
    }

    mutex_lock( &virtual_mutex );  /* no need for signal masking inside signal handler */
    vprot = get_host_page_vprot( page );

#if defined(__APPLE__) && defined(__x86_64__)
    /* Rosetta on Apple Silicon misreports certain write faults as read faults. */
    if (err == EXCEPTION_READ_FAULT && (get_unix_prot( vprot ) & PROT_READ))
    {
        WARN( "treating read fault in a readable page as a write fault, addr %p\n", addr );
        err = EXCEPTION_WRITE_FAULT;
    }
#endif

    if (!is_inside_signal_stack( data, stack ) && (vprot & VPROT_GUARD))
    {
        struct thread_stack_info stack_info;
        if (!is_inside_thread_stack( data, page, &stack_info ))
        {
            set_page_vprot_bits( page, host_page_size, 0, VPROT_GUARD );
            mprotect_range( page, host_page_size, 0, 0 );
            ret = STATUS_GUARD_PAGE_VIOLATION;
        }
        else ret = grow_thread_stack( data, page, &stack_info );
    }
    else if (err == EXCEPTION_WRITE_FAULT && g_igx_fex_smc_write_fault_fn &&
             (get_page_vprot( addr ) & (VPROT_WRITE | VPROT_WRITECOPY)) &&
             g_igx_fex_smc_write_fault_fn( (UINT_PTR)addr ))
    {
        ret = STATUS_SUCCESS;
    }
    else if (err == EXCEPTION_WRITE_FAULT)
    {
        if (vprot & VPROT_WRITEWATCH)
        {
            if (enable_write_exceptions && is_vprot_exec_write( vprot ) && !data->allow_writes)
            {
                rec->NumberParameters = 3;
                rec->ExceptionInformation[2] = STATUS_EXECUTABLE_MEMORY_WRITE;
                ret = STATUS_IN_PAGE_ERROR;
            }
            else
            {
                set_page_vprot_bits( page, host_page_size, 0, VPROT_WRITEWATCH );
                mprotect_range( page, host_page_size, 0, 0 );
            }
        }
        else if (is_write_exec_fault( page, vprot ))
        {
            mprotect_range( page, host_page_size, 0, VPROT_EXEC );
            ret = STATUS_SUCCESS;
        }
        /* ignore fault if page is writable now */
        if (get_unix_prot( get_host_page_vprot( page )) & PROT_WRITE)
        {
            if ((vprot & VPROT_WRITEWATCH) || is_write_watch_range( page, 1 ))
                ret = STATUS_SUCCESS;
        }
    }
    else if (err == EXCEPTION_EXECUTE_FAULT)
    {
        if (is_write_exec_fault( page, vprot ))
        {
            mprotect_range( page, host_page_size, 0, VPROT_WRITE | VPROT_WRITECOPY );
            ret = STATUS_SUCCESS;
        }
    }
#if defined(__APPLE__) && TARGET_OS_IPHONE
    if (ret == STATUS_ACCESS_VIOLATION && igamecx_wx_oscillation_recover( page, addr, err ))
        ret = STATUS_SUCCESS;
#endif
    mutex_unlock( &virtual_mutex );
    rec->ExceptionCode = ret;
    return ret;
}


static int igx_module_for_addr( const void *addr, char *out, size_t outlen, ULONG_PTR *offset )
{
    const PEB_LDR_DATA *ldr;
    const LIST_ENTRY *head, *entry;
    unsigned int guard = 0;

    if (!peb || !(ldr = peb->LdrData)) return 0;
    head = &ldr->InMemoryOrderModuleList;
    for (entry = head->Flink; entry && entry != head && guard++ < 512; entry = entry->Flink)
    {
        const LDR_DATA_TABLE_ENTRY *mod =
            CONTAINING_RECORD( entry, LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks );
        const char *base = mod->DllBase;
        unsigned int i, n;

        if (!base || !mod->SizeOfImage) continue;
        if ((const char *)addr < base || (const char *)addr >= base + mod->SizeOfImage) continue;
        n = mod->BaseDllName.Length / sizeof(WCHAR);
        if (n >= outlen) n = (unsigned int)outlen - 1;
        for (i = 0; i < n; i++)
        {
            WCHAR c = mod->BaseDllName.Buffer[i];
            out[i] = (c && c < 0x80) ? (char)c : '?';
        }
        out[n] = 0;
        *offset = (ULONG_PTR)((const char *)addr - base);
        return 1;
    }
    return 0;
}

/***********************************************************************
 *           virtual_setup_exception
 */
void *virtual_setup_exception( struct thread_data *data, void *stack_ptr, size_t size, EXCEPTION_RECORD *rec )
{
    char *stack = stack_ptr;
    struct thread_stack_info stack_info;

    if (!is_inside_thread_stack( data, stack, &stack_info ))
    {
        if (is_inside_signal_stack( data, stack ))
        {
            ERR( "nested exception on signal stack addr %p stack %p\n", rec->ExceptionAddress, stack );
            abort_thread(1);
        }
        WARN( "exception outside of stack limits addr %p stack %p (%p-%p-%p)\n",
              rec->ExceptionAddress, stack, data->teb->DeallocationStack,
              data->teb->Tib.StackLimit, data->teb->Tib.StackBase );
        return stack - size;
    }

    stack -= size;

    {
        static __thread void *igx_last_xcpt_addr;
        static __thread unsigned igx_xcpt_reps;
        static __thread unsigned long igx_xcpt_total;
        igx_xcpt_total++;
        if (rec->ExceptionAddress == igx_last_xcpt_addr) igx_xcpt_reps++;
        else { igx_xcpt_reps = 0; igx_last_xcpt_addr = rec->ExceptionAddress; }
        static int igx_xcpt_trace = -1;
        if (igx_xcpt_trace < 0) igx_xcpt_trace = getenv( "IGAMECX_XCPT_TRACE" ) ? 1 : 0;
        if (igx_xcpt_total <= 40 || (igx_xcpt_trace && (igx_xcpt_total & (igx_xcpt_total - 1)) == 0))
        {
            char modname[64];
            ULONG_PTR modoff = 0;
            int named = igx_module_for_addr( rec->ExceptionAddress, modname, sizeof(modname), &modoff );

            fprintf( stderr, "[iGameCX XCPT] n=%lu code=0x%08x addr=%p (%s+0x%lx) acc=%lu fault_ea=%p sp=%p limit=%p reps=%u\n",
                     igx_xcpt_total, (unsigned)rec->ExceptionCode, rec->ExceptionAddress,
                     named ? modname : "?", named ? (unsigned long)modoff : 0UL,
                     (rec->NumberParameters >= 1) ? (unsigned long)rec->ExceptionInformation[0] : 0,
                     (void *)((rec->NumberParameters >= 2) ? rec->ExceptionInformation[1] : 0),
                     stack, stack_info.limit, igx_xcpt_reps );
        }
        if (igx_xcpt_reps == 512)
        {
            ERR( "iGameCX XCPT-CASCADE: fault re-delivered 512x with no progress — "
                 "code=0x%08x addr=%p sp=%p (stack %p-%p-%p); aborting thread (exception-in-handler loop)\n",
                 (unsigned)rec->ExceptionCode, rec->ExceptionAddress, stack,
                 stack_info.start, stack_info.limit, stack_info.end );
            abort_thread(1);
        }
    }

    if (stack < stack_info.start + host_page_size)
    {
        /* stack overflow on last page, unrecoverable */
        UINT diff = stack_info.start + host_page_size - stack;
        ERR( "stack overflow %u bytes addr %p stack %p (%p-%p-%p)\n",
             diff, rec->ExceptionAddress, stack, stack_info.start, stack_info.limit, stack_info.end );
        abort_thread(1);
    }
    else if (stack < stack_info.limit)
    {
        char *page = ROUND_ADDR( stack, host_page_mask );
        mutex_lock( &virtual_mutex );  /* no need for signal masking inside signal handler */
        if ((get_host_page_vprot( page ) & VPROT_GUARD) && grow_thread_stack( data, page, &stack_info ))
        {
            rec->ExceptionCode = STATUS_STACK_OVERFLOW;
            rec->NumberParameters = 0;
        }
        mutex_unlock( &virtual_mutex );
    }
#if defined(VALGRIND_MAKE_MEM_UNDEFINED)
    VALGRIND_MAKE_MEM_UNDEFINED( stack, size );
#elif defined(VALGRIND_MAKE_WRITABLE)
    VALGRIND_MAKE_WRITABLE( stack, size );
#endif
    return stack;
}


/***********************************************************************
 *           check_write_access
 *
 * Check if the memory range is writable, temporarily disabling write watches if necessary.
 */
static NTSTATUS check_write_access( void *base, size_t size, BOOL *has_write_watch )
{
    size_t i;
    char *addr = ROUND_ADDR( base, host_page_mask );

    size = ROUND_SIZE( base, size, host_page_mask );
    for (i = 0; i < size; i += host_page_size)
    {
        BYTE vprot = get_host_page_vprot( addr + i );
        if (vprot & VPROT_WRITEWATCH) *has_write_watch = TRUE;
        if (!(get_unix_prot( vprot & ~VPROT_WRITEWATCH ) & PROT_WRITE))
            return STATUS_INVALID_USER_BUFFER;
    }
    if (*has_write_watch)
        mprotect_range( addr, size, 0, VPROT_WRITEWATCH );  /* temporarily enable write access */
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           virtual_locked_server_call
 */
unsigned int virtual_locked_server_call( void *req_ptr )
{
    struct __server_request_info * const req = req_ptr;
    sigset_t sigset;
    void *addr = req->reply_data;
    data_size_t size = req->u.req.request_header.reply_size;
    BOOL has_write_watch = FALSE;
    unsigned int ret;

    if (!size) return wine_server_call( req_ptr );

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    ret = check_write_access( addr, size, &has_write_watch );
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (ret == STATUS_INVALID_USER_BUFFER)
    {
        char *aligned = (char *)ROUND_ADDR( addr, host_page_mask );
        size_t aligned_size = ROUND_SIZE( addr, size, host_page_mask );
        BOOL all_zero = TRUE;
        for (size_t i = 0; i < aligned_size; i += host_page_size)
        {
            if (get_host_page_vprot( aligned + i ))
            {
                all_zero = FALSE;
                break;
            }
        }
        if (all_zero
            && (((size_t)aligned + aligned_size) >> page_shift) <= pages_vprot_size << pages_vprot_shift
            && alloc_pages_vprot( aligned, aligned_size ))
        {
            set_page_vprot( aligned, aligned_size,
                            VPROT_READ | VPROT_WRITE | VPROT_COMMITTED );
            if (getenv( "IGAMECX_PIPE_VPROT_TRACE" ))
                fprintf( stderr,
                         "[iGameCX P6-15 vprot-populate] addr=%p size=%u "
                         "aligned=%p span=%lu — vprot bytes were all-zero, "
                         "populating with READ|WRITE|COMMITTED and retrying\n",
                         addr, (unsigned)size, aligned, (unsigned long)aligned_size );
            ret = check_write_access( addr, size, &has_write_watch );
        }
    }
#endif
    if (ret)
    {
        if (getenv( "IGAMECX_PIPE_VPROT_TRACE" ))
        {
            char *p_addr = (char *)addr;
            char *p_aligned = (char *)ROUND_ADDR( p_addr, host_page_mask );
            size_t p_size = ROUND_SIZE( p_addr, size, host_page_mask );
            fprintf( stderr,
                     "[iGameCX P6-15 vprot-trace] virtual_locked_server_call fail: "
                     "addr=%p size=%u aligned=%p span=%lu (%lu host pages)\n",
                     addr, (unsigned)size, p_aligned,
                     (unsigned long)p_size, (unsigned long)(p_size / host_page_size) );
            for (size_t i = 0; i < p_size; i += host_page_size)
            {
                char *page = p_aligned + i;
                size_t pidx = (size_t)page >> page_shift;
#ifdef _WIN64
                size_t L1 = pidx >> pages_vprot_shift;
                size_t L2 = pidx & pages_vprot_mask;
                BYTE *L1ptr = (L1 < pages_vprot_size) ? pages_vprot[L1] : NULL;
                fprintf( stderr,
                         "[iGameCX P6-15 vprot-trace]   host_page=%p pidx=0x%lx "
                         "L1=%lu L1_in_range=%d L1ptr=%p\n",
                         page, (unsigned long)pidx,
                         (unsigned long)L1, (int)(L1 < pages_vprot_size),
                         L1ptr );
                if (L1ptr)
                {
                    for (size_t j = 0; j < host_page_size / page_size; j++)
                    {
                        BYTE vp = L1ptr[L2 + j];
                        fprintf( stderr,
                                 "[iGameCX P6-15 vprot-trace]     wine_page %lu @%p vprot=0x%02x"
                                 " %s%s%s%s%s%s\n",
                                 (unsigned long)j, page + j * page_size, vp,
                                 (vp & 0x01) ? "R" : "-",
                                 (vp & 0x02) ? "W" : "-",
                                 (vp & 0x04) ? "X" : "-",
                                 (vp & 0x08) ? "Wc" : "-",
                                 (vp & 0x10) ? "G" : "-",
                                 (vp & 0x40) ? "Wt" : "-" );
                    }
                }
#endif
            }
        }
        if (getenv( "IGAMECX_PIPE_BYPASS_WRITE_CHECK" ))
        {
            fprintf( stderr,
                     "[iGameCX P6-14] virtual_locked_server_call bypass: addr=%p size=%u "
                     "would-be ret=0x%x (= STATUS_INVALID_USER_BUFFER); calling server anyway\n",
                     addr, (unsigned)size, ret );
            ret = server_call_unlocked( req );
            if (has_write_watch) update_write_watches( addr, size, wine_server_reply_size( req ));
        }
        else memset( &req->u.reply, 0, sizeof(req->u.reply) );
    }
    else
    {
        ret = server_call_unlocked( req );
        if (has_write_watch) update_write_watches( addr, size, wine_server_reply_size( req ));
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return ret;
}


static BOOL igamecx_smc_release_range( void *base, size_t size )
{
    char *addr, *end;
    BOOL released = FALSE;

    if (!g_igx_fex_smc_write_fault_fn || !size) return FALSE;
    addr = ROUND_ADDR( base, host_page_mask );
    end  = (char *)base + size;
    for (; addr < end; addr += host_page_size)
        if (g_igx_fex_smc_write_fault_fn( (UINT_PTR)addr )) released = TRUE;
    if (released)
    {
        static unsigned int seen;
        if (seen < 32)
            ERR( "iGameCX P6-155: kernel write into FEX-protected guest memory at %p+%u "
                 "(EFAULT #%u) — released the SMC protection and retrying\n",
                 base, (unsigned int)size, ++seen );
    }
    return released;
}


/***********************************************************************
 *           virtual_locked_read
 */
ssize_t virtual_locked_read( int fd, void *addr, size_t size )
{
    sigset_t sigset;
    BOOL has_write_watch = FALSE;
    int err = EFAULT;

    ssize_t ret = read( fd, addr, size );
    if (ret == -1 && errno == EFAULT && igamecx_smc_release_range( addr, size ))
    {
        ret = read( fd, addr, size );
        if (ret != -1) return ret;
    }
    if (ret != -1 || use_kernel_writewatch || errno != EFAULT) return ret;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (!check_write_access( addr, size, &has_write_watch ))
    {
        ret = read( fd, addr, size );
        err = errno;
        if (has_write_watch) update_write_watches( addr, size, max( 0, ret ));
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    errno = err;
    return ret;
}


/***********************************************************************
 *           virtual_locked_pread
 */
ssize_t virtual_locked_pread( int fd, void *addr, size_t size, off_t offset )
{
    sigset_t sigset;
    BOOL has_write_watch = FALSE;
    int err = EFAULT;

    ssize_t ret = pread( fd, addr, size, offset );
    if (ret == -1 && errno == EFAULT && igamecx_smc_release_range( addr, size ))
    {
        ret = pread( fd, addr, size, offset );
        if (ret != -1) return ret;
    }
    if (ret != -1 || use_kernel_writewatch || errno != EFAULT) return ret;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (!check_write_access( addr, size, &has_write_watch ))
    {
        ret = pread( fd, addr, size, offset );
        err = errno;
        if (has_write_watch) update_write_watches( addr, size, max( 0, ret ));
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    errno = err;
    return ret;
}


/***********************************************************************
 *           virtual_locked_recvmsg
 */
ssize_t virtual_locked_recvmsg( int fd, struct msghdr *hdr, int flags )
{
    sigset_t sigset;
    size_t i;
    BOOL has_write_watch = FALSE;
    int err = EFAULT;

    ssize_t ret = recvmsg( fd, hdr, flags );
    if (ret == -1 && errno == EFAULT && g_igx_fex_smc_write_fault_fn)
    {
        BOOL released = FALSE;
        for (i = 0; i < hdr->msg_iovlen; i++)
            if (igamecx_smc_release_range( hdr->msg_iov[i].iov_base, hdr->msg_iov[i].iov_len ))
                released = TRUE;
        if (released)
        {
            ret = recvmsg( fd, hdr, flags );
            if (ret != -1) return ret;
        }
    }
    if (ret != -1 || use_kernel_writewatch || errno != EFAULT) return ret;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    for (i = 0; i < hdr->msg_iovlen; i++)
        if (check_write_access( hdr->msg_iov[i].iov_base, hdr->msg_iov[i].iov_len, &has_write_watch ))
            break;
    if (i == hdr->msg_iovlen)
    {
        ret = recvmsg( fd, hdr, flags );
        err = errno;
    }
    if (has_write_watch)
        while (i--) update_write_watches( hdr->msg_iov[i].iov_base, hdr->msg_iov[i].iov_len, 0 );

    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    errno = err;
    return ret;
}


/***********************************************************************
 *           virtual_is_valid_code_address
 */
BOOL virtual_is_valid_code_address( const void *addr, SIZE_T size )
{
    struct file_view *view;
    BOOL ret = FALSE;
    sigset_t sigset;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if ((view = find_view( addr, size )))
        ret = !(view->protect & VPROT_SYSTEM);  /* system views are not visible to the app */
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return ret;
}


/***********************************************************************
 *           virtual_check_buffer_for_read
 *
 * Check if a memory buffer can be read, triggering page faults if needed for DIB section access.
 */
BOOL virtual_check_buffer_for_read( const void *ptr, SIZE_T size )
{
    if (!size) return TRUE;
    if (!ptr) return FALSE;
    if (igx_guest_range_scattered( ptr, size )) return TRUE;

    __TRY
    {
        volatile const char *p = ptr;
        char dummy __attribute__((unused));
        SIZE_T count = size;

        while (count > host_page_size)
        {
            dummy = *p;
            p += host_page_size;
            count -= host_page_size;
        }
        dummy = p[0];
        dummy = p[count - 1];
    }
    __EXCEPT
    {
        return FALSE;
    }
    __ENDTRY
    return TRUE;
}


/***********************************************************************
 *           virtual_check_buffer_for_write
 *
 * Check if a memory buffer can be written to, triggering page faults if needed for write watches.
 */
BOOL virtual_check_buffer_for_write( void *ptr, SIZE_T size )
{
    if (!size) return TRUE;
    if (!ptr) return FALSE;
    if (igx_guest_range_scattered( ptr, size )) return TRUE;

    __TRY
    {
        volatile char *p = ptr;
        SIZE_T count = size;

        while (count > host_page_size)
        {
            *p |= 0;
            p += host_page_size;
            count -= host_page_size;
        }
        p[0] |= 0;
        p[count - 1] |= 0;
    }
    __EXCEPT
    {
        return FALSE;
    }
    __ENDTRY
    return TRUE;
}


/***********************************************************************
 *           virtual_uninterrupted_read_memory
 *
 * Similar to NtReadVirtualMemory, but without wineserver calls. Moreover
 * permissions are checked before accessing each page, to ensure that no
 * exceptions can happen.
 */
SIZE_T virtual_uninterrupted_read_memory( const void *addr, void *buffer, SIZE_T size )
{
    struct file_view *view;
    sigset_t sigset;
    SIZE_T bytes_read = 0;

    if (!size) return 0;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if ((view = find_view( addr, size )))
    {
        if (!(view->protect & VPROT_SYSTEM))
        {
            if (igx_guest_range_scattered( addr, size ))
            {
                if (igx_guest_copy_between( buffer, addr, size ) == 0) bytes_read = size;
            }
            else while (bytes_read < size && (get_unix_prot( get_host_page_vprot( addr )) & PROT_READ))
            {
                SIZE_T block_size = min( size - bytes_read, host_page_size - ((UINT_PTR)addr & host_page_mask) );
                memcpy( buffer, addr, block_size );

                addr   = (const void *)((const char *)addr + block_size);
                buffer = (void *)((char *)buffer + block_size);
                bytes_read += block_size;
            }
        }
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return bytes_read;
}


/***********************************************************************
 *           virtual_uninterrupted_write_memory
 *
 * Similar to NtWriteVirtualMemory, but without wineserver calls. Moreover
 * permissions are checked before accessing each page, to ensure that no
 * exceptions can happen.
 */
NTSTATUS virtual_uninterrupted_write_memory( void *addr, const void *buffer, SIZE_T size )
{
    BOOL has_write_watch = FALSE;
    sigset_t sigset;
    NTSTATUS ret;

    if (!size) return STATUS_SUCCESS;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (!(ret = check_write_access( addr, size, &has_write_watch )))
    {
        if (igx_guest_range_scattered( addr, size ))
            igx_guest_copy_between( addr, buffer, size );
        else
            memcpy( addr, buffer, size );
        if (has_write_watch) update_write_watches( addr, size, size );
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return ret;
}


/***********************************************************************
 *           virtual_set_force_exec
 *
 * Whether to force exec prot on all views.
 */
void virtual_set_force_exec( BOOL enable )
{
    struct file_view *view;
    sigset_t sigset;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (!force_exec_prot != !enable)  /* change all existing views */
    {
        force_exec_prot = enable;

        WINE_RB_FOR_EACH_ENTRY( view, &views_tree, struct file_view, entry )
        {
            /* file mappings are always accessible */
            BYTE commit = is_view_valloc( view ) ? 0 : VPROT_COMMITTED;

            mprotect_range( view->base, view->size, commit, 0 );
        }
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
}


/***********************************************************************
 *           virtual_manage_exec_writes
 */
void virtual_enable_write_exceptions( BOOL enable )
{
    struct file_view *view;
    sigset_t sigset;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (!enable_write_exceptions && enable)  /* change all existing views */
    {
        WINE_RB_FOR_EACH_ENTRY( view, &views_tree, struct file_view, entry )
            if (set_page_vprot_exec_write_protect( view->base, view->size ))
                mprotect_range( view->base, view->size, 0, 0 );
    }
    enable_write_exceptions = enable;
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
}


/***********************************************************************
 *             allocate_virtual_memory
 *
 * NtAllocateVirtualMemory[Ex] implementation.
 */
static NTSTATUS allocate_virtual_memory( void **ret, SIZE_T *size_ptr, ULONG type, ULONG protect,
                                         ULONG_PTR limit_low, ULONG_PTR limit_high,
                                         ULONG_PTR align, ULONG attributes )
{
    void *base;
    unsigned int vprot;
    BOOL is_dos_memory = FALSE;
    struct file_view *view;
    sigset_t sigset;
    SIZE_T size = *size_ptr;
    NTSTATUS status = STATUS_SUCCESS;

    /* Round parameters to a page boundary */

    if (is_beyond_limit( 0, size, working_set_limit )) return STATUS_WORKING_SET_LIMIT_RANGE;

    if (*ret)
    {
        if (type & MEM_RESERVE && !(type & MEM_REPLACE_PLACEHOLDER)) /* Round down to 64k boundary */
            base = ROUND_ADDR( *ret, granularity_mask );
        else
            base = ROUND_ADDR( *ret, page_mask );
        size = (((UINT_PTR)*ret + size + page_mask) & ~page_mask) - (UINT_PTR)base;

        /* disallow low 64k, wrap-around and kernel space */
        if (((char *)base < (char *)0x10000) ||
            ((char *)base + size < (char *)base) ||
            is_beyond_limit( base, size, address_space_limit ))
        {
            /* address 1 is magic to mean DOS area */
            if (!base && *ret == (void *)1 && size == 0x110000) is_dos_memory = TRUE;
            else return STATUS_INVALID_PARAMETER;
        }
    }
    else
    {
        base = NULL;
        size = ROUND_SIZE( 0, size, page_mask );
    }

    /* Compute the alloc type flags */

    if (!(type & (MEM_COMMIT | MEM_RESERVE | MEM_RESET))
        || (type & MEM_REPLACE_PLACEHOLDER && !(type & MEM_RESERVE)))
    {
        WARN("called with wrong alloc type flags (%08x) !\n", type);
        return STATUS_INVALID_PARAMETER;
    }
    switch (type & (MEM_PHYSICAL | MEM_LARGE_PAGES))
    {
    case MEM_PHYSICAL:
        if (type & (MEM_COMMIT | MEM_RESET)) return STATUS_INVALID_PARAMETER;
        break;
    case MEM_LARGE_PAGES:
        if (size & (user_shared_data->LargePageMinimum - 1)) return STATUS_INVALID_PARAMETER;
        if (!(type & MEM_COMMIT)) return STATUS_INVALID_PARAMETER;
        return STATUS_PRIVILEGE_NOT_HELD;
    case MEM_PHYSICAL | MEM_LARGE_PAGES:
        if (size & granularity_mask) return STATUS_INVALID_PARAMETER;
        break;
    }
    if (type & MEM_RESERVE_PLACEHOLDER && (protect != PAGE_NOACCESS)) return STATUS_INVALID_PARAMETER;
    if (!arm64ec_view && (attributes & MEM_EXTENDED_PARAMETER_EC_CODE)) return STATUS_INVALID_PARAMETER;

    /* Reserve the memory */

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );

    if ((type & MEM_RESERVE) || !base)
    {
        if (!(status = get_vprot_flags( protect, &vprot, FALSE )))
        {
            if (type & MEM_COMMIT) vprot |= VPROT_COMMITTED;
            if (type & MEM_WRITE_WATCH) vprot |= VPROT_WRITEWATCH;
            if (type & MEM_RESERVE_PLACEHOLDER) vprot |= VPROT_PLACEHOLDER | VPROT_FREE_PLACEHOLDER;
            if (protect & PAGE_NOCACHE) vprot |= SEC_NOCACHE;

            if (vprot & VPROT_WRITECOPY) status = STATUS_INVALID_PAGE_PROTECTION;
            else if (is_dos_memory) status = allocate_dos_memory( &view, vprot );
            else status = map_view( &view, base, size, type, vprot, limit_low, limit_high,
                                    align ? align - 1 : granularity_mask );

            if (status == STATUS_SUCCESS)
            {
                base = view->base;
                if (vprot & VPROT_EXEC || needs_force_exec( base )) mprotect_range( base, size, 0, 0 );
            }
        }
    }
    else if (type & MEM_RESET)
    {
        if (!(view = find_view( base, size ))) status = STATUS_NOT_MAPPED_VIEW;
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
        else if (igx_probe_live_stack_overlap_vc( "MEM_RESET-MADV_DONTNEED", base, size ))
        {
            char b[128]; int n = snprintf( b, sizeof(b),
                "[iGameCX STACK-GUARD] BLOCKED MEM_RESET/MADV_DONTNEED over live stack base=%p size=0x%zx\n",
                base, (size_t)size );
            (void)!write( 2, b, n );
        }
#endif
        else madvise( base, size, MADV_DONTNEED );
    }
    else  /* commit the pages */
    {
        if (!(view = find_view( base, size ))) status = STATUS_NOT_MAPPED_VIEW;
        else if (view->protect & SEC_FILE) status = STATUS_ALREADY_COMMITTED;
        else if (view->protect & VPROT_FREE_PLACEHOLDER) status = STATUS_CONFLICTING_ADDRESSES;
        else if (!(status = set_protection( view, base, size, protect )) && (view->protect & SEC_RESERVE))
        {
            SERVER_START_REQ( add_mapping_committed_range )
            {
                req->base   = wine_server_client_ptr( view->base );
                req->offset = (char *)base - (char *)view->base;
                req->size   = size;
                wine_server_call( req );
            }
            SERVER_END_REQ;
        }
    }

    if (!status && (attributes & MEM_EXTENDED_PARAMETER_EC_CODE))
    {
        commit_arm64ec_map( view );
        set_arm64ec_range( base, size );
    }

    if (!status) VIRTUAL_DEBUG_DUMP_VIEW( view );

    server_leave_uninterrupted_section( &virtual_mutex, &sigset );

    if (status == STATUS_SUCCESS)
    {
        *ret = base;
        *size_ptr = size;
    }
    else if (status == STATUS_NO_MEMORY)
        ERR( "out of memory for allocation, base %p size %08lx\n", base, size );

    return status;
}


/***********************************************************************
 *             NtAllocateVirtualMemory   (NTDLL.@)
 *             ZwAllocateVirtualMemory   (NTDLL.@)
 */
NTSTATUS WINAPI NtAllocateVirtualMemory( HANDLE process, PVOID *ret, ULONG_PTR zero_bits,
                                         SIZE_T *size_ptr, ULONG type, ULONG protect )
{
    static const ULONG type_mask = MEM_COMMIT | MEM_RESERVE | MEM_RESET | MEM_TOP_DOWN |
                                   MEM_PHYSICAL | MEM_LARGE_PAGES | MEM_WRITE_WATCH;
    ULONG_PTR limit;

    TRACE("%p %p %08lx %x %08x\n", process, *ret, *size_ptr, type, protect );

    if (!*size_ptr) return STATUS_INVALID_PARAMETER;
    if (zero_bits > 21 && zero_bits < 32) return STATUS_INVALID_PARAMETER_3;
    if (zero_bits > 32 && zero_bits < granularity_mask) return STATUS_INVALID_PARAMETER_3;
#ifndef _WIN64
    if (!is_old_wow64() && zero_bits >= 32) return STATUS_INVALID_PARAMETER_3;
#endif
    if (type & ~type_mask) return STATUS_INVALID_PARAMETER;

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;
        unsigned int status;

        if (is_old_wow64() && !zero_bits) zero_bits = ~0u;

        memset( &call, 0, sizeof(call) );

        call.virtual_alloc.type         = APC_VIRTUAL_ALLOC;
        call.virtual_alloc.addr         = wine_server_client_ptr( *ret );
        call.virtual_alloc.size         = *size_ptr;
        call.virtual_alloc.zero_bits    = zero_bits;
        call.virtual_alloc.op_type      = type;
        call.virtual_alloc.prot         = protect;
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (result.virtual_alloc.status == STATUS_SUCCESS)
        {
            *ret      = wine_server_get_ptr( result.virtual_alloc.addr );
            *size_ptr = result.virtual_alloc.size;
        }
        else
        {
            WARN( "cross-process allocation failed, process=%p base=%p size=%08lx status=%08x",
                  process, *ret, *size_ptr, result.virtual_alloc.status );
        }
        return result.virtual_alloc.status;
    }

    if (!*ret)
        limit = get_zero_bits_limit( zero_bits );
    else
        limit = 0;

    if (igamecx_hybrid_window_candidate( *ret, zero_bits, *size_ptr, type, protect ))
    {
        static UINT64 igx_win_cursor = IGX_HYBRID_WIN_LO;
        UINT64 step = ((UINT64)*size_ptr + granularity_mask) & ~(UINT64)granularity_mask;
        UINT64 wbase = __atomic_fetch_add( &igx_win_cursor, step, __ATOMIC_RELAXED );
        if (wbase + step <= IGX_HYBRID_WIN_HI)
        {
            PVOID addr = (PVOID)(UINT_PTR)wbase;
            SIZE_T wsize = *size_ptr;
            NTSTATUS wst = allocate_virtual_memory( &addr, &wsize, type | MEM_RESERVE, protect, 0, 0, 0, 0 );
            fprintf( stderr, "[iGameCX C-scatter HYBRID] window place base=%p size=0x%llx st=0x%x\n",
                     addr, (unsigned long long)wsize, (unsigned)wst );
            if (!wst)
            {
                extern void igamecx_softmmu_scatter_if_tagged( UINT64 base, UINT64 size );
                *ret = addr;
                *size_ptr = wsize;
                igamecx_softmmu_scatter_if_tagged( (UINT64)(UINT_PTR)addr, (UINT64)wsize );
                igamecx_softmmu_scatter_bulk( (UINT64)(UINT_PTR)addr, (UINT64)wsize, type, TRUE );
                return wst;
            }
        }
    }

    {
        static int g_p635vtinit = 0;
        static int g_p635vt = 0;
        if (!g_p635vtinit) {
            const char *e = getenv("IGAMECX_P6_635_VIRTUAL_TRACE");
            g_p635vt = (e && *e && *e != '0') ? 1 : 0;
            g_p635vtinit = 1;
            if (g_p635vt)
                fprintf(stderr, "[iGameCX P6-635] NtAllocateVirtualMemory trace enabled\n");
        }
        if (g_p635vt) {
            PVOID req_base = *ret;
            SIZE_T req_size = *size_ptr;
            NTSTATUS st = allocate_virtual_memory( ret, size_ptr, type, protect, 0, limit, 0, 0 );
            fprintf(stderr,
                    "[iGameCX P6-635-NtAVM] req_base=%p req_size=0x%lx type=0x%x prot=0x%x -> base=%p size=0x%lx status=0x%x\n",
                    req_base, (unsigned long)req_size, type, protect,
                    *ret, (unsigned long)*size_ptr, st);
            if (!st && IGX_PROT_IS_EXEC( protect ))
                igamecx_register_exec_range_if_ready( (UINT_PTR)*ret, *size_ptr, 2 | (IGX_PROT_IS_EXEC_WRITE( protect ) ? 1 : 0) );
            return st;
        }
    }

    {
        PVOID igx_req_base = *ret;
        NTSTATUS st = allocate_virtual_memory( ret, size_ptr, type, protect, 0, limit, 0, 0 );
        if (!st && IGX_PROT_IS_EXEC( protect ))
            igamecx_register_exec_range_if_ready( (UINT_PTR)*ret, *size_ptr, 2 | (IGX_PROT_IS_EXEC_WRITE( protect ) ? 1 : 0) );
        if (!st && !IGX_PROT_IS_EXEC( protect ))
        {
            extern void igamecx_softmmu_scatter_if_tagged( UINT64 base, UINT64 size );
            igamecx_softmmu_scatter_if_tagged( (UINT64)(UINT_PTR)*ret, (UINT64)*size_ptr );
            igamecx_softmmu_scatter_bulk( (UINT64)(UINT_PTR)*ret, (UINT64)*size_ptr, type, !igx_req_base );
        }
        return st;
    }
}


static NTSTATUS get_extended_params( const MEM_EXTENDED_PARAMETER *parameters, ULONG count,
                                     ULONG_PTR *limit_low, ULONG_PTR *limit_high, ULONG_PTR *align,
                                     ULONG *attributes, USHORT *machine )
{
    ULONG i, present = 0;

    if (count && !parameters) return STATUS_INVALID_PARAMETER;

    for (i = 0; i < count; ++i)
    {
        if (parameters[i].Type >= 32) return STATUS_INVALID_PARAMETER;
        if (present & (1u << parameters[i].Type)) return STATUS_INVALID_PARAMETER;
        present |= 1u << parameters[i].Type;

        switch (parameters[i].Type)
        {
        case MemExtendedParameterAddressRequirements:
        {
            MEM_ADDRESS_REQUIREMENTS *r = parameters[i].Pointer;

            if (r->Alignment)
            {
                if ((r->Alignment & (r->Alignment - 1)) || r->Alignment - 1 < granularity_mask)
                {
                    WARN( "Invalid alignment %lu.\n", r->Alignment );
                    return STATUS_INVALID_PARAMETER;
                }
                *align = r->Alignment;
            }
            if (r->LowestStartingAddress)
            {
                *limit_low = (ULONG_PTR)r->LowestStartingAddress;
                if (*limit_low >= (ULONG_PTR)user_space_limit || (*limit_low & granularity_mask))
                {
                    WARN( "Invalid limit %p.\n", r->LowestStartingAddress );
                    return STATUS_INVALID_PARAMETER;
                }
            }
            if (r->HighestEndingAddress)
            {
                *limit_high = (ULONG_PTR)r->HighestEndingAddress;
                if (*limit_high > (ULONG_PTR)user_space_limit ||
                    *limit_high <= *limit_low ||
                    ((*limit_high + 1) & (page_mask - 1)))
                {
                    WARN( "Invalid limit %p.\n", r->HighestEndingAddress );
                    return STATUS_INVALID_PARAMETER;
                }
            }
            break;
        }

        case MemExtendedParameterAttributeFlags:
            *attributes = parameters[i].ULong;
            break;

        case MemExtendedParameterImageMachine:
            *machine = parameters[i].ULong;
            break;

        case MemExtendedParameterNumaNode:
        case MemExtendedParameterPartitionHandle:
        case MemExtendedParameterUserPhysicalHandle:
            FIXME( "Parameter type %d is not supported.\n", parameters[i].Type );
            break;

        default:
            WARN( "Invalid parameter type %u\n", parameters[i].Type );
            return STATUS_INVALID_PARAMETER;
        }
    }
    return STATUS_SUCCESS;
}


/***********************************************************************
 *             NtAllocateVirtualMemoryEx   (NTDLL.@)
 *             ZwAllocateVirtualMemoryEx   (NTDLL.@)
 */
NTSTATUS WINAPI NtAllocateVirtualMemoryEx( HANDLE process, PVOID *ret, SIZE_T *size_ptr, ULONG type,
                                           ULONG protect, MEM_EXTENDED_PARAMETER *parameters,
                                           ULONG count )
{
    static const ULONG type_mask = MEM_COMMIT | MEM_RESERVE | MEM_RESET | MEM_TOP_DOWN |
                                   MEM_PHYSICAL | MEM_LARGE_PAGES | MEM_WRITE_WATCH |
                                   MEM_RESERVE_PLACEHOLDER | MEM_REPLACE_PLACEHOLDER;
    ULONG_PTR limit_low = 0;
    ULONG_PTR limit_high = 0;
    ULONG_PTR align = 0;
    ULONG attributes = 0;
    USHORT machine = 0;
    unsigned int status;

    TRACE( "%p %p %08lx %x %08x %p %u\n",
          process, *ret, *size_ptr, type, protect, parameters, count );

    status = get_extended_params( parameters, count, &limit_low, &limit_high,
                                  &align, &attributes, &machine );
    if (status) return status;

    if (type & ~type_mask) return STATUS_INVALID_PARAMETER;
    if (*ret && (align || limit_low || limit_high)) return STATUS_INVALID_PARAMETER;
    if (!*size_ptr) return STATUS_INVALID_PARAMETER;

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        if (is_old_wow64() && !limit_high && !*ret) limit_high = ~0u;

        memset( &call, 0, sizeof(call) );

        call.virtual_alloc_ex.type         = APC_VIRTUAL_ALLOC_EX;
        call.virtual_alloc_ex.addr         = wine_server_client_ptr( *ret );
        call.virtual_alloc_ex.size         = *size_ptr;
        call.virtual_alloc_ex.limit_low    = limit_low;
        call.virtual_alloc_ex.limit_high   = limit_high;
        call.virtual_alloc_ex.align        = align;
        call.virtual_alloc_ex.op_type      = type;
        call.virtual_alloc_ex.prot         = protect;
        call.virtual_alloc_ex.attributes   = attributes;
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (result.virtual_alloc_ex.status == STATUS_SUCCESS)
        {
            *ret      = wine_server_get_ptr( result.virtual_alloc_ex.addr );
            *size_ptr = result.virtual_alloc_ex.size;
        }
        return result.virtual_alloc_ex.status;
    }

    return allocate_virtual_memory( ret, size_ptr, type, protect,
                                    limit_low, limit_high, align, attributes );
}


/***********************************************************************
 *             NtFreeVirtualMemory   (NTDLL.@)
 *             ZwFreeVirtualMemory   (NTDLL.@)
 */
NTSTATUS WINAPI NtFreeVirtualMemory( HANDLE process, PVOID *addr_ptr, SIZE_T *size_ptr, ULONG type )
{
    struct file_view *view;
    char *base;
    sigset_t sigset;
    unsigned int status = STATUS_SUCCESS;
    LPVOID addr = *addr_ptr;
    SIZE_T size = *size_ptr;
    UINT_PTR igx_inval_base = 0, igx_inval_size = 0;

    TRACE("%p %p %08lx %x\n", process, addr, size, type );

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        memset( &call, 0, sizeof(call) );

        call.virtual_free.type      = APC_VIRTUAL_FREE;
        call.virtual_free.addr      = wine_server_client_ptr( addr );
        call.virtual_free.size      = size;
        call.virtual_free.op_type   = type;
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (result.virtual_free.status == STATUS_SUCCESS)
        {
            *addr_ptr = wine_server_get_ptr( result.virtual_free.addr );
            *size_ptr = result.virtual_free.size;
        }
        return result.virtual_free.status;
    }

    /* Fix the parameters */

    if (size) size = ROUND_SIZE( addr, size, page_mask );
    base = ROUND_ADDR( addr, page_mask );

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );

    /* avoid freeing the DOS area when a broken app passes a NULL pointer */
    if (!base)
    {
#ifndef _WIN64
        /* address 1 is magic to mean release reserved space */
        if (addr == (void *)1 && !size && type == MEM_RELEASE) virtual_release_address_space();
        else
#endif
        status = STATUS_INVALID_PARAMETER;
    }
    else if (!(view = find_view( base, 0 ))) status = STATUS_MEMORY_NOT_ALLOCATED;
    else if (!is_view_valloc( view )) status = STATUS_INVALID_PARAMETER;
    else if (!size && base != view->base) status = STATUS_FREE_VM_NOT_AT_BASE;
    else if ((char *)view->base + view->size - base < size && !(type & MEM_COALESCE_PLACEHOLDERS))
             status = STATUS_UNABLE_TO_FREE_VM;
    else switch (type)
    {
    case MEM_DECOMMIT:
        igx_inval_base = (UINT_PTR)(size ? base : view->base);
        igx_inval_size = size ? size : view->size;
        status = decommit_pages( view, base, size );
        break;
    case MEM_RELEASE:
        if (!size) size = view->size;
        igx_inval_base = (UINT_PTR)base;
        igx_inval_size = size;
        status = free_pages( view, base, size );
        break;
    case MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER:
        igx_inval_base = (UINT_PTR)base;
        igx_inval_size = size;
        status = free_pages_preserve_placeholder( view, base, size );
        break;
    case MEM_RELEASE | MEM_COALESCE_PLACEHOLDERS:
        status = coalesce_placeholders( view, base, size );
        break;
    case MEM_COALESCE_PLACEHOLDERS:
        status = STATUS_INVALID_PARAMETER_4;
        break;
    default:
        status = STATUS_INVALID_PARAMETER;
        break;
    }

    if (status == STATUS_SUCCESS)
    {
        *addr_ptr = base;
        *size_ptr = size;
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    if (status == STATUS_SUCCESS && igx_inval_size)
        igamecx_invalidate_managed_code_range( igx_inval_base, igx_inval_size );
    return status;
}


/***********************************************************************
 *             NtProtectVirtualMemory   (NTDLL.@)
 *             ZwProtectVirtualMemory   (NTDLL.@)
 */
NTSTATUS WINAPI NtProtectVirtualMemory( HANDLE process, PVOID *addr_ptr, SIZE_T *size_ptr,
                                        ULONG new_prot, ULONG *old_prot )
{
    struct file_view *view;
    sigset_t sigset;
    unsigned int status = STATUS_SUCCESS;
    char *base;
    BYTE vprot;
    SIZE_T size = *size_ptr;
    LPVOID addr = *addr_ptr;
    DWORD old;
    UINT_PTR igx_inval_base = 0, igx_inval_size = 0;
    BOOL igx_dynamic_view = FALSE;

    TRACE("%p %p %08lx %08x\n", process, addr, size, new_prot );

    if (!old_prot)
        return STATUS_ACCESS_VIOLATION;

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        memset( &call, 0, sizeof(call) );

        call.virtual_protect.type = APC_VIRTUAL_PROTECT;
        call.virtual_protect.addr = wine_server_client_ptr( addr );
        call.virtual_protect.size = size;
        call.virtual_protect.prot = new_prot;
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (result.virtual_protect.status == STATUS_SUCCESS)
        {
            *addr_ptr = wine_server_get_ptr( result.virtual_protect.addr );
            *size_ptr = result.virtual_protect.size;
            *old_prot = result.virtual_protect.prot;
        }
        else *old_prot = PAGE_NOACCESS;
        return result.virtual_protect.status;
    }

    /* Fix the parameters */

    size = ROUND_SIZE( addr, size, page_mask );
    base = ROUND_ADDR( addr, page_mask );

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );

    if ((view = find_view( base, size )))
    {
        igx_dynamic_view = is_view_valloc( view );
        /* Make sure all the pages are committed */
        if (get_committed_size( view, base, size, &vprot, VPROT_COMMITTED ) >= size && (vprot & VPROT_COMMITTED))
        {
            old = get_win32_prot( vprot, view->protect );
            status = set_protection( view, base, size, new_prot );
        }
        else status = STATUS_NOT_COMMITTED;
    }
    else status = STATUS_INVALID_PARAMETER;

    if (!status) VIRTUAL_DEBUG_DUMP_VIEW( view );

    server_leave_uninterrupted_section( &virtual_mutex, &sigset );

    if (status == STATUS_SUCCESS)
    {
        *addr_ptr = base;
        *size_ptr = size;
        *old_prot = old;
        igx_inval_base = (UINT_PTR)base;
        igx_inval_size = size;
        if (igx_inval_size)
            igamecx_invalidate_managed_code_range( igx_inval_base, igx_inval_size );
        if (IGX_PROT_IS_EXEC( new_prot ) &&
            (!igamecx_guest_window_base || igx_dynamic_view))
        {
            igamecx_register_exec_range_if_ready( (UINT_PTR)base, size, 2 | (IGX_PROT_IS_EXEC_WRITE( new_prot ) ? 1 : 0) );
            if (igx_guest_range_scattered( base, size ))
                fprintf( stderr, "[iGameCX C-scatter GUARD] EXEC protect on SCATTERED range %p+0x%zx — "
                         "unsupported until M5 frontend fetch; exclude this allocation from the scatter tier\n",
                         base, (size_t)size );
        }
    }
    else *old_prot = PAGE_NOACCESS;
    return status;
}


#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static void igamecx_query_host_memory( char *base, char **region_start, char **region_end, BOOL *fake_reserved )
{
    static char *lowest;
    char *cur = base, *end = *region_end;
    BOOL held = FALSE;

    if (!lowest)
    {
        task_vm_info_data_t vm;
        mach_msg_type_number_t n = TASK_VM_INFO_COUNT;

        lowest = !task_info( mach_task_self(), TASK_VM_INFO, (task_info_t)&vm, &n ) && vm.min_address
                 ? (char *)ROUND_ADDR( (char *)(UINT_PTR)vm.min_address + granularity_mask, granularity_mask )
                 : (char *)0x100000000ull;
    }

    if (base < (char *)0x10000)
    {
        *region_end = min( end, (char *)0x10000 );
        return;
    }
    while (cur < end)
    {
        unsigned int area = find_mem_area( cur );
        char *next = min( end, (char *)mem_area_end( area ));
        BOOL host = FALSE;

        if (mem_area_state( area ) == AREA_FREE &&
            !(igamecx_in_image_band( cur, 1 ) && (!igamecx_image_band_claim || igamecx_image_band_wanted)))
        {
            if (cur < lowest)
            {
                host = TRUE;
                next = min( next, lowest );
            }
            else
            {
                vm_address_t address = (vm_address_t)cur;
                vm_size_t size = 0;
                vm_region_basic_info_data_64_t info;
                mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
                mach_port_t object = MACH_PORT_NULL;

                if (!vm_region_64( mach_task_self(), &address, &size, VM_REGION_BASIC_INFO_64,
                                   (vm_region_info_t)&info, &count, &object ))
                {
                    if ((char *)address <= cur)
                    {
                        host = TRUE;
                        next = min( next, (char *)address + size );
                    }
                    else next = min( next, (char *)address );
                    if (igamecx_image_band_base && !host && !igamecx_image_band_claim && cur < igamecx_image_band_base)
                        next = min( next, igamecx_image_band_base );
                }
            }
        }
        if (cur == base) held = host;
        else if (host != held) break;
        cur = next;
    }
    *region_end = cur;
    if (held)
    {
        *region_start = base;
        *fake_reserved = TRUE;
    }
}
#endif

static struct file_view *get_memory_region_size( char *base, char **region_start, char **region_end,
                                                 BOOL *fake_reserved )
{
    struct wine_rb_entry *ptr;
    struct file_view *view;

    *fake_reserved = FALSE;
    *region_start = NULL;
    *region_end = working_set_limit;

    ptr = views_tree.root;
    while (ptr)
    {
        view = WINE_RB_ENTRY_VALUE( ptr, struct file_view, entry );
        if ((char *)view->base > base)
        {
            *region_end = min( *region_end, (char *)view->base );
            ptr = ptr->left;
        }
        else if ((char *)view->base + view->size <= base)
        {
            *region_start = (char *)view->base + view->size;
            ptr = ptr->right;
        }
        else
        {
            *region_start = view->base;
            *region_end = (char *)view->base + view->size;
            return view;
        }
    }
#ifdef __i386__
    {
        char *next, *end;
        size_t size;
        unsigned int area = find_mem_area( base );

        /* on i386, check free space for host allocations so that the app
         * doesn't believe it's fully available */

        if (mem_area_state( area ) != AREA_FREE)
        {
            *region_start = max( *region_start, (char *)mem_area_base( area ));
            *region_end   = min( *region_end, (char *)mem_area_end( area ));
            return NULL;
        }
        if (mem_area_end( area ) <= address_space_start)
        {
            *region_end = min( *region_end, (char *)mem_area_end( area + 1 ));
            return NULL;
        }

        end = min( *region_end, (char *)mem_area_end( area ));

        /* report the remaining part of the 64K after the view as free */
        if ((UINT_PTR)*region_start & granularity_mask)
        {
            next = (char *)ROUND_ADDR( *region_start, granularity_mask ) + granularity_mask + 1;
            if (base < next) goto is_free;
        }

        next = ROUND_ADDR( base, granularity_mask );
        size = min( end - next, granularity_mask + 1 );
        if (anon_mmap_tryfixed( next, size, PROT_NONE, MAP_NORESERVE ) == MAP_FAILED)
        {
            /* not free, look for the next free 64k block */
            for (next += size; next < end; next += size)
            {
                size = min( end - next, granularity_mask + 1 );
                if (anon_mmap_tryfixed( next, size, PROT_NONE, MAP_NORESERVE ) == MAP_FAILED) continue;
                munmap( next, size );
                break;
            }
            *region_start = base;
            *region_end = next;
            *fake_reserved = TRUE;
            return NULL;
        }

        *region_start = next;
        munmap( next, size );
        next += size;

     is_free:
        /* free region, bisect the total free size */
        size = end - next;
        while (size)
        {
            if (anon_mmap_tryfixed( next, size, PROT_NONE, MAP_NORESERVE ) != MAP_FAILED)
            {
                munmap( next, size );
                next += size;
                size = end - next;
            }
            else size = (size / 2) & ~granularity_mask;
        }
        /* also include the next area if it's not allocated */
        if (next == mem_area_end( area ) && mem_area_state( area + 1 ) == AREA_RESERVED)
            next = mem_area_end( area + 1 );
        *region_end = min( next, *region_end );
    }
#endif
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    igamecx_query_host_memory( base, region_start, region_end, fake_reserved );
#endif
    return NULL;
}


static BOOL is_beyond_query_limit( const void *base )
{
    if (!is_beyond_limit( base, 1, working_set_limit )) return FALSE;
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_slot_band)
    {
        struct file_view *view = find_view( base, 0 );
        if (view && (view->protect & SEC_IMAGE) && view->image_machine == IMAGE_FILE_MACHINE_ARM64) return FALSE;
    }
#endif
    return TRUE;
}


static unsigned int fill_basic_memory_info( const void *addr, MEMORY_BASIC_INFORMATION *info )
{
    char *base, *alloc_base, *alloc_end;
    struct file_view *view;
    BOOL fake_reserved;
    sigset_t sigset;

    base = ROUND_ADDR( addr, page_mask );

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (is_beyond_query_limit( base ))
    {
        server_leave_uninterrupted_section( &virtual_mutex, &sigset );
        return STATUS_INVALID_PARAMETER;
    }

    /* Find the view containing the address */

    view = get_memory_region_size( base, &alloc_base, &alloc_end, &fake_reserved );

    /* Fill the info structure */

    info->BaseAddress = base;
    info->RegionSize  = alloc_end - base;

    if (!view)
    {
        if (fake_reserved)
        {
            info->State             = MEM_RESERVE;
            info->Protect           = PAGE_NOACCESS;
            info->AllocationBase    = alloc_base;
            info->AllocationProtect = PAGE_NOACCESS;
            info->Type              = MEM_PRIVATE;
        }
        else
        {
            info->State             = MEM_FREE;
            info->Protect           = PAGE_NOACCESS;
            info->AllocationBase    = 0;
            info->AllocationProtect = 0;
            info->Type              = 0;
        }
    }
    else
    {
        BYTE vprot;

        info->AllocationBase = alloc_base;
        info->RegionSize = get_committed_size( view, base, ~(size_t)0, &vprot, ~VPROT_WRITEWATCH );
        info->State = (vprot & VPROT_COMMITTED) ? MEM_COMMIT : MEM_RESERVE;
        info->Protect = (vprot & VPROT_COMMITTED) ? get_win32_prot( vprot, view->protect ) : 0;
        info->AllocationProtect = get_win32_prot( view->protect, view->protect );
        if (view->protect & SEC_IMAGE) info->Type = MEM_IMAGE;
        else if (view->protect & (SEC_FILE | SEC_RESERVE | SEC_COMMIT)) info->Type = MEM_MAPPED;
        else info->Type = MEM_PRIVATE;
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );

    return STATUS_SUCCESS;
}

/* get basic information about a memory block */
static unsigned int get_basic_memory_info( HANDLE process, LPCVOID addr,
                                           MEMORY_BASIC_INFORMATION *info,
                                           SIZE_T len, SIZE_T *res_len )
{
    unsigned int status;

    if (len < sizeof(*info))
        return STATUS_INFO_LENGTH_MISMATCH;

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        memset( &call, 0, sizeof(call) );

        call.virtual_query.type = APC_VIRTUAL_QUERY;
        call.virtual_query.addr = wine_server_client_ptr( addr );
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (result.virtual_query.status == STATUS_SUCCESS)
        {
            info->BaseAddress       = wine_server_get_ptr( result.virtual_query.base );
            info->AllocationBase    = wine_server_get_ptr( result.virtual_query.alloc_base );
            info->RegionSize        = result.virtual_query.size;
            info->Protect           = result.virtual_query.prot;
            info->AllocationProtect = result.virtual_query.alloc_prot;
            info->State             = (DWORD)result.virtual_query.state << 12;
            info->Type              = (DWORD)result.virtual_query.alloc_type << 16;
#ifndef _WIN64
            if (result.virtual_query.base >= ~granularity_mask) return STATUS_INVALID_PARAMETER;
            if ((result.virtual_query.base + result.virtual_query.size) >> 32)  /* overflow */
                info->RegionSize = ~granularity_mask - result.virtual_query.base;
#endif
            if (res_len) *res_len = sizeof(*info);
        }
        return result.virtual_query.status;
    }

    if ((status = fill_basic_memory_info( addr, info ))) return status;

    if (res_len) *res_len = sizeof(*info);
    return STATUS_SUCCESS;
}

static unsigned int get_memory_region_info( HANDLE process, LPCVOID addr, MEMORY_REGION_INFORMATION *info,
                                            SIZE_T len, SIZE_T *res_len )
{
    char *base, *region_start, *region_end;
    struct file_view *view;
    BYTE vprot, vprot_mask;
    BOOL fake_reserved;
    sigset_t sigset;
    SIZE_T size;

    if (len < FIELD_OFFSET(MEMORY_REGION_INFORMATION, CommitSize))
        return STATUS_INFO_LENGTH_MISMATCH;

    if (process != NtCurrentProcess())
    {
        FIXME("Unimplemented for other processes.\n");
        return STATUS_NOT_IMPLEMENTED;
    }

    base = ROUND_ADDR( addr, page_mask );

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (is_beyond_query_limit( base ))
    {
        server_leave_uninterrupted_section( &virtual_mutex, &sigset );
        return STATUS_INVALID_PARAMETER;
    }

    if ((view = get_memory_region_size( base, &region_start, &region_end, &fake_reserved )))
    {
        info->AllocationBase = view->base;
        info->AllocationProtect = get_win32_prot( view->protect, view->protect );
        info->RegionType = 0; /* FIXME */
        if (len >= FIELD_OFFSET(MEMORY_REGION_INFORMATION, CommitSize))
            info->RegionSize = view->size;
        if (len >= FIELD_OFFSET(MEMORY_REGION_INFORMATION, PartitionId))
        {
            base = region_start;
            info->CommitSize = 0;
            vprot_mask = VPROT_COMMITTED;
            if (!is_view_valloc( view )) vprot_mask |= PAGE_WRITECOPY;
            while (base != region_end &&
                   (size = get_committed_size( view, base, ~(size_t)0, &vprot, vprot_mask )))
            {
                if ((vprot & vprot_mask) == vprot_mask) info->CommitSize += size;
                base += size;
            }
        }
    }
    else
    {
        if (!fake_reserved)
        {
            server_leave_uninterrupted_section( &virtual_mutex, &sigset );
            return STATUS_INVALID_ADDRESS;
        }
        info->AllocationBase = region_start;
        info->AllocationProtect = PAGE_NOACCESS;
        info->RegionType = 0; /* FIXME */
        info->RegionSize = region_end - region_start;
        info->CommitSize = 0;
    }

    server_leave_uninterrupted_section( &virtual_mutex, &sigset );

    if (res_len) *res_len = sizeof(*info);
    return STATUS_SUCCESS;
}

struct working_set_info_ref
{
    char *addr;
    SIZE_T orig_index;
};

#if defined(HAVE_LIBPROCSTAT)
struct fill_working_set_info_data
{
    struct procstat *pstat;
    struct kinfo_proc *kip;
    unsigned int vmentry_count;
    struct kinfo_vmentry *vmentries;
};

static void init_fill_working_set_info_data( struct fill_working_set_info_data *d, char *end )
{
    unsigned int proc_count;

    d->kip = NULL;
    d->vmentry_count = 0;
    d->vmentries = NULL;

    if ((d->pstat = procstat_open_sysctl()))
        d->kip = procstat_getprocs( d->pstat, KERN_PROC_PID, getpid(), &proc_count );
    if (d->kip)
        d->vmentries = procstat_getvmmap( d->pstat, d->kip, &d->vmentry_count );
    if (!d->vmentries)
        WARN( "couldn't get process vmmap, errno %d\n", errno );
}

static void free_fill_working_set_info_data( struct fill_working_set_info_data *d )
{
    if (d->vmentries)
        procstat_freevmmap( d->pstat, d->vmentries );
    if (d->kip)
        procstat_freeprocs( d->pstat, d->kip );
    if (d->pstat)
        procstat_close( d->pstat );
}

static void fill_working_set_info( struct fill_working_set_info_data *d, struct file_view *view, BYTE vprot,
                                   struct working_set_info_ref *ref, SIZE_T count,
                                   MEMORY_WORKING_SET_EX_INFORMATION *info )
{
    SIZE_T i;
    int j;

    for (i = 0; i < count; ++i)
    {
        MEMORY_WORKING_SET_EX_INFORMATION *p = &info[ref[i].orig_index];
        struct kinfo_vmentry *entry = NULL;

        for (j = 0; j < d->vmentry_count; j++)
        {
            if (d->vmentries[j].kve_start <= (ULONG_PTR)p->VirtualAddress && (ULONG_PTR)p->VirtualAddress <= d->vmentries[j].kve_end)
            {
                entry = &d->vmentries[j];
                break;
            }
        }

        p->VirtualAttributes.Valid = !(vprot & VPROT_GUARD) && (vprot & 0x0f) && entry && entry->kve_type != KVME_TYPE_SWAP;
        p->VirtualAttributes.Shared = !is_view_valloc( view );
        if (p->VirtualAttributes.Shared && p->VirtualAttributes.Valid)
            p->VirtualAttributes.ShareCount = 1; /* FIXME */
        if (p->VirtualAttributes.Valid)
            p->VirtualAttributes.Win32Protection = get_win32_prot( vprot, view->protect );
    }
}
#else
static int pagemap_fd = -2;

struct fill_working_set_info_data
{
    UINT64 pm_buffer[256];
    SIZE_T buffer_start;
    ssize_t buffer_len;
    SIZE_T end_page;
};

static void init_fill_working_set_info_data( struct fill_working_set_info_data *d, char *end )
{
    d->buffer_start = 0;
    d->buffer_len = 0;
    d->end_page = (UINT_PTR)end / host_page_size;
    memset( d->pm_buffer, 0, sizeof(d->pm_buffer) );

    if (pagemap_fd != -2) return;

#ifdef O_CLOEXEC
    if ((pagemap_fd = open( "/proc/self/pagemap", O_RDONLY | O_CLOEXEC, 0 )) == -1 && errno == EINVAL)
#endif
        pagemap_fd = open( "/proc/self/pagemap", O_RDONLY, 0 );

    if (pagemap_fd == -1) WARN( "unable to open /proc/self/pagemap\n" );
    else fcntl(pagemap_fd, F_SETFD, FD_CLOEXEC);  /* in case O_CLOEXEC isn't supported */
}

static void free_fill_working_set_info_data( struct fill_working_set_info_data *d )
{
}

static void fill_working_set_info( struct fill_working_set_info_data *d, struct file_view *view, BYTE vprot,
                                   struct working_set_info_ref *ref, SIZE_T count,
                                   MEMORY_WORKING_SET_EX_INFORMATION *info )
{
    MEMORY_WORKING_SET_EX_INFORMATION *p;
    UINT64 pagemap;
    SIZE_T i, page;
    ssize_t len;

    for (i = 0; i < count; ++i)
    {
        page = (UINT_PTR)ref[i].addr / host_page_size;
        p = &info[ref[i].orig_index];

        assert(page >= d->buffer_start);
        if (page >= d->buffer_start + d->buffer_len)
        {
            d->buffer_start = page;
            len = min( sizeof(d->pm_buffer), (d->end_page - page) * sizeof(pagemap) );
            if (pagemap_fd != -1)
            {
                d->buffer_len = pread( pagemap_fd, d->pm_buffer, len, page * sizeof(pagemap) );
                if (d->buffer_len != len)
                {
                    d->buffer_len = max( d->buffer_len, 0 );
                    memset( d->pm_buffer + d->buffer_len / sizeof(pagemap), 0, len - d->buffer_len );
                }
            }
            d->buffer_len = len / sizeof(pagemap);
        }
        pagemap = d->pm_buffer[page - d->buffer_start];

        p->VirtualAttributes.Valid = !(vprot & VPROT_GUARD) && (vprot & 0x0f) && (pagemap >> 63);
        p->VirtualAttributes.Shared = !is_view_valloc( view ) && ((pagemap >> 61) & 1);
        if (p->VirtualAttributes.Shared && p->VirtualAttributes.Valid)
            p->VirtualAttributes.ShareCount = 1; /* FIXME */
        if (p->VirtualAttributes.Valid)
            p->VirtualAttributes.Win32Protection = get_win32_prot( vprot, view->protect );
    }
}
#endif

static int compare_working_set_info_ref( const void *a, const void *b )
{
    const struct working_set_info_ref *r1 = a, *r2 = b;

    if (r1->addr < r2->addr) return -1;
    return r1->addr > r2->addr;
}

static NTSTATUS get_working_set_ex( HANDLE process, LPCVOID addr,
                                    MEMORY_WORKING_SET_EX_INFORMATION *info,
                                    SIZE_T len, SIZE_T *res_len )
{
    struct working_set_info_ref ref_buffer[256], *ref = ref_buffer, *r;
    struct fill_working_set_info_data data;
    char *start, *end;
    SIZE_T i, count;
    struct file_view *view, *prev_view;
    sigset_t sigset;
    BYTE vprot;

    if (process != NtCurrentProcess())
    {
        FIXME( "(process=%p,addr=%p) Unimplemented information class: MemoryWorkingSetExInformation\n", process, addr );
        return STATUS_INVALID_INFO_CLASS;
    }

    if (len < sizeof(*info)) return STATUS_INFO_LENGTH_MISMATCH;

    count = len / sizeof(*info);

    if (count > ARRAY_SIZE(ref_buffer)) ref = malloc( count * sizeof(*ref) );
    for (i = 0; i < count; ++i)
    {
        ref[i].orig_index = i;
        ref[i].addr = ROUND_ADDR( info[i].VirtualAddress, page_mask );
        info[i].VirtualAttributes.Flags = 0;
    }
    qsort( ref, count, sizeof(*ref), compare_working_set_info_ref );
    start = ref[0].addr;
    end = ref[count - 1].addr + page_size;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    init_fill_working_set_info_data( &data, end );

    view = find_view_range( start, end - start );
    while (view && (char *)view->base > start)
    {
        prev_view = RB_ENTRY_VALUE( rb_prev( &view->entry ), struct file_view, entry );
        if (!prev_view || (char *)prev_view->base + prev_view->size <= start) break;
        view = prev_view;
    }

    r = ref;
    while (view && (char *)view->base < end)
    {
        if (start < (char *)view->base) start = view->base;
        while (r != ref + count && r->addr < start) ++r;
        while (start != (char *)view->base + view->size && r != ref + count
               && r->addr < (char *)view->base + view->size)
        {
            start += get_committed_size( view, start, end - start, &vprot, ~VPROT_WRITEWATCH );
            i = 0;
            while (r + i != ref + count && r[i].addr < start) ++i;
            if (vprot & VPROT_COMMITTED) fill_working_set_info( &data, view, vprot, r, i, info );
            r += i;
        }
        if (r == ref + count) break;
        view = RB_ENTRY_VALUE( rb_next( &view->entry ), struct file_view, entry );
    }

    free_fill_working_set_info_data( &data );
    if (ref != ref_buffer) free( ref );
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );

    if (res_len)
        *res_len = len;
    return STATUS_SUCCESS;
}

static unsigned int get_memory_section_name( HANDLE process, LPCVOID addr,
                                             MEMORY_SECTION_NAME *info, SIZE_T len, SIZE_T *ret_len )
{
    unsigned int status;

    if (!info) return STATUS_ACCESS_VIOLATION;

    SERVER_START_REQ( get_mapping_filename )
    {
        req->process = wine_server_obj_handle( process );
        req->addr = wine_server_client_ptr( addr );
        if (len > sizeof(*info) + sizeof(WCHAR))
            wine_server_set_reply( req, info + 1, len - sizeof(*info) - sizeof(WCHAR) );
        status = wine_server_call( req );
        if (!status || status == STATUS_BUFFER_OVERFLOW)
        {
            if (ret_len) *ret_len = sizeof(*info) + reply->len + sizeof(WCHAR);
            if (len < sizeof(*info)) status = STATUS_INFO_LENGTH_MISMATCH;
            if (!status)
            {
                info->SectionFileName.Buffer = (WCHAR *)(info + 1);
                info->SectionFileName.Length = reply->len;
                info->SectionFileName.MaximumLength = reply->len + sizeof(WCHAR);
                info->SectionFileName.Buffer[reply->len / sizeof(WCHAR)] = 0;
            }
        }
    }
    SERVER_END_REQ;
    return status;
}

static unsigned int get_memory_image_info( HANDLE process, LPCVOID addr, MEMORY_IMAGE_INFORMATION *info,
                                           SIZE_T len, SIZE_T *res_len )
{
    unsigned int status;

    if (len < sizeof(*info)) return STATUS_INFO_LENGTH_MISMATCH;
    memset( info, 0, sizeof(*info) );

    SERVER_START_REQ( get_image_view_info )
    {
        req->process = wine_server_obj_handle( process );
        req->addr = wine_server_client_ptr( addr );
        status = wine_server_call( req );
        if (!status && reply->base)
        {
            info->ImageBase = wine_server_get_ptr( reply->base );
            info->SizeOfImage = reply->size;
            info->ImageSigningLevel = 12;
        }
    }
    SERVER_END_REQ;

    if (status == STATUS_NOT_MAPPED_VIEW)
    {
        MEMORY_BASIC_INFORMATION basic_info;

        status = get_basic_memory_info( process, addr, &basic_info, sizeof(basic_info), NULL );
        if (status || basic_info.State == MEM_FREE) status = STATUS_INVALID_ADDRESS;
    }

    if (!status && res_len) *res_len = sizeof(*info);
    return status;
}


/***********************************************************************
 *             NtQueryVirtualMemory   (NTDLL.@)
 *             ZwQueryVirtualMemory   (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryVirtualMemory( HANDLE process, LPCVOID addr,
                                      MEMORY_INFORMATION_CLASS info_class,
                                      PVOID buffer, SIZE_T len, SIZE_T *res_len )
{
    NTSTATUS status;

    TRACE("(%p, %p, info_class=%d, %p, %ld, %p)\n",
          process, addr, info_class, buffer, len, res_len);

    switch(info_class)
    {
        case MemoryBasicInformation:
            return get_basic_memory_info( process, addr, buffer, len, res_len );

        case MemoryWorkingSetExInformation:
            return get_working_set_ex( process, addr, buffer, len, res_len );

        case MemoryMappedFilenameInformation:
            return get_memory_section_name( process, addr, buffer, len, res_len );

        case MemoryRegionInformation:
            return get_memory_region_info( process, addr, buffer, len, res_len );

        case MemoryImageInformation:
            return get_memory_image_info( process, addr, buffer, len, res_len );

        case MemoryWineLoadUnixLib:
        case MemoryWineLoadUnixLibWow64:
            if (len != sizeof(unixlib_handle_t)) return STATUS_INFO_LENGTH_MISMATCH;
            if (process == GetCurrentProcess())
            {
                void *module = (void *)addr;
                const void *funcs = NULL;

                status = load_builtin_unixlib( module, info_class == MemoryWineLoadUnixLibWow64, &funcs );
                if (!status) *(unixlib_handle_t *)buffer = (UINT_PTR)funcs;
                return status;
            }
            return STATUS_INVALID_HANDLE;

        case MemoryWineLoadUnixLibByName:
        case MemoryWineLoadUnixLibByNameWow64:
            if (process == GetCurrentProcess())
            {
                UINT64 res[2];
                const UNICODE_STRING *name = addr;
                NTSTATUS (*entry)(void) = NULL;
                const void *funcs;
                void *handle;

                if ((status = load_unixlib_by_name( name, &handle ))) return status;
                res[0] = (UINT_PTR)handle;
                if (!(status = get_unixlib_funcs( handle, info_class == MemoryWineLoadUnixLibByNameWow64,
                                                  &funcs, &entry )))
                {
                    res[1] = (UINT_PTR)funcs;
                    if (entry) status = entry();
                }
                if (status) dlclose( handle );
                else memcpy( buffer, res, min( len, sizeof(res) ));
                return status;
            }
            return STATUS_INVALID_HANDLE;

        case MemoryWineUnloadUnixLib:
            if (process == GetCurrentProcess())
            {
                const unixlib_module_t *handle = addr;

                if (!dlclose( (void *)(UINT_PTR)*handle )) return STATUS_SUCCESS;
            }
            return STATUS_INVALID_HANDLE;

        default:
            FIXME("(%p,%p,info_class=%d,%p,%ld,%p) Unknown information class\n",
                  process, addr, info_class, buffer, len, res_len);
            return STATUS_INVALID_INFO_CLASS;
    }
}


/***********************************************************************
 *             NtLockVirtualMemory   (NTDLL.@)
 *             ZwLockVirtualMemory   (NTDLL.@)
 */
NTSTATUS WINAPI NtLockVirtualMemory( HANDLE process, PVOID *addr, SIZE_T *size, ULONG unknown )
{
    unsigned int status = STATUS_SUCCESS;

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        memset( &call, 0, sizeof(call) );

        call.virtual_lock.type = APC_VIRTUAL_LOCK;
        call.virtual_lock.addr = wine_server_client_ptr( *addr );
        call.virtual_lock.size = *size;
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (result.virtual_lock.status == STATUS_SUCCESS)
        {
            *addr = wine_server_get_ptr( result.virtual_lock.addr );
            *size = result.virtual_lock.size;
        }
        return result.virtual_lock.status;
    }

    *size = ROUND_SIZE( *addr, *size, page_mask );
    *addr = ROUND_ADDR( *addr, page_mask );

    if (mlock( ROUND_ADDR( *addr, host_page_mask ), ROUND_SIZE( *addr, *size, host_page_mask ) ))
        status = STATUS_ACCESS_DENIED;
    return status;
}


/***********************************************************************
 *             NtUnlockVirtualMemory   (NTDLL.@)
 *             ZwUnlockVirtualMemory   (NTDLL.@)
 */
NTSTATUS WINAPI NtUnlockVirtualMemory( HANDLE process, PVOID *addr, SIZE_T *size, ULONG unknown )
{
    unsigned int status = STATUS_SUCCESS;

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        memset( &call, 0, sizeof(call) );

        call.virtual_unlock.type = APC_VIRTUAL_UNLOCK;
        call.virtual_unlock.addr = wine_server_client_ptr( *addr );
        call.virtual_unlock.size = *size;
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (result.virtual_unlock.status == STATUS_SUCCESS)
        {
            *addr = wine_server_get_ptr( result.virtual_unlock.addr );
            *size = result.virtual_unlock.size;
        }
        return result.virtual_unlock.status;
    }

    *size = ROUND_SIZE( *addr, *size, page_mask );
    *addr = ROUND_ADDR( *addr, page_mask );

    if (munlock( ROUND_ADDR( *addr, host_page_mask ), ROUND_SIZE( *addr, *size, host_page_mask ) ))
        status = STATUS_ACCESS_DENIED;
    return status;
}


static const char *igx_obj_sec_name( HANDLE h )
{
    int i, n = __atomic_load_n( &igx_obj_nsecs, __ATOMIC_ACQUIRE );
    for (i = 0; i < n; i++) if (igx_obj_secs[i].h == h) return igx_obj_secs[i].name;
    return NULL;
}

/***********************************************************************
 *             NtMapViewOfSection   (NTDLL.@)
 *             ZwMapViewOfSection   (NTDLL.@)
 */
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
NTSTATUS WINAPI igamecx_NtMapViewOfSection_real(
    HANDLE handle, HANDLE process, PVOID *addr_ptr, ULONG_PTR zero_bits,
    SIZE_T commit_size, const LARGE_INTEGER *offset_ptr, SIZE_T *size_ptr,
    SECTION_INHERIT inherit, ULONG alloc_type, ULONG protect );

__attribute__((visibility("default")))
NTSTATUS WINAPI igamecx_NtMapViewOfSection_apple(
    HANDLE handle, HANDLE process, PVOID *addr_ptr, ULONG_PTR zero_bits,
    SIZE_T commit_size, const LARGE_INTEGER *offset_ptr, SIZE_T *size_ptr,
    SECTION_INHERIT inherit, ULONG alloc_type, ULONG protect )
{
    return igamecx_NtMapViewOfSection_real( handle, process, addr_ptr, zero_bits,
                                            commit_size, offset_ptr, size_ptr,
                                            inherit, alloc_type, protect );
}

__asm__(
    ".text\n"
    ".globl _NtMapViewOfSection\n"
    ".globl _ZwMapViewOfSection\n"
    "_NtMapViewOfSection:\n"
    "_ZwMapViewOfSection:\n"
    "    sub sp, sp, #32\n"
    "    stp x29, x30, [sp, #16]\n"
    "    add x29, sp, #16\n"
    "    ldr w8, [sp, #32]\n"
    "    ldr w9, [sp, #40]\n"
    "    str w8, [sp, #0]\n"
    "    str w9, [sp, #4]\n"
    "    bl _igamecx_NtMapViewOfSection_real\n"
    "    ldp x29, x30, [sp, #16]\n"
    "    add sp, sp, #32\n"
    "    ret\n"
);

NTSTATUS WINAPI igamecx_NtMapViewOfSection_real(
    HANDLE handle, HANDLE process, PVOID *addr_ptr, ULONG_PTR zero_bits,
    SIZE_T commit_size, const LARGE_INTEGER *offset_ptr, SIZE_T *size_ptr,
    SECTION_INHERIT inherit, ULONG alloc_type, ULONG protect )
#else
NTSTATUS WINAPI NtMapViewOfSection( HANDLE handle, HANDLE process, PVOID *addr_ptr, ULONG_PTR zero_bits,
                                    SIZE_T commit_size, const LARGE_INTEGER *offset_ptr, SIZE_T *size_ptr,
                                    SECTION_INHERIT inherit, ULONG alloc_type, ULONG protect )
#endif
{
    unsigned int res;
    SIZE_T mask = granularity_mask;
    LARGE_INTEGER offset;
    const char *igx_nm;

    offset.QuadPart = offset_ptr ? offset_ptr->QuadPart : 0;

    TRACE("handle=%p process=%p addr=%p off=%s size=0x%lx alloc_type=0x%x access=0x%x\n",
          handle, process, *addr_ptr, wine_dbgstr_longlong(offset.QuadPart), *size_ptr, alloc_type, protect );

    igx_nm = igx_obj_trace_mode() ? igx_obj_sec_name( handle ) : NULL;
    if (igx_nm)
        fprintf( stderr, "[iGameCX OBJ] p%04x t%04x NtMapViewOfSection ENTER h=%p name=%s addr=%p size=0x%lx atype=%x prot=%x\n",
                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread,
                 handle, igx_nm, *addr_ptr, (unsigned long)*size_ptr, alloc_type, protect );

    /* Check parameters */
    if (zero_bits > 21 && zero_bits < 32)
        return STATUS_INVALID_PARAMETER_4;

    /* If both addr_ptr and zero_bits are passed, they have match */
    if (zero_bits && zero_bits < 32 && ((UINT_PTR)*addr_ptr >> (32 - zero_bits)))
        return STATUS_INVALID_PARAMETER_4;
    if (zero_bits >= 32 && ((UINT_PTR)*addr_ptr & ~zero_bits))
        return STATUS_INVALID_PARAMETER_4;

    if (!is_win64 && !is_wow64())
    {
        if (zero_bits >= 32) return STATUS_INVALID_PARAMETER_4;
        if (alloc_type & AT_ROUND_TO_PAGE)
        {
            *addr_ptr = ROUND_ADDR( *addr_ptr, page_mask );
            mask = page_mask;
        }
    }
    else if (alloc_type & AT_ROUND_TO_PAGE) return STATUS_INVALID_PARAMETER_9;

    if (alloc_type & MEM_REPLACE_PLACEHOLDER) mask = page_mask;
    if (offset.u.LowPart & mask) return STATUS_MAPPED_ALIGNMENT;
    if ((UINT_PTR)*addr_ptr & mask) return STATUS_MAPPED_ALIGNMENT;
    if ((UINT_PTR)*addr_ptr & host_page_mask)
    {
        ERR( "unaligned placeholder at %p\n", *addr_ptr );
        return STATUS_MAPPED_ALIGNMENT;
    }

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        if (is_old_wow64() && !zero_bits) zero_bits = ~0u;

        memset( &call, 0, sizeof(call) );

        call.map_view.type         = APC_MAP_VIEW;
        call.map_view.handle       = wine_server_obj_handle( handle );
        call.map_view.addr         = wine_server_client_ptr( *addr_ptr );
        call.map_view.size         = *size_ptr;
        call.map_view.offset       = offset.QuadPart;
        call.map_view.zero_bits    = zero_bits;
        call.map_view.alloc_type   = alloc_type;
        call.map_view.prot         = protect;
        res = server_queue_process_apc( process, &call, &result );
        if (res != STATUS_SUCCESS) return res;

        if (NT_SUCCESS(result.map_view.status))
        {
            *addr_ptr = wine_server_get_ptr( result.map_view.addr );
            *size_ptr = result.map_view.size;
        }
        if (igx_nm)
            fprintf( stderr, "[iGameCX OBJ] p%04x t%04x NtMapViewOfSection RET(apc) h=%p name=%s ret=%08x base=%p size=0x%lx\n",
                     (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                     (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread,
                     handle, igx_nm, (unsigned int)result.map_view.status, *addr_ptr, (unsigned long)*size_ptr );
        return result.map_view.status;
    }

    res = virtual_map_section( handle, addr_ptr, 0, get_zero_bits_limit( zero_bits ), commit_size,
                               offset_ptr, size_ptr, alloc_type, protect, 0 );
    if (igx_nm || (igx_obj_trace_mode() == 1 && res))
        fprintf( stderr, "[iGameCX OBJ] p%04x t%04x NtMapViewOfSection RET h=%p name=%s ret=%08x base=%p size=0x%lx\n",
                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread,
                 handle, igx_nm ? igx_nm : "?", res, *addr_ptr, (unsigned long)*size_ptr );
    return res;
}

/***********************************************************************
 *             NtMapViewOfSectionEx   (NTDLL.@)
 *             ZwMapViewOfSectionEx   (NTDLL.@)
 */
NTSTATUS WINAPI NtMapViewOfSectionEx( HANDLE handle, HANDLE process, PVOID *addr_ptr,
                                      const LARGE_INTEGER *offset_ptr, SIZE_T *size_ptr,
                                      ULONG alloc_type, ULONG protect,
                                      MEM_EXTENDED_PARAMETER *parameters, ULONG count )
{
    ULONG_PTR limit_low = 0, limit_high = 0, align = 0;
    ULONG attributes = 0;
    USHORT machine = 0;
    unsigned int status;
    SIZE_T mask = granularity_mask;
    LARGE_INTEGER offset;
    const char *igx_nm = igx_obj_trace_mode() ? igx_obj_sec_name( handle ) : NULL;

    if (igx_nm)
        fprintf( stderr, "[iGameCX OBJ] p%04x t%04x NtMapViewOfSectionEx ENTER h=%p name=%s addr=%p size=0x%lx atype=%x prot=%x\n",
                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread,
                 handle, igx_nm, *addr_ptr, (unsigned long)*size_ptr, alloc_type, protect );

    offset.QuadPart = offset_ptr ? offset_ptr->QuadPart : 0;

    TRACE( "handle=%p process=%p addr=%p off=%s size=0x%lx alloc_type=0x%x access=0x%x\n",
           handle, process, *addr_ptr, wine_dbgstr_longlong(offset.QuadPart), *size_ptr, alloc_type, protect );

    status = get_extended_params( parameters, count, &limit_low, &limit_high,
                                  &align, &attributes, &machine );
    if (status) return status;

    if (align) return STATUS_INVALID_PARAMETER;
    if (*addr_ptr && (limit_low || limit_high)) return STATUS_INVALID_PARAMETER;

    if (alloc_type & AT_ROUND_TO_PAGE)
    {
        if (is_win64 || is_wow64()) return STATUS_INVALID_PARAMETER;
        *addr_ptr = ROUND_ADDR( *addr_ptr, page_mask );
        mask = page_mask;
    }

    if (alloc_type & MEM_REPLACE_PLACEHOLDER) mask = page_mask;
    if (offset.u.LowPart & mask) return STATUS_MAPPED_ALIGNMENT;
    if ((UINT_PTR)*addr_ptr & mask) return STATUS_MAPPED_ALIGNMENT;
    if ((UINT_PTR)*addr_ptr & host_page_mask)
    {
        ERR( "unaligned placeholder at %p\n", *addr_ptr );
        return STATUS_MAPPED_ALIGNMENT;
    }

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        if (is_old_wow64() && !limit_high && !*addr_ptr) limit_high = ~0u;

        memset( &call, 0, sizeof(call) );

        call.map_view_ex.type         = APC_MAP_VIEW_EX;
        call.map_view_ex.handle       = wine_server_obj_handle( handle );
        call.map_view_ex.addr         = wine_server_client_ptr( *addr_ptr );
        call.map_view_ex.size         = *size_ptr;
        call.map_view_ex.offset       = offset.QuadPart;
        call.map_view_ex.limit_low    = limit_low;
        call.map_view_ex.limit_high   = limit_high;
        call.map_view_ex.alloc_type   = alloc_type;
        call.map_view_ex.prot         = protect;
        call.map_view_ex.machine      = machine;
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (NT_SUCCESS(result.map_view_ex.status))
        {
            *addr_ptr = wine_server_get_ptr( result.map_view_ex.addr );
            *size_ptr = result.map_view_ex.size;
        }
        if (igx_nm)
            fprintf( stderr, "[iGameCX OBJ] p%04x t%04x NtMapViewOfSectionEx RET(apc) h=%p name=%s ret=%08x base=%p size=0x%lx\n",
                     (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                     (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread,
                     handle, igx_nm, (unsigned int)result.map_view_ex.status, *addr_ptr, (unsigned long)*size_ptr );
        return result.map_view_ex.status;
    }

    status = virtual_map_section( handle, addr_ptr, limit_low, limit_high, 0,
                                  offset_ptr, size_ptr, alloc_type, protect, machine );
    if (igx_nm || (igx_obj_trace_mode() == 1 && status))
        fprintf( stderr, "[iGameCX OBJ] p%04x t%04x NtMapViewOfSectionEx RET h=%p name=%s ret=%08x base=%p size=0x%lx\n",
                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread,
                 handle, igx_nm ? igx_nm : "?", status, *addr_ptr, (unsigned long)*size_ptr );
    return status;
}


/***********************************************************************
 *             unmap_view_of_section
 *
 * NtUnmapViewOfSection[Ex] implementation.
 */
static NTSTATUS unmap_view_of_section( HANDLE process, PVOID addr, ULONG flags )
{
    struct file_view *view;
    unsigned int status = STATUS_NOT_MAPPED_VIEW;
    sigset_t sigset;
    UINT_PTR igx_unmap_inval_base = 0, igx_unmap_inval_size = 0;

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        memset( &call, 0, sizeof(call) );

        call.unmap_view.type = APC_UNMAP_VIEW;
        call.unmap_view.addr = wine_server_client_ptr( addr );
        call.unmap_view.flags = flags;
        status = server_queue_process_apc( process, &call, &result );
        if (status == STATUS_SUCCESS) status = result.unmap_view.status;
        return status;
    }

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (!(view = find_view( addr, 0 )) || is_view_valloc( view )) goto done;

    if (flags & MEM_PRESERVE_PLACEHOLDER && !(view->protect & VPROT_PLACEHOLDER))
    {
        status = STATUS_CONFLICTING_ADDRESSES;
        goto done;
    }
    if (view->protect & VPROT_SYSTEM)
    {
        struct builtin_module *builtin = get_builtin_module( view->base );

        if (builtin && builtin->refcount > 1)
        {
            TRACE( "not freeing in-use builtin %p\n", view->base );
            builtin->refcount--;
            server_leave_uninterrupted_section( &virtual_mutex, &sigset );
            return STATUS_SUCCESS;
        }
    }

    SERVER_START_REQ( unmap_view )
    {
        req->base = wine_server_client_ptr( view->base );
        status = wine_server_call( req );
    }
    SERVER_END_REQ;
    if (!status)
    {
        igx_unmap_inval_base = (UINT_PTR)view->base;
        igx_unmap_inval_size = view->size;
        igamecx_retire_managed_image_range( igx_unmap_inval_base, igx_unmap_inval_size );
        if (view->protect & SEC_IMAGE) release_builtin_module( view->base );
        if (flags & MEM_PRESERVE_PLACEHOLDER) free_pages_preserve_placeholder( view, view->base, view->size );
        else delete_view( view );
    }
    else FIXME( "failed to unmap %p %x\n", view->base, status );
done:
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    if (igx_unmap_inval_size)
        igamecx_invalidate_managed_code_range( igx_unmap_inval_base, igx_unmap_inval_size );
    return status;
}


/***********************************************************************
 *             NtUnmapViewOfSection   (NTDLL.@)
 *             ZwUnmapViewOfSection   (NTDLL.@)
 */
NTSTATUS WINAPI NtUnmapViewOfSection( HANDLE process, PVOID addr )
{
    return unmap_view_of_section( process, addr, 0 );
}

/***********************************************************************
 *             NtUnmapViewOfSectionEx   (NTDLL.@)
 *             ZwUnmapViewOfSectionEx   (NTDLL.@)
 */
NTSTATUS WINAPI NtUnmapViewOfSectionEx( HANDLE process, PVOID addr, ULONG flags )
{
    static const ULONG type_mask = MEM_UNMAP_WITH_TRANSIENT_BOOST | MEM_PRESERVE_PLACEHOLDER;

    if (flags & ~type_mask)
    {
        WARN( "Unsupported flags %#x.\n", flags );
        return STATUS_INVALID_PARAMETER;
    }
    if (flags & MEM_UNMAP_WITH_TRANSIENT_BOOST) FIXME( "Ignoring MEM_UNMAP_WITH_TRANSIENT_BOOST.\n" );
    return unmap_view_of_section( process, addr, flags );
}

/******************************************************************************
 *             virtual_fill_image_information
 *
 * Helper for NtQuerySection.
 */
void virtual_fill_image_information( const struct pe_image_info *pe_info, SECTION_IMAGE_INFORMATION *info )
{
    info->TransferAddress             = wine_server_get_ptr( pe_info->base + pe_info->entry_point );
    info->ZeroBits                    = pe_info->zerobits;
    info->MaximumStackSize            = pe_info->stack_size;
    info->CommittedStackSize          = pe_info->stack_commit;
    info->SubSystemType               = pe_info->subsystem;
    info->MinorSubsystemVersion       = pe_info->subsystem_minor;
    info->MajorSubsystemVersion       = pe_info->subsystem_major;
    info->MajorOperatingSystemVersion = pe_info->osversion_major;
    info->MinorOperatingSystemVersion = pe_info->osversion_minor;
    info->ImageCharacteristics        = pe_info->image_charact;
    info->DllCharacteristics          = pe_info->dll_charact;
    info->Machine                     = pe_info->machine;
    info->ImageContainsCode           = pe_info->contains_code;
    info->ImageFlags                  = pe_info->image_flags;
    info->LoaderFlags                 = pe_info->loader_flags;
    info->ImageFileSize               = pe_info->file_size;
    info->CheckSum                    = pe_info->checksum;
#ifndef _WIN64 /* don't return 64-bit values to 32-bit processes */
    if (is_machine_64bit( pe_info->machine ))
    {
        info->TransferAddress = (void *)0x81231234;  /* sic */
        info->MaximumStackSize = 0x100000;
        info->CommittedStackSize = 0x10000;
    }
#endif
}

/******************************************************************************
 *             NtQuerySection   (NTDLL.@)
 *             ZwQuerySection   (NTDLL.@)
 */
NTSTATUS WINAPI NtQuerySection( HANDLE handle, SECTION_INFORMATION_CLASS class, void *ptr,
                                SIZE_T size, SIZE_T *ret_size )
{
    unsigned int status;
    struct pe_image_info image_info;

    switch (class)
    {
    case SectionBasicInformation:
        if (size < sizeof(SECTION_BASIC_INFORMATION)) return STATUS_INFO_LENGTH_MISMATCH;
        break;
    case SectionImageInformation:
        if (size < sizeof(SECTION_IMAGE_INFORMATION)) return STATUS_INFO_LENGTH_MISMATCH;
        break;
    default:
	FIXME( "class %u not implemented\n", class );
	return STATUS_NOT_IMPLEMENTED;
    }
    if (!ptr) return STATUS_ACCESS_VIOLATION;

    SERVER_START_REQ( get_mapping_info )
    {
        req->handle = wine_server_obj_handle( handle );
        req->access = SECTION_QUERY;
        wine_server_set_reply( req, &image_info, sizeof(image_info) );
        if (!(status = wine_server_call( req )))
        {
            if (class == SectionBasicInformation)
            {
                SECTION_BASIC_INFORMATION *info = ptr;
                info->Attributes    = reply->flags;
                info->BaseAddress   = NULL;
                info->Size.QuadPart = reply->size;
                if (ret_size) *ret_size = sizeof(*info);
            }
            else if (reply->flags & SEC_IMAGE)
            {
                SECTION_IMAGE_INFORMATION *info = ptr;
                virtual_fill_image_information( &image_info, info );
                if (ret_size) *ret_size = sizeof(*info);
            }
            else status = STATUS_SECTION_NOT_IMAGE;
        }
    }
    SERVER_END_REQ;

    return status;
}


/***********************************************************************
 *             NtFlushVirtualMemory   (NTDLL.@)
 *             ZwFlushVirtualMemory   (NTDLL.@)
 */
NTSTATUS WINAPI NtFlushVirtualMemory( HANDLE process, LPCVOID *addr_ptr,
                                      SIZE_T *size_ptr, IO_STATUS_BLOCK *io )
{
    struct file_view *view;
    unsigned int status = STATUS_SUCCESS;
    sigset_t sigset;
    void *addr = ROUND_ADDR( *addr_ptr, page_mask );

    if (io)
        FIXME("Currently output io values not set.\n");

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        memset( &call, 0, sizeof(call) );

        call.virtual_flush.type = APC_VIRTUAL_FLUSH;
        call.virtual_flush.addr = wine_server_client_ptr( addr );
        call.virtual_flush.size = *size_ptr;
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (result.virtual_flush.status == STATUS_SUCCESS)
        {
            *addr_ptr = wine_server_get_ptr( result.virtual_flush.addr );
            *size_ptr = result.virtual_flush.size;
        }
        return result.virtual_flush.status;
    }

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    if (!(view = find_view( addr, *size_ptr ))) status = STATUS_INVALID_PARAMETER;
    else
    {
        if (!*size_ptr) *size_ptr = view->size;
        *addr_ptr = addr;
#ifdef MS_ASYNC
        if (msync( ROUND_ADDR( addr, host_page_mask ), ROUND_SIZE( addr, *size_ptr, host_page_mask ), MS_ASYNC ))
            status = STATUS_NOT_MAPPED_DATA;
#endif
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return status;
}


/***********************************************************************
 *             NtGetWriteWatch   (NTDLL.@)
 *             ZwGetWriteWatch   (NTDLL.@)
 */
NTSTATUS WINAPI NtGetWriteWatch( HANDLE process, ULONG flags, PVOID base, SIZE_T size, PVOID *addresses,
                                 ULONG_PTR *count, ULONG *granularity )
{
    NTSTATUS status = STATUS_SUCCESS;
    sigset_t sigset;

    size = ROUND_SIZE( base, size, page_mask );
    base = ROUND_ADDR( base, page_mask );

    if (!count || !granularity) return STATUS_ACCESS_VIOLATION;
    if (!*count || !size) return STATUS_INVALID_PARAMETER;
    if (flags & ~WRITE_WATCH_FLAG_RESET) return STATUS_INVALID_PARAMETER;

    if (!addresses) return STATUS_ACCESS_VIOLATION;

    TRACE( "%p %x %p-%p %p %lu\n", process, flags, base, (char *)base + size,
           addresses, *count );

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );

    if (is_write_watch_range( base, size ))
    {
        ULONG_PTR pos = 0;
        char *addr = base;
        char *end = addr + size;

        if (use_kernel_writewatch)
            kernel_get_write_watches( base, size, addresses, count, flags & WRITE_WATCH_FLAG_RESET );
        else
        {
            while (pos < *count && addr < end)
            {
                BYTE vprot = get_page_vprot( addr );
                if (vprot && !(vprot & VPROT_WRITEWATCH)) addresses[pos++] = addr;
                addr += page_size;
            }
            size = addr - (char *)base;
            *count = pos;
        }
        if (flags & WRITE_WATCH_FLAG_RESET && (enable_write_exceptions || !use_kernel_writewatch))
        {
            if (use_kernel_writewatch)
                set_page_vprot_exec_write_protect( base, size );
            else
                set_page_vprot_bits( base, size, VPROT_WRITEWATCH, 0 );
            mprotect_range( base, size, 0, 0 );
        }
        *granularity = page_size;
    }
    else status = STATUS_INVALID_PARAMETER;

    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return status;
}


/***********************************************************************
 *             NtResetWriteWatch   (NTDLL.@)
 *             ZwResetWriteWatch   (NTDLL.@)
 */
NTSTATUS WINAPI NtResetWriteWatch( HANDLE process, PVOID base, SIZE_T size )
{
    NTSTATUS status = STATUS_SUCCESS;
    sigset_t sigset;

    size = ROUND_SIZE( base, size, page_mask );
    base = ROUND_ADDR( base, page_mask );

    TRACE( "%p %p-%p\n", process, base, (char *)base + size );

    if (!size) return STATUS_INVALID_PARAMETER;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );

    if (is_write_watch_range( base, size ))
        reset_write_watches( base, size );
    else
        status = STATUS_INVALID_PARAMETER;

    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return status;
}


static int igamecx_process_handle_is_self( HANDLE process )
{
#if defined(__APPLE__) && TARGET_OS_IPHONE
    static int enabled = -1;
    if (enabled < 0)
    {
        const char *e = getenv( "IGAMECX_RPM_SELF_INPROC" );
        enabled = (e && !strcmp( e, "0" )) ? 0 : 1;
    }
    if (enabled)
    {
        static __thread HANDLE cache_h;
        static __thread int    cache_v;
        PROCESS_BASIC_INFORMATION pbi;

        if (process == cache_h) return cache_v;
        cache_v = (!NtQueryInformationProcess( process, ProcessBasicInformation, &pbi, sizeof(pbi), NULL )
                   && pbi.UniqueProcessId == NtCurrentTeb()->ClientId.UniqueProcess);
        cache_h = process;
        return cache_v;
    }
#endif
    (void)process;
    return 0;
}


/***********************************************************************
 *             NtReadVirtualMemory   (NTDLL.@)
 *             ZwReadVirtualMemory   (NTDLL.@)
 */
NTSTATUS WINAPI NtReadVirtualMemory( HANDLE process, const void *addr, void *buffer,
                                     SIZE_T size, SIZE_T *bytes_read )
{
    unsigned int status;

    if (!virtual_check_buffer_for_write( buffer, size ))
    {
        status = STATUS_ACCESS_VIOLATION;
        size = 0;
    }
    else if (process == GetCurrentProcess())
    {
        __TRY
        {
            memmove( buffer, addr, size );
            status = STATUS_SUCCESS;
        }
        __EXCEPT
        {
            status = STATUS_PARTIAL_COPY;
            size = 0;
        }
        __ENDTRY
    }
    else if (igamecx_process_handle_is_self( process ))
    {
        __TRY
        {
            memmove( buffer, addr, size );
            status = STATUS_SUCCESS;
        }
        __EXCEPT
        {
            status = STATUS_PARTIAL_COPY;
            size = 0;
        }
        __ENDTRY
    }
    else
    {
        static int igx_rpm_trace = -1;
        if (igx_rpm_trace < 0) igx_rpm_trace = getenv( "IGAMECX_RPM_TRACE" ) ? 1 : 0;
        if (igx_rpm_trace)
        {
            static __thread const void *igx_ring_a[3];
            static __thread SIZE_T      igx_ring_s[3];
            static __thread unsigned    igx_ring_i;
            static __thread unsigned    igx_reps;
            static __thread unsigned long igx_total;
            unsigned slot = igx_ring_i % 3;
            int same = (igx_ring_a[slot] == addr && igx_ring_s[slot] == size);
            igx_ring_a[slot] = addr; igx_ring_s[slot] = size; igx_ring_i++;
            igx_total++;
            unsigned tid = (unsigned)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread;
            if (igx_total <= 400 || (igx_total & (igx_total - 1)) == 0)
                fprintf( stderr, "[iGameCX RPM] t%04x h=%p addr=%p size=%zx n=%lu\n",
                         tid, process, addr, (size_t)size, igx_total );
            if (same)
            {
                if (++igx_reps == 64)
                    fprintf( stderr, "[iGameCX RPM-STALL] t%04x non-forward-progress "
                             "addr[0]=%p addr[1]=%p addr[2]=%p size=%zx reps>=64\n",
                             tid, igx_ring_a[0], igx_ring_a[1], igx_ring_a[2], (size_t)size );
            }
            else igx_reps = 0;
        }
        SERVER_START_REQ( read_process_memory )
        {
            req->handle = wine_server_obj_handle( process );
            req->addr   = wine_server_client_ptr( addr );
            wine_server_set_reply( req, buffer, size );
            if ((status = wine_server_call( req ))) size = 0;
        }
        SERVER_END_REQ;
        if (igx_rpm_trace && !status && size >= 8)
        {
            static __thread unsigned igx_dumped;
            static __thread unsigned long igx_seen;
            igx_seen++;
            if (igx_dumped < 30 || igx_seen > 55)
            {
                const unsigned long long *w = buffer;
                unsigned nwords = size / 8; if (nwords > 6) nwords = 6;
                igx_dumped++;
                fprintf( stderr, "[iGameCX RPM-BYTES] n=%lu addr=%p sz=%zx w=[", igx_seen, addr, (size_t)size );
                for (unsigned k = 0; k < nwords; k++)
                    fprintf( stderr, "%llx%s", w[k], k + 1 < nwords ? " " : "" );
                fprintf( stderr, "]\n" );
            }
        }
    }
    if (bytes_read) *bytes_read = size;
    return status;
}


static BOOL write_own_memory( void *addr, const void *buffer, SIZE_T size )
{
    char *page = ROUND_ADDR( addr, page_mask ), *end = (char *)addr + size;
    sigset_t sigset;
    BOOL ret = end > (char *)addr;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    for (; ret && page < end; page += page_size)
        ret = (get_unix_prot( get_page_vprot( page ) & ~VPROT_WRITEWATCH ) & PROT_WRITE) != 0;
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    if (!ret) return FALSE;

    __TRY
    {
        memcpy( addr, buffer, size );
    }
    __EXCEPT
    {
        ret = FALSE;
    }
    __ENDTRY
    return ret;
}

void igamecx_smc_open_range( void *base, SIZE_T size )
{
    char *addr = ROUND_ADDR( base, host_page_mask ), *end = (char *)base + size;

    if (!g_igx_fex_smc_write_fault_fn) return;
    for (; addr < end; addr += host_page_size) g_igx_fex_smc_write_fault_fn( (UINT_PTR)addr );
}

static BOOL is_own_process( HANDLE process )
{
    PROCESS_BASIC_INFORMATION info;

    if (process == NtCurrentProcess()) return TRUE;
    return !NtQueryInformationProcess( process, ProcessBasicInformation, &info, sizeof(info), NULL ) &&
           info.UniqueProcessId == HandleToULong( NtCurrentTeb()->ClientId.UniqueProcess );
}

static unsigned int server_write_memory( HANDLE process, void *addr, const void *buffer, SIZE_T size, SIZE_T *written )
{
    unsigned int status;

    SERVER_START_REQ( write_process_memory )
    {
        req->handle     = wine_server_obj_handle( process );
        req->addr       = wine_server_client_ptr( addr );
        wine_server_add_data( req, buffer, size );
        status = wine_server_call( req );
        *written = reply->written;
    }
    SERVER_END_REQ;
    return status;
}


/***********************************************************************
 *             NtWriteVirtualMemory   (NTDLL.@)
 *             ZwWriteVirtualMemory   (NTDLL.@)
 */
NTSTATUS WINAPI NtWriteVirtualMemory( HANDLE process, void *addr, const void *buffer,
                                      SIZE_T size, SIZE_T *bytes_written )
{
    unsigned int status;

    if (virtual_check_buffer_for_read( buffer, size ))
    {
        SIZE_T written = 0;

        status = server_write_memory( process, addr, buffer, size, &written );
        if (status && status != STATUS_INVALID_HANDLE && size && !written)
        {
            if (is_own_process( process ))
            {
                if (write_own_memory( addr, buffer, size ))
                {
                    written = size;
                    status = STATUS_SUCCESS;
                }
            }
            else
            {
                MEMORY_BASIC_INFORMATION info;
                int tries;

                for (tries = 0; status && tries < 8; tries++)
                {
                    void *base = addr;
                    SIZE_T len = size;
                    ULONG old;

                    if (NtQueryVirtualMemory( process, addr, MemoryBasicInformation, &info, sizeof(info), NULL )) break;
                    if (info.State != MEM_COMMIT || (char *)addr + size > (char *)info.BaseAddress + info.RegionSize) break;
                    if (!(info.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) ||
                        (info.Protect & PAGE_GUARD)) break;
                    if (NtProtectVirtualMemory( process, &base, &len, info.Protect, &old )) break;
                    status = server_write_memory( process, addr, buffer, size, &written );
                }
            }
        }
        size = written;
    }
    else
    {
        status = STATUS_PARTIAL_COPY;
        size = 0;
    }
    if (bytes_written) *bytes_written = size;
    return status;
}


/***********************************************************************
 *             NtAreMappedFilesTheSame   (NTDLL.@)
 *             ZwAreMappedFilesTheSame   (NTDLL.@)
 */
NTSTATUS WINAPI NtAreMappedFilesTheSame(PVOID addr1, PVOID addr2)
{
    struct file_view *view1, *view2;
    unsigned int status;
    sigset_t sigset;

    TRACE("%p %p\n", addr1, addr2);

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );

    view1 = find_view( addr1, 0 );
    view2 = find_view( addr2, 0 );

    if (!view1 || !view2)
        status = STATUS_INVALID_ADDRESS;
    else if (is_view_valloc( view1 ) || is_view_valloc( view2 ))
        status = STATUS_CONFLICTING_ADDRESSES;
    else if (view1 == view2)
        status = STATUS_SUCCESS;
    else if ((view1->protect & VPROT_SYSTEM) || (view2->protect & VPROT_SYSTEM))
        status = STATUS_NOT_SAME_DEVICE;
    else
    {
        SERVER_START_REQ( is_same_mapping )
        {
            req->base1 = wine_server_client_ptr( view1->base );
            req->base2 = wine_server_client_ptr( view2->base );
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
    }

    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return status;
}


static NTSTATUS prefetch_memory( HANDLE process, ULONG_PTR count,
                                 PMEMORY_RANGE_ENTRY addresses, ULONG flags )
{
    ULONG_PTR i;
    PVOID base;
    SIZE_T size;
    static unsigned int once;

    if (!once++)
    {
        FIXME( "(process=%p,flags=%u) NtSetInformationVirtualMemory(VmPrefetchInformation) partial stub\n",
                process, flags );
    }

    for (i = 0; i < count; i++)
    {
        if (!addresses[i].NumberOfBytes) return STATUS_INVALID_PARAMETER_4;
    }

    if (process != NtCurrentProcess()) return STATUS_SUCCESS;

    for (i = 0; i < count; i++)
    {
        base = ROUND_ADDR( addresses[i].VirtualAddress, host_page_mask );
        size = ROUND_SIZE( addresses[i].VirtualAddress, addresses[i].NumberOfBytes, host_page_mask );
        madvise( base, size, MADV_WILLNEED );
    }

    return STATUS_SUCCESS;
}

static NTSTATUS set_dirty_state_information( ULONG_PTR count, MEMORY_RANGE_ENTRY *addresses )
{
    ULONG_PTR i;
    sigset_t sigset;
    NTSTATUS ret = STATUS_SUCCESS;

    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    for (i = 0; i < count; i++)
    {
        void *base = ROUND_ADDR( addresses[i].VirtualAddress, page_mask );
        SIZE_T size = ROUND_SIZE( addresses[i].VirtualAddress, addresses[i].NumberOfBytes, page_mask );
        struct file_view *view = find_view( base, size );

        if (!view)
        {
            ret = STATUS_MEMORY_NOT_ALLOCATED;
            break;
        }
        if (use_kernel_writewatch) reset_write_watches( base, size );
        else if (set_page_vprot_exec_write_protect( base, size ))
            mprotect_range( base, size, 0, 0 );
    }
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    return ret;
}

/***********************************************************************
 *           NtSetInformationVirtualMemory   (NTDLL.@)
 *           ZwSetInformationVirtualMemory   (NTDLL.@)
 */
NTSTATUS WINAPI NtSetInformationVirtualMemory( HANDLE process,
                                               VIRTUAL_MEMORY_INFORMATION_CLASS info_class,
                                               ULONG_PTR count, PMEMORY_RANGE_ENTRY addresses,
                                               PVOID ptr, ULONG size )
{
    TRACE("(%p, info_class=%d, %lu, %p, %p, %u)\n",
          process, info_class, count, addresses, ptr, size);

    switch (info_class)
    {
    case VmPrefetchInformation:
        if (!ptr) return STATUS_INVALID_PARAMETER_5;
        if (size != sizeof(ULONG)) return STATUS_INVALID_PARAMETER_6;
        if (!count) return STATUS_INVALID_PARAMETER_3;
        return prefetch_memory( process, count, addresses, *(ULONG *)ptr );

    case VmPageDirtyStateInformation:
        if (process != GetCurrentProcess()) return STATUS_NOT_SUPPORTED;
        if (!enable_write_exceptions) return STATUS_NOT_SUPPORTED;
        if (!ptr) return STATUS_INVALID_PARAMETER_5;
        if (size != sizeof(ULONG)) return STATUS_INVALID_PARAMETER_6;
        if (*(ULONG *)ptr) return STATUS_INVALID_PARAMETER_5;
        if (!count) return STATUS_INVALID_PARAMETER_3;
        return set_dirty_state_information( count, addresses );

    default:
        FIXME("(%p,info_class=%d,%lu,%p,%p,%u) Unknown information class\n",
              process, info_class, count, addresses, ptr, size);
        return STATUS_INVALID_PARAMETER_2;
    }
}


/**********************************************************************
 *           NtFlushInstructionCache  (NTDLL.@)
 */
NTSTATUS WINAPI NtFlushInstructionCache( HANDLE handle, const void *addr, SIZE_T size )
{
#if defined(__APPLE__) && defined(__aarch64__)
    if (handle == GetCurrentProcess() && addr && size)
        igamecx_invalidate_managed_code_range( (UINT_PTR)addr, size );
#endif
#if defined(__x86_64__) || defined(__i386__)
    /* no-op */
#elif defined(HAVE___CLEAR_CACHE)
    if (handle == GetCurrentProcess())
    {
        __clear_cache( (char *)addr, (char *)addr + size );
    }
    else
    {
        static int once;
        if (!once++) FIXME( "%p %p %ld other process not supported\n", handle, addr, size );
    }
#else
    static int once;
    if (!once++) FIXME( "%p %p %ld\n", handle, addr, size );
#endif
    return STATUS_SUCCESS;
}


#ifdef __APPLE__

/**********************************************************************
 *           NtFlushProcessWriteBuffers  (NTDLL.@)
 */
NTSTATUS WINAPI NtFlushProcessWriteBuffers(void)
{
    /* Taken from https://github.com/dotnet/runtime/blob/7be37908e5a1cbb83b1062768c1649827eeaceaa/src/coreclr/pal/src/thread/process.cpp#L2799 */
    mach_msg_type_number_t count, i;
    thread_act_array_t threads;

    /* Get references to all threads of this process */
    if (task_threads( mach_task_self(), &threads, &count )) return STATUS_SUCCESS;

    for (i = 0; i < count; i++)
    {
        uintptr_t reg_values[128];
        size_t reg_count = ARRAY_SIZE( reg_values );
        uintptr_t sp;

        /* Request the thread's register pointer values to force the thread to go through a memory barrier */
        thread_get_register_pointer_values( threads[i], &sp, &reg_count, reg_values );
        mach_port_deallocate( mach_task_self(), threads[i] );
    }
    vm_deallocate( mach_task_self(), (vm_address_t)threads, count * sizeof(threads[0]) );
    return STATUS_SUCCESS;
}

#elif defined(__linux__) && defined(__NR_membarrier)

#define MEMBARRIER_CMD_PRIVATE_EXPEDITED            0x08
#define MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED   0x10

static pthread_once_t membarrier_init_once = PTHREAD_ONCE_INIT;

static int membarrier( int cmd, unsigned int flags, int cpu_id )
{
    return syscall( __NR_membarrier, cmd, flags, cpu_id );
}

static void membarrier_init(void)
{
    if (membarrier( MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED, 0, 0 ))
        FIXME( "membarrier not supported for NtFlushProcessWriteBuffers\n" );
}

/**********************************************************************
 *           NtFlushProcessWriteBuffers  (NTDLL.@)
 */
NTSTATUS WINAPI NtFlushProcessWriteBuffers(void)
{
    pthread_once( &membarrier_init_once, membarrier_init );
    membarrier( MEMBARRIER_CMD_PRIVATE_EXPEDITED, 0, 0 );
    return STATUS_SUCCESS;
}

#else /* __linux__ */

/**********************************************************************
 *           NtFlushProcessWriteBuffers  (NTDLL.@)
 */
NTSTATUS WINAPI NtFlushProcessWriteBuffers(void)
{
    static int once = 0;
    if (!once++) FIXME( "stub\n" );
    return STATUS_SUCCESS;
}

#endif

/**********************************************************************
 *           NtCreatePagingFile  (NTDLL.@)
 */
NTSTATUS WINAPI NtCreatePagingFile( UNICODE_STRING *name, LARGE_INTEGER *min_size,
                                    LARGE_INTEGER *max_size, LARGE_INTEGER *actual_size )
{
    FIXME( "(%s %p %p %p) stub\n", debugstr_us(name), min_size, max_size, actual_size );
    return STATUS_SUCCESS;
}

#ifndef _WIN64

/***********************************************************************
 *             NtWow64AllocateVirtualMemory64   (NTDLL.@)
 *             ZwWow64AllocateVirtualMemory64   (NTDLL.@)
 */
NTSTATUS WINAPI NtWow64AllocateVirtualMemory64( HANDLE process, ULONG64 *ret, ULONG64 zero_bits,
                                                ULONG64 *size_ptr, ULONG type, ULONG protect )
{
    void *base;
    SIZE_T size;
    unsigned int status;

    TRACE("%p %s %s %x %08x\n", process,
          wine_dbgstr_longlong(*ret), wine_dbgstr_longlong(*size_ptr), type, protect );

    if (!*size_ptr) return STATUS_INVALID_PARAMETER_4;
    if (zero_bits > 21 && zero_bits < 32) return STATUS_INVALID_PARAMETER_3;

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        memset( &call, 0, sizeof(call) );

        call.virtual_alloc.type         = APC_VIRTUAL_ALLOC;
        call.virtual_alloc.addr         = *ret;
        call.virtual_alloc.size         = *size_ptr;
        call.virtual_alloc.zero_bits    = zero_bits;
        call.virtual_alloc.op_type      = type;
        call.virtual_alloc.prot         = protect;
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (result.virtual_alloc.status == STATUS_SUCCESS)
        {
            *ret      = result.virtual_alloc.addr;
            *size_ptr = result.virtual_alloc.size;
        }
        return result.virtual_alloc.status;
    }

    base = (void *)(ULONG_PTR)*ret;
    size = *size_ptr;
    if ((ULONG_PTR)base != *ret) return STATUS_CONFLICTING_ADDRESSES;
    if (size != *size_ptr) return STATUS_WORKING_SET_LIMIT_RANGE;

    status = NtAllocateVirtualMemory( process, &base, zero_bits, &size, type, protect );
    if (!status)
    {
        *ret = (ULONG_PTR)base;
        *size_ptr = size;
    }
    return status;
}


/***********************************************************************
 *             NtWow64ReadVirtualMemory64   (NTDLL.@)
 *             ZwWow64ReadVirtualMemory64   (NTDLL.@)
 */
NTSTATUS WINAPI NtWow64ReadVirtualMemory64( HANDLE process, ULONG64 addr, void *buffer,
                                            ULONG64 size, ULONG64 *bytes_read )
{
    unsigned int status;

    if (size > MAXLONG) size = MAXLONG;

    if (virtual_check_buffer_for_write( buffer, size ))
    {
        SERVER_START_REQ( read_process_memory )
        {
            req->handle = wine_server_obj_handle( process );
            req->addr   = addr;
            wine_server_set_reply( req, buffer, size );
            if ((status = wine_server_call( req ))) size = 0;
        }
        SERVER_END_REQ;
    }
    else
    {
        status = STATUS_ACCESS_VIOLATION;
        size = 0;
    }
    if (bytes_read) *bytes_read = size;
    return status;
}


/***********************************************************************
 *             NtWow64WriteVirtualMemory64   (NTDLL.@)
 *             ZwWow64WriteVirtualMemory64   (NTDLL.@)
 */
NTSTATUS WINAPI NtWow64WriteVirtualMemory64( HANDLE process, ULONG64 addr, const void *buffer,
                                             ULONG64 size, ULONG64 *bytes_written )
{
    unsigned int status;

    if (size > MAXLONG) size = MAXLONG;

    if (virtual_check_buffer_for_read( buffer, size ))
    {
        SERVER_START_REQ( write_process_memory )
        {
            req->handle     = wine_server_obj_handle( process );
            req->addr       = addr;
            wine_server_add_data( req, buffer, size );
            if ((status = wine_server_call( req ))) size = 0;
        }
        SERVER_END_REQ;
    }
    else
    {
        status = STATUS_PARTIAL_COPY;
        size = 0;
    }
    if (bytes_written) *bytes_written = size;
    return status;
}


/***********************************************************************
 *             NtWow64GetNativeSystemInformation   (NTDLL.@)
 *             ZwWow64GetNativeSystemInformation   (NTDLL.@)
 */
NTSTATUS WINAPI NtWow64GetNativeSystemInformation( SYSTEM_INFORMATION_CLASS class, void *info,
                                                   ULONG len, ULONG *retlen )
{
    NTSTATUS status;

    switch (class)
    {
    case SystemCpuInformation:
        status = NtQuerySystemInformation( class, info, len, retlen );
        if (!status && is_old_wow64())
        {
            SYSTEM_CPU_INFORMATION *cpu = info;

            if (cpu->ProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL)
                cpu->ProcessorArchitecture = PROCESSOR_ARCHITECTURE_AMD64;
        }
        return status;
    case SystemBasicInformation:
    case SystemEmulationBasicInformation:
    case SystemEmulationProcessorInformation:
        return NtQuerySystemInformation( class, info, len, retlen );
    case SystemNativeBasicInformation:
        return NtQuerySystemInformation( SystemBasicInformation, info, len, retlen );
    default:
        if (is_old_wow64()) return STATUS_INVALID_INFO_CLASS;
        return NtQuerySystemInformation( class, info, len, retlen );
    }
}

/***********************************************************************
 *             NtWow64IsProcessorFeaturePresent   (NTDLL.@)
 *             ZwWow64IsProcessorFeaturePresent   (NTDLL.@)
 */
NTSTATUS WINAPI NtWow64IsProcessorFeaturePresent( UINT feature )
{
    return feature < PROCESSOR_FEATURE_MAX && user_shared_data->ProcessorFeatures[feature];
}

#endif  /* _WIN64 */
