#if 0
#pragma makedep unix
#endif

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <sys/mman.h>
#include <mach/mach.h>
#include <TargetConditionals.h>
#if !TARGET_OS_IPHONE
# include <mach/mach_vm.h>
# define IGX_HAVE_MACH_VM 1
#endif
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <stdint.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wine/debug.h"
#include "wine/unixlib.h"
#include "unixlib.h"

WINE_DEFAULT_DEBUG_CHANNEL(wow);

typedef struct igamecx_fex_ctx igamecx_fex_ctx_t;
typedef struct igamecx_fex_thread igamecx_fex_thread_t;

typedef struct
{
    UINT32 version;
    UINT32 is_64bit;
    UINT64 shadow_base;
    int    enable_lse_atomics;
} igx_init_cfg;

typedef struct
{
    UINT32 eax, ecx, edx, ebx, esp, ebp, esi, edi;
    UINT32 eip, eflags;
    UINT32 cs, ss, ds, es, fs, gs;
    UINT64 mm[16];
    UINT64 xmm[16];
    UINT16 fcw, fsw;
} igx_state32;

static int  (*p_fex_init)( const igx_init_cfg *, igamecx_fex_ctx_t ** );
static int  (*p_fex_create_thread)( igamecx_fex_ctx_t *, UINT64, UINT64, igamecx_fex_thread_t ** );
static int  (*p_fex_run)( igamecx_fex_thread_t * );
static void (*p_fex_destroy_thread)( igamecx_fex_thread_t * );
static void (*p_fex_register_exec_range)( igamecx_fex_ctx_t *, UINT64, UINT64, int );
static void (*p_fex_invalidate)( igamecx_fex_ctx_t *, UINT64, UINT64 );
static void (*p_fex_set_segment_base)( igamecx_fex_thread_t *, int, UINT64 );
static int  (*p_fex_get_state32)( igamecx_fex_thread_t *, igx_state32 * );
static int  (*p_fex_set_state32)( igamecx_fex_thread_t *, const igx_state32 * );
static void (*p_fex_set_rip)( igamecx_fex_thread_t *, UINT64 );
static void (*p_fex_dump_state)( const char * );
static void (*p_fex_set_guest_base)( UINT64 );

typedef struct
{
    UINT32 valid;
    UINT32 code;
    UINT32 nparams;
    UINT32 access;
    UINT32 address;
    UINT32 eip;
} igx_fault32;

static int (*p_fex_take_fault32)( igamecx_fex_thread_t *, igx_fault32 * );

extern void igamecx_wow64_set_fex_thread( void *th );
extern const volatile UINT *igamecx_syscall_frame_restore_flags(void);

static igamecx_fex_ctx_t *fex_ctx;
static UINT64 guest_base;
static BOOL dbg_watchdog, dbg_boptest, dbg_imgtest, dbg_run_trace, dbg_loader_coord;
static BOOL dbg_callback_boundary;
static void (*p_callback_run_boundary)( unsigned int, unsigned long long [3] );
static NTSTATUS (*p_exception_copy_v2)( struct igx_exception_copy_call * );
static unsigned int callback_boundary_seen, callback_boundary_emitted;
static ULONG  bop_syscall, bop_unixcall;

static __thread igamecx_fex_thread_t *cur_thread;
static igamecx_fex_thread_t *g_watch_thread;

#define LOADSYM(v,n) do { \
        *(void **)&(v) = dlsym( RTLD_DEFAULT, (n) ); \
        if (!(v)) { ERR( "iGameCX: FEX-bridge symbol %s not found\n", (n) ); return STATUS_DLL_NOT_FOUND; } \
    } while (0)

static inline void *g2h( ULONG addr )
{
    return addr ? (void *)(ULONG_PTR)(guest_base + addr) : NULL;
}

#ifdef IGX_HAVE_MACH_VM
static void loader_coord_region( const char *label, ULONG guest )
{
    mach_vm_address_t query = guest_base + guest;
    mach_vm_address_t base = query;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    kern_return_t kr = mach_vm_region( mach_task_self(), &base, &size,
                                      VM_REGION_BASIC_INFO_64,
                                      (vm_region_info_t)&info, &count, &object );

    if (kr != KERN_SUCCESS || query < base || query - base >= size)
        fprintf( stderr, "[IGX-COORD] point=%s guest=%#lx host=%#llx region=unknown kr=%d\n",
                 label, (unsigned long)guest, (unsigned long long)query, (int)kr );
    else
        fprintf( stderr, "[IGX-COORD] point=%s guest=%#lx host=%#llx host_region=%#llx+%#llx "
                 "host_prot=%d host_max=%d host_shared=%d\n", label, (unsigned long)guest,
                 (unsigned long long)query, (unsigned long long)base,
                 (unsigned long long)size, (int)info.protection,
                 (int)info.max_protection, (int)info.shared );
}

static void loader_coord_first_fault( const igx_state32 *st )
{
    static int emitted;
    unsigned char bytes[15];
    mach_vm_size_t copied = 0;
    kern_return_t kr;
    unsigned int i;

    if (!dbg_loader_coord || emitted++) return;
    fprintf( stderr, "[IGX-COORD] first-fault guest_base=%#llx eip=%#lx bop_sc=%#lx "
             "bop_uc=%#lx ebx=%#lx esi=%#lx\n", (unsigned long long)guest_base,
             (unsigned long)st->eip, (unsigned long)bop_syscall,
             (unsigned long)bop_unixcall, (unsigned long)st->ebx,
             (unsigned long)st->esi );
    loader_coord_region( "eip", st->eip );
    loader_coord_region( "bop_sc", bop_syscall );
    if ((bop_unixcall & ~0xfffu) != (bop_syscall & ~0xfffu))
        loader_coord_region( "bop_uc", bop_unixcall );
    else
        fprintf( stderr, "[IGX-COORD] point=bop_uc guest=%#lx same_region=bop_sc\n",
                 (unsigned long)bop_unixcall );
    loader_coord_region( "ebx", st->ebx );
    if ((st->esi & ~0xfffu) != (st->ebx & ~0xfffu)) loader_coord_region( "esi", st->esi );
    else fprintf( stderr, "[IGX-COORD] point=esi guest=%#lx same_page=ebx\n",
                  (unsigned long)st->esi );

    kr = mach_vm_read_overwrite( mach_task_self(), guest_base + st->eip, sizeof(bytes),
                                 (mach_vm_address_t)bytes, &copied );
    fprintf( stderr, "[IGX-COORD] eip-bytes kr=%d copied=%llu hex=",
             (int)kr, (unsigned long long)copied );
    if (kr == KERN_SUCCESS)
        for (i = 0; i < copied && i < sizeof(bytes); i++) fprintf( stderr, "%02x", bytes[i] );
    else copied = 0;
    fprintf( stderr, "\n" );
}
#else
static void loader_coord_first_fault( const igx_state32 *st )
{
    static int emitted;
    if (dbg_loader_coord && !emitted++)
        fprintf( stderr, "[IGX-COORD] unavailable guest_eip=%#lx (Mach VM API unavailable)\n",
                 (unsigned long)st->eip );
}
#endif

static void (*p_fex_set_stop32)( UINT32, UINT32 );
static int (*p_fex_get_stop32)( igamecx_fex_thread_t *, UINT32 * );
static int (*p_fex_resume32)( igamecx_fex_thread_t *, const UINT32 * );
static BOOL direct_unix_calls;
static int (*p_fex_get_ymm_high)( igamecx_fex_thread_t *, UINT64 * );
static int (*p_fex_set_ymm_high)( igamecx_fex_thread_t *, const UINT64 * );

static NTSTATUS wow64cpu_process_init( void *args )
{
    struct igx_wow64_process_init *p = args;
    const char *env;
    igx_init_cfg cfg;
    int rc;

    LOADSYM( p_fex_init,               "igamecx_fex_init" );
    LOADSYM( p_fex_create_thread,      "igamecx_fex_create_thread" );
    LOADSYM( p_fex_run,                "igamecx_fex_run" );
    LOADSYM( p_fex_destroy_thread,     "igamecx_fex_destroy_thread" );
    LOADSYM( p_fex_register_exec_range,"igamecx_fex_register_executable_range" );
    LOADSYM( p_fex_invalidate,         "igamecx_fex_invalidate_code_range" );
    LOADSYM( p_fex_set_segment_base,   "igamecx_fex_set_segment_base" );
    LOADSYM( p_fex_get_state32,        "igamecx_fex_get_state32" );
    LOADSYM( p_fex_set_state32,        "igamecx_fex_set_state32" );
    *(void **)&p_fex_get_ymm_high = dlsym( RTLD_DEFAULT, "igamecx_fex_get_ymm_high" );
    *(void **)&p_fex_set_ymm_high = dlsym( RTLD_DEFAULT, "igamecx_fex_set_ymm_high" );
    *(void **)&p_fex_set_stop32 = dlsym( RTLD_DEFAULT, "igamecx_fex_set_stop32" );
    *(void **)&p_fex_get_stop32 = dlsym( RTLD_DEFAULT, "igamecx_fex_get_stop32" );
    *(void **)&p_fex_resume32   = dlsym( RTLD_DEFAULT, "igamecx_fex_resume32" );
    LOADSYM( p_fex_set_rip,            "igamecx_fex_set_rip" );
    p_fex_dump_state = dlsym( RTLD_DEFAULT, "igamecx_fex_dump_current_guest_state" );
    LOADSYM( p_fex_set_guest_base,     "igamecx_fex_set_guest_base" );
    LOADSYM( p_fex_take_fault32,       "igamecx_fex_take_fault32" );

    dbg_watchdog  = getenv( "IGAMECX_WOW64_WATCHDOG" ) != NULL;
    dbg_boptest   = getenv( "IGAMECX_WOW64_BOPTEST" ) != NULL;
    dbg_imgtest   = getenv( "IGAMECX_WOW64_IMGTEST" ) != NULL;
    dbg_run_trace = getenv( "IGAMECX_WOW64_RUN_TRACE" ) != NULL;
    env = getenv( "IGAMECX_CALLBACK_BOUNDARY_TRACE" );
    dbg_callback_boundary = env && env[0] == '1' && !env[1];
    if (dbg_callback_boundary)
    {
        *(void **)&p_callback_run_boundary = dlsym( RTLD_DEFAULT, "igamecx_callback_run_boundary" );
        *(void **)&p_exception_copy_v2 = dlsym( RTLD_DEFAULT, "igamecx_exception_copy_v2" );
    }
    env = getenv( "IGAMECX_WOW64_DIRECT_UNIX" );
    direct_unix_calls = !(env && env[0] == '0');
    env = getenv( "IGAMECX_LOADER_DEP_DIAG" );
    dbg_loader_coord = env && env[0] == '1' && !env[1];

    env = getenv( "IGAMECX_GUEST_BASE" );
    if (!env || !*env)
    {
        ERR( "iGameCX: IGAMECX_GUEST_BASE is unset; a 32-bit guest cannot be run "
             "(the low 4GB is __PAGEZERO and can never be mapped)\n" );
        return STATUS_NOT_SUPPORTED;
    }
    guest_base = strtoull( env, NULL, 16 );
    if (guest_base & 0xffffffffull)
    {
        ERR( "iGameCX: IGAMECX_GUEST_BASE %#llx is not 4GB-aligned\n",
             (unsigned long long)guest_base );
        return STATUS_INVALID_PARAMETER;
    }

    p_fex_set_guest_base( guest_base );

    memset( &cfg, 0, sizeof(cfg) );
    cfg.version = 1;
    cfg.is_64bit = 0;
    cfg.shadow_base = guest_base;
    cfg.enable_lse_atomics = 1;
    if ((rc = p_fex_init( &cfg, &fex_ctx )))
    {
        ERR( "iGameCX: igamecx_fex_init(i386) failed rc=%d\n", rc );
        return STATUS_UNSUCCESSFUL;
    }

    bop_syscall  = p->bop_syscall;
    bop_unixcall = p->bop_unixcall;
    if (p_fex_set_stop32) p_fex_set_stop32( bop_syscall, bop_unixcall );
    p_fex_register_exec_range( fex_ctx, guest_base + 0x10000, 0x100000000ull - 0x10000, 0 );

    p->guest_base = guest_base;
    TRACE( "iGameCX: i386 FEX context up, guest_base=%#llx BOP syscall=%#lx unixcall=%#lx\n",
           (unsigned long long)guest_base, (unsigned long)bop_syscall, (unsigned long)bop_unixcall );
    return STATUS_SUCCESS;
}

static NTSTATUS wow64cpu_thread_init( void *args )
{
    struct igx_wow64_thread_init *p = args;
    int rc;

    if (!fex_ctx) return STATUS_INVALID_DEVICE_STATE;
    if ((rc = p_fex_create_thread( fex_ctx, p->eip, p->esp, &cur_thread )))
    {
        ERR( "iGameCX: create i386 guest thread failed rc=%d\n", rc );
        return STATUS_UNSUCCESSFUL;
    }
    if (dbg_watchdog)
    {
        int nul = open( "/dev/null", O_WRONLY );
        int code_ok = 0, stack_ok = 0;
        if (nul >= 0)
        {
            code_ok  = write( nul, g2h( p->eip ), 1 ) == 1;
            stack_ok = write( nul, g2h( p->esp ), 1 ) == 1;
            close( nul );
        }
        fprintf( stderr, "[iGameCX P6-155] thread_init eip=%#lx->%p code=%s  esp=%#lx->%p stack=%s  teb=%#lx\n",
                 (unsigned long)p->eip, g2h( p->eip ), code_ok ? "PRESENT" : "ABSENT",
                 (unsigned long)p->esp, g2h( p->esp ), stack_ok ? "PRESENT" : "ABSENT",
                 (unsigned long)p->teb );
        if (code_ok)
        {
            const unsigned char *c = g2h( p->eip );
            fprintf( stderr, "[iGameCX P6-155] guest code bytes: %02x %02x %02x %02x %02x %02x\n",
                     c[0], c[1], c[2], c[3], c[4], c[5] );
        }
    }

    if (p->teb) p_fex_set_segment_base( cur_thread, 0 , p->teb );
    g_watch_thread = cur_thread;
    igamecx_wow64_set_fex_thread( cur_thread );
    return STATUS_SUCCESS;
}

static void *watchdog_thread( void *arg )
{
    for (;;)
    {
        struct timespec ts = { 3, 0 };
        nanosleep( &ts, NULL );
        if (g_watch_thread)
        {
            igx_state32 w;
            if (p_fex_get_state32( g_watch_thread, &w ))
                fprintf( stderr, "[iGameCX P6-155 watchdog] eip=%#lx esp=%#lx eax=%#lx ebx=%#lx ecx=%#lx edx=%#lx esi=%#lx edi=%#lx ebp=%#lx\n",
                         (unsigned long)w.eip, (unsigned long)w.esp, (unsigned long)w.eax,
                         (unsigned long)w.ebx, (unsigned long)w.ecx, (unsigned long)w.edx,
                         (unsigned long)w.esi, (unsigned long)w.edi, (unsigned long)w.ebp );
        }
        if (p_fex_dump_state) p_fex_dump_state( "P6-155 wow64 watchdog" );
    }
    return NULL;
}

static void arm_resume( struct igx_wow64_run *p, ULONG event, ULONG64 event_id,
                        ULONG stop_eip, ULONG stop_esp, ULONG resume_eip, ULONG resume_esp )
{
    p->event = event;
    p->event_id = event_id;
    p->stop_eip = stop_eip;
    p->stop_esp = stop_esp;
    p->resume_eip = resume_eip;
    p->resume_esp = resume_esp;
}

static int DECLSPEC_NOINLINE callback_traced_fex_run( igamecx_fex_thread_t *thread )
{
    unsigned long long callback_snapshot[3] = {0};
    int result;
    p_callback_run_boundary( 0, callback_snapshot );
    result = p_fex_run( thread );
    p_callback_run_boundary( 1, callback_snapshot );
    return result;
}

static NTSTATUS run_guest( struct igx_wow64_run *p, igamecx_fex_thread_t *thread )
{
    igx_state32 st;
    UINT32 stop[3];
    ULONG in_event = p->event;
    ULONG64 in_event_id = p->event_id;
    static ULONG64 last_event_id;
    ULONG64 event_id = dbg_callback_boundary ? __atomic_add_fetch( &last_event_id, 1, __ATOMIC_RELAXED ) : 1;
    int rc;

    if (dbg_callback_boundary && in_event == IGX_EVENT_SYSCALL && p->syscall_nr == 5)
    {
        unsigned int seen = __atomic_fetch_add( &callback_boundary_seen, 1, __ATOMIC_RELAXED );
        unsigned int anomaly = (p->stop_esp & 3) | ((p->resume_esp & 3) << 4);
        if (seen < 8 || anomaly)
        {
            unsigned int record = __atomic_fetch_add( &callback_boundary_emitted, 1, __ATOMIC_RELAXED );
            if (record < 64)
                fprintf( stderr, "[IGX-CALLBACK] wow64-enter=%u seen=%u anomaly=%#x run=%p "
                         "event=%lu event_id=%llu stop=%#lx/%#lx resume=%#lx/%#lx result=%#llx\n",
                     record, seen, anomaly, p,
                     (unsigned long)in_event, (unsigned long long)in_event_id,
                     (unsigned long)p->stop_eip, (unsigned long)p->stop_esp,
                     (unsigned long)p->resume_eip, (unsigned long)p->resume_esp,
                     (unsigned long long)p->result );
        }
    }

    if (in_event == IGX_EVENT_SYSCALL || in_event == IGX_EVENT_UNIXCALL)
    {
        BOOL applied;

        if (p_fex_resume32)
        {
            const UINT32 to[5] = { p->stop_eip, p->stop_esp, p->resume_eip, p->resume_esp, (UINT32)p->result };
            applied = in_event_id && p_fex_resume32( thread, to );
        }
        else
        {
            if (!p_fex_get_state32( thread, &st )) return STATUS_UNSUCCESSFUL;
            if ((applied = in_event_id && st.eip == p->stop_eip && st.esp == p->stop_esp))
            {
                st.eax = (UINT32)p->result;
                st.esp = p->resume_esp;
                st.eip = p->resume_eip;
                p_fex_set_state32( thread, &st );
            }
        }
        if (!applied)
            TRACE( "iGameCX: discarding stale resume for event %llu; the guest left %#lx/%#lx -- the service installed its own context\n",
                   (unsigned long long)in_event_id, (unsigned long)p->stop_eip, (unsigned long)p->stop_esp );
    }

    p->event_id = 0;
    memset( &p->syscall_nr, 0, sizeof(*p) - offsetof(struct igx_wow64_run, syscall_nr) );

    if (dbg_watchdog)
    {
        static pthread_t wd;
        static int started;
        if (!started) { started = 1; pthread_create( &wd, NULL, watchdog_thread, NULL ); }
    }

    if (dbg_boptest)
    {
        igx_state32 b;
        if (p_fex_get_state32( thread, &b ))
        {
            fprintf( stderr, "[iGameCX P6-155] BOPTEST: eip %#lx -> BOP %#lx\n",
                     (unsigned long)b.eip, (unsigned long)bop_syscall );
            b.eip = bop_syscall;
            p_fex_set_state32( thread, &b );
        }
    }

    if (dbg_imgtest)
    {
        static int done;
        if (!done)
        {
            igx_state32 e;
            done = 1;
            if (p_fex_get_state32( thread, &e ))
            {
#ifdef IGX_HAVE_MACH_VM
                mach_vm_address_t a = (mach_vm_address_t)(ULONG_PTR)g2h( e.eip );
                mach_vm_size_t sz = 0;
                vm_region_basic_info_data_64_t info;
                mach_msg_type_number_t cnt = VM_REGION_BASIC_INFO_COUNT_64;
                mach_port_t obj = MACH_PORT_NULL;
                kern_return_t kr = mach_vm_region( mach_task_self(), &a, &sz,
                                                   VM_REGION_BASIC_INFO_64,
                                                   (vm_region_info_t)&info, &cnt, &obj );
                fprintf( stderr, "[iGameCX P6-155] IMGTEST eip=%#lx host=%p kr=%d region=%#llx+%#llx prot=%d max=%d shared=%d\n",
                         (unsigned long)e.eip, g2h( e.eip ), (int)kr,
                         (unsigned long long)a, (unsigned long long)sz,
                         (int)info.protection, (int)info.max_protection, (int)info.shared );
#else
                fprintf( stderr, "[iGameCX P6-155] IMGTEST eip=%#lx host=%p "
                         "(region protection query unavailable: mach_vm.h is macOS-only)\n",
                         (unsigned long)e.eip, g2h( e.eip ) );
#endif
            }
        }
    }

    rc = p_callback_run_boundary ? callback_traced_fex_run( thread ) : p_fex_run( thread );
    if (!p_fex_get_stop32 || !p_fex_get_stop32( thread, stop ) || rc < 0 || dbg_watchdog ||
        (stop[0] != bop_syscall && stop[0] != bop_syscall + 1 && stop[0] != bop_unixcall && stop[0] != bop_unixcall + 1))
    {
        if (!p_fex_get_state32( thread, &st )) return STATUS_UNSUCCESSFUL;
        stop[0] = st.eip;
        stop[1] = st.esp;
        stop[2] = st.eax;
    }

    p->eip = stop[0];
    p->esp = stop[1];

    {
        static int traced;
        if (traced < 40 && dbg_watchdog)
        {
            traced++;
            fprintf( stderr, "[iGameCX P6-155] run#%d rc=%d eip=%#lx esp=%#lx eax=%#lx (bop_sc=%#lx bop_uc=%#lx)\n",
                     traced, rc, (unsigned long)st.eip, (unsigned long)st.esp,
                     (unsigned long)st.eax, (unsigned long)bop_syscall, (unsigned long)bop_unixcall );
        }
    }

    if (rc < 0 || (stop[0] != bop_syscall && stop[0] != bop_syscall + 1 &&
                   stop[0] != bop_unixcall && stop[0] != bop_unixcall + 1))
    {
        static int dumped;
        if (dumped < 4 && dbg_watchdog)
        {
            const UINT32 *fr = g2h( st.ebp );
            int nul = open( "/dev/null", O_WRONLY );
            int ok = nul >= 0 && fr && write( nul, fr, 24 ) == 24;
            if (nul >= 0) close( nul );
            dumped++;
            if (ok)
                fprintf( stderr, "[iGameCX P6-155] stop eip=%#lx eax=%#lx ebp=%#lx frame: saved_ebp=%08x ret=%08x a1=%08x a2=%08x a3=%08x a4=%08x\n",
                         (unsigned long)st.eip, (unsigned long)st.eax, (unsigned long)st.ebp,
                         fr[0], fr[1], fr[2], fr[3], fr[4], fr[5] );
            else
                fprintf( stderr, "[iGameCX P6-155] stop eip=%#lx eax=%#lx ebp=%#lx (frame unreadable)\n",
                         (unsigned long)st.eip, (unsigned long)st.eax, (unsigned long)st.ebp );
        }
    }
    if (rc < 0)
    {
        p->event = IGX_EVENT_FAULT;
        p->fault_addr = stop[0];
        p->fault_access = 8;
        p->fault_code = STATUS_ACCESS_VIOLATION;
        p->fault_nparams = 2;
        return STATUS_SUCCESS;
    }

    if (stop[0] == bop_syscall || stop[0] == bop_syscall + 1)
    {
        const UINT32 *stack = g2h( stop[1] );
        if (!stack) { p->event = IGX_EVENT_FAULT; p->fault_code = STATUS_ACCESS_VIOLATION; return STATUS_SUCCESS; }
        arm_resume( p, IGX_EVENT_SYSCALL, event_id, stop[0], stop[1], stack[0], stop[1] + 4 );
        p->syscall_nr = stop[2];
        p->args = (ULONG64)(ULONG_PTR)g2h( stop[1] + 8 );

        if (dbg_callback_boundary && p->syscall_nr == 5)
        {
            unsigned int seen = __atomic_fetch_add( &callback_boundary_seen, 1, __ATOMIC_RELAXED );
            unsigned int anomaly = (p->stop_esp & 3) | ((p->resume_esp & 3) << 4);
            if (seen < 8 || anomaly)
            {
                unsigned int record = __atomic_fetch_add( &callback_boundary_emitted, 1, __ATOMIC_RELAXED );
                if (record < 64)
                    fprintf( stderr, "[IGX-CALLBACK] wow64-stop=%u seen=%u anomaly=%#x run=%p "
                             "event_id=%llu syscall=%#lx stop=%#lx/%#lx resume=%#lx/%#lx\n",
                         record, seen, anomaly, p,
                         (unsigned long long)p->event_id, (unsigned long)p->syscall_nr,
                         (unsigned long)p->stop_eip, (unsigned long)p->stop_esp,
                         (unsigned long)p->resume_eip, (unsigned long)p->resume_esp );
            }
        }
    }
    else if (stop[0] == bop_unixcall || stop[0] == bop_unixcall + 1)
    {
        const UINT32 *stack = g2h( stop[1] );
        if (!stack) { p->event = IGX_EVENT_FAULT; p->fault_code = STATUS_ACCESS_VIOLATION; return STATUS_SUCCESS; }
        arm_resume( p, IGX_EVENT_UNIXCALL, event_id, stop[0], stop[1], stack[0], stop[1] + 4 + 16 );
        p->unix_handle = ((ULONG64)stack[2] << 32) | stack[1];
        p->unix_id     = stack[3];
        p->unix_args   = (ULONG64)(ULONG_PTR)g2h( stack[4] );
    }
    else
    {
        if ((st.eip & ~0xfffu) == (bop_syscall & ~0xfffu))
        {
            static int warned;
            if (!warned++)
                ERR( "iGameCX: guest stopped in the BOP page at %#lx, which is neither the "
                     "syscall BOP (%#lx) nor the unix-call BOP (%#lx)\n",
                     (unsigned long)st.eip, (unsigned long)bop_syscall,
                     (unsigned long)bop_unixcall );
        }
        igx_fault32 f;
        memset( &f, 0, sizeof(f) );
        if (p_fex_take_fault32( thread, &f ) && f.valid)
        {
            loader_coord_first_fault( &st );
            p->event = IGX_EVENT_FAULT;
            p->fault_code = f.code;
            p->fault_addr = f.address;
            p->fault_access = f.access;
            p->fault_nparams = f.nparams;
            p->eip = f.eip;
            p->fault_eax = st.eax; p->fault_ecx = st.ecx; p->fault_edx = st.edx;
            p->fault_ebx = st.ebx; p->fault_esi = st.esi; p->fault_edi = st.edi;
            p->fault_ebp = st.ebp;
            TRACE( "iGameCX: guest fault code=%#lx eip=%#lx addr=%#lx access=%lu\n",
                   (unsigned long)f.code, (unsigned long)f.eip,
                   (unsigned long)f.address, (unsigned long)f.access );
        }
        else p->event = IGX_EVENT_EXIT;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS wow64cpu_run( void *args )
{
    struct igx_wow64_run *p = args;
    igamecx_fex_thread_t *thread = cur_thread;
    const volatile UINT *restore_flags;
    NTSTATUS status;

    if (!thread) return STATUS_INVALID_DEVICE_STATE;
    p->direct = 0;
    if (!direct_unix_calls) return run_guest( p, thread );
    restore_flags = igamecx_syscall_frame_restore_flags();
    while (!(status = run_guest( p, thread )) && p->event == IGX_EVENT_UNIXCALL)
    {
        p->direct = IGX_DIRECT_RUNNING;
        p->result = ((const unixlib_entry_t *)(ULONG_PTR)p->unix_handle)[p->unix_id]( (void *)(ULONG_PTR)p->unix_args );
        p->direct = IGX_DIRECT_DONE;
        if (*restore_flags || cur_thread != thread) return STATUS_SUCCESS;
        p->direct = 0;
    }
    return status;
}

static NTSTATUS wow64cpu_get_context( void *args )
{
    struct igx_wow64_context *p = args;
    I386_CONTEXT *ctx = (I386_CONTEXT *)(ULONG_PTR)p->ctx;
    igx_state32 st;

    if (!cur_thread) return STATUS_INVALID_DEVICE_STATE;
    if (!p_fex_get_state32( cur_thread, &st )) return STATUS_UNSUCCESSFUL;

    if ((ctx->ContextFlags & CONTEXT_I386_INTEGER) == CONTEXT_I386_INTEGER)
    {
        ctx->Eax = st.eax; ctx->Ecx = st.ecx; ctx->Edx = st.edx; ctx->Ebx = st.ebx;
        ctx->Esi = st.esi; ctx->Edi = st.edi;
    }
    if ((ctx->ContextFlags & CONTEXT_I386_CONTROL) == CONTEXT_I386_CONTROL)
    {
        ctx->Esp = st.esp; ctx->Ebp = st.ebp; ctx->Eip = st.eip;
        ctx->EFlags = st.eflags;
    }
    if ((ctx->ContextFlags & CONTEXT_I386_FLOATING_POINT) == CONTEXT_I386_FLOATING_POINT)
    {
        ctx->FloatSave.ControlWord = st.fcw;
        ctx->FloatSave.StatusWord  = st.fsw;
        for (unsigned int i = 0; i < 8; i++) memcpy( ctx->FloatSave.RegisterArea + 10 * i, &st.mm[2 * i], 10 );
    }
    if ((ctx->ContextFlags & CONTEXT_I386_EXTENDED_REGISTERS) == CONTEXT_I386_EXTENDED_REGISTERS)
        memcpy( ctx->ExtendedRegisters + 160, st.xmm, sizeof(st.xmm) );
    if (p->xstate) p->xstate = p_fex_get_ymm_high && p_fex_get_ymm_high( cur_thread, p->ymm_high );
    return STATUS_SUCCESS;
}

static NTSTATUS wow64cpu_set_context( void *args )
{
    struct igx_wow64_context *p = args;
    const I386_CONTEXT *ctx = (const I386_CONTEXT *)(ULONG_PTR)p->ctx;
    igx_state32 st;

    if (!cur_thread) return STATUS_INVALID_DEVICE_STATE;
    if (!p_fex_get_state32( cur_thread, &st )) return STATUS_UNSUCCESSFUL;

    if ((ctx->ContextFlags & CONTEXT_I386_INTEGER) == CONTEXT_I386_INTEGER)
    {
        st.eax = ctx->Eax; st.ecx = ctx->Ecx; st.edx = ctx->Edx; st.ebx = ctx->Ebx;
        st.esi = ctx->Esi; st.edi = ctx->Edi;
    }
    if ((ctx->ContextFlags & CONTEXT_I386_CONTROL) == CONTEXT_I386_CONTROL)
    {
        st.esp = ctx->Esp; st.ebp = ctx->Ebp; st.eip = ctx->Eip;
        st.eflags = ctx->EFlags;
    }
    if ((ctx->ContextFlags & CONTEXT_I386_FLOATING_POINT) == CONTEXT_I386_FLOATING_POINT)
    {
        st.fcw = (UINT16)ctx->FloatSave.ControlWord;
        st.fsw = (UINT16)ctx->FloatSave.StatusWord;
        for (unsigned int i = 0; i < 8; i++) memcpy( &st.mm[2 * i], ctx->FloatSave.RegisterArea + 10 * i, 10 );
    }
    if ((ctx->ContextFlags & CONTEXT_I386_EXTENDED_REGISTERS) == CONTEXT_I386_EXTENDED_REGISTERS)
        memcpy( st.xmm, ctx->ExtendedRegisters + 160, sizeof(st.xmm) );

    if (dbg_run_trace)
    fprintf( stderr, "[iGameCX P6-155] set_context flags=%#lx eip=%#lx esp=%#lx cs=%#lx ss=%#lx fs=%#lx\n",
             (unsigned long)ctx->ContextFlags, (unsigned long)ctx->Eip, (unsigned long)ctx->Esp,
             (unsigned long)ctx->SegCs, (unsigned long)ctx->SegSs, (unsigned long)ctx->SegFs );
    p_fex_set_state32( cur_thread, &st );
    if (p->xstate && p_fex_set_ymm_high) p_fex_set_ymm_high( cur_thread, p->ymm_high );
    return STATUS_SUCCESS;
}

static NTSTATUS wow64cpu_invalidate( void *args )
{
    struct igx_wow64_invalidate *p = args;
    if (fex_ctx) p_fex_invalidate( fex_ctx, p->addr, p->size );
    return STATUS_SUCCESS;
}

static NTSTATUS wow64cpu_thread_term( void *args )
{
    if (cur_thread)
    {
        igamecx_wow64_set_fex_thread( NULL );
        p_fex_destroy_thread( cur_thread );
        cur_thread = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS DECLSPEC_NOINLINE callback_traced_unix_call( unixlib_entry_t function,
                                                           void *args, unsigned int phase )
{
    unsigned long long snapshot[3] = {0};
    NTSTATUS status;
    p_callback_run_boundary( 0, snapshot );
    status = function( args );
    p_callback_run_boundary( phase, snapshot );
    return status;
}

#define CALLBACK_TRACED_ENTRY(name, phase) \
static NTSTATUS name##_entry( void *args ) \
{ \
    return p_callback_run_boundary ? callback_traced_unix_call( name, args, phase ) : name( args ); \
}
CALLBACK_TRACED_ENTRY(wow64cpu_run, 2)
CALLBACK_TRACED_ENTRY(wow64cpu_get_context, 3)
CALLBACK_TRACED_ENTRY(wow64cpu_set_context, 4)
#undef CALLBACK_TRACED_ENTRY

static NTSTATUS wow64cpu_exception_copy_v2( void *args )
{
    static const char marker[] = IGX_EXCEPTION_COPY_MARKER;
    static unsigned int unavailable_seen;
    struct igx_exception_copy_call *call = args;
    if (!call || call->version != IGX_EXCEPTION_COPY_VERSION || call->size != sizeof(*call) ||
        call->phase > 1 || call->reserved || !call->token) return STATUS_INVALID_PARAMETER;
    if (!p_exception_copy_v2)
    {
        if (dbg_callback_boundary && !__atomic_fetch_add( &unavailable_seen, 1, __ATOMIC_RELAXED ))
            ERR( "%s: ntdll observer unavailable\n", marker );
        return STATUS_NOT_SUPPORTED;
    }
    return p_exception_copy_v2( call );
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    wow64cpu_process_init,
    wow64cpu_thread_init,
    wow64cpu_run_entry,
    wow64cpu_get_context_entry,
    wow64cpu_set_context_entry,
    wow64cpu_invalidate,
    wow64cpu_thread_term,
    wow64cpu_exception_copy_v2,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_funcs) == unix_funcs_count );
