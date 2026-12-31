/*
 * ARM64 signal handling routines
 *
 * Copyright 2010-2013 André Hentschel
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

#ifdef __aarch64__

#include "config.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdatomic.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <mach/task_info.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
#if defined(__APPLE__)
# include <dlfcn.h>
# if TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE)
#  include <mach/mach.h>
#  include <mach/vm_map.h>
# endif
#endif
#ifdef HAVE_SYS_PARAM_H
# include <sys/param.h>
#endif
#ifdef HAVE_SYSCALL_H
# include <syscall.h>
#else
# ifdef HAVE_SYS_SYSCALL_H
#  include <sys/syscall.h>
# endif
#endif
#ifdef HAVE_SYS_SIGNAL_H
# include <sys/signal.h>
#endif
#ifdef HAVE_SYS_UCONTEXT_H
# include <sys/ucontext.h>
#endif
#ifdef __APPLE__
#define os_custom_x18_abi_enabled igx_os_custom_x18_abi_enabled
#define os_set_custom_x18_abi_enabled igx_os_set_custom_x18_abi_enabled
bool igx_os_custom_x18_abi_enabled(void) __attribute__((used, visibility("hidden")));
void igx_os_set_custom_x18_abi_enabled( bool enabled ) __attribute__((used, visibility("hidden")));
bool igx_os_custom_x18_abi_enabled(void) { return false; }
void igx_os_set_custom_x18_abi_enabled( bool enabled ) { (void)enabled; }
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winnt.h"
#include "winternl.h"
#include "wine/asm.h"
#include "wine/igamecx_exception_copy.h"
#include "unix_private.h"
#ifndef IGX_EXITFIX_DEFAULT
# define IGX_EXITFIX_DEFAULT 3
#endif
int igx_exitfix_enabled = IGX_EXITFIX_DEFAULT;
#include "wine/debug.h"
#include "igamecx_xcpt_reg_receipt.h"

WINE_DEFAULT_DEBUG_CHANNEL(seh);

#define NTDLL_DWARF_H_NO_UNWINDER
#include "dwarf.h"

struct arm64_thread_data
{
    BOOL suspend_pending;
};

C_ASSERT( sizeof(struct arm64_thread_data) <= sizeof(((struct teb_data *)0)->cpu_data) );

static inline struct arm64_thread_data *arm64_thread_data( struct thread_data *data )
{
    return (struct arm64_thread_data *)get_teb_data(data)->cpu_data;
}

/***********************************************************************
 * signal context platform-specific definitions
 */
#ifdef linux

/* All Registers access - only for local access */
# define REG_sig(reg_name, context) ((context)->uc_mcontext.reg_name)
# define REGn_sig(reg_num, context) ((context)->uc_mcontext.regs[reg_num])

/* Special Registers access  */
# define SP_sig(context)            REG_sig(sp, context)    /* Stack pointer */
# define PC_sig(context)            REG_sig(pc, context)    /* Program counter */
# define PSTATE_sig(context)        REG_sig(pstate, context) /* Current State Register */
# define FP_sig(context)            REGn_sig(29, context)    /* Frame pointer */
# define LR_sig(context)            REGn_sig(30, context)    /* Link Register */

static struct _aarch64_ctx *get_extended_sigcontext( const ucontext_t *sigcontext, unsigned int magic )
{
    struct _aarch64_ctx *ctx = (struct _aarch64_ctx *)sigcontext->uc_mcontext.__reserved;
    while ((char *)ctx < (char *)(&sigcontext->uc_mcontext + 1) && ctx->magic && ctx->size)
    {
        if (ctx->magic == magic) return ctx;
        ctx = (struct _aarch64_ctx *)((char *)ctx + ctx->size);
    }
    return NULL;
}

static struct fpsimd_context *get_fpsimd_context( const ucontext_t *sigcontext )
{
    return (struct fpsimd_context *)get_extended_sigcontext( sigcontext, FPSIMD_MAGIC );
}

static DWORD64 get_fault_esr( ucontext_t *sigcontext )
{
#ifdef ESR_MAGIC
    struct esr_context *esr = (struct esr_context *)get_extended_sigcontext( sigcontext, ESR_MAGIC );
    if (esr) return esr->esr;
#endif
    return 0;
}

static DWORD64 make_esr( ULONG ec, ULONG info )
{
    return ((DWORD64)ec << 26) | (info & 0xffff);
}

#elif defined(__APPLE__)

/* All Registers access - only for local access */
# define REG_sig(reg_name, context) ((context)->uc_mcontext->__ss.__ ## reg_name)
# define REGn_sig(reg_num, context) (((__uint64_t *)&(context)->uc_mcontext->__ss)[reg_num])

/* Special Registers access  */
# define SP_sig(context)            REG_sig(sp, context)    /* Stack pointer */
# define PC_sig(context)            REG_sig(pc, context)    /* Program counter */
# define PSTATE_sig(context)        REG_sig(cpsr, context)  /* Current State Register */
# define FP_sig(context)            REG_sig(fp, context)    /* Frame pointer */
# define LR_sig(context)            REG_sig(lr, context)    /* Link Register */

static DWORD64 get_fault_esr( ucontext_t *sigcontext )
{
    return sigcontext->uc_mcontext->__es.__esr;
}

#endif /* linux */

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static struct igx_xcpt_reg_state igx_xcpt_reg_state;

static void igamecx_xcpt_reg_receipt( int signal, const siginfo_t *siginfo, ucontext_t *context )
{
    struct igx_xcpt_reg_record r;

    if (!igx_xcpt_reg_state.enabled) return;
    r.signal = signal;
    r.fault = (uintptr_t)(siginfo ? siginfo->si_addr : NULL);
    r.pc = PC_sig( context );
    r.sp = SP_sig( context );
    r.x0 = REGn_sig( 0, context );
    r.x1 = REGn_sig( 1, context );
    r.x2 = REGn_sig( 2, context );
    r.x8 = REGn_sig( 8, context );
    r.x9 = REGn_sig( 9, context );
    r.x10 = REGn_sig( 10, context );
    r.x11 = REGn_sig( 11, context );
    r.x29 = FP_sig( context );
    r.x30 = LR_sig( context );
    igx_xcpt_reg_emit( &igx_xcpt_reg_state, &r, write, STDERR_FILENO );
}
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static int g_igamecx_sigcontext_trace;
static int       g_igamecx_deep_copy_sigframe = 1;
static int       g_igamecx_signal_frame_bias  = -1;
static uintptr_t g_igamecx_signal_frame_bias_guard = 0x800;

#define RESTORE_FLAGS_EMULATION 0x00010000

static __thread uintptr_t g_igamecx_ksigframe_lo;
static __thread uintptr_t g_igamecx_ksigframe_hi;

static void igamecx_note_kernel_sigframe( const void *kuc, const void *kmc )
{
    uintptr_t uc_lo = (uintptr_t)kuc, mc_lo = (uintptr_t)kmc;
    uintptr_t lo, hi;

    if (mc_lo <= 0x10000) mc_lo = 0;
    if (!uc_lo && !mc_lo) { g_igamecx_ksigframe_lo = g_igamecx_ksigframe_hi = 0; return; }
    if (!uc_lo)      { lo = mc_lo; hi = mc_lo + sizeof(struct __darwin_mcontext64); }
    else if (!mc_lo) { lo = uc_lo; hi = uc_lo + sizeof(ucontext_t); }
    else
    {
        lo = uc_lo < mc_lo ? uc_lo : mc_lo;
        hi = uc_lo + sizeof(ucontext_t);
        if (mc_lo + sizeof(struct __darwin_mcontext64) > hi) hi = mc_lo + sizeof(struct __darwin_mcontext64);
    }
    g_igamecx_ksigframe_lo = lo;
    g_igamecx_ksigframe_hi = hi;
}

static void igamecx_dump_sigctx(const char *tag, ucontext_t *uc)
{
    if (!g_igamecx_sigcontext_trace) return;
    if (!uc) {
        fprintf(stderr, "[iGameCX SIGCTX] %s: uc=NULL\n", tag);
        return;
    }
    unsigned long long mc_addr = (unsigned long long)(uintptr_t)uc->uc_mcontext;
    if (mc_addr > 0x10000) {
        fprintf(stderr,
            "[iGameCX SIGCTX] %s: uc=%p uc_mc=0x%llx SP_sig=0x%llx PC_sig=0x%llx mc_end=0x%llx\n",
            tag, uc, mc_addr,
            (unsigned long long)(uintptr_t)SP_sig(uc),
            (unsigned long long)(uintptr_t)PC_sig(uc),
            mc_addr + (unsigned long long)sizeof(_STRUCT_MCONTEXT64));
    } else {
        fprintf(stderr,
            "[iGameCX SIGCTX] %s: uc=%p uc_mc=0x%llx INVALID/NULL - skip SP/PC\n",
            tag, uc, mc_addr);
    }
}

static void igamecx_dump_overlap_map(const char *tag,
                                     void *sigctx_uc,
                                     void *sigctx_uc_mc,
                                     void *sp_sig,
                                     void *alloc_base,
                                     size_t alloc_size,
                                     void *cur_c_sp)
{
    if (!g_igamecx_sigcontext_trace) return;

    uintptr_t uc_lo = (uintptr_t)sigctx_uc;
    uintptr_t uc_hi = uc_lo + sizeof(ucontext_t);
    uintptr_t mc_lo = (uintptr_t)sigctx_uc_mc;
    uintptr_t mc_hi = mc_lo + sizeof(_STRUCT_MCONTEXT64);
    uintptr_t al_lo = (uintptr_t)alloc_base;
    uintptr_t al_hi = al_lo + alloc_size;

    int uc_overlap = uc_lo && !(al_hi <= uc_lo || uc_hi <= al_lo);
    int mc_overlap = mc_lo && !(al_hi <= mc_lo || mc_hi <= al_lo);

    fprintf(stderr,
        "[iGameCX OVERLAP] %s: alloc=[0x%lx,0x%lx) uc=0x%lx uc_end=0x%lx mc=0x%lx mc_end=0x%lx SP=%p csp=%p ov_uc=%d ov_mc=%d\n",
        tag,
        (unsigned long)al_lo, (unsigned long)al_hi,
        (unsigned long)uc_lo, (unsigned long)uc_hi,
        (unsigned long)mc_lo, (unsigned long)mc_hi,
        sp_sig, cur_c_sp, uc_overlap, mc_overlap);
}

static void *igamecx_get_safe_exception_sp(ucontext_t *sigcontext,
                                           void *original_sp,
                                           size_t needed_size,
                                           uintptr_t guard)
{
    uintptr_t frame_lo = g_igamecx_ksigframe_lo;
    uintptr_t frame_hi = g_igamecx_ksigframe_hi;
    uintptr_t orig = (uintptr_t)original_sp & ~(uintptr_t)15;
    uintptr_t want_lo, c_sp, lo, safe;
    int forced = (g_igamecx_signal_frame_bias == 1);

    if (!frame_lo && sigcontext)
    {
        uintptr_t uc_lo = (uintptr_t)sigcontext;
        uintptr_t mc_lo = (uintptr_t)sigcontext->uc_mcontext;
        if (mc_lo <= 0x10000) mc_lo = 0;
        frame_lo = (mc_lo && mc_lo < uc_lo) ? mc_lo : uc_lo;
        frame_hi = uc_lo + sizeof(ucontext_t);
        if (mc_lo && mc_lo + sizeof(struct __darwin_mcontext64) > frame_hi)
            frame_hi = mc_lo + sizeof(struct __darwin_mcontext64);
    }
    if (!frame_lo)
    {
        if (forced)
            fprintf(stderr, "[iGameCX BIAS] no kernel sigframe recorded — stock placement %p\n",
                    original_sp);
        return original_sp;
    }

    want_lo = orig - needed_size;
    if (!forced && (want_lo >= frame_hi || orig <= frame_lo))
        return original_sp;

    c_sp = (uintptr_t)&safe;
    lo = frame_lo;
    if (c_sp && c_sp < lo && (lo - c_sp) < 0x40000) lo = c_sp;

    if (lo <= guard + needed_size)
    {
        fprintf(stderr, "[iGameCX BIAS] frame_lo=0x%lx too low for guard+needed=0x%lx — "
                        "stock placement %p\n",
                (unsigned long)lo, (unsigned long)(guard + needed_size), original_sp);
        return original_sp;
    }
    safe = (lo - guard) & ~(uintptr_t)15;
    if (safe >= orig)
    {
        fprintf(stderr, "[iGameCX BIAS] computed sp 0x%lx is not below the stock sp 0x%lx — "
                        "stock placement\n", (unsigned long)safe, (unsigned long)orig);
        return original_sp;
    }
    if (orig - safe > 0x40000)
    {
        fprintf(stderr, "[iGameCX BIAS] refusing a %#lx-byte move (orig=0x%lx safe=0x%lx) — "
                        "stock placement\n",
                (unsigned long)(orig - safe), (unsigned long)orig, (unsigned long)safe);
        return original_sp;
    }
    if (g_igamecx_sigcontext_trace)
        fprintf(stderr,
            "[iGameCX BIAS] orig=0x%lx kframe=[0x%lx,0x%lx) c_sp=0x%lx guard=0x%lx "
            "needed=0x%lx -> sp=0x%lx delta=0x%lx forced=%d\n",
            (unsigned long)orig, (unsigned long)frame_lo, (unsigned long)frame_hi,
            (unsigned long)c_sp, (unsigned long)guard, (unsigned long)needed_size,
            (unsigned long)safe, (unsigned long)(orig - safe), forced);
    return (void *)safe;
}
#else
static inline void igamecx_dump_sigctx(const char *tag, void *uc) { (void)tag; (void)uc; }
static inline void igamecx_dump_overlap_map(const char *tag, void *uc, void *mc,
                                            void *sp, void *alloc, size_t size,
                                            void *cur_sp)
{ (void)tag; (void)uc; (void)mc; (void)sp; (void)alloc; (void)size; (void)cur_sp; }
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static void setup_raise_exception( struct thread_data *data, ucontext_t *sigcontext,
                                   EXCEPTION_RECORD *rec, CONTEXT *context );
static void setup_exception( ucontext_t *sigcontext, EXCEPTION_RECORD *rec );

typedef void (*igamecx_signal_then_fn)( ucontext_t *uc, EXCEPTION_RECORD *rec );

static int igamecx_clone_sigframe_and_dispatch( void *sigcontext,
                                                  EXCEPTION_RECORD *rec,
                                                  igamecx_signal_then_fn then )
{
    if (!g_igamecx_deep_copy_sigframe) return 0;
    ucontext_t *kuc = (ucontext_t *)sigcontext;
    if (!kuc || !kuc->uc_mcontext || (uintptr_t)kuc->uc_mcontext <= 0x10000)
        return 0;
    {
        mcontext_t saved_kmc_ptr = kuc->uc_mcontext;
        struct __darwin_mcontext64 local_mc = *saved_kmc_ptr;
        ucontext_t local_uc = *kuc;
        local_uc.uc_mcontext = &local_mc;

        igamecx_note_kernel_sigframe( kuc, saved_kmc_ptr );

        then( &local_uc, rec );
        igamecx_note_kernel_sigframe( NULL, NULL );

        *saved_kmc_ptr = local_mc;
        local_uc.uc_mcontext = saved_kmc_ptr;
        *kuc = local_uc;
    }
    return 1;
}

static void igamecx_dispatch_setup_exception( ucontext_t *uc, EXCEPTION_RECORD *rec )
{
    setup_exception( uc, rec );
}

typedef void (*igamecx_signal_then_raise_fn)( ucontext_t *uc, EXCEPTION_RECORD *rec, CONTEXT *ctx );

static int igamecx_clone_sigframe_and_dispatch_raise( void *sigcontext,
                                                       EXCEPTION_RECORD *rec,
                                                       CONTEXT *ctx,
                                                       igamecx_signal_then_raise_fn then )
{
    if (!g_igamecx_deep_copy_sigframe) return 0;
    ucontext_t *kuc = (ucontext_t *)sigcontext;
    if (!kuc || !kuc->uc_mcontext || (uintptr_t)kuc->uc_mcontext <= 0x10000)
        return 0;
    {
        mcontext_t saved_kmc_ptr = kuc->uc_mcontext;
        struct __darwin_mcontext64 local_mc = *saved_kmc_ptr;
        ucontext_t local_uc = *kuc;
        local_uc.uc_mcontext = &local_mc;

        igamecx_note_kernel_sigframe( kuc, saved_kmc_ptr );

        then( &local_uc, rec, ctx );
        igamecx_note_kernel_sigframe( NULL, NULL );

        *saved_kmc_ptr = local_mc;
        local_uc.uc_mcontext = saved_kmc_ptr;
        *kuc = local_uc;
    }
    return 1;
}

static void igamecx_dispatch_setup_raise_exception( ucontext_t *uc, EXCEPTION_RECORD *rec, CONTEXT *ctx )
{
    setup_raise_exception( get_thread_data(), uc, rec, ctx );
}

static int igamecx_try_dispatch_jit_data_av( ucontext_t *uc, siginfo_t *siginfo, ULONG_PTR esr,
                                             unsigned int fault_status )
{
    extern int (*g_igx_fex_dispatch_jit_data_av_fn)( uint64_t, uint64_t, uint64_t, int, uint64_t,
                                                     uint64_t *, void *, uint64_t * );
    extern int (*g_igx_fex_dispatch_jit_data_av2_fn)( uint64_t, uint64_t, uint64_t, int, uint64_t,
                                                      uint64_t *, void *, uint64_t *, unsigned int );
    uint64_t regs[32];
    uint64_t new_pc = 0;
    int i;

    if (!g_igx_fex_dispatch_jit_data_av_fn && !g_igx_fex_dispatch_jit_data_av2_fn) return 0;
    if (main_image_info.Machine != IMAGE_FILE_MACHINE_AMD64) return 0;
    for (i = 0; i < 29; i++) regs[i] = uc->uc_mcontext->__ss.__x[i];
    regs[29] = uc->uc_mcontext->__ss.__fp;
    regs[30] = uc->uc_mcontext->__ss.__lr;
    regs[31] = uc->uc_mcontext->__ss.__sp;
    if (g_igx_fex_dispatch_jit_data_av2_fn)
    {
        int ret = g_igx_fex_dispatch_jit_data_av2_fn( regs[28], (uint64_t)PC_sig(uc),
                                                      (uint64_t)(uintptr_t)siginfo->si_addr,
                                                      (esr & 0x40) ? 1 : 0,
                                                      (uint64_t)PSTATE_sig(uc),
                                                      regs, &uc->uc_mcontext->__ns.__v[0], &new_pc,
                                                      fault_status );
        if (ret == 2)
        {
            fprintf( stderr, "[iGameCX JIT-DATA-AV] UNRECOVERABLE guest stack exhaustion "
                     "(fault=0x%llx status=0x%x) — aborting thread (Wine "
                     "virtual_setup_exception policy)\n",
                     (unsigned long long)(uintptr_t)siginfo->si_addr, fault_status );
            abort_thread(1);
        }
        if (ret != 1) return 0;
    }
    else
    {
        if (fault_status == STATUS_STACK_OVERFLOW)
        {
            fprintf( stderr, "[iGameCX JIT-DATA-AV] STATUS_STACK_OVERFLOW with no v2 bridge — "
                     "aborting thread (fail closed; old entry would store unguarded)\n" );
            abort_thread(1);
        }
        if (!g_igx_fex_dispatch_jit_data_av_fn( regs[28], (uint64_t)PC_sig(uc),
                                                (uint64_t)(uintptr_t)siginfo->si_addr,
                                                (esr & 0x40) ? 1 : 0,
                                                (uint64_t)PSTATE_sig(uc),
                                                regs, &uc->uc_mcontext->__ns.__v[0], &new_pc ))
            return 0;
    }
    for (i = 0; i < 29; i++) uc->uc_mcontext->__ss.__x[i] = regs[i];
    uc->uc_mcontext->__ss.__fp = regs[29];
    uc->uc_mcontext->__ss.__lr = regs[30];
    PC_sig(uc) = new_pc;
    return 1;
}

static void igamecx_smc_write_served( ucontext_t *uc, ULONG_PTR esr )
{
    extern int (*g_igx_fex_smc_leave_unit_fn)( uint64_t, uint64_t, const uint64_t *, const void *, uint64_t * );
    uint64_t regs[32], new_pc;
    int i;

    if (!g_igx_fex_smc_leave_unit_fn || !(esr & 0x40) || (esr & 0xf0000000) == 0x80000000) return;
    for (i = 0; i < 29; i++) regs[i] = uc->uc_mcontext->__ss.__x[i];
    regs[29] = uc->uc_mcontext->__ss.__fp;
    regs[30] = uc->uc_mcontext->__ss.__lr;
    regs[31] = uc->uc_mcontext->__ss.__sp;
    if (g_igx_fex_smc_leave_unit_fn( PC_sig(uc), PSTATE_sig(uc), regs, &uc->uc_mcontext->__ns.__v[0], &new_pc )) PC_sig(uc) = new_pc;
}

static inline void *igamecx_apple_x18_read_tsd(void);
static __thread int g_igamecx_x18_frame_repaired;
static __thread unsigned long g_igamecx_signal_seq;

static int igamecx_apple_x18_complete_insn( ucontext_t *uc, uintptr_t fault_addr )
{
    unsigned int insn, rn, rt, imm12, scale;
    int is_load;
    uintptr_t ea;
    void *teb;

    if (!g_igamecx_x18_frame_repaired) return 0;
    if (fault_addr >= 0x10000) return 0;
    if ((uintptr_t)PC_sig( uc ) < 0x10000 || (uintptr_t)PC_sig( uc ) == fault_addr) return 0;
    if (!(teb = igamecx_apple_x18_read_tsd())) return 0;

    insn = *(const unsigned int *)(uintptr_t)PC_sig( uc );
    rn = (insn >> 5) & 31;
    if (rn != 18) return 0;
    rt = insn & 31;
    imm12 = (insn >> 10) & 0xfff;
    switch (insn & 0xffc00000)
    {
    case 0xf9400000: scale = 8; is_load = 1; break;
    case 0xb9400000: scale = 4; is_load = 1; break;
    case 0xf9000000: scale = 8; is_load = 0; break;
    case 0xb9000000: scale = 4; is_load = 0; break;
    default: return 0;
    }
    if ((uintptr_t)imm12 * scale != fault_addr) return 0;

    ea = (uintptr_t)teb + (uintptr_t)imm12 * scale;
    if (is_load)
    {
        ULONG_PTR value = (scale == 8) ? *(const ULONG_PTR *)ea : *(const unsigned int *)ea;
        if (rt != 31) REGn_sig( rt, uc ) = value;
    }
    else
    {
        ULONG_PTR value = (rt == 31) ? 0 : REGn_sig( rt, uc );
        if (scale == 8) *(ULONG_PTR *)ea = value;
        else *(unsigned int *)ea = (unsigned int)value;
    }
    REGn_sig( 18, uc ) = (ULONG_PTR)teb;
    PC_sig( uc ) += 4;
    {
        static unsigned int seen;
        if (seen < 16)
            ERR( "iGameCX P6-155: completed a TEB access that Apple's dropped x18 broke: "
                 "%s at pc=%p offset %#lx (#%u)\n", is_load ? "load" : "store",
                 (void *)(PC_sig( uc ) - 4), (unsigned long)fault_addr, ++seen );
    }
    return 1;
}

static int igamecx_try_retry_x18_fault( ucontext_t *uc, siginfo_t *siginfo )
{
    enum { IGX_X18_MAX_CONSECUTIVE = 8 };
    static __thread uintptr_t last_pc, last_addr;
    static __thread unsigned long last_seq;
    static __thread unsigned int consecutive;
    uintptr_t pc = (uintptr_t)PC_sig( uc );
    uintptr_t addr = (uintptr_t)(siginfo ? siginfo->si_addr : NULL);
    void *teb;

    if (!g_igamecx_x18_frame_repaired) return 0;
    if (addr >= 0x10000) return 0;
    if (igamecx_apple_x18_complete_insn( uc, addr )) return 1;
    if (pc == last_pc && addr == last_addr && g_igamecx_signal_seq == last_seq + 1)
        consecutive++;
    else
        consecutive = 0;
    if (consecutive >= IGX_X18_MAX_CONSECUTIVE) return 0;
    if (!(teb = igamecx_apple_x18_read_tsd())) return 0;

    last_pc = pc;
    last_addr = addr;
    last_seq = g_igamecx_signal_seq;
    REGn_sig( 18, uc ) = (ULONG_PTR)teb;
    {
        static unsigned int seen;
        if (seen < 16)
            ERR( "iGameCX P6-155: host access at pc=%p faulted on %#lx with x18=0 (Apple drops "
                 "the platform register across a signal) — restored TEB %p and retrying (#%u)\n",
                 (void *)pc, (unsigned long)addr, teb, ++seen );
    }
    return 1;
}

static int igamecx_try_dispatch_guest_fault32( ucontext_t *uc, siginfo_t *siginfo, ULONG_PTR esr,
                                               unsigned int fault_status )
{
    extern int (*g_igx_fex_dispatch_guest_fault32_fn)( uint64_t, uint64_t, uint64_t, int, uint64_t,
                                                       uint64_t *, void *, uint64_t *, unsigned int );
    uint64_t regs[32];
    uint64_t new_pc = 0;
    int i;

    if (!g_igx_fex_dispatch_guest_fault32_fn) return 0;
    for (i = 0; i < 29; i++) regs[i] = uc->uc_mcontext->__ss.__x[i];
    regs[29] = uc->uc_mcontext->__ss.__fp;
    regs[30] = uc->uc_mcontext->__ss.__lr;
    regs[31] = uc->uc_mcontext->__ss.__sp;
    if (g_igx_fex_dispatch_guest_fault32_fn( regs[28], (uint64_t)PC_sig(uc),
                                             (uint64_t)(uintptr_t)siginfo->si_addr,
                                             (esr & 0x40) ? 1 : 0,
                                             (uint64_t)PSTATE_sig(uc),
                                             regs, &uc->uc_mcontext->__ns.__v[0], &new_pc,
                                             fault_status ) != 1)
        return 0;
    for (i = 0; i < 29; i++) uc->uc_mcontext->__ss.__x[i] = regs[i];
    uc->uc_mcontext->__ss.__fp = regs[29];
    uc->uc_mcontext->__ss.__lr = regs[30];
    PC_sig(uc) = new_pc;
    return 1;
}
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static int igamecx_guest_fault32_first( ucontext_t *uc, siginfo_t *siginfo, ULONG_PTR esr, unsigned int status )
{
    extern int g_igx_fault32_before_syscall;
    if (!g_igx_fault32_before_syscall) return 0;
    return igamecx_try_dispatch_guest_fault32( uc, siginfo, esr, status );
}
#endif

/* stack layout when calling KiUserExceptionDispatcher */
struct exc_stack_layout
{
    CONTEXT              context;        /* 000 */
    CONTEXT_EX           context_ex;     /* 390 */
    EXCEPTION_RECORD     rec;            /* 3b0 */
    ULONG64              align;          /* 448 */
    ULONG64              redzone[2];     /* 450 */
};
C_ASSERT( offsetof(struct exc_stack_layout, rec) == 0x3b0 );
C_ASSERT( sizeof(struct exc_stack_layout) == 0x460 );

/* stack layout when calling KiUserApcDispatcher */
struct apc_stack_layout
{
    void                *func;           /* 000 APC to call*/
    ULONG64              args[3];        /* 008 function arguments */
    ULONG64              alertable;      /* 020 */
    ULONG64              align;          /* 028 */
    CONTEXT              context;        /* 030 */
    ULONG64              redzone[2];     /* 3c0 */
};
C_ASSERT( offsetof(struct apc_stack_layout, context) == 0x30 );
C_ASSERT( sizeof(struct apc_stack_layout) == 0x3d0 );

/* stack layout when calling KiUserCallbackDispatcher */
struct callback_stack_layout
{
    void                *args;           /* 000 arguments */
    ULONG                len;            /* 008 arguments len */
    ULONG                id;             /* 00c function id */
    ULONG64              unknown;        /* 010 */
    ULONG64              lr;             /* 018 */
    ULONG64              sp;             /* 020 sp+pc (machine frame) */
    ULONG64              pc;             /* 028 */
    BYTE                 args_data[0];   /* 030 copied argument data*/
};
C_ASSERT( offsetof(struct callback_stack_layout, sp) == 0x20 );
C_ASSERT( sizeof(struct callback_stack_layout) == 0x30 );

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static void igamecx_dump_vm_map( const char *tag )
{
    vm_address_t addr = 0;
    vm_size_t size = 0;
    vm_region_extended_info_data_t info;
    mach_msg_type_number_t cnt;
    mach_port_t obj;
    int count = 0;
    const int max_regions = 262144;
    unsigned long long total_mapped = 0, prev_end = 0, largest_gap = 0, largest_gap_at = 0;
    fprintf( stderr, "[iGameCX VM] === BEGIN %s ===\n", tag ? tag : "?" );
    while (count < max_regions)
    {
        cnt = VM_REGION_EXTENDED_INFO_COUNT;
        kern_return_t kr = vm_region_64( mach_task_self(), &addr, &size,
                                         VM_REGION_EXTENDED_INFO,
                                         (vm_region_info_t)&info, &cnt, &obj );
        if (kr != KERN_SUCCESS) break;
        char prot[4] = "---";
        if (info.protection & VM_PROT_READ)    prot[0] = 'r';
        if (info.protection & VM_PROT_WRITE)   prot[1] = 'w';
        if (info.protection & VM_PROT_EXECUTE) prot[2] = 'x';
        Dl_info di = {0};
        const char *mod = (dladdr( (void *)(uintptr_t)addr, &di ) && di.dli_fname)
                          ? di.dli_fname : "";
        fprintf( stderr,
                 "[iGameCX VM] %s %012llx-%012llx %10llu prot=%s tag=%u share=%u pages=%u %s\n",
                 tag ? tag : "?",
                 (unsigned long long)addr,
                 (unsigned long long)(addr + size),
                 (unsigned long long)size,
                 prot, (unsigned)info.user_tag,
                 (unsigned)info.share_mode,
                 (unsigned)info.pages_resident,
                 mod );
        if (prev_end && addr > prev_end && (addr - prev_end) > largest_gap)
        {
            largest_gap = addr - prev_end;
            largest_gap_at = prev_end;
        }
        total_mapped += (unsigned long long)size;
        prev_end = (unsigned long long)addr + (unsigned long long)size;
        addr += size;
        count++;
    }
    fprintf( stderr, "[iGameCX VM] %s SUMMARY regions=%d mapped=%llu MB "
                     "highest_end=0x%llx largest_free_gap=%llu MB at 0x%llx\n",
             tag ? tag : "?", count, total_mapped / (1024ull * 1024ull),
             prev_end, largest_gap / (1024ull * 1024ull), largest_gap_at );
    if (count >= max_regions)
        fprintf( stderr, "[iGameCX VM] 🔴 %s TRUNCATED at %d regions — THERE ARE MORE. "
                         "This listing stops at 0x%llx and says nothing above it.\n",
                 tag ? tag : "?", max_regions, prev_end );
    fprintf( stderr, "[iGameCX VM] === END %s (%d regions%s) ===\n",
             tag ? tag : "?", count, count >= max_regions ? ", TRUNCATED" : "" );
}

void igamecx_dump_vm_map_ext( const char *tag )
{
    igamecx_dump_vm_map( tag );
}

__attribute__((visibility("default")))
void igamecx_vm_window_report( const char *tag, unsigned long long win_start, unsigned long long win_end,
                               unsigned long long want, unsigned long long align_mask )
{
    vm_address_t addr = 0;
    vm_size_t size = 0;
    vm_region_extended_info_data_t info;
    mach_msg_type_number_t cnt;
    mach_port_t obj;
    int count = 0, in_count = 0;
    const int max_regions = 262144;
    unsigned long long prev_end = 0, total_mapped = 0, in_mapped = 0;
    unsigned long long gap_in = 0, gap_in_at = 0, gap_out = 0, gap_out_at = 0;
    unsigned long long in_free = 0;
    int fits = 0;

    while (count < max_regions)
    {
        cnt = VM_REGION_EXTENDED_INFO_COUNT;
        if (vm_region_64( mach_task_self(), &addr, &size, VM_REGION_EXTENDED_INFO,
                          (vm_region_info_t)&info, &cnt, &obj ) != KERN_SUCCESS) break;
        if (prev_end && (unsigned long long)addr > prev_end)
        {
            unsigned long long gs = prev_end, ge = (unsigned long long)addr, g = ge - gs;
            if (g > gap_out || g > gap_in)
            {
                unsigned long long cs = gs > win_start ? gs : win_start;
                unsigned long long ce = ge < win_end ? ge : win_end;
                if (ce > cs)
                {
                    unsigned long long cg = ce - cs;
                    in_free += cg;
                    if (cg >= want) fits++;
                    if (cg > gap_in) { gap_in = cg; gap_in_at = cs; }
                }
                if (g > gap_out && (gs >= win_end || ge <= win_start)) { gap_out = g; gap_out_at = gs; }
            }
            else if (prev_end >= win_start && (unsigned long long)addr <= win_end)
            {
                in_free += g;
                if (g >= want) fits++;
            }
        }
        total_mapped += (unsigned long long)size;
        if ((unsigned long long)addr >= win_start && (unsigned long long)addr < win_end)
        {
            in_mapped += (unsigned long long)size;
            in_count++;
        }
        prev_end = (unsigned long long)addr + (unsigned long long)size;
        addr += size;
        count++;
    }

    fprintf( stderr, "[iGameCX VM] %s TASK regions=%d%s mapped=%llu MB highest_end=0x%llx\n",
             tag, count, count >= max_regions ? " (TRUNCATED!)" : "",
             total_mapped / (1024ull*1024ull), prev_end );
    fprintf( stderr, "[iGameCX VM] %s WINDOW [0x%llx,0x%llx) regions=%d mapped=%llu MB free=%llu MB "
                     "largest_gap=%llu MB at 0x%llx gaps_fitting_0x%llx=%d\n",
             tag, win_start, win_end, in_count, in_mapped / (1024ull*1024ull),
             in_free / (1024ull*1024ull), gap_in / (1024ull*1024ull), gap_in_at, want, fits );
    fprintf( stderr, "[iGameCX VM] %s OUTSIDE largest_gap=%llu MB at 0x%llx\n",
             tag, gap_out / (1024ull*1024ull), gap_out_at );

    {
        unsigned long long top_addr[12] = {0}, top_size[12] = {0};
        unsigned top_tag[12] = {0};
        char top_mod[12][64];
        unsigned long long tag_bytes[256] = {0};
        unsigned tag_count[256] = {0};
        int i, j, n2 = 0;
        memset( top_mod, 0, sizeof(top_mod) );
        addr = (vm_address_t)win_start;
        while (n2 < max_regions)
        {
            cnt = VM_REGION_EXTENDED_INFO_COUNT;
            if (vm_region_64( mach_task_self(), &addr, &size, VM_REGION_EXTENDED_INFO,
                              (vm_region_info_t)&info, &cnt, &obj ) != KERN_SUCCESS) break;
            if ((unsigned long long)addr >= win_end) break;
            tag_bytes[info.user_tag & 0xff] += (unsigned long long)size;
            tag_count[info.user_tag & 0xff]++;
            if ((unsigned long long)size > top_size[11])
            {
                for (i = 0; i < 12; i++) if ((unsigned long long)size > top_size[i]) break;
                for (j = 11; j > i; j--)
                {
                    top_size[j] = top_size[j-1]; top_addr[j] = top_addr[j-1]; top_tag[j] = top_tag[j-1];
                    memcpy( top_mod[j], top_mod[j-1], sizeof(top_mod[0]) );
                }
                top_size[i] = (unsigned long long)size;
                top_addr[i] = (unsigned long long)addr;
                top_tag[i] = info.user_tag;
                {
                    Dl_info di = {0};
                    const char *m = (dladdr( (void *)(uintptr_t)addr, &di ) && di.dli_fname) ? di.dli_fname : "";
                    const char *b = strrchr( m, '/' );
                    snprintf( top_mod[i], sizeof(top_mod[0]), "%s", b ? b + 1 : m );
                }
            }
            addr += size;
            n2++;
        }
        for (i = 0; i < 12 && top_size[i]; i++)
            fprintf( stderr, "[iGameCX VM] %s WINDOW-TOP#%d 0x%llx size=%llu MB tag=%u %s\n",
                     tag, i + 1, top_addr[i], top_size[i] / (1024ull*1024ull), top_tag[i], top_mod[i] );
        for (i = 0; i < 256; i++)
            if (tag_bytes[i] >= 64ull * 1024ull * 1024ull || tag_count[i] >= 500)
                fprintf( stderr, "[iGameCX VM] %s WINDOW-TAG %d: %llu MB over %u region(s)\n",
                         tag, i, tag_bytes[i] / (1024ull*1024ull), tag_count[i] );
    }

    {
        unsigned long long bkt_bytes[28] = {0};
        unsigned bkt_count[28] = {0};
        int n3 = 0, b;
        addr = (vm_address_t)win_start;
        while (n3 < max_regions)
        {
            cnt = VM_REGION_EXTENDED_INFO_COUNT;
            if (vm_region_64( mach_task_self(), &addr, &size, VM_REGION_EXTENDED_INFO,
                              (vm_region_info_t)&info, &cnt, &obj ) != KERN_SUCCESS) break;
            if ((unsigned long long)addr >= win_end) break;
            for (b = 0; b < 27 && ((unsigned long long)1 << (b + 13)) < (unsigned long long)size; b++) {}
            bkt_bytes[b] += (unsigned long long)size;
            bkt_count[b]++;
            addr += size;
            n3++;
        }
        for (b = 0; b < 28; b++)
            if (bkt_count[b])
                fprintf( stderr, "[iGameCX VM] %s WINDOW-SIZE <=%lluKB: %u region(s) %llu MB\n",
                         tag, ((unsigned long long)1 << (b + 13)) / 1024ull, bkt_count[b],
                         bkt_bytes[b] / (1024ull*1024ull) );
    }

    {
        struct rlimit rl;
        if (!getrlimit( RLIMIT_AS, &rl ))
            fprintf( stderr, "[iGameCX VM] %s RLIMIT_AS cur=%llu max=%llu\n", tag,
                     (unsigned long long)rl.rlim_cur, (unsigned long long)rl.rlim_max );
        if (!getrlimit( RLIMIT_DATA, &rl ))
            fprintf( stderr, "[iGameCX VM] %s RLIMIT_DATA cur=%llu max=%llu\n", tag,
                     (unsigned long long)rl.rlim_cur, (unsigned long long)rl.rlim_max );
    }
    {
        task_vm_info_data_t vmi;
        mach_msg_type_number_t c = TASK_VM_INFO_COUNT;
        if (task_info( mach_task_self(), TASK_VM_INFO, (task_info_t)&vmi, &c ) == KERN_SUCCESS)
            fprintf( stderr, "[iGameCX VM] %s task_vm_info virtual=%llu MB phys_footprint=%llu MB "
                             "resident=%llu MB\n", tag,
                     (unsigned long long)vmi.virtual_size / (1024ull*1024ull),
                     (unsigned long long)vmi.phys_footprint / (1024ull*1024ull),
                     (unsigned long long)vmi.resident_size / (1024ull*1024ull) );
    }

    {
        unsigned long long spots[2] = { gap_in_at, gap_out_at };
        const char *names[2] = { "in-window", "outside" };
        unsigned long long sizes[2] = { gap_in, gap_out };
        int i;
        for (i = 0; i < 2; i++)
        {
            vm_address_t a;
            kern_return_t kr;
            if (sizes[i] < want) {
                fprintf( stderr, "[iGameCX VM] %s FIXED-probe %s SKIPPED (largest gap %llu MB < %llu bytes)\n",
                         tag, names[i], sizes[i] / (1024ull*1024ull), want );
                continue;
            }
            a = (vm_address_t)((spots[i] + align_mask) & ~align_mask);
            kr = vm_allocate( mach_task_self(), &a, (vm_size_t)want, VM_FLAGS_FIXED );
            fprintf( stderr, "[iGameCX VM] %s FIXED-probe %s at 0x%llx size=0x%llx -> kr=%d (%s)\n",
                     tag, names[i], (unsigned long long)a, want, (int)kr,
                     kr == KERN_SUCCESS ? "SUCCESS — the hole is usable; mmap(NULL) declined it" : "failed" );
            if (kr == KERN_SUCCESS) vm_deallocate( mach_task_self(), a, (vm_size_t)want );
        }
        {
            vm_address_t a = 0;
            kern_return_t kr = vm_allocate( mach_task_self(), &a, (vm_size_t)want, VM_FLAGS_ANYWHERE );
            fprintf( stderr, "[iGameCX VM] %s ANYWHERE-probe size=0x%llx -> kr=%d at 0x%llx%s\n",
                     tag, want, (int)kr, (unsigned long long)a,
                     kr == KERN_SUCCESS ? "" : "  (the kernel will not place it ANYWHERE either)" );
            if (kr == KERN_SUCCESS) vm_deallocate( mach_task_self(), a, (vm_size_t)want );
        }
    }
    fflush( stderr );
}

void igamecx_vm_summary( const char *tag )
{
    vm_address_t addr = 0;
    vm_size_t size = 0;
    vm_region_extended_info_data_t info;
    mach_msg_type_number_t cnt;
    mach_port_t obj;
    int count = 0;
    const int max_regions = 262144;
    unsigned long long total_mapped = 0, prev_end = 0, largest_gap = 0, largest_gap_at = 0;

    while (count < max_regions)
    {
        cnt = VM_REGION_EXTENDED_INFO_COUNT;
        if (vm_region_64( mach_task_self(), &addr, &size, VM_REGION_EXTENDED_INFO,
                          (vm_region_info_t)&info, &cnt, &obj ) != KERN_SUCCESS) break;
        if (prev_end && (unsigned long long)addr > prev_end &&
            ((unsigned long long)addr - prev_end) > largest_gap)
        {
            largest_gap = (unsigned long long)addr - prev_end;
            largest_gap_at = prev_end;
        }
        total_mapped += (unsigned long long)size;
        prev_end = (unsigned long long)addr + (unsigned long long)size;
        addr += size;
        count++;
    }
    fprintf( stderr, "[iGameCX VM] %s SUMMARY regions=%d%s mapped=%llu MB "
                     "highest_end=0x%llx largest_free_gap=%llu MB at 0x%llx\n",
             tag ? tag : "?", count, count >= max_regions ? " (TRUNCATED!)" : "",
             total_mapped / (1024ull * 1024ull), prev_end,
             largest_gap / (1024ull * 1024ull), largest_gap_at );
    fflush( stderr );
}
#endif

struct syscall_frame
{
    ULONG64               x[29];          /* 000 */
    ULONG64               fp;             /* 0e8 */
    ULONG64               lr;             /* 0f0 */
    ULONG64               sp;             /* 0f8 */
    ULONG64               pc;             /* 100 */
    ULONG                 cpsr;           /* 108 */
    ULONG                 restore_flags;  /* 10c */
    struct syscall_frame *prev_frame;     /* 110 */
    void                 *syscall_cfa;    /* 118 */
    ULONG                 syscall_id;     /* 120 */
    ULONG                 align;          /* 124 */
    ULONG                 fpcr;           /* 128 */
    ULONG                 fpsr;           /* 12c */
    NEON128               v[32];          /* 130 */
};

C_ASSERT( sizeof( struct syscall_frame ) == 0x330 );

#if defined(__APPLE__) && defined(__aarch64__)
static void trace_callback_exception_range( struct thread_data *data, const void *exception_stack );
static int callback_exception_copy_enabled(void);
static void traced_callback_exception_copy( struct thread_data *data, struct exc_stack_layout *stack,
                                           EXCEPTION_RECORD *rec, CONTEXT *context, unsigned int phase );
#endif


#define ESR_ELx_EC(esr)                 (((DWORD64)(esr) >> 26) & 0x3f)
#define ESR_ELx_EC_IABT_LOW             0x20
#define ESR_ELx_EC_IABT_CUR             0x21
#define ESR_ELx_EC_PC_ALIGN             0x22
#define ESR_ELx_EC_DABT_LOW             0x24
#define ESR_ELx_EC_DABT_CUR             0x25
#define ESR_ELx_EC_SOFTSTP_LOW          0x32
#define ESR_ELx_EC_SOFTSTP_CUR          0x33
#define ESR_ELx_EC_BRK64                0x3c
#define ESR_ELx_ISS_DABT_WNR(esr)       (((esr) >> 6) & 0x01)
#define ESR_ELx_ISS_BRK_COMMENT(esr)    ((esr) & 0xffff)
#define ESR_ELx_ISS_DFSC(esr)           ((esr) & 0x3f)
#define ESR_ELx_ISS_DFSC_ALIGN_FAULT    0x21

/***********************************************************************
 *           context_init_empty_xstate
 *
 * Initializes a context's CONTEXT_EX structure to point to an empty xstate buffer
 */
static inline void context_init_empty_xstate( CONTEXT *context, void *xstate_buffer )
{
    CONTEXT_EX *xctx;

    xctx = (CONTEXT_EX *)(context + 1);
    xctx->Legacy.Length = sizeof(CONTEXT);
    xctx->Legacy.Offset = -(LONG)sizeof(CONTEXT);
    xctx->XState.Length = 0;
    xctx->XState.Offset = (BYTE *)xstate_buffer - (BYTE *)xctx;
    xctx->All.Length = sizeof(CONTEXT) + xctx->XState.Offset + xctx->XState.Length;
    xctx->All.Offset = -(LONG)sizeof(CONTEXT);
}

void set_process_instrumentation_callback( void *callback )
{
    if (callback) FIXME( "Not supported.\n" );
}


/***********************************************************************
 *           syscall_frame_fixup_for_fastpath
 *
 * Fixes up the given syscall frame such that the syscall dispatcher
 * can return via the fast path if CONTEXT_INTEGER is set in
 * restore_flags.
 *
 * Clobbers the frame's X16 and X17 register values.
 */
static void syscall_frame_fixup_for_fastpath( struct syscall_frame *frame )
{
    frame->x[16] = frame->pc;
    frame->x[17] = frame->sp;
}

/***********************************************************************
 *           save_fpu
 *
 * Set the FPU context from a sigcontext.
 */
static BOOL save_fpu( NEON128 vregs[32], ULONG *fpcr, ULONG *fpsr, const ucontext_t *sigcontext )
{
#ifdef linux
    struct fpsimd_context *fp = get_fpsimd_context( sigcontext );

    if (!fp) return FALSE;
    *fpcr = fp->fpcr;
    *fpsr = fp->fpsr;
    memcpy( vregs, fp->vregs, 32 * sizeof(*vregs) );
    return TRUE;
#elif defined(__APPLE__)
    *fpcr = sigcontext->uc_mcontext->__ns.__fpcr;
    *fpsr = sigcontext->uc_mcontext->__ns.__fpsr;
    memcpy( vregs, sigcontext->uc_mcontext->__ns.__v, 32 * sizeof(*vregs) );
    return TRUE;
#else
    return FALSE;
#endif
}


/***********************************************************************
 *           restore_fpu
 *
 * Restore the FPU context to a sigcontext.
 */
static void restore_fpu( const CONTEXT *context, ucontext_t *sigcontext )
{
#ifdef linux
    struct fpsimd_context *fp = get_fpsimd_context( sigcontext );

    if (!fp) return;
    fp->fpcr = context->Fpcr;
    fp->fpsr = context->Fpsr;
    memcpy( fp->vregs, context->V, sizeof(fp->vregs) );
#elif defined(__APPLE__)
    sigcontext->uc_mcontext->__ns.__fpcr = context->Fpcr;
    sigcontext->uc_mcontext->__ns.__fpsr = context->Fpsr;
    memcpy( sigcontext->uc_mcontext->__ns.__v, context->V, sizeof(context->V) );
#endif
}


static int igx_ctx_trace(void)
{
    static int t = -1;
    if (t < 0) { const char *e = getenv( "IGAMECX_CTX_TRACE" ); t = (e && *e == '1'); }
    return t;
}
static unsigned int igx_ctx_zmask( const CONTEXT *context )
{
    unsigned int m = 0;
    int i;
    for (i = 19; i <= 28; i++) if (!context->X[i]) m |= 1u << (i - 19);
    if (!context->Fp) m |= 1u << 10;
    if (!context->Lr) m |= 1u << 11;
    return m;
}
static unsigned int igx_sig_zmask( const ucontext_t *sigcontext )
{
    unsigned int m = 0;
    int i;
    for (i = 19; i <= 28; i++) if (!REGn_sig( i, sigcontext )) m |= 1u << (i - 19);
    if (!FP_sig( sigcontext )) m |= 1u << 10;
    if (!LR_sig( sigcontext )) m |= 1u << 11;
    return m;
}
static void igx_ctx_log( const char *fmt, ... )
{
    char b[256];
    int n;
    va_list args;
    va_start( args, fmt );
    n = vsnprintf( b, sizeof(b), fmt, args );
    va_end( args );
    if (n > 0) { if (n > (int)sizeof(b)) n = sizeof(b); write( 2, b, n ); }
}
static void igx_ctx_apply_trace( const char *site, const CONTEXT *context )
{
    unsigned int m;
    if (!igx_ctx_trace()) return;
    m = igx_ctx_zmask( context );
    if (__builtin_popcount( m ) < 8) return;
    igx_ctx_log( "[iGameCX CTX-APPLY] site=%s tid=%04x zmask=0x%03x pc=%llx sp=%llx lr=%llx fp=%llx x0=%llx flags=0x%x\n",
                 site, (unsigned)GetCurrentThreadId(), m,
                 (unsigned long long)context->Pc, (unsigned long long)context->Sp,
                 (unsigned long long)context->Lr, (unsigned long long)context->Fp,
                 (unsigned long long)context->X[0], (unsigned)context->ContextFlags );
}
static void igx_ctx_entry_trace( const char *site, const ucontext_t *sigcontext, int always )
{
    unsigned int m;
    stack_t ss;
    if (!igx_ctx_trace()) return;
    m = igx_sig_zmask( sigcontext );
    if (!always && __builtin_popcount( m ) < 8) return;
    ss.ss_flags = -1;
    sigaltstack( NULL, &ss );
    igx_ctx_log( "[iGameCX CTX-ENTRY] site=%s tid=%04x zmask=0x%03x pc=%llx sp=%llx lr=%llx in_sc=%d ss=0x%x\n",
                 site, (unsigned)GetCurrentThreadId(), m,
                 (unsigned long long)PC_sig( sigcontext ), (unsigned long long)SP_sig( sigcontext ),
                 (unsigned long long)LR_sig( sigcontext ),
                 is_inside_syscall( get_thread_data(), SP_sig( sigcontext ) ), (unsigned)ss.ss_flags );
}

static inline struct thread_data *init_handler( ucontext_t *sigcontext )
{
#ifdef __APPLE__
    if (os_custom_x18_abi_enabled())
    {
        os_set_custom_x18_abi_enabled( false );
        sigcontext->uc_link = (void *)((uintptr_t)sigcontext->uc_link | 0x1);
    }
#endif
    return get_thread_data();
}


/***********************************************************************
 *           leave_handler
 */
static inline void leave_handler( struct thread_data *data, ucontext_t *sigcontext )
{
#ifdef __APPLE__
    if (!is_inside_signal_stack( data, (void *)SP_sig(sigcontext )) &&
        !is_inside_syscall( data, SP_sig(sigcontext )))
    {
        os_set_custom_x18_abi_enabled( true );
    }
    else
    {
        /* Could be returning to PE or not: restore the x18 ABI state from when the signal was raised. */
        if ((uintptr_t)sigcontext->uc_link & 0x1)
            os_set_custom_x18_abi_enabled( true );
    }
    sigcontext->uc_link = (void *)((uintptr_t)sigcontext->uc_link & ~0x1);
#endif
}


/***********************************************************************
 *           save_context
 *
 * Set the register values from a sigcontext.
 */
static void save_context( CONTEXT *context, const ucontext_t *sigcontext )
{
    DWORD i;

    context->ContextFlags = CONTEXT_FULL | CONTEXT_ARM64_X18;
    context->Fp   = FP_sig(sigcontext);     /* Frame pointer */
    context->Lr   = LR_sig(sigcontext);     /* Link register */
    context->Sp   = SP_sig(sigcontext);     /* Stack pointer */
    context->Pc   = PC_sig(sigcontext);     /* Program Counter */
    context->Cpsr = PSTATE_sig(sigcontext) & cpsr_user_mask; /* Current State Register */
    for (i = 0; i <= 28; i++) context->X[i] = REGn_sig( i, sigcontext );
    if (save_fpu( context->V, &context->Fpcr, &context->Fpsr, sigcontext ))
        context->ContextFlags |= CONTEXT_FLOATING_POINT;
}


/***********************************************************************
 *           restore_context
 *
 * Build a sigcontext from the register values.
 */
static void restore_context( struct thread_data *data, const CONTEXT *context, ucontext_t *sigcontext )
{
    DWORD i;

    igx_ctx_apply_trace( "restore_context", context );

    FP_sig(sigcontext)     = context->Fp;   /* Frame pointer */
    LR_sig(sigcontext)     = context->Lr;   /* Link register */
    PSTATE_sig(sigcontext) = (PSTATE_sig(sigcontext) & ~cpsr_user_mask) | (context->Cpsr & cpsr_user_mask);
    for (i = 0; i <= 28; i++) REGn_sig( i, sigcontext ) = context->X[i];
    restore_fpu( context, sigcontext );
    leave_handler( data, sigcontext );
}


/***********************************************************************
 *           signal_set_full_context
 */
NTSTATUS signal_set_full_context( CONTEXT *context )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    struct arm64_thread_data *arm64_data = arm64_thread_data( data );
    CHPE_V2_CPU_AREA_INFO *cpu_area = data->teb->ChpeV2CpuAreaInfo;
    NTSTATUS status;

    if (arm64_data->suspend_pending && !cpu_area->InSyscallCallback && !cpu_area->InSimulation)
    {
        sigset_t old_set;
        pthread_sigmask( SIG_BLOCK, &server_block_set, &old_set );
        *cpu_area->SuspendDoorbell = 0;
        arm64_data->suspend_pending = FALSE;
        wait_suspend( context );
        status = NtSetContextThread( GetCurrentThread(), context );
        pthread_sigmask( SIG_SETMASK, &old_set, NULL );
    }
    else status = NtSetContextThread( GetCurrentThread(), context );

    if (!status && (context->ContextFlags & CONTEXT_INTEGER) == CONTEXT_INTEGER)
        frame->restore_flags |= CONTEXT_INTEGER;
    return status;
}


/***********************************************************************
 *              get_native_context
 */
void *get_native_context( CONTEXT *context )
{
    return context;
}


/***********************************************************************
 *              get_wow_context
 */
void *get_wow_context( CONTEXT *context )
{
    return get_cpu_area( get_thread_data(), main_image_info.Machine );
}


/***********************************************************************
 *           set_frame_pc
 */
static void set_frame_pc( struct syscall_frame *frame, ULONG64 pc )
{
    frame->pc = pc;
    if (is_emulated_code( frame->pc )) frame->restore_flags |= RESTORE_FLAGS_EMULATION;
    else frame->restore_flags &= ~RESTORE_FLAGS_EMULATION;
}


/***********************************************************************
 *              NtSetContextThread  (NTDLL.@)
 *              ZwSetContextThread  (NTDLL.@)
 */
NTSTATUS WINAPI NtSetContextThread( HANDLE handle, const CONTEXT *context )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    NTSTATUS ret = STATUS_SUCCESS;
    BOOL self = (handle == GetCurrentThread());
    DWORD flags = context->ContextFlags & ~CONTEXT_ARM64;

    if (self && !frame) return STATUS_ACCESS_DENIED;
    if (self && (flags & CONTEXT_DEBUG_REGISTERS)) self = FALSE;

    if (!self)
    {
        ret = set_thread_context( handle, context, &self, IMAGE_FILE_MACHINE_ARM64 );
        if (ret || !self) return ret;
    }

    if (flags & CONTEXT_INTEGER)
    {
        if (igx_ctx_trace())
        {
            unsigned int m = igx_ctx_zmask( context );
            char onstack;
            if (__builtin_popcount( m ) >= 8)
                igx_ctx_log( "[iGameCX CTX-APPLY] site=NtSetContextThread(self) tid=%04x zmask=0x%03x pc=%llx sp=%llx lr=%llx frame=%p natsp=%p flags=0x%x\n",
                             (unsigned)GetCurrentThreadId(), m,
                             (unsigned long long)context->Pc, (unsigned long long)context->Sp,
                             (unsigned long long)context->Lr, (void *)frame, (void *)&onstack,
                             (unsigned)context->ContextFlags );
        }
        memcpy( frame->x, context->X, sizeof(context->X[0]) * 18 );
        /* skip x18 */
        memcpy( frame->x + 19, context->X + 19, sizeof(context->X[0]) * 10 );
    }
    if (flags & CONTEXT_CONTROL)
    {
        frame->fp    = context->Fp;
        frame->lr    = context->Lr;
        frame->sp    = context->Sp;
        frame->cpsr  = context->Cpsr & cpsr_user_mask;
        set_frame_pc( frame, context->Pc );
    }
    if (flags & (CONTEXT_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_LOW))
    {
        frame->fpcr = context->Fpcr;
        frame->fpsr = context->Fpsr;
        memcpy( frame->v, context->V, 16 * sizeof(frame->v[0]) );
    }
    if (flags & (CONTEXT_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_HIGH))
    {
        memcpy( &frame->v[16], &context->V[16], 16 * sizeof(frame->v[0]) );
    }
    if (flags & CONTEXT_ARM64_X18)
    {
        frame->x[18] = context->X[18];
    }
    if (flags & CONTEXT_DEBUG_REGISTERS) FIXME( "debug registers not supported\n" );
    frame->restore_flags |= flags & ~CONTEXT_INTEGER;
    return STATUS_SUCCESS;
}


/***********************************************************************
 *              NtGetContextThread  (NTDLL.@)
 *              ZwGetContextThread  (NTDLL.@)
 */
NTSTATUS WINAPI NtGetContextThread( HANDLE handle, CONTEXT *context )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    DWORD needed_flags = context->ContextFlags & ~CONTEXT_ARM64;
    BOOL self = (handle == GetCurrentThread());

    if (!self)
    {
        NTSTATUS ret = get_thread_context( handle, context, &self, IMAGE_FILE_MACHINE_ARM64 );
        if (ret || !self) return ret;
    }
    else if (!frame) return STATUS_ACCESS_DENIED;

    if (needed_flags & CONTEXT_INTEGER)
    {
        memcpy( context->X, frame->x, sizeof(context->X[0]) * 18 );
        /* skip x18 */
        memcpy( context->X + 19, frame->x + 19, sizeof(context->X[0]) * 10 );
        context->ContextFlags |= CONTEXT_INTEGER;
    }
    if (needed_flags & CONTEXT_CONTROL)
    {
        context->Fp   = frame->fp;
        context->Lr   = frame->lr;
        context->Sp   = frame->sp;
        context->Pc   = frame->pc;
        context->Cpsr = frame->cpsr;
        context->ContextFlags |= CONTEXT_CONTROL;
    }
    if (needed_flags & (CONTEXT_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_LOW))
    {
        context->Fpcr = frame->fpcr;
        context->Fpsr = frame->fpsr;
        memcpy( context->V, frame->v, 16 * sizeof(context->V[0]) );
        context->ContextFlags |= CONTEXT_ARM64 | (needed_flags & (CONTEXT_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_LOW));
    }
    if (needed_flags & (CONTEXT_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_HIGH))
    {
        memcpy( &context->V[16], &frame->v[16], 16 * sizeof(frame->v[0]) );
        context->ContextFlags |= CONTEXT_ARM64 | (needed_flags & CONTEXT_ARM64_FLOATING_POINT_HIGH);
    }
    if (needed_flags & CONTEXT_ARM64_X18)
    {
        context->X[18] = frame->x[18];
        context->ContextFlags |= CONTEXT_ARM64_X18;
    }
    if (needed_flags & CONTEXT_DEBUG_REGISTERS) FIXME( "debug registers not supported\n" );
    set_context_exception_reporting_flags( &context->ContextFlags, CONTEXT_SERVICE_ACTIVE );
    return STATUS_SUCCESS;
}


/***********************************************************************
 *              set_thread_wow64_context
 */
NTSTATUS set_thread_wow64_context( HANDLE handle, const void *ctx, ULONG size )
{
    BOOL self = (handle == GetCurrentThread());
    struct thread_data *data = get_thread_data();
    USHORT machine;
    void *frame;

    switch (size)
    {
    case sizeof(I386_CONTEXT): machine = IMAGE_FILE_MACHINE_I386; break;
    case sizeof(ARM_CONTEXT): machine = IMAGE_FILE_MACHINE_ARMNT; break;
    default: return STATUS_INFO_LENGTH_MISMATCH;
    }

    if (machine == IMAGE_FILE_MACHINE_I386)
    {
        const I386_CONTEXT *context = ctx;
        if ((context->ContextFlags & CONTEXT_I386_DEBUG_REGISTERS) == CONTEXT_I386_DEBUG_REGISTERS && (context->Dr7 & 0xff))
        {
            ERR( "iGameCX: hardware breakpoints are not supported (Dr7 %x)\n", (unsigned int)context->Dr7 );
            return STATUS_NOT_SUPPORTED;
        }
    }

    if (!self)
    {
        NTSTATUS ret = set_thread_context( handle, ctx, &self, machine );
        if (ret || !self) return ret;
    }

    if (!(frame = get_cpu_area( data, machine ))) return STATUS_INVALID_PARAMETER;

    switch (machine)
    {
    case IMAGE_FILE_MACHINE_I386:
    {
        I386_CONTEXT *wow_frame = frame;
        const I386_CONTEXT *context = ctx;
        DWORD flags = context->ContextFlags & ~CONTEXT_i386;

        if (flags & CONTEXT_I386_INTEGER)
        {
            wow_frame->Eax = context->Eax;
            wow_frame->Ebx = context->Ebx;
            wow_frame->Ecx = context->Ecx;
            wow_frame->Edx = context->Edx;
            wow_frame->Esi = context->Esi;
            wow_frame->Edi = context->Edi;
        }
        if (flags & CONTEXT_I386_CONTROL)
        {
            WOW64_CPURESERVED *cpu = data->teb->TlsSlots[WOW64_TLS_CPURESERVED];

            wow_frame->Esp    = context->Esp;
            wow_frame->Ebp    = context->Ebp;
            wow_frame->Eip    = context->Eip;
            wow_frame->EFlags = context->EFlags;
            wow_frame->SegCs  = context->SegCs;
            wow_frame->SegSs  = context->SegSs;
            cpu->Flags |= WOW64_CPURESERVED_FLAG_RESET_STATE;
        }
        if (flags & CONTEXT_I386_SEGMENTS)
        {
            wow_frame->SegDs = context->SegDs;
            wow_frame->SegEs = context->SegEs;
            wow_frame->SegFs = context->SegFs;
            wow_frame->SegGs = context->SegGs;
        }
        if (flags & CONTEXT_I386_DEBUG_REGISTERS)
        {
            wow_frame->Dr0 = context->Dr0;
            wow_frame->Dr1 = context->Dr1;
            wow_frame->Dr2 = context->Dr2;
            wow_frame->Dr3 = context->Dr3;
            wow_frame->Dr6 = context->Dr6;
            wow_frame->Dr7 = context->Dr7;
        }
        if (flags & CONTEXT_I386_EXTENDED_REGISTERS)
        {
            memcpy( &wow_frame->ExtendedRegisters, context->ExtendedRegisters, sizeof(context->ExtendedRegisters) );
        }
        if (flags & CONTEXT_I386_FLOATING_POINT)
        {
            memcpy( &wow_frame->FloatSave, &context->FloatSave, sizeof(context->FloatSave) );
        }
        if (flags & CONTEXT_I386_XSTATE)
        {
            CONTEXT_EX *xctx = (CONTEXT_EX *)(context + 1);
            CONTEXT_EX *wow_xctx = (CONTEXT_EX *)(wow_frame + 1);
            XSTATE *xs = (XSTATE *)((char *)xctx + xctx->XState.Offset);
            XSTATE *wow_xs = (XSTATE *)((char *)wow_xctx + wow_xctx->XState.Offset);

            if (xs->Mask & XSTATE_MASK_AVX)
            {
                wow_xs->Mask = XSTATE_MASK_AVX;
                wow_xs->YmmContext = xs->YmmContext;
            }
            else wow_xs->Mask = 0;
        }
        break;
    }

    case IMAGE_FILE_MACHINE_ARMNT:
    {
        ARM_CONTEXT *wow_frame = frame;
        const ARM_CONTEXT *context = ctx;
        DWORD flags = context->ContextFlags & ~CONTEXT_ARM;

        if (flags & CONTEXT_INTEGER)
        {
            wow_frame->R0  = context->R0;
            wow_frame->R1  = context->R1;
            wow_frame->R2  = context->R2;
            wow_frame->R3  = context->R3;
            wow_frame->R4  = context->R4;
            wow_frame->R5  = context->R5;
            wow_frame->R6  = context->R6;
            wow_frame->R7  = context->R7;
            wow_frame->R8  = context->R8;
            wow_frame->R9  = context->R9;
            wow_frame->R10 = context->R10;
            wow_frame->R11 = context->R11;
            wow_frame->R12 = context->R12;
        }
        if (flags & CONTEXT_CONTROL)
        {
            wow_frame->Sp = context->Sp;
            wow_frame->Lr = context->Lr;
            wow_frame->Pc = context->Pc & ~1;
            wow_frame->Cpsr = context->Cpsr;
            if (context->Cpsr & 0x20) wow_frame->Pc |= 1; /* thumb */
        }
        if (flags & CONTEXT_FLOATING_POINT)
        {
            wow_frame->Fpscr = context->Fpscr;
            memcpy( wow_frame->D, context->D, sizeof(context->D) );
        }
        break;
    }

    }
    return STATUS_SUCCESS;
}


/***********************************************************************
 *              get_thread_wow64_context
 */
NTSTATUS get_thread_wow64_context( HANDLE handle, void *ctx, ULONG size )
{
    BOOL self = (handle == GetCurrentThread());
    struct thread_data *data = get_thread_data();
    USHORT machine;
    void *frame;

    switch (size)
    {
    case sizeof(I386_CONTEXT): machine = IMAGE_FILE_MACHINE_I386; break;
    case sizeof(ARM_CONTEXT): machine = IMAGE_FILE_MACHINE_ARMNT; break;
    default: return STATUS_INFO_LENGTH_MISMATCH;
    }

    if (!self)
    {
        NTSTATUS ret = get_thread_context( handle, ctx, &self, machine );
        if (ret || !self) return ret;
    }

    if (!(frame = get_cpu_area( data, machine ))) return STATUS_INVALID_PARAMETER;

    switch (machine)
    {
    case IMAGE_FILE_MACHINE_I386:
    {
        I386_CONTEXT *wow_frame = frame, *context = ctx;
        DWORD needed_flags = context->ContextFlags & ~CONTEXT_i386;

        if (needed_flags & CONTEXT_I386_INTEGER)
        {
            context->Eax = wow_frame->Eax;
            context->Ebx = wow_frame->Ebx;
            context->Ecx = wow_frame->Ecx;
            context->Edx = wow_frame->Edx;
            context->Esi = wow_frame->Esi;
            context->Edi = wow_frame->Edi;
            context->ContextFlags |= CONTEXT_I386_INTEGER;
        }
        if (needed_flags & CONTEXT_I386_CONTROL)
        {
            context->Esp    = wow_frame->Esp;
            context->Ebp    = wow_frame->Ebp;
            context->Eip    = wow_frame->Eip;
            context->EFlags = wow_frame->EFlags;
            context->SegCs  = wow_frame->SegCs;
            context->SegSs  = wow_frame->SegSs;
            context->ContextFlags |= CONTEXT_I386_CONTROL;
        }
        if (needed_flags & CONTEXT_I386_SEGMENTS)
        {
            context->SegDs = wow_frame->SegDs;
            context->SegEs = wow_frame->SegEs;
            context->SegFs = wow_frame->SegFs;
            context->SegGs = wow_frame->SegGs;
            context->ContextFlags |= CONTEXT_I386_SEGMENTS;
        }
        if (needed_flags & CONTEXT_I386_EXTENDED_REGISTERS)
        {
            memcpy( context->ExtendedRegisters, &wow_frame->ExtendedRegisters, sizeof(context->ExtendedRegisters) );
            context->ContextFlags |= CONTEXT_I386_EXTENDED_REGISTERS;
        }
        if (needed_flags & CONTEXT_I386_FLOATING_POINT)
        {
            memcpy( &context->FloatSave, &wow_frame->FloatSave, sizeof(context->FloatSave) );
            context->ContextFlags |= CONTEXT_I386_FLOATING_POINT;
        }
        if (needed_flags & CONTEXT_I386_DEBUG_REGISTERS)
        {
            context->Dr0 = wow_frame->Dr0;
            context->Dr1 = wow_frame->Dr1;
            context->Dr2 = wow_frame->Dr2;
            context->Dr3 = wow_frame->Dr3;
            context->Dr6 = wow_frame->Dr6;
            context->Dr7 = wow_frame->Dr7;
        }
        if (needed_flags & CONTEXT_I386_XSTATE)
        {
            CONTEXT_EX *xctx = (CONTEXT_EX *)(context + 1);
            CONTEXT_EX *wow_xctx = (CONTEXT_EX *)(wow_frame + 1);
            XSTATE *xs = (XSTATE *)((char *)xctx + xctx->XState.Offset);
            XSTATE *wow_xs = (XSTATE *)((char *)wow_xctx + wow_xctx->XState.Offset);

            if (xctx->XState.Length < sizeof(XSAVE_AREA_HEADER) || xctx->XState.Length > sizeof(XSTATE))
                return STATUS_INVALID_PARAMETER;

            xs->Mask &= XSTATE_MASK_AVX;
            xs->CompactionMask = 0;
            memset( xs->Reserved, 0, sizeof(xs->Reserved) );
            if (xs->Mask)
            {
                if (xctx->XState.Length < sizeof(XSTATE)) return STATUS_BUFFER_OVERFLOW;
                if (wow_xs->Mask & XSTATE_MASK_AVX) xs->YmmContext = wow_xs->YmmContext;
                else memset( &xs->YmmContext, 0, sizeof(xs->YmmContext) );
            }
            context->ContextFlags |= CONTEXT_I386_XSTATE;
        }
        set_context_exception_reporting_flags( &context->ContextFlags, CONTEXT_SERVICE_ACTIVE );
        break;
    }

    case IMAGE_FILE_MACHINE_ARMNT:
    {
        ARM_CONTEXT *wow_frame = frame, *context = ctx;
        DWORD needed_flags = context->ContextFlags & ~CONTEXT_ARM;

        if (needed_flags & CONTEXT_INTEGER)
        {
            context->R0  = wow_frame->R0;
            context->R1  = wow_frame->R1;
            context->R2  = wow_frame->R2;
            context->R3  = wow_frame->R3;
            context->R4  = wow_frame->R4;
            context->R5  = wow_frame->R5;
            context->R6  = wow_frame->R6;
            context->R7  = wow_frame->R7;
            context->R8  = wow_frame->R8;
            context->R9  = wow_frame->R9;
            context->R10 = wow_frame->R10;
            context->R11 = wow_frame->R11;
            context->R12 = wow_frame->R12;
            context->ContextFlags |= CONTEXT_INTEGER;
        }
        if (needed_flags & CONTEXT_CONTROL)
        {
            context->Sp   = wow_frame->Sp;
            context->Lr   = wow_frame->Lr;
            context->Pc   = wow_frame->Pc;
            context->Cpsr = wow_frame->Cpsr;
            context->ContextFlags |= CONTEXT_CONTROL;
        }
        if (needed_flags & CONTEXT_FLOATING_POINT)
        {
            context->Fpscr = wow_frame->Fpscr;
            memcpy( context->D, wow_frame->D, sizeof(wow_frame->D) );
            context->ContextFlags |= CONTEXT_FLOATING_POINT;
        }
        set_context_exception_reporting_flags( &context->ContextFlags, CONTEXT_SERVICE_ACTIVE );
        break;
    }

    }
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           setup_raise_exception
 */
static void setup_raise_exception( struct thread_data *data, ucontext_t *sigcontext,
                                   EXCEPTION_RECORD *rec, CONTEXT *context )
{
    CHPE_V2_CPU_AREA_INFO *chpe = data->teb->ChpeV2CpuAreaInfo;
    struct exc_stack_layout *stack;
    void *stack_ptr = (void *)(SP_sig(sigcontext) & ~15);

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (g_igamecx_signal_frame_bias != 0) {
        stack_ptr = igamecx_get_safe_exception_sp(sigcontext, stack_ptr,
                        sizeof(struct exc_stack_layout),
                        g_igamecx_signal_frame_bias_guard);
    }
#endif

    igamecx_dump_sigctx("setup_raise_exception ENTRY", sigcontext);

    if (!chpe || !chpe->InSimulation)
    {
        NTSTATUS status = send_debug_event( data, rec, context, TRUE );
        if (status == DBG_CONTINUE || status == DBG_EXCEPTION_HANDLED)
        {
            restore_context( data, context, sigcontext );
            return;
        }
    }

    /* fix up instruction pointer in context for EXCEPTION_BREAKPOINT */
    if (rec->ExceptionCode == EXCEPTION_BREAKPOINT) context->Pc -= 4;

    stack = virtual_setup_exception( data, stack_ptr, sizeof(*stack), rec );
#if defined(__APPLE__) && defined(__aarch64__)
    trace_callback_exception_range( data, stack );
#endif
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    igamecx_dump_overlap_map("setup_raise_exception POST-ALLOC",
        sigcontext, sigcontext->uc_mcontext,
        (void *)SP_sig(sigcontext), stack, sizeof(*stack), (void *)&stack);
#endif
#if defined(__APPLE__) && defined(__aarch64__)
    if (callback_exception_copy_enabled())
        traced_callback_exception_copy( data, stack, rec, context, 0 );
    else
#endif
    {
        stack->rec = *rec;
        stack->context = *context;
        context_init_empty_xstate( &stack->context, stack->redzone );
    }

    igamecx_dump_sigctx("setup_raise_exception PRE-SP-WRITE", sigcontext);

    SP_sig(sigcontext) = (ULONG_PTR)stack;
    PC_sig(sigcontext) = (ULONG_PTR)pKiUserExceptionDispatcher;
    REGn_sig(18, sigcontext) = (ULONG_PTR)NtCurrentTeb();
}


static void setup_exception( ucontext_t *sigcontext, EXCEPTION_RECORD *rec )
{
    CONTEXT context;

    igamecx_dump_sigctx("setup_exception ENTRY", sigcontext);

    rec->ExceptionAddress = (void *)PC_sig(sigcontext);
    save_context( &context, sigcontext );
    setup_raise_exception( get_thread_data(), sigcontext, rec, &context );
}


/***********************************************************************
 *           call_user_apc_dispatcher
 */
NTSTATUS call_user_apc_dispatcher( CONTEXT *context, unsigned int flags, ULONG_PTR arg1, ULONG_PTR arg2, ULONG_PTR arg3,
                                   PNTAPCFUNC func, NTSTATUS status )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    ULONG64 sp = context ? context->Sp : frame->sp;
    struct apc_stack_layout *stack;

    if (flags) FIXME( "flags %#x are not supported.\n", flags );

    sp &= ~15;
    stack = (struct apc_stack_layout *)sp - 1;
    if (context)
    {
        memmove( &stack->context, context, sizeof(stack->context) );
        NtSetContextThread( GetCurrentThread(), &stack->context );
    }
    else
    {
        stack->context.ContextFlags = CONTEXT_FULL;
        NtGetContextThread( GetCurrentThread(), &stack->context );
        stack->context.X0 = status;
    }
    stack->func      = func;
    stack->args[0]   = arg1;
    stack->args[1]   = arg2;
    stack->args[2]   = arg3;
    stack->alertable = TRUE;

    frame->sp = (ULONG64)stack;
    set_frame_pc( frame, (ULONG64)pKiUserApcDispatcher );
    frame->restore_flags |= CONTEXT_CONTROL;
    syscall_frame_fixup_for_fastpath( frame );
    return status;
}


/***********************************************************************
 *           call_raise_user_exception_dispatcher
 */
void call_raise_user_exception_dispatcher( struct thread_data *data )
{
    set_frame_pc( get_syscall_frame(data), (UINT64)pKiRaiseUserExceptionDispatcher );
}


/***********************************************************************
 *           call_user_exception_dispatcher
 */
NTSTATUS call_user_exception_dispatcher( struct thread_data *data, EXCEPTION_RECORD *rec, CONTEXT *context )
{
    struct syscall_frame *frame = get_syscall_frame( data );
    struct exc_stack_layout *stack;
    NTSTATUS status = NtSetContextThread( GetCurrentThread(), context );

    if (status) return status;
    stack = (struct exc_stack_layout *)(context->Sp & ~15) - 1;
#if defined(__APPLE__) && defined(__aarch64__)
    if (callback_exception_copy_enabled())
        traced_callback_exception_copy( data, stack, rec, context, 1 );
    else
#endif
    {
        memmove( &stack->context, context, sizeof(*context) );
        memmove( &stack->rec, rec, sizeof(*rec) );
        context_init_empty_xstate( &stack->context, stack->redzone );
    }

    set_frame_pc( frame, (ULONG64)pKiUserExceptionDispatcher );
    frame->sp = (ULONG64)stack;
    frame->restore_flags |= CONTEXT_CONTROL;
    syscall_frame_fixup_for_fastpath( frame );
    return status;
}


/***********************************************************************
 *           call_user_mode_callback
 */
extern NTSTATUS call_user_mode_callback( ULONG64 user_sp, void **ret_ptr, ULONG *ret_len,
                                         void *func, TEB *teb );
__ASM_GLOBAL_FUNC( call_user_mode_callback,
                   "stp x29, x30, [sp,#-0xd0]!\n\t"
                   __ASM_CFI(".cfi_def_cfa_offset 0xd0\n\t")
                   __ASM_CFI(".cfi_offset 29,-0xd0\n\t")
                   __ASM_CFI(".cfi_offset 30,-0xc8\n\t")
                   "mov x29, sp\n\t"
                   __ASM_CFI(".cfi_def_cfa_register 29\n\t")
                   "stp x19, x20, [x29, #0x10]\n\t"
                   __ASM_CFI(".cfi_rel_offset 19,0x10\n\t")
                   __ASM_CFI(".cfi_rel_offset 20,0x18\n\t")
                   "stp x21, x22, [x29, #0x20]\n\t"
                   __ASM_CFI(".cfi_rel_offset 21,0x20\n\t")
                   __ASM_CFI(".cfi_rel_offset 22,0x28\n\t")
                   "stp x23, x24, [x29, #0x30]\n\t"
                   __ASM_CFI(".cfi_rel_offset 23,0x30\n\t")
                   __ASM_CFI(".cfi_rel_offset 24,0x38\n\t")
                   "stp x25, x26, [x29, #0x40]\n\t"
                   __ASM_CFI(".cfi_rel_offset 25,0x40\n\t")
                   __ASM_CFI(".cfi_rel_offset 26,0x48\n\t")
                   "stp x27, x28, [x29, #0x50]\n\t"
                   __ASM_CFI(".cfi_rel_offset 27,0x50\n\t")
                   __ASM_CFI(".cfi_rel_offset 28,0x58\n\t")
                   "stp d8,  d9,  [x29, #0x60]\n\t"
                   "stp d10, d11, [x29, #0x70]\n\t"
                   "stp d12, d13, [x29, #0x80]\n\t"
                   "stp d14, d15, [x29, #0x90]\n\t"
                   "stp x1, x2, [x29, #0xa0]\n\t" /* ret_ptr, ret_len */
#ifdef __APPLE__
                   "mov x20, x0\n\t"
                   "mov x21, x3\n\t"
                   "mov x22, x4\n\t"
                   "mov x0, #1\n\t"
                   "bl " __ASM_NAME("igx_os_set_custom_x18_abi_enabled") "\n\t"
                   "mov x4,  x22\n\t"
                   "mov x3,  x21\n\t"
                   "mov x0,  x20\n\t"
#endif
                   "mov x18, x4\n\t"              /* teb */
                   "mrs x1, fpcr\n\t"
                   "mrs x2, fpsr\n\t"
                   "bfi x1, x2, #0, #32\n\t"
                   "ldr x2, [x18]\n\t"            /* teb->Tib.ExceptionList */
                   "stp x1, x2, [x29, #0xb0]\n\t"

                   "ldr x7, [x18, #0x378]\n\t"    /* thread_data->syscall_frame */
                   "sub x1, sp, #0x330\n\t"       /* sizeof(struct syscall_frame) */
                   "str x1, [x18, #0x378]\n\t"    /* thread_data->syscall_frame */
                   "add x8, x29, #0xd0\n\t"
                   "stp x7, x8, [x1, #0x110]\n\t" /* frame->prev_frame,syscall_cfa */
                   "ldr w11, [x18, #0x380]\n\t"   /* thread_data->syscall_trace */
                   "cbnz x11, 2f\n\t"
                   /* switch to user stack */
                   "1:mov sp, x0\n\t"             /* user_sp */
                   __ASM_LOCAL_LABEL("call_user_mode_callback_user_stack") ":\n\t"
                   "br x3\n"
                   "2:\tmov x19, x18\n\t"         /* teb */
                   "mov x20, x0\n\t"              /* user_sp */
                   "mov x21, x3\n\t"              /* func */
                   "mov sp, x1\n\t"
                   "ldr x1, [x20]\n\t"            /* args */
                   "ldp w2, w0, [x20, #8]\n\t"    /* len, id */
                   "str x0, [x29, #0xc0]\n\t"     /* id */
                   "bl " __ASM_NAME("trace_usercall") "\n\t"
                   "mov x18, x19\n\t"             /* teb */
                   "mov x0, x20\n\t"              /* user_sp */
                   "mov x3, x21\n\t"
                   "b 1b" )


/***********************************************************************
 *           user_mode_callback_return
 */
extern void DECLSPEC_NORETURN user_mode_callback_return( void *ret_ptr, ULONG ret_len,
                                                         NTSTATUS status, TEB *teb );
__ASM_GLOBAL_FUNC( user_mode_callback_return,
                   "ldr x4, [x3, #0x378]\n\t"     /* thread_data->syscall_frame */
                   "ldp x5, x29, [x4,#0x110]\n\t" /* prev_frame,syscall_cfa */
                   "str x5, [x3, #0x378]\n\t"     /* thread_data->syscall_frame */
                   "sub x29, x29, #0xd0\n\t"
                   __ASM_CFI(".cfi_def_cfa_register 29\n\t")
                   __ASM_CFI(".cfi_rel_offset 29,0x00\n\t")
                   __ASM_CFI(".cfi_rel_offset 30,0x08\n\t")
                   __ASM_CFI(".cfi_rel_offset 19,0x10\n\t")
                   __ASM_CFI(".cfi_rel_offset 20,0x18\n\t")
                   __ASM_CFI(".cfi_rel_offset 21,0x20\n\t")
                   __ASM_CFI(".cfi_rel_offset 22,0x28\n\t")
                   __ASM_CFI(".cfi_rel_offset 23,0x30\n\t")
                   __ASM_CFI(".cfi_rel_offset 24,0x38\n\t")
                   __ASM_CFI(".cfi_rel_offset 25,0x40\n\t")
                   __ASM_CFI(".cfi_rel_offset 26,0x48\n\t")
                   __ASM_CFI(".cfi_rel_offset 27,0x50\n\t")
                   __ASM_CFI(".cfi_rel_offset 28,0x58\n\t")
                   "ldp x5, x6, [x29, #0xb0]\n\t"
                   "str x6, [x3]\n\t"             /* teb->Tib.ExceptionList */
                   "msr fpcr, x5\n\t"
                   "lsr x5, x5, #32\n\t"
                   "msr fpsr, x5\n\t"
                   "ldp x5, x6, [x29, #0xa0]\n\t" /* ret_ptr, ret_len */
                   "str x0, [x5]\n\t"             /* ret_ptr */
                   "str w1, [x6]\n\t"             /* ret_len */
                   "ldr w11, [x3, #0x380]\n\t"    /* thread_data->syscall_trace */
                   "cbz x11, 1f\n\t"
                   "ldr w3, [x29, #0xc0]\n\t"     /* id */
                   "mov x19, x2\n\t"
                   "bl " __ASM_NAME("trace_userret") "\n\t"
                   "mov x2, x19\n"                /* status */
                   "1:\tldp x19, x20, [x29, #0x10]\n\t"
                   __ASM_CFI(".cfi_same_value 19\n\t")
                   __ASM_CFI(".cfi_same_value 20\n\t")
                   "ldp x21, x22, [x29, #0x20]\n\t"
                   __ASM_CFI(".cfi_same_value 21\n\t")
                   __ASM_CFI(".cfi_same_value 22\n\t")
                   "ldp x23, x24, [x29, #0x30]\n\t"
                   __ASM_CFI(".cfi_same_value 23\n\t")
                   __ASM_CFI(".cfi_same_value 24\n\t")
                   "ldp x25, x26, [x29, #0x40]\n\t"
                   __ASM_CFI(".cfi_same_value 25\n\t")
                   __ASM_CFI(".cfi_same_value 26\n\t")
                   "ldp x27, x28, [x29, #0x50]\n\t"
                   __ASM_CFI(".cfi_same_value 27\n\t")
                   __ASM_CFI(".cfi_same_value 28\n\t")
                   "ldp d8,  d9,  [x29, #0x60]\n\t"
                   "ldp d10, d11, [x29, #0x70]\n\t"
                   "ldp d12, d13, [x29, #0x80]\n\t"
                   "ldp d14, d15, [x29, #0x90]\n\t"
                   "mov x0, x2\n\t"               /* status */
                   "mov sp, x29\n\t"
                   "ldp x29, x30, [sp], #0xd0\n\t"
                   "ret" )


/***********************************************************************
 *           user_mode_abort_thread
 */
extern void DECLSPEC_NORETURN user_mode_abort_thread( NTSTATUS status, struct syscall_frame *frame );
__ASM_GLOBAL_FUNC( user_mode_abort_thread,
                   "ldr x1, [x1, #0x118]\n\t"    /* frame->syscall_cfa */
                   "sub x29, x1, #0xc0\n\t"
                   /* switch to kernel stack */
                   "mov sp, x29\n\t"
                   __ASM_CFI(".cfi_def_cfa 29,0xc0\n\t")
                   __ASM_CFI(".cfi_offset 29,-0xc0\n\t")
                   __ASM_CFI(".cfi_offset 30,-0xb8\n\t")
                   __ASM_CFI(".cfi_offset 19,-0xb0\n\t")
                   __ASM_CFI(".cfi_offset 20,-0xa8\n\t")
                   __ASM_CFI(".cfi_offset 21,-0xa0\n\t")
                   __ASM_CFI(".cfi_offset 22,-0x98\n\t")
                   __ASM_CFI(".cfi_offset 23,-0x90\n\t")
                   __ASM_CFI(".cfi_offset 24,-0x88\n\t")
                   __ASM_CFI(".cfi_offset 25,-0x80\n\t")
                   __ASM_CFI(".cfi_offset 26,-0x78\n\t")
                   __ASM_CFI(".cfi_offset 27,-0x70\n\t")
                   __ASM_CFI(".cfi_offset 28,-0x68\n\t")
                   "bl " __ASM_NAME("abort_thread") )


/***********************************************************************
 *           KeUserModeCallback
 */
extern int (*g_igx_fex_cb_active_fn)(void);
extern unsigned int (*g_igx_fex_call_cb_fn)(unsigned int, const void *, unsigned int,
                                            void **, unsigned int *, uint64_t);
extern uint64_t g_igx_fex_guest_dispatcher_va;
#if defined(__APPLE__) && defined(__aarch64__)
static unsigned long long callback_live_begin( struct syscall_frame *frame );
static void callback_live_end( unsigned long long generation, struct syscall_frame *frame );
#endif
NTSTATUS KeUserModeCallback( ULONG id, const void *args, ULONG len, void **ret_ptr, ULONG *ret_len )
{
    if (g_igx_fex_call_cb_fn && g_igx_fex_guest_dispatcher_va)
    {
        struct thread_data *cbd = get_thread_data();
        struct igx_hook_zone *outer_zone = cbd ? cbd->igx_hook_zone : NULL;
        void *outer_pend = cbd ? cbd->igx_pend : NULL;
        unsigned int st;

        if (cbd) { cbd->igx_hook_zone = NULL; cbd->igx_pend = NULL; }
        st = g_igx_fex_call_cb_fn( (unsigned int)id, args, (unsigned int)len,
                                   ret_ptr, (unsigned int *)ret_len,
                                   g_igx_fex_guest_dispatcher_va );
        if (cbd) { cbd->igx_hook_zone = outer_zone; cbd->igx_pend = outer_pend; }
        return (NTSTATUS)st;
    }

    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    ULONG64 sp = (frame->sp - offsetof( struct callback_stack_layout, args_data[len] ) - 16) & ~15;
    struct callback_stack_layout *stack = (struct callback_stack_layout *)sp;
#if defined(__APPLE__) && defined(__aarch64__)
    unsigned long long live_generation;
#endif
    NTSTATUS status;

    if ((char *)get_kernel_stack( data ) + min_kernel_stack > (char *)&frame) return STATUS_STACK_OVERFLOW;

    stack->args = stack->args_data;
    stack->len  = len;
    stack->id   = id;
    stack->lr   = frame->lr;
    stack->sp   = frame->sp;
    stack->pc   = frame->pc;
    memcpy( stack->args_data, args, len );
#if defined(__APPLE__) && defined(__aarch64__)
    live_generation = callback_live_begin( frame );
#endif
    status = call_user_mode_callback( sp, ret_ptr, ret_len, pKiUserCallbackDispatcher, data->teb );
#if defined(__APPLE__) && defined(__aarch64__)
    callback_live_end( live_generation, frame );
#endif
    return status;
}


/***********************************************************************
 *           NtCallbackReturn  (NTDLL.@)
 */
#if defined(__APPLE__) && defined(__aarch64__)
static pthread_once_t callback_boundary_file_once = PTHREAD_ONCE_INIT;
static int callback_boundary_file = -1;
static int callback_boundary_file_requested;
static volatile sig_atomic_t callback_exception_seen;
static volatile sig_atomic_t callback_exception_overlap_seen;

static void init_callback_boundary_file(void)
{
    const char *path = getenv( "IGAMECX_CALLBACK_BOUNDARY_FILE" );
    struct stat st;
    int fd;

    if (!path) return;
    callback_boundary_file_requested = 1;
    if (path[0] != '/') return;
    fd = open( path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC | O_APPEND, 0600 );
    if (fd == -1) return;
    if (fstat( fd, &st ) == -1 || !S_ISREG( st.st_mode ) || st.st_nlink != 1 || fchmod( fd, 0600 ) == -1)
    {
        close( fd );
        return;
    }
    __atomic_store_n( &callback_boundary_file, fd, __ATOMIC_RELEASE );
}

static int get_callback_boundary_file(void)
{
    pthread_once( &callback_boundary_file_once, init_callback_boundary_file );
    return __atomic_load_n( &callback_boundary_file, __ATOMIC_ACQUIRE );
}

static void write_callback_boundary_file( const char *buffer, size_t size )
{
    ssize_t ret;
    int fd = get_callback_boundary_file();

    if (fd == -1) return;
    do ret = write( fd, buffer, size ); while (ret == -1 && errno == EINTR);
}

struct callback_live_frame
{
    struct syscall_frame *parent, *child;
    unsigned long long prev, cfa, generation, thread;
    unsigned int changed;
};
struct callback_retired_frame
{
    struct syscall_frame *parent, *child;
    unsigned long long generation;
};
static __thread struct callback_live_frame callback_live_frames[8];
struct callback_signal_frame
{
    ULONG_PTR parent;
    unsigned long long generation, thread;
};
static __thread struct callback_signal_frame callback_signal_frames[8];
C_ASSERT( __atomic_always_lock_free( sizeof(ULONG_PTR), 0 ) );
C_ASSERT( __atomic_always_lock_free( sizeof(unsigned long long), 0 ) );
static __thread unsigned long long callback_exception_copy_epoch;
static unsigned int callback_exception_copy_seen, callback_exception_copy_special;
static __thread struct callback_retired_frame callback_retired_frames[16];
static __thread unsigned int callback_live_depth;
static __thread unsigned int callback_retired_next;
static __thread unsigned long long callback_live_generation;
static unsigned int callback_live_baseline_emitted, callback_live_emitted;
static unsigned int callback_live_anomaly_emitted;

static int callback_live_enabled(void)
{
    const char *env = getenv( "IGAMECX_CALLBACK_BOUNDARY_TRACE" );
    return env && env[0] == '1' && !env[1] && get_callback_boundary_file() >= 0;
}

static void callback_live_check( const char *phase, struct syscall_frame *current )
{
    ULONG_PTR lo, hi, addr;
    unsigned int i;
    unsigned long long thread = 0;
    int saved_errno = errno;

    if (!callback_live_depth) return;
    lo = (ULONG_PTR)get_kernel_stack( get_thread_data() );
    hi = lo + kernel_stack_size;
    pthread_threadid_np( NULL, &thread );
    for (i = 0; i < callback_live_depth; ++i)
    {
        struct callback_live_frame *live = &callback_live_frames[i];
        unsigned long long prev, cfa;
        unsigned int changed, new_child = 0, baseline, record;
        char buffer[448];
        int size;

        addr = (ULONG_PTR)live->parent;
        if (live->thread != thread || !lo || hi < lo || addr < lo ||
            addr > hi - sizeof(*live->parent) || (addr & 15) ||
            (ULONG_PTR)current > addr) continue;
        prev = (ULONG_PTR)live->parent->prev_frame;
        cfa = (ULONG_PTR)live->parent->syscall_cfa;
        changed = live->prev != prev || live->cfa != cfa;
        if (i == callback_live_depth - 1 && (ULONG_PTR)current < addr && !live->child)
        {
            live->child = current;
            new_child = 1;
        }
        baseline = live->generation <= 8 &&
                   (((ULONG_PTR)current == addr &&
                     (!strcmp( phase, "begin" ) || !strcmp( phase, "end" ))) || new_child);
        if (changed && live->changed) continue;
        if (!(baseline || (changed && !live->changed))) continue;
        if (!changed && __atomic_fetch_add( &callback_live_baseline_emitted, 1,
                                             __ATOMIC_RELAXED ) >= 24) continue;
        record = __atomic_fetch_add( &callback_live_emitted, 1, __ATOMIC_RELAXED );
        if (record >= 64) { if (changed) live->changed = 1; continue; }
        size = snprintf( buffer, sizeof(buffer),
                         "[IGX-CALLBACK-LIVE] record=%u phase=%s thread=%#llx gen=%llu "
                         "depth=%u parent=%p child=%p current=%p changed=%u "
                         "before=%#llx/%#llx now=%#llx/%#llx\n",
                         record, phase, thread, live->generation, i + 1,
                         live->parent, live->child, current, changed,
                         live->prev, live->cfa, prev, cfa );
        if (size > 0) write_callback_boundary_file( buffer,
                         size < (int)sizeof(buffer) ? (size_t)size : sizeof(buffer) - 1 );
        if (changed) live->changed = 1;
    }
    errno = saved_errno;
}

static unsigned long long callback_live_begin( struct syscall_frame *frame )
{
    struct callback_live_frame *live;
    unsigned long long thread = 0;
    int saved_errno = errno;

    if (!callback_live_enabled()) { errno = saved_errno; return 0; }
    while (callback_live_depth &&
           (ULONG_PTR)frame >= (ULONG_PTR)callback_live_frames[callback_live_depth - 1].parent)
    {
        __atomic_store_n( &callback_signal_frames[callback_live_depth - 1].generation, 0, __ATOMIC_RELEASE );
        --callback_live_depth;
    }
    if (callback_live_depth == ARRAY_SIZE(callback_live_frames))
    { errno = saved_errno; return 0; }
    pthread_threadid_np( NULL, &thread );
    live = &callback_live_frames[callback_live_depth++];
    live->parent = frame;
    live->child = NULL;
    live->prev = (ULONG_PTR)frame->prev_frame;
    live->cfa = (ULONG_PTR)frame->syscall_cfa;
    live->generation = ++callback_live_generation;
    live->thread = thread;
    live->changed = 0;
    __atomic_store_n( &callback_signal_frames[callback_live_depth - 1].parent,
                      (ULONG_PTR)frame, __ATOMIC_RELAXED );
    __atomic_store_n( &callback_signal_frames[callback_live_depth - 1].thread, thread, __ATOMIC_RELAXED );
    __atomic_store_n( &callback_signal_frames[callback_live_depth - 1].generation,
                      live->generation, __ATOMIC_RELEASE );
    callback_live_check( "begin", frame );
    errno = saved_errno;
    return live->generation;
}

static void callback_live_end( unsigned long long generation, struct syscall_frame *frame )
{
    int saved_errno = errno;
    if (!generation || !callback_live_depth) return;
    callback_live_check( "end", frame );
    if (callback_live_frames[callback_live_depth - 1].generation == generation &&
        callback_live_frames[callback_live_depth - 1].parent == frame)
    {
        struct callback_live_frame *live = &callback_live_frames[callback_live_depth - 1];
        struct callback_retired_frame *retired = &callback_retired_frames[callback_retired_next++ %
                                                    ARRAY_SIZE(callback_retired_frames)];
        __atomic_store_n( &callback_signal_frames[callback_live_depth - 1].generation, 0, __ATOMIC_RELEASE );
        retired->parent = live->parent;
        retired->child = live->child;
        retired->generation = generation;
        --callback_live_depth;
    }
    errno = saved_errno;
}

static void callback_live_trace_anomaly( const struct syscall_frame *frame )
{
    unsigned int record = __atomic_fetch_add( &callback_live_anomaly_emitted, 1, __ATOMIC_RELAXED );
    unsigned int active_match = 0, i;
    unsigned long long thread = 0, retired_generation = 0, top_generation = 0;
    const struct callback_live_frame *top = NULL;
    char buffer[448];
    int saved_errno = errno, size;

    if (record >= 8) return;
    pthread_threadid_np( NULL, &thread );
    for (i = 0; i < callback_live_depth; ++i)
    {
        if (callback_live_frames[i].parent == frame) active_match |= 1;
        if (callback_live_frames[i].child == frame) active_match |= 2;
    }
    for (i = 0; i < ARRAY_SIZE(callback_retired_frames); ++i)
        if (callback_retired_frames[i].child == frame &&
            callback_retired_frames[i].generation > retired_generation)
            retired_generation = callback_retired_frames[i].generation;
    if (callback_live_depth)
    {
        top = &callback_live_frames[callback_live_depth - 1];
        top_generation = top->generation;
    }
    size = snprintf( buffer, sizeof(buffer),
                     "[IGX-CALLBACK-LIFE-ANOMALY] record=%u thread=%#llx frame=%p "
                     "depth=%u generations=%llu active_match=%u retired_gen=%llu "
                     "top_gen=%llu top_parent=%p top_child=%p\n",
                     record, thread, frame, callback_live_depth, callback_live_generation,
                     active_match, retired_generation, top_generation,
                     top ? top->parent : NULL, top ? top->child : NULL );
    if (size > 0) write_callback_boundary_file( buffer,
                    size < (int)sizeof(buffer) ? (size_t)size : sizeof(buffer) - 1 );
    errno = saved_errno;
}

static char *callback_append_text( char *dst, const char *end, const char *src )
{
    const volatile char *cursor = src;
    while (dst < end && *cursor) *dst++ = *cursor++;
    return dst;
}

static char *callback_append_hex( char *dst, const char *end, ULONG_PTR value )
{
    static const char digits[] = "0123456789abcdef";
    unsigned int shift = sizeof(value) * 8;

    dst = callback_append_text( dst, end, "0x" );
    while (shift && dst < end)
    {
        shift -= 4;
        *dst++ = digits[(value >> shift) & 15];
    }
    return dst;
}

static void DECLSPEC_NOINLINE trace_callback_exception_range( struct thread_data *data,
                                                              const void *exception_stack )
{
    char buffer[512], *p = buffer, *end = buffer + sizeof(buffer) - 1;
    ULONG_PTR kernel_lo, kernel_hi, frame_lo = 0, frame_hi = 0, cfa_lo = 0, cfa_hi = 0;
    ULONG_PTR exception_lo = (ULONG_PTR)exception_stack;
    ULONG_PTR exception_hi = exception_lo + sizeof(struct exc_stack_layout);
    struct syscall_frame *frame;
    unsigned int valid = 0, overlap = 0, seen, overlap_seen = 0;
    int saved_errno = errno;
    int fd = __atomic_load_n( &callback_boundary_file, __ATOMIC_ACQUIRE );

    if (fd < 0 || !data) return;
    kernel_lo = (ULONG_PTR)get_kernel_stack( data );
    kernel_hi = kernel_lo + kernel_stack_size;
    frame = get_syscall_frame( data );
    frame_lo = (ULONG_PTR)frame;
    if (kernel_lo && kernel_hi >= kernel_lo && frame_lo && !(frame_lo & 15) &&
        frame_lo >= kernel_lo && frame_lo <= kernel_hi - sizeof(*frame))
    {
        ULONG_PTR cfa = (ULONG_PTR)frame->syscall_cfa;
        valid |= 1;
        frame_hi = frame_lo + sizeof(*frame);
        if (!(cfa & 15) && cfa >= kernel_lo + 0xd0 && cfa <= kernel_hi)
        {
            valid |= 2;
            cfa_lo = cfa - 0xd0;
            cfa_hi = cfa;
        }
    }
    if ((valid & 1) && exception_lo < frame_hi && frame_lo < exception_hi) overlap |= 1;
    if ((valid & 2) && exception_lo < cfa_hi && cfa_lo < exception_hi) overlap |= 2;

    seen = __atomic_fetch_add( &callback_exception_seen, 1, __ATOMIC_RELAXED );
    if (overlap)
        overlap_seen = __atomic_fetch_add( &callback_exception_overlap_seen, 1, __ATOMIC_RELAXED );
    if (seen >= 8 && (!overlap || overlap_seen >= 8)) return;

    p = callback_append_text( p, end, "[IGX-CALLBACK-EXCEPTION] seen=" );
    p = callback_append_hex( p, end, seen );
    p = callback_append_text( p, end, " overlap_seen=" );
    p = callback_append_hex( p, end, overlap_seen );
    p = callback_append_text( p, end, " valid=" );
    p = callback_append_hex( p, end, valid );
    p = callback_append_text( p, end, " overlap=" );
    p = callback_append_hex( p, end, overlap );
    p = callback_append_text( p, end, " exception=" );
    p = callback_append_hex( p, end, exception_lo );
    p = callback_append_text( p, end, "-" );
    p = callback_append_hex( p, end, exception_hi );
    p = callback_append_text( p, end, " frame=" );
    p = callback_append_hex( p, end, frame_lo );
    p = callback_append_text( p, end, "-" );
    p = callback_append_hex( p, end, frame_hi );
    p = callback_append_text( p, end, " save=" );
    p = callback_append_hex( p, end, cfa_lo );
    p = callback_append_text( p, end, "-" );
    p = callback_append_hex( p, end, cfa_hi );
    if (p < end) *p++ = '\n';
    write( fd, buffer, p - buffer );
    errno = saved_errno;
}

static int callback_exception_copy_enabled(void)
{
    unsigned int i;
    if (__atomic_load_n( &callback_boundary_file, __ATOMIC_ACQUIRE ) < 0) return 0;
    for (i = 0; i < ARRAY_SIZE(callback_signal_frames); ++i)
        if (__atomic_load_n( &callback_signal_frames[i].generation, __ATOMIC_ACQUIRE )) return 1;
    return 0;
}

struct callback_copy_parent
{
    ULONG_PTR parent, prev, cfa;
    unsigned long long generation, thread;
    unsigned int overlap, before_valid, range_valid;
};

static void callback_copy_capture( struct callback_copy_parent before[8], ULONG_PTR lo, ULONG_PTR hi,
                                   ULONG_PTR current, ULONG_PTR dst, ULONG_PTR dst_end, unsigned int dst_valid )
{
    unsigned int i;
    for (i = 0; i < 8; ++i)
    {
        struct callback_signal_frame *published = &callback_signal_frames[i];
        struct callback_copy_parent *s = &before[i];
        ULONG_PTR end, control;
        unsigned long long generation = __atomic_load_n( &published->generation, __ATOMIC_ACQUIRE );
        if (!generation) continue;
        s->parent = __atomic_load_n( &published->parent, __ATOMIC_RELAXED );
        s->thread = __atomic_load_n( &published->thread, __ATOMIC_RELAXED );
        if (__atomic_load_n( &published->generation, __ATOMIC_ACQUIRE ) != generation) continue;
        s->generation = generation;
        if (dst_valid && dst_end >= dst) s->range_valid |= 4;
        if (!lo || hi < lo || hi - lo < sizeof(struct syscall_frame) ||
            (s->parent & 15) || s->parent < lo || s->parent > hi - sizeof(struct syscall_frame)) continue;
        s->range_valid |= 1;
        if ((current & 15) || current < lo || current > hi - sizeof(struct syscall_frame) ||
            current > s->parent) continue;
        s->range_valid |= 2;
        end = s->parent + sizeof(struct syscall_frame);
        control = s->parent + offsetof(struct syscall_frame, prev_frame);
        s->prev = __atomic_load_n( (ULONG_PTR *)control, __ATOMIC_RELAXED );
        s->cfa = __atomic_load_n( (ULONG_PTR *)(control + sizeof(ULONG_PTR)), __ATOMIC_RELAXED );
        if (__atomic_load_n( &published->generation, __ATOMIC_ACQUIRE ) != generation) continue;
        s->before_valid = 1;
        if (!(s->cfa & 15) && s->cfa >= lo && s->cfa - lo >= 0xd0 && s->cfa <= hi)
            s->range_valid |= 8;
        if (!(s->range_valid & 4)) continue;
        if (dst < end && s->parent < dst_end) s->overlap |= 1;
        if (dst < control + 2 * sizeof(ULONG_PTR) && control < dst_end) s->overlap |= 2;
        if ((s->range_valid & 8) && dst < s->cfa && s->cfa - 0xd0 < dst_end) s->overlap |= 4;
    }

}

static void DECLSPEC_NOINLINE traced_callback_exception_copy( struct thread_data *data,
        struct exc_stack_layout *stack, EXCEPTION_RECORD *rec, CONTEXT *context, unsigned int phase )
{
    struct callback_copy_parent before[8] = {{0}};
    ULONG_PTR lo = (ULONG_PTR)get_kernel_stack( data ), hi = lo + kernel_stack_size;
    ULONG_PTR dst = (ULONG_PTR)stack, dst_end = dst + sizeof(*stack);
    ULONG_PTR current = (ULONG_PTR)get_syscall_frame( data );
    unsigned long long epoch = __atomic_add_fetch( &callback_exception_copy_epoch, 1, __ATOMIC_RELAXED );
    unsigned int i;
    int saved_errno = errno, fd = __atomic_load_n( &callback_boundary_file, __ATOMIC_ACQUIRE );

    callback_copy_capture( before, lo, hi, current, dst, dst_end, dst_end >= dst );

    if (!phase)
    {
        stack->rec = *rec;
        stack->context = *context;
        context_init_empty_xstate( &stack->context, stack->redzone );
    }
    else
    {
        memmove( &stack->context, context, sizeof(*context) );
        memmove( &stack->rec, rec, sizeof(*rec) );
        context_init_empty_xstate( &stack->context, stack->redzone );
    }

    for (i = 0; i < ARRAY_SIZE(before); ++i)
    {
        struct callback_signal_frame *published = &callback_signal_frames[i];
        const struct callback_copy_parent *s = &before[i];
        ULONG_PTR prev = 0, cfa = 0, control, after_current = (ULONG_PTR)get_syscall_frame( data );
        unsigned int valid, changed = 0, nested, seen, special = 0;
        char buffer[640], *p = buffer, *end = buffer + sizeof(buffer) - 1;
        if (!s->generation || fd < 0) continue;
        valid = s->before_valid &&
                __atomic_load_n( &published->generation, __ATOMIC_ACQUIRE ) == s->generation &&
                __atomic_load_n( &published->parent, __ATOMIC_RELAXED ) == s->parent &&
                !(after_current & 15) && after_current >= lo &&
                after_current <= hi - sizeof(struct syscall_frame) && after_current <= s->parent;
        if (valid)
        {
            control = s->parent + offsetof(struct syscall_frame, prev_frame);
            prev = __atomic_load_n( (ULONG_PTR *)control, __ATOMIC_RELAXED );
            cfa = __atomic_load_n( (ULONG_PTR *)(control + sizeof(ULONG_PTR)), __ATOMIC_RELAXED );
            valid = __atomic_load_n( &published->generation, __ATOMIC_ACQUIRE ) == s->generation;
            if (valid) changed = (prev != s->prev) | ((cfa != s->cfa) << 1);
        }
        nested = __atomic_load_n( &callback_exception_copy_epoch, __ATOMIC_RELAXED ) != epoch;
        seen = __atomic_fetch_add( &callback_exception_copy_seen, 1, __ATOMIC_RELAXED );
        if (s->overlap || changed || !valid || nested)
            special = __atomic_fetch_add( &callback_exception_copy_special, 1, __ATOMIC_RELAXED );
        if (seen >= 8 && (!(s->overlap || changed || !valid || nested) || special >= 16)) continue;
#define COPY_FIELD(name, value) \
        p = callback_append_text( p, end, " " name "=" ); \
        p = callback_append_hex( p, end, (ULONG_PTR)(value) )
        p = callback_append_text( p, end, "[IGX-CALLBACK-EXCEPTION-COPY]" );
        COPY_FIELD("seen", seen); COPY_FIELD("phase", phase); COPY_FIELD("epoch", epoch);
        COPY_FIELD("thread", s->thread); COPY_FIELD("gen", s->generation); COPY_FIELD("slot", i);
        COPY_FIELD("parent", s->parent); COPY_FIELD("dst", dst); COPY_FIELD("dst_end", dst_end);
        COPY_FIELD("current", current); COPY_FIELD("after_current", after_current);
        COPY_FIELD("overlap", s->overlap); COPY_FIELD("pair_valid", valid);
        COPY_FIELD("range_valid", s->range_valid);
        COPY_FIELD("changed", changed); COPY_FIELD("nested_copy", nested);
        COPY_FIELD("before_prev", s->prev); COPY_FIELD("before_cfa", s->cfa);
        COPY_FIELD("after_prev", prev); COPY_FIELD("after_cfa", cfa);
#undef COPY_FIELD
        if (p < end) *p++ = '\n';
        write( fd, buffer, p - buffer );
    }
    errno = saved_errno;
}

struct wow_copy_snapshot
{
    ULONG_PTR owner, lo, hi, current, dst_end, context_end;
    unsigned long long epoch;
    unsigned int input_valid, token_range_valid, token_overlap, xstate_valid;
    struct callback_copy_parent before[8];
};
C_ASSERT( sizeof(struct wow_copy_snapshot) <= sizeof(((struct igx_exception_copy_token *)0)->opaque) );

struct wow_copy_guard
{
    unsigned long long state;
    ULONG_PTR address;
    struct igx_exception_copy_token expected;
};
static __thread struct wow_copy_guard wow_copy_guards[8];
static unsigned int wow_copy_seen[2], wow_copy_special[2], wow_copy_guard_seen;

static unsigned int wow_copy_overlap( const struct callback_copy_parent *s,
                                     ULONG_PTR start, ULONG_PTR end, unsigned int valid )
{
    ULONG_PTR control = s->parent + offsetof(struct syscall_frame, prev_frame);
    unsigned int overlap = 0;
    if (!valid || !s->before_valid || end <= start) return 0;
    if (start < s->parent + sizeof(struct syscall_frame) && s->parent < end) overlap |= 1;
    if (start < control + 16 && control < end) overlap |= 2;
    if ((s->range_valid & 8) && start < s->cfa && s->cfa - 0xd0 < end) overlap |= 4;
    return overlap;
}

static void wow_copy_guard_record( unsigned int reason, ULONG_PTR address )
{
    char buffer[192], *p = buffer, *end = buffer + sizeof(buffer) - 1;
    unsigned int seen = __atomic_fetch_add( &wow_copy_guard_seen, 1, __ATOMIC_RELAXED );
    int fd = __atomic_load_n( &callback_boundary_file, __ATOMIC_ACQUIRE );
    if (seen >= 8 || fd < 0) return;
    p = callback_append_text( p, end, "[IGX-WOW64-COPY-GUARD] abi=" IGX_EXCEPTION_COPY_MARKER " reason=" );
    p = callback_append_hex( p, end, reason );
    p = callback_append_text( p, end, " token=" );
    p = callback_append_hex( p, end, address );
    if (p < end) *p++ = '\n';
    write( fd, buffer, p - buffer );
}

static void wow_copy_record( const struct igx_exception_copy_token *token,
        const struct wow_copy_snapshot *snapshot, unsigned int phase, unsigned int token_valid )
{
    struct thread_data *data = get_thread_data();
    ULONG_PTR current = (ULONG_PTR)get_syscall_frame( data );
    unsigned int i, writer_index = token->writer - 1;
    int fd = __atomic_load_n( &callback_boundary_file, __ATOMIC_ACQUIRE );
    for (i = 0; i < 8; ++i)
    {
        const struct callback_copy_parent *s = &snapshot->before[i];
        struct callback_signal_frame *published = &callback_signal_frames[i];
        ULONG_PTR control, prev = 0, cfa = 0;
        unsigned int valid, changed = 0, seen, special = 0, anomaly, nested;
        unsigned int record_overlap, context_overlap = 0, ex_overlap = 0, extra_overlap = 0, regions_valid = 0;
        char buffer[1792], *p = buffer, *end = buffer + sizeof(buffer) - 1;
        if (!s->generation || fd < 0) continue;
        valid = phase && token_valid && s->before_valid && snapshot->owner == (ULONG_PTR)data &&
                (ULONG_PTR)get_kernel_stack( data ) == snapshot->lo &&
                __atomic_load_n( &published->generation, __ATOMIC_ACQUIRE ) == s->generation &&
                __atomic_load_n( &published->parent, __ATOMIC_RELAXED ) == s->parent &&
                __atomic_load_n( &published->thread, __ATOMIC_RELAXED ) == s->thread &&
                !(current & 15) && current >= snapshot->lo &&
                current <= snapshot->hi - sizeof(struct syscall_frame) && current <= s->parent;
        if (valid)
        {
            control = s->parent + offsetof(struct syscall_frame, prev_frame);
            prev = __atomic_load_n( (ULONG_PTR *)control, __ATOMIC_RELAXED );
            cfa = __atomic_load_n( (ULONG_PTR *)(control + 8), __ATOMIC_RELAXED );
            valid = __atomic_load_n( &published->generation, __ATOMIC_ACQUIRE ) == s->generation &&
                    __atomic_load_n( &published->parent, __ATOMIC_RELAXED ) == s->parent &&
                    __atomic_load_n( &published->thread, __ATOMIC_RELAXED ) == s->thread;
            if (valid) changed = (prev != s->prev) | ((cfa != s->cfa) << 1);
        }
        if (token->writer == IGX_EXCEPTION_COPY_LOCAL_RECORD)
        {
            regions_valid = snapshot->token_range_valid;
            record_overlap = wow_copy_overlap( s, token->host_dst, snapshot->dst_end, regions_valid );
        }
        else
        {
            if (snapshot->input_valid & 16) regions_valid |= 3;
            if (snapshot->input_valid & 32) regions_valid |= 4;
            record_overlap = wow_copy_overlap( s, token->host_dst, token->host_dst + token->context_offset,
                                                snapshot->input_valid & 16 );
            context_overlap = wow_copy_overlap( s, token->host_dst + token->context_offset, snapshot->context_end,
                                                 snapshot->input_valid & 16 );
            ex_overlap = wow_copy_overlap( s, snapshot->context_end, snapshot->context_end + 24,
                                            snapshot->input_valid & 32 );
            extra_overlap = wow_copy_overlap( s, snapshot->context_end, snapshot->dst_end,
                                               snapshot->input_valid & 16 );
        }
        nested = __atomic_load_n( &callback_exception_copy_epoch, __ATOMIC_RELAXED ) != snapshot->epoch;
        anomaly = changed || s->overlap || !valid || nested || snapshot->token_overlap;
        seen = __atomic_fetch_add( &wow_copy_seen[writer_index], 1, __ATOMIC_RELAXED );
        if (anomaly) special = __atomic_fetch_add( &wow_copy_special[writer_index], 1, __ATOMIC_RELAXED );
        if (seen >= 8 && (!anomaly || special >= 16)) continue;
#define WOW_COPY_FIELD(name, value) \
        p = callback_append_text( p, end, " " name "=" ); \
        p = callback_append_hex( p, end, (ULONG_PTR)(value) )
        p = callback_append_text( p, end, "[IGX-WOW64-EXCEPTION-COPY]" );
        WOW_COPY_FIELD("abi_version", token->version); WOW_COPY_FIELD("writer", token->writer);
        WOW_COPY_FIELD("caller", token->caller);
        WOW_COPY_FIELD("nparams", token->writer == IGX_EXCEPTION_COPY_LOCAL_RECORD ? token->flags : 0);
        WOW_COPY_FIELD("seen", seen); WOW_COPY_FIELD("phase", phase); WOW_COPY_FIELD("epoch", snapshot->epoch);
        WOW_COPY_FIELD("thread", s->thread); WOW_COPY_FIELD("gen", s->generation); WOW_COPY_FIELD("slot", i);
        WOW_COPY_FIELD("parent", s->parent); WOW_COPY_FIELD("guest_dst", token->guest_dst);
        WOW_COPY_FIELD("dst_size", token->dst_size); WOW_COPY_FIELD("guest_base", token->guest_base);
        WOW_COPY_FIELD("host_dst", token->host_dst); WOW_COPY_FIELD("host_end", snapshot->dst_end);
        WOW_COPY_FIELD("context_size", token->context_size); WOW_COPY_FIELD("context_length", token->context_length);
        WOW_COPY_FIELD("input_valid", snapshot->input_valid); WOW_COPY_FIELD("range_valid", s->range_valid);
        WOW_COPY_FIELD("regions_valid", regions_valid); WOW_COPY_FIELD("dst_overlap", s->overlap);
        WOW_COPY_FIELD("allocation_overlap", token->writer == IGX_EXCEPTION_COPY_GUEST_FRAME ? s->overlap : 0);
        WOW_COPY_FIELD("record_overlap", record_overlap);
        WOW_COPY_FIELD("context_overlap", context_overlap); WOW_COPY_FIELD("context_ex_overlap", ex_overlap);
        WOW_COPY_FIELD("extra_allocation_overlap", extra_overlap); WOW_COPY_FIELD("xstate_valid", snapshot->xstate_valid);
        WOW_COPY_FIELD("token_range_valid", snapshot->token_range_valid); WOW_COPY_FIELD("token_overlap", snapshot->token_overlap);
        WOW_COPY_FIELD("token_valid", token_valid); WOW_COPY_FIELD("pair_valid", valid);
        WOW_COPY_FIELD("fingerprint_valid", token->fingerprint_valid); WOW_COPY_FIELD("fingerprint_match", token->fingerprint_match);
        WOW_COPY_FIELD("current", snapshot->current); WOW_COPY_FIELD("after_current", current);
        WOW_COPY_FIELD("changed", changed); WOW_COPY_FIELD("nested_copy", nested);
        WOW_COPY_FIELD("before_prev", s->prev); WOW_COPY_FIELD("before_cfa", s->cfa);
        WOW_COPY_FIELD("after_prev", prev); WOW_COPY_FIELD("after_cfa", cfa);
#undef WOW_COPY_FIELD
        if (p < end) *p++ = '\n';
        write( fd, buffer, p - buffer );
    }
}

__attribute__((visibility("default")))
NTSTATUS igamecx_exception_copy_v2( struct igx_exception_copy_call *call )
{
    struct igx_exception_copy_token *token;
    struct wow_copy_guard *guard = NULL;
    struct wow_copy_snapshot snapshot;
    struct thread_data *data;
    unsigned long long state, wanted;
    ULONG_PTR address;
    unsigned int i, j;
    int saved_errno = errno;
    NTSTATUS status = STATUS_SUCCESS;

    if (!call || call->version != IGX_EXCEPTION_COPY_VERSION || call->size != sizeof(*call) ||
        call->phase > 1 || call->reserved || !call->token) return STATUS_INVALID_PARAMETER;
    address = call->token;
    token = (void *)address;
    if (call->phase)
    {
        for (i = 0; i < 8; ++i)
        {
            guard = &wow_copy_guards[i];
            state = __atomic_load_n( &guard->state, __ATOMIC_ACQUIRE );
            if ((state & 3) != 2 || __atomic_load_n( &guard->address, __ATOMIC_RELAXED ) != address) continue;
            wanted = state + 1;
            if (!__atomic_compare_exchange_n( &guard->state, &state, wanted, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE )) continue;
            memcpy( &snapshot, guard->expected.opaque, sizeof(snapshot) );
            j = 0;
            if (snapshot.owner == (ULONG_PTR)get_thread_data())
                for (; j < sizeof(*token) / sizeof(ULONG64); ++j)
                    if (((const volatile ULONG64 *)token)[j] != ((const ULONG64 *)&guard->expected)[j]) break;
            wow_copy_record( &guard->expected, &snapshot, 1, j == sizeof(*token) / sizeof(ULONG64) );
            __atomic_store_n( &guard->state, wanted + 1, __ATOMIC_RELEASE );
            break;
        }
        errno = saved_errno;
        return status;
    }

    if (!callback_exception_copy_enabled()) { errno = saved_errno; return STATUS_NOT_SUPPORTED; }
    if ((address & 7) || address > ~(ULONG_PTR)0 - sizeof(*token) ||
        token->version != IGX_EXCEPTION_COPY_VERSION || token->size != sizeof(*token) ||
        token->writer < IGX_EXCEPTION_COPY_GUEST_FRAME || token->writer > IGX_EXCEPTION_COPY_LOCAL_RECORD ||
        (token->writer == IGX_EXCEPTION_COPY_GUEST_FRAME ? token->caller != 0 :
         (token->caller < IGX_EXCEPTION_COPY_PASS_TO_GUEST || token->caller > IGX_EXCEPTION_COPY_RAISE)) ||
        token->fingerprint_valid > 1 || token->fingerprint_match > token->fingerprint_valid)
    { errno = saved_errno; return STATUS_INVALID_PARAMETER; }
    data = get_thread_data();

    for (i = 0; i < 8; ++i)
    {
        unsigned int live = 0, reason = 0;
        guard = &wow_copy_guards[i];
        state = __atomic_load_n( &guard->state, __ATOMIC_ACQUIRE );
        if ((state & 3) != 2) continue;
        wanted = state + 1;
        if (!__atomic_compare_exchange_n( &guard->state, &state, wanted, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE )) continue;
        memcpy( &snapshot, guard->expected.opaque, sizeof(snapshot) );
        for (j = 0; j < 8; ++j)
            if (snapshot.before[j].generation &&
                __atomic_load_n( &callback_signal_frames[j].generation, __ATOMIC_ACQUIRE ) == snapshot.before[j].generation &&
                __atomic_load_n( &callback_signal_frames[j].parent, __ATOMIC_RELAXED ) == snapshot.before[j].parent)
                live = 1;
        if (__atomic_load_n( &guard->address, __ATOMIC_RELAXED ) == address) reason = 1;
        else if (!live) reason = 2;
        if (reason)
        {
            wow_copy_guard_record( reason, __atomic_load_n( &guard->address, __ATOMIC_RELAXED ) );
            __atomic_store_n( &guard->state, wanted + 1, __ATOMIC_RELEASE );
        }
        else __atomic_store_n( &guard->state, wanted - 1, __ATOMIC_RELEASE );
    }
    guard = NULL;
    for (i = 0; i < 8; ++i)
    {
        state = __atomic_load_n( &wow_copy_guards[i].state, __ATOMIC_ACQUIRE );
        if (state & 3) continue;
        wanted = state + 5;
        if (__atomic_compare_exchange_n( &wow_copy_guards[i].state, &state, wanted, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE ))
        { guard = &wow_copy_guards[i]; break; }
    }
    if (!guard)
    { wow_copy_guard_record( 3, address ); errno = saved_errno; return STATUS_NOT_SUPPORTED; }
    __atomic_store_n( &guard->address, address, __ATOMIC_RELAXED );
    guard->expected = *token;
    memset( &snapshot, 0, sizeof(snapshot) );
    snapshot.owner = (ULONG_PTR)data;
    snapshot.lo = (ULONG_PTR)get_kernel_stack( data );
    snapshot.hi = snapshot.lo + kernel_stack_size;
    snapshot.current = (ULONG_PTR)get_syscall_frame( data );
    snapshot.epoch = __atomic_add_fetch( &callback_exception_copy_epoch, 1, __ATOMIC_RELAXED );
    snapshot.dst_end = token->host_dst + token->dst_size;
    if (token->dst_size && snapshot.dst_end >= token->host_dst) snapshot.input_valid |= 8;
    if (token->writer == IGX_EXCEPTION_COPY_LOCAL_RECORD)
    {
        if (token->flags <= EXCEPTION_MAXIMUM_PARAMETERS && token->dst_size == 0x14 + 4 * token->flags)
            snapshot.input_valid |= 1;
        if (!token->guest_dst && !token->guest_base && !token->context_offset && !token->context_size && !token->context_length)
            snapshot.input_valid |= 2;
        if (token->host_dst >= 0x10000 && !(token->host_dst & 3)) snapshot.input_valid |= 4;
        snapshot.token_range_valid = (snapshot.input_valid & 15) == 15;
    }
    else
    {
        if (token->dst_size && (ULONG64)token->guest_dst + token->dst_size <= 0x100000000ull) snapshot.input_valid |= 1;
        if (token->guest_base <= ~(ULONG64)0 - token->guest_dst) snapshot.input_valid |= 2;
        if ((snapshot.input_valid & 2) && token->guest_base + token->guest_dst == token->host_dst) snapshot.input_valid |= 4;
        if ((snapshot.input_valid & 15) == 15 && token->context_offset == 0x58 && token->context_size == sizeof(I386_CONTEXT) &&
            token->context_length >= token->context_size && !(token->host_dst & 3) &&
            (ULONG64)token->context_offset + token->context_length == token->dst_size)
        {
            snapshot.input_valid |= 16;
            snapshot.context_end = token->host_dst + token->context_offset + token->context_size;
            if (token->context_length - token->context_size >= 24) snapshot.input_valid |= 32;
            snapshot.xstate_valid = (snapshot.input_valid & 32) && !(token->flags & 0x40);
        }
        snapshot.token_range_valid = (snapshot.input_valid & 63) == 63;
    }
    if (snapshot.token_range_valid)
        snapshot.token_overlap = address < snapshot.dst_end && token->host_dst < address + sizeof(*token);
    callback_copy_capture( snapshot.before, snapshot.lo, snapshot.hi, snapshot.current,
                           token->host_dst, snapshot.dst_end, snapshot.token_range_valid );
    memcpy( guard->expected.opaque, &snapshot, sizeof(snapshot) );
    if (!snapshot.token_range_valid || snapshot.token_overlap)
    {
        wow_copy_record( &guard->expected, &snapshot, 0, 0 );
        __atomic_store_n( &guard->state, wanted + 3, __ATOMIC_RELEASE );
        status = STATUS_NOT_SUPPORTED;
    }
    else
    {
        memcpy( token->opaque, guard->expected.opaque, sizeof(token->opaque) );
        __atomic_store_n( &guard->state, wanted + 1, __ATOMIC_RELEASE );
    }
    errno = saved_errno;
    return status;
}

__attribute__((visibility("default")))
void igamecx_callback_run_boundary( unsigned int phase, unsigned long long snapshot[3] )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    ULONG_PTR lo = (ULONG_PTR)get_kernel_stack( data ), addr = (ULONG_PTR)frame;
    unsigned long long prev, cfa;
    static unsigned int seen, emitted;
    unsigned int index, anomaly;
    int saved_errno = errno, size;
    char buffer[384];

    if (get_callback_boundary_file() < 0) { errno = saved_errno; return; }
    callback_live_check( phase ? "fex-after" : "fex-before", frame );
    if (!lo || addr < lo || addr > lo + kernel_stack_size - sizeof(*frame) || (addr & 15))
    { errno = saved_errno; return; }
    prev = (ULONG_PTR)frame->prev_frame;
    cfa = (ULONG_PTR)frame->syscall_cfa;
    if (!phase)
    {
        snapshot[0] = addr;
        snapshot[1] = prev;
        snapshot[2] = cfa;
        errno = saved_errno;
        return;
    }
    if (!snapshot[0]) { errno = saved_errno; return; }
    anomaly = (snapshot[0] != addr) | ((snapshot[1] != prev) << 1) |
              ((snapshot[2] != cfa) << 2) | (((prev | cfa) & 15) ? 8 : 0);
    index = __atomic_fetch_add( &seen, 1, __ATOMIC_RELAXED );
    if ((index < 4 || anomaly) && __atomic_fetch_add( &emitted, 1, __ATOMIC_RELAXED ) < 16)
    {
        size = snprintf( buffer, sizeof(buffer),
                         "[IGX-CALLBACK-RUN] seen=%u anomaly=%#x before=%#llx/%#llx/%#llx "
                         "after=%#llx/%#llx/%#llx phase=%u syscall=%#x\n", index, anomaly,
                         snapshot[0], snapshot[1], snapshot[2],
                         (unsigned long long)addr, prev, cfa, phase, frame->syscall_id );
        if (size > 0) write_callback_boundary_file( buffer,
                        size < sizeof(buffer) ? (size_t)size : sizeof(buffer) - 1 );
    }
    errno = saved_errno;
}

static void DECLSPEC_NOINLINE trace_callback_boundary( const struct syscall_frame *frame,
                                                       ULONG ret_len, NTSTATUS status )
{
    static int trace_enabled = -1;
    static unsigned int trace_seen, trace_emitted;
    int saved_errno = errno;
    int enabled = __atomic_load_n( &trace_enabled, __ATOMIC_ACQUIRE );
    int private_fd = get_callback_boundary_file();

    if (private_fd != -1) callback_live_check( "nt-return", (struct syscall_frame *)frame );

    if (enabled == -1)
    {
        const char *env = getenv( "IGAMECX_CALLBACK_BOUNDARY_TRACE" );
        int expected = -1;
        enabled = (env && env[0] == '1' && !env[1]) || private_fd != -1;
        if (!__atomic_compare_exchange_n( &trace_enabled, &expected, enabled, FALSE,
                                          __ATOMIC_RELEASE, __ATOMIC_ACQUIRE ))
            enabled = expected;
    }
    if (enabled)
    {
        unsigned int seen = __atomic_fetch_add( &trace_seen, 1, __ATOMIC_RELAXED );
        unsigned int anomaly = (!frame->prev_frame ? 1 : 0) |
                               (((ULONG_PTR)frame->syscall_cfa & 15) ? 2 : 0) |
                               ((frame->sp & 15) ? 4 : 0) |
                               (((ULONG_PTR)frame->prev_frame & 15) ? 8 : 0);

        if (anomaly && private_fd != -1) callback_live_trace_anomaly( frame );

        if (seen < 8 || anomaly)
        {
            unsigned int record = __atomic_fetch_add( &trace_emitted, 1, __ATOMIC_RELAXED );
            if (record < 64)
            {
                char buffer[384];
                int size = snprintf( buffer, sizeof(buffer),
                                     "[IGX-CALLBACK] return=%u seen=%u anomaly=%#x frame=%p "
                                     "prev=%p cfa=%#llx frame_sp=%#llx frame_pc=%#llx "
                                     "ret_len=%u status=%#x\n",
                                     record, seen, anomaly, frame, frame->prev_frame,
                                     (unsigned long long)frame->syscall_cfa,
                                     (unsigned long long)frame->sp, (unsigned long long)frame->pc,
                                     ret_len, (unsigned int)status );
                if (private_fd != -1)
                {
                    if (size > 0)
                        write_callback_boundary_file( buffer, size < (int)sizeof(buffer) ?
                                                      (size_t)size : sizeof(buffer) - 1 );
                }
                else if (!callback_boundary_file_requested) fputs( buffer, stderr );
            }
        }
    }
    errno = saved_errno;
}
#endif

NTSTATUS WINAPI NtCallbackReturn( void *ret_ptr, ULONG ret_len, NTSTATUS status )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
#if defined(__APPLE__) && defined(__aarch64__)
    trace_callback_boundary( frame, ret_len, status );
#endif

    if (!frame->prev_frame) return STATUS_NO_CALLBACK_ACTIVE;
    user_mode_callback_return( ret_ptr, ret_len, status, data->teb );
}


/***********************************************************************
 *           handle_syscall_fault
 *
 * Handle a page fault happening during a system call.
 */
static BOOL handle_syscall_fault( struct thread_data *data, ucontext_t *context, EXCEPTION_RECORD *rec )
{
    struct syscall_frame *frame;
    DWORD i;

    if (!is_inside_syscall( data, SP_sig(context) )) return FALSE;

#if defined(__APPLE__) && defined(__aarch64__)
    if (g_igamecx_x18_frame_repaired && rec->NumberParameters >= 2 &&
        rec->ExceptionInformation[1] < 0x10000)
    {
        enum { IGX_X18_MAX_CONSECUTIVE = 8 };
        static __thread uintptr_t last_pc, last_addr;
        static __thread unsigned long last_seq;
        static __thread unsigned int consecutive;
        uintptr_t pc = (uintptr_t)PC_sig(context), addr = rec->ExceptionInformation[1];
        void *teb;

        if (igamecx_apple_x18_complete_insn( (ucontext_t *)context, addr )) return TRUE;
        if (pc == last_pc && addr == last_addr && g_igamecx_signal_seq == last_seq + 1)
            consecutive++;
        else
            consecutive = 0;
        teb = (consecutive >= IGX_X18_MAX_CONSECUTIVE) ? NULL : igamecx_apple_x18_read_tsd();
        if (teb)
        {
            static unsigned int seen;
            last_pc = pc; last_addr = addr; last_seq = g_igamecx_signal_seq;
            REGn_sig(18, context) = (ULONG_PTR)teb;
            if (seen < 16)
                ERR( "iGameCX P6-155: syscall thunk resumed with x18=0 (Apple drops the "
                     "platform register); faulted at %#lx, pc=%p — restored TEB %p and "
                     "retrying the instruction (#%u)\n",
                     (unsigned long)rec->ExceptionInformation[1],
                     (void *)PC_sig(context), teb, ++seen );
            return TRUE;
        }
    }
#endif

    TRACE( "code=%x flags=%x addr=%p pc=%p tid=%04x\n",
           rec->ExceptionCode, rec->ExceptionFlags, rec->ExceptionAddress,
           (void *)PC_sig(context), GetCurrentThreadId() );
    for (i = 0; i < rec->NumberParameters; i++)
        TRACE( " info[%d]=%016lx\n", i, rec->ExceptionInformation[i] );

    TRACE("  x0=%016lx  x1=%016lx  x2=%016lx  x3=%016lx\n",
          (DWORD64)REGn_sig(0, context), (DWORD64)REGn_sig(1, context),
          (DWORD64)REGn_sig(2, context), (DWORD64)REGn_sig(3, context) );
    TRACE("  x4=%016lx  x5=%016lx  x6=%016lx  x7=%016lx\n",
          (DWORD64)REGn_sig(4, context), (DWORD64)REGn_sig(5, context),
          (DWORD64)REGn_sig(6, context), (DWORD64)REGn_sig(7, context) );
    TRACE("  x8=%016lx  x9=%016lx x10=%016lx x11=%016lx\n",
          (DWORD64)REGn_sig(8, context), (DWORD64)REGn_sig(9, context),
          (DWORD64)REGn_sig(10, context), (DWORD64)REGn_sig(11, context) );
    TRACE(" x12=%016lx x13=%016lx x14=%016lx x15=%016lx\n",
          (DWORD64)REGn_sig(12, context), (DWORD64)REGn_sig(13, context),
          (DWORD64)REGn_sig(14, context), (DWORD64)REGn_sig(15, context) );
    TRACE(" x16=%016lx x17=%016lx x18=%016lx x19=%016lx\n",
          (DWORD64)REGn_sig(16, context), (DWORD64)REGn_sig(17, context),
          (DWORD64)REGn_sig(18, context), (DWORD64)REGn_sig(19, context) );
    TRACE(" x20=%016lx x21=%016lx x22=%016lx x23=%016lx\n",
          (DWORD64)REGn_sig(20, context), (DWORD64)REGn_sig(21, context),
          (DWORD64)REGn_sig(22, context), (DWORD64)REGn_sig(23, context) );
    TRACE(" x24=%016lx x25=%016lx x26=%016lx x27=%016lx\n",
          (DWORD64)REGn_sig(24, context), (DWORD64)REGn_sig(25, context),
          (DWORD64)REGn_sig(26, context), (DWORD64)REGn_sig(27, context) );
    TRACE(" x28=%016lx  fp=%016lx  lr=%016lx  sp=%016lx\n",
          (DWORD64)REGn_sig(28, context), (DWORD64)FP_sig(context),
          (DWORD64)LR_sig(context), (DWORD64)SP_sig(context) );

    if (data->jmp_buf)
    {
        TRACE( "returning to handler\n" );
        REGn_sig(0, context) = (ULONG_PTR)data->jmp_buf;
        REGn_sig(1, context) = 1;
        PC_sig(context)      = (ULONG_PTR)__wine_unix_longjmp;
        data->jmp_buf = NULL;
        return TRUE;
    }
    if ((frame = get_syscall_frame( data )))
    {
        extern BOOL igx_virtual_release_after_fault(void);

        data->igx_park_jmp = NULL;
        if (igx_virtual_release_after_fault())
        {
            unsigned int sig;
            for (sig = 1; sig < NSIG; sig++)
                if (sigismember( &server_block_set, sig )) sigdelset( &context->uc_sigmask, sig );
            ERR( "iGameCX: the system call that faulted held the memory lock; given back\n" );
        }
        {
            static unsigned int igx_seen;
            if (igx_seen < 24)
                ERR( "iGameCX P6-155 SYSCALL-FAULT->RESULT #%u: host fault becomes the guest's "
                     "syscall return value: code=%08x pc=%p addr=%#lx x18=%#lx repaired=%d\n",
                     ++igx_seen, rec->ExceptionCode, (void *)PC_sig(context),
                     (unsigned long)((rec->NumberParameters >= 2) ? rec->ExceptionInformation[1] : 0),
                     (unsigned long)REGn_sig(18, context), g_igamecx_x18_frame_repaired );
            if (igx_seen < 24)
            {
                void *const at[2] = { (void *)PC_sig(context), (void *)LR_sig(context) };
                Dl_info where[2] = { { 0 }, { 0 } };
                int i;
                for (i = 0; i < 2; i++) dladdr( at[i], &where[i] );
                ERR( "  in %s+%#lx (%s), called from %s+%#lx (%s)\n",
                     debugstr_a( where[0].dli_sname ), (long)((char *)at[0] - (char *)where[0].dli_saddr), debugstr_a( where[0].dli_fname ),
                     debugstr_a( where[1].dli_sname ), (long)((char *)at[1] - (char *)where[1].dli_saddr), debugstr_a( where[1].dli_fname ) );
            }
        }
        TRACE( "returning to user mode ip=%p ret=%08x\n", (void *)frame->pc, rec->ExceptionCode );
        REGn_sig(0, context)  = rec->ExceptionCode;
        REGn_sig(18, context) = (ULONG_PTR)data->teb;
        SP_sig(context)       = (ULONG_PTR)frame;
        PC_sig(context)       = (ULONG_PTR)__wine_syscall_dispatcher_return;
        return TRUE;
    }
    return FALSE;
}


#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static int g_igx_unix_try_en = 1;
static int g_igx_unix_try_tr = 0;
int g_igx_syscall_fault_en = 1;
static int g_igx_fault_hold;

static void igamecx_unix_try_recovery_init(void)
{
    const char *e = getenv( "IGAMECX_UNIX_TRY_RECOVERY" );
    const char *d = getenv( "IGAMECX_DISABLE_UNIX_TRY_RECOVERY" );
    const char *t = getenv( "IGAMECX_UNIX_TRY_RECOVERY_TRACE" );
    const char *why;

    if (e && *e)                   { g_igx_unix_try_en = (*e != '0'); why = "explicit IGAMECX_UNIX_TRY_RECOVERY"; }
    else if (d && *d && *d != '0') { g_igx_unix_try_en = 0;           why = "IGAMECX_DISABLE_UNIX_TRY_RECOVERY"; }
    else                           { g_igx_unix_try_en = 1;           why = "built-in default"; }
    g_igx_unix_try_tr = (t && *t && *t != '0') ? 1 : 0;
    { const char *fh = getenv( "IGAMECX_FOREIGN_FAULT_HOLD" ); g_igx_fault_hold = fh && fh[0] == '1'; }
    { const char *sf = getenv( "IGAMECX_SYSCALL_FAULT" ); g_igx_syscall_fault_en = !(sf && sf[0] == '0'); }

    fprintf( stderr, "[iGameCX P6-174] unix __TRY recovery %s (%s) — a guarded host fault "
                     "off the kernel stack %s\n",
             g_igx_unix_try_en ? "ARMED" : "disabled", why,
             g_igx_unix_try_en ? "longjmps to its __EXCEPT" : "is dispatched to the guest as before" );
    fprintf( stderr, "[iGameCX SYSCALL-FAULT] host fault inside a guest syscall %s\n",
             g_igx_syscall_fault_en ? "ARMED: ends the syscall with its NTSTATUS (IGAMECX_SYSCALL_FAULT=0 turns it off)"
                                    : "disabled (IGAMECX_SYSCALL_FAULT=0): dispatched to the guest as before" );
}
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static void igx_print_fault_context( ucontext_t *context )
{
    uintptr_t pc = PC_sig( context ), fp = FP_sig( context ), low = SP_sig( context );
    unsigned int i;
    Dl_info info;

    for (i = 0; i < 29; i++) fprintf( stderr, "%sx%u=%#llx", i % 6 ? " " : "\n[iGameCX]   ", i, (unsigned long long)REGn_sig( i, context ) );
    fprintf( stderr, "\n" );
    for (i = 0; i < 24; i++)
    {
        memset( &info, 0, sizeof(info) );
        dladdr( (void *)pc, &info );
        fprintf( stderr, "[iGameCX]   #%u %#lx %s (%s)\n", i, (unsigned long)pc, info.dli_sname ? info.dli_sname : "?",
                 info.dli_fname ? info.dli_fname : "?" );
        if (fp <= low || fp - low > 0x800000 || (fp & 15)) break;
        pc = ((uintptr_t *)fp)[1];
        if (((uintptr_t *)fp)[0] <= fp) break;
        fp = ((uintptr_t *)fp)[0];
    }
}

static struct igx_hook_zone *igx_hook_zone_for_fault( struct thread_data *data, ULONG_PTR sp )
{
    struct igx_hook_zone *zone = data->igx_hook_zone;

    if (!g_igx_syscall_fault_en || !zone) return NULL;
    if (sp >= (ULONG_PTR)zone + sizeof(*zone)) return NULL;
    if (data->igx_alt_region && sp >= (ULONG_PTR)data->igx_alt_region && sp < (ULONG_PTR)data->igx_alt_region + 0x100000) return NULL;
    if (data->igx_frame_region && sp >= (ULONG_PTR)data->igx_frame_region && sp < (ULONG_PTR)data->igx_frame_region + 0x20000) return NULL;
    if (is_inside_signal_stack( data, (void *)sp )) return NULL;
    return zone;
}

static BOOL igamecx_unix_try_recovery( ucontext_t *context, siginfo_t *siginfo, BOOL vhf_tried, NTSTATUS status )
{
    struct thread_data *data;
    struct igx_hook_zone *zone = NULL;
    void *jmp = NULL;

    if (!g_igx_unix_try_en && !g_igx_syscall_fault_en) return FALSE;
    if (!igamecx_apple_x18_read_tsd()) return FALSE;
    if (main_image_info.Machine != IMAGE_FILE_MACHINE_AMD64) return FALSE;
    if (!(data = get_thread_data())) return FALSE;
    if (g_igx_unix_try_en) jmp = data->jmp_buf;
    if (!jmp && !(zone = igx_hook_zone_for_fault( data, SP_sig(context) ))) return FALSE;

    if (!vhf_tried)
    {
        DWORD64 esr = get_fault_esr( context );
        EXCEPTION_RECORD frec = { 0 };
        frec.NumberParameters = 2;
        if ((esr & 0xf0000000) == 0x80000000) frec.ExceptionInformation[0] = EXCEPTION_EXECUTE_FAULT;
        else if (esr & 0x40) frec.ExceptionInformation[0] = EXCEPTION_WRITE_FAULT;
        else frec.ExceptionInformation[0] = EXCEPTION_READ_FAULT;
        frec.ExceptionInformation[1] = (ULONG_PTR)siginfo->si_addr;
        if (virtual_handle_fault( data, &frec, (void *)SP_sig(context) ) == STATUS_SUCCESS)
        {
            if (g_igx_unix_try_tr)
                fprintf( stderr, "[iGameCX P6-174 UNIXTRY] fa=%p serviced by virtual_handle_fault — resuming\n",
                         siginfo->si_addr );
            return TRUE;
        }
        status = frec.ExceptionCode;
    }

    if (!jmp)
    {
        if (!status) status = STATUS_ACCESS_VIOLATION;
        if (g_igx_fault_hold)
        {
            fprintf( stderr, "[iGameCX] fault at %p in host code below a program's call\n", siginfo->si_addr );
            igx_print_fault_context( context );
            for (;;) pause();
        }
        zone->fault_pc = PC_sig(context);
        zone->fault_addr = (ULONG_PTR)siginfo->si_addr;
        data->igx_hook_zone = NULL;
        data->igx_park_jmp = NULL;
        REGn_sig(0, context) = (ULONG_PTR)zone->jb;
        REGn_sig(1, context) = (ULONG_PTR)(unsigned int)status;
        PC_sig(context)      = (ULONG_PTR)_longjmp;
        return TRUE;
    }

    {
        static unsigned int seen;
        if (g_igx_unix_try_tr || seen < 8)
            fprintf( stderr, "[iGameCX P6-174 UNIXTRY] #%u fa=%p pc=%p sp=%p jmp_buf=%p — "
                             "longjmp to the unix __EXCEPT instead of dispatching to the guest\n",
                     ++seen, siginfo->si_addr, (void *)PC_sig(context),
                     (void *)SP_sig(context), jmp );
    }
    REGn_sig(0, context) = (ULONG_PTR)jmp;
    REGn_sig(1, context) = 1;
    PC_sig(context)      = (ULONG_PTR)__wine_unix_longjmp;
    data->jmp_buf = NULL;
    return TRUE;
}
#endif


#if defined(__APPLE__) && defined(__aarch64__)
static __thread uint64_t igamecx_p6206_native_thread_id;

static inline void igamecx_p6206_capture_native_thread_id(void)
{
    if (getenv( "IGAMECX_NATIVE_FAULT_IDENTITY" ))
        pthread_threadid_np( NULL, &igamecx_p6206_native_thread_id );
}

static inline void igamecx_apple_x18_save_tsd( void *teb )
{
    __asm__ volatile (
        "mrs x9, TPIDRRO_EL0\n\t"
        "and x9, x9, #~7\n\t"
        "str %0, [x9, #48]\n\t"
        : : "r"(teb) : "x9", "memory");
}

#define IGAMECX_F9_RESTORE_X18()                                  \
    __asm__ volatile (                                            \
        "mrs x9, TPIDRRO_EL0\n\t"                                 \
        "and x9, x9, #~7\n\t"                                     \
        "ldr x18, [x9, #48]\n\t"                                  \
        : : : "x9", "memory")

static inline void *igamecx_apple_x18_read_tsd(void)
{
    void *teb;
    __asm__ volatile (
        "mrs x9, TPIDRRO_EL0\n\t"
        "and x9, x9, #~7\n\t"
        "ldr %0, [x9, #48]\n\t"
        : "=r"(teb) : : "x9", "memory");
    return teb;
}

static inline void *igamecx_apple_x18_read_tsd(void);

static void igamecx_apple_x18_fixup_frame( void *sigcontext )
{
    ucontext_t *uc = sigcontext;
    void *teb;

    g_igamecx_signal_seq++;
    g_igamecx_x18_frame_repaired = 0;
    if (!uc || !uc->uc_mcontext || (uintptr_t)uc->uc_mcontext <= 0x10000) return;
    if (uc->uc_mcontext->__ss.__x[18]) return;
    if (!(teb = igamecx_apple_x18_read_tsd())) return;
    uc->uc_mcontext->__ss.__x[18] = (uintptr_t)teb;
    g_igamecx_x18_frame_repaired = 1;
    {
        static unsigned int seen;
        if (seen < 8 && !(igx_exitfix_enabled & 2))
            fprintf( stderr, "[iGameCX P6-155] signal frame had x18=0 at pc=%#llx — restored "
                             "TEB %p so sigreturn does not resume with a NULL TEB (#%u)\n",
                     (unsigned long long)PC_sig( uc ), teb, ++seen );
        else if (seen < 8)
        {
            char b[160], *o = b; unsigned long long v; int sh; const char *m1 = "[iGameCX P6-155] signal frame had x18=0 at pc=0x";
            const char *m2 = " - restored TEB 0x"; const char *m3 = " so sigreturn does not resume with a NULL TEB (#"; ssize_t wr;
            while (*m1) *o++ = *m1++;
            v = (unsigned long long)PC_sig( uc ); for (sh = 60; sh >= 0; sh -= 4) *o++ = "0123456789abcdef"[(v >> sh) & 15];
            while (*m2) *o++ = *m2++;
            v = (unsigned long long)(uintptr_t)teb; for (sh = 60; sh >= 0; sh -= 4) *o++ = "0123456789abcdef"[(v >> sh) & 15];
            while (*m3) *o++ = *m3++;
            *o++ = '0' + ++seen; *o++ = ')'; *o++ = '\n';
            wr = write( 2, b, o - b ); (void)wr;
        }
    }
}

extern void igamecx_apple_sigreturn_x18_trampoline(void);

static inline void igamecx_prepare_sigreturn_x18_restore( ucontext_t *sigcontext )
{
    REGn_sig( 16, sigcontext ) = PC_sig( sigcontext );
    PC_sig( sigcontext ) = (ULONG_PTR)igamecx_apple_sigreturn_x18_trampoline;
}

__ASM_GLOBAL_FUNC( igamecx_apple_sigreturn_x18_trampoline,
                   "mrs x9, TPIDRRO_EL0\n\t"
                   "bic x9, x9, #0x7\n\t"
                   "ldr x18, [x9, #48]\n\t"
                   "br x16" )

#else
#define igamecx_apple_x18_save_tsd(teb)  ((void)(teb))
#define IGAMECX_F9_RESTORE_X18()         ((void)0)
static inline void *igamecx_apple_x18_read_tsd(void) { return (void *)-1; }
#define igamecx_prepare_sigreturn_x18_restore(sigcontext) ((void)0)
#define igamecx_apple_x18_fixup_frame(sigcontext) ((void)0)
#endif


#ifdef __APPLE__
static void igx_foreign_fault( int sig, siginfo_t *siginfo, void *sigcontext )
{
    static struct { _Atomic uintptr_t thread, pc, addr, since, last; } seen[16];
    ucontext_t *context = sigcontext;
    uintptr_t thread = pthread_mach_thread_np( pthread_self() ), pc = PC_sig( context ), addr = (uintptr_t)siginfo->si_addr;
    uintptr_t now = clock_gettime_nsec_np( CLOCK_UPTIME_RAW ) / 1000000;
    unsigned int slot = (thread >> 8) % ARRAY_SIZE(seen);
    struct sigaction dfl;

    if (seen[slot].thread != thread || seen[slot].pc != pc || seen[slot].addr != addr || now - seen[slot].last > 100)
    {
        seen[slot].thread = thread;
        seen[slot].pc = pc;
        seen[slot].addr = addr;
        seen[slot].since = seen[slot].last = now;
        return;
    }
    seen[slot].last = now;
    if (now - seen[slot].since < 1000) return;

    fprintf( stderr, "[iGameCX] fault %d at %p that nothing repairs, on a thread that is not a program's (main %d)\n", sig, siginfo->si_addr,
             pthread_main_np() );
    igx_print_fault_context( context );
    if (g_igx_fault_hold) for (;;) pause();
    memset( &dfl, 0, sizeof(dfl) );
    dfl.sa_handler = SIG_DFL;
    (sigaction)( sig, &dfl, NULL );
}
#endif

/**********************************************************************
 *		segv_handler
 *
 * Handler for SIGSEGV and related errors.
 */
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static void igamecx_usd_move_base( ucontext_t *context, unsigned int Rn, int64_t by )
{
    if (Rn == 31) SP_sig(context) += by;
    else REGn_sig(Rn, context) += by;
}

static void igamecx_usd_writeback( ucontext_t *context, uint32_t inst )
{
    int imm9 = (int)((inst >> 12) & 0x1ff);

    if ((inst & 0x01200400U) != 0x00000400U) return;
    if (imm9 & 0x100) imm9 |= ~0x1ff;
    igamecx_usd_move_base( context, (inst >> 5) & 0x1f, imm9 );
}

static int igamecx_usd_emulate( ucontext_t *context, void *fault_addr )
{
    if (!user_shared_data) return 0;
    uintptr_t addr = (uintptr_t)fault_addr;
    if (g_igamecx_sigcontext_trace && addr >= 0x7ffe0000UL && addr < 0x80000000UL)
    {
        uint32_t inst0 = *(volatile uint32_t *)PC_sig( context );
        if (addr < 0x7ffe1000UL)
            fprintf( stderr, "[USD-EMU] fault=0x%lx off=0x%lx instr=%08x usd[off]=0x%llx\n",
                     (unsigned long)addr, (unsigned long)(addr - 0x7ffe0000UL), inst0,
                     (unsigned long long)*(volatile uint64_t *)((uintptr_t)user_shared_data + (addr - 0x7ffe0000UL)) );
        else
            fprintf( stderr, "[USD-EMU] fault=0x%lx OUT-OF-USD instr=%08x -> DECLINE\n",
                     (unsigned long)addr, inst0 );
    }
    if (addr < 0x7ffe0000UL || addr >= 0x7ffe1000UL) return 0;

    static volatile int unknown_logged;
    uint32_t inst = *(volatile uint32_t *)PC_sig( context );
    unsigned int Rt = inst & 0x1f;
    unsigned int Rn = (inst >> 5) & 0x1f;
    unsigned int Rt2 = (inst >> 10) & 0x1f;
    uintptr_t src = (uintptr_t)user_shared_data + (addr - 0x7ffe0000UL);

    if ((inst & 0x3FFFFC00U) == 0x08DFFC00U)
    {
        unsigned int size = (inst >> 30) & 3;
        uint64_t v;
        switch (size)
        {
            case 0: v = *(volatile uint8_t  *)src; break;
            case 1: v = *(volatile uint16_t *)src; break;
            case 2: v = *(volatile uint32_t *)src; break;
            case 3: v = *(volatile uint64_t *)src; break;
            default: return 0;
        }
        if (Rt != 31) REGn_sig(Rt, context) = v;
        PC_sig( context ) += 4;
        return 1;
    }

    if ((inst & 0x3FC00000U) == 0x39400000U)
    {
        unsigned int size = (inst >> 30) & 3;
        unsigned int imm12 = (inst >> 10) & 0xfff;
        uint64_t base = REGn_sig(Rn, context);
        uint64_t off = (uint64_t)imm12 << size;
        uintptr_t fa = (uintptr_t)base + off;
        if (fa < 0x7ffe0000UL || fa >= 0x7ffe1000UL) return 0;
        src = (uintptr_t)user_shared_data + (fa - 0x7ffe0000UL);
        uint64_t v;
        switch (size)
        {
            case 0: v = *(volatile uint8_t  *)src; break;
            case 1: v = *(volatile uint16_t *)src; break;
            case 2: v = *(volatile uint32_t *)src; break;
            case 3: v = *(volatile uint64_t *)src; break;
            default: return 0;
        }
        if (Rt != 31) REGn_sig(Rt, context) = v;
        PC_sig( context ) += 4;
        return 1;
    }

    if ((inst & 0x3A400000U) == 0x28400000U)
    {
        unsigned int opc = inst >> 30, mode = (inst >> 23) & 3, vector = (inst >> 26) & 1;
        unsigned int size = vector ? 4u << opc : opc == 2 ? 8 : 4;
        int imm7 = (int)((inst >> 15) & 0x7f);
        if (opc == 3 || (!vector && opc == 1 && mode == 0) || src + 2 * size > (uintptr_t)user_shared_data + 0x1000)
            goto usd_decline;
        if (imm7 & 0x40) imm7 |= ~0x7f;
        if (vector)
        {
            __uint128_t *v = (__uint128_t *)context->uc_mcontext->__ns.__v;
            v[Rt] = 0;  memcpy( &v[Rt],  (const void *)src, size );
            v[Rt2] = 0; memcpy( &v[Rt2], (const void *)(src + size), size );
        }
        else
        {
            uint64_t v1 = 0, v2 = 0;
            memcpy( &v1, (const void *)src, size );
            memcpy( &v2, (const void *)(src + size), size );
            if (opc == 1) { v1 = (int64_t)(int32_t)v1; v2 = (int64_t)(int32_t)v2; }
            if (Rt  != 31) REGn_sig(Rt,  context) = v1;
            if (Rt2 != 31) REGn_sig(Rt2, context) = v2;
        }
        if (mode & 1) igamecx_usd_move_base( context, Rn, (int64_t)imm7 * (int)size );
        PC_sig( context ) += 4;
        return 1;
    }

    if ((inst & 0x3E400000U) == 0x3C400000U)
    {
        __uint128_t *v = (__uint128_t *)context->uc_mcontext->__ns.__v;
        unsigned int size = (inst >> 30) & 3, nbytes = inst & 0x00800000U ? 16 : 1u << size;
        if ((nbytes == 16 && size) || src + nbytes > (uintptr_t)user_shared_data + 0x1000) goto usd_decline;
        v[Rt] = 0; memcpy( &v[Rt], (const void *)src, nbytes );
        igamecx_usd_writeback( context, inst );
        PC_sig( context ) += 4;
        return 1;
    }

    if (((inst & 0x3F200C00U) == 0x19000000U && (inst & 0x00C00000U)) || (inst & 0x3FFFFC00U) == 0x38BFC000U)
    {
        unsigned int size = (inst >> 30) & 3, opc = (inst & 0x20000000U) ? 1 : (inst >> 22) & 3, bits = 8u << size;
        uint64_t v = 0;
        if ((opc == 2 && size == 3) || (opc == 3 && size >= 2)) goto usd_decline;
        memcpy( &v, (const void *)src, 1u << size );
        if (opc & 2) v = (uint64_t)((int64_t)(v << (64 - bits)) >> (64 - bits));
        if (opc == 3) v &= 0xffffffffULL;
        if (Rt != 31) REGn_sig(Rt, context) = v;
        PC_sig( context ) += 4;
        return 1;
    }

    if ((inst & 0x3E000000U) == 0x38000000U && !((inst & 0x01200C00U) == 0x00200000U))
    {
        unsigned int size = (inst >> 30) & 3;
        unsigned int opc  = (inst >> 22) & 3;
        unsigned int nbytes = 1u << size;
        if (opc == 0 || (opc == 2 && size == 3) || (opc == 3 && size >= 2))
            goto usd_decline;
        uint64_t raw = 0;
        switch (nbytes)
        {
            case 1: raw = *(volatile uint8_t  *)src; break;
            case 2: raw = *(volatile uint16_t *)src; break;
            case 4: raw = *(volatile uint32_t *)src; break;
            case 8: raw = *(volatile uint64_t *)src; break;
        }
        uint64_t v;
        if (opc == 2 || opc == 3)
        {
            unsigned int bits = nbytes * 8;
            int64_t s = (int64_t)(raw << (64 - bits)) >> (64 - bits);
            v = (uint64_t)s;
            if (opc == 3) v &= 0xffffffffULL;
        }
        else v = raw;
        if (Rt != 31) REGn_sig(Rt, context) = v;
        igamecx_usd_writeback( context, inst );
        PC_sig( context ) += 4;
        return 1;
    }

usd_decline:
    if (!unknown_logged)
    {
        unknown_logged = 1;
        fprintf( stderr,
                 "[iGameCX F4] USD fault not emulated: pc=0x%llx instr=0x%08x fault_addr=0x%llx\n",
                 (unsigned long long)PC_sig(context), inst,
                 (unsigned long long)(uintptr_t)fault_addr );
    }
    return 0;
}
#endif

extern int (*g_igx_fex_try_defer_signal_fn)(void);
extern int (*g_igx_fex_check_intr_fault_fn)(void *);
extern int (*g_igx_fex_capture_ctx_fn)(void *);

static __thread volatile sig_atomic_t igx_usr1_deferred;
static volatile int igx_usr1_deferred_armed;

static int igx_defer_trace(void)
{
    static int t = -1;
    if (t < 0) { const char *e = getenv("IGAMECX_P6_119_REQ_TRACE"); t = (e && *e == '1'); }
    return t;
}

static void igx_sigtrace( int sig, const char *action, void *host_pc, int si_code, void *addr )
{
    char b[160];
    int n;
    if (!igx_defer_trace()) return;
    n = snprintf( b, sizeof(b),
                  "[iGameCX P6-120 sigtrc] sig=%d %s tid=%04x hpc=%p code=%d addr=%p\n",
                  sig, action, (unsigned)GetCurrentThreadId(), host_pc, si_code, addr );
    if (n > 0) { if (n > (int)sizeof(b)) n = sizeof(b); (void)write( 2, b, n ); }
}

static volatile int g_igx_parked;
static int igx_suspend_trace(void)
{
    static int t = -1;
    if (t < 0) { const char *e = getenv("IGAMECX_SUSPEND_TRACE"); t = (e && *e == '1'); }
    return t;
}
static void igx_suspend_log( const char *action, void *host_pc, int parked )
{
    char b[160];
    int n;
    if (!igx_suspend_trace()) return;
    n = snprintf( b, sizeof(b), "[iGameCX SUSPEND] %s tid=%04x hpc=%p parked=%d\n",
                  action, (unsigned)GetCurrentThreadId(), host_pc, parked );
    if (n > 0) { if (n > (int)sizeof(b)) n = sizeof(b); (void)write( 2, b, n ); }
}

static void park_in_handler( ucontext_t *sigcontext );
static void handle_suspend_signal( ucontext_t *ucontext )
{
    CONTEXT context;
    int parked;

    struct thread_data *data = get_thread_data();

    if (is_inside_syscall( data, SP_sig(ucontext) ))
    {
        context.ContextFlags = CONTEXT_FULL | CONTEXT_EXCEPTION_REQUEST;
        NtGetContextThread( GetCurrentThread(), &context );
        if (igx_ctx_trace())
            igx_ctx_log( "[iGameCX CTX-SUSP] pre(sc) tid=%04x zmask=0x%03x pc=%llx sp=%llx frame=%p\n",
                         (unsigned)GetCurrentThreadId(), igx_ctx_zmask( &context ),
                         (unsigned long long)context.Pc, (unsigned long long)context.Sp,
                         (void *)get_syscall_frame( data ) );
        parked = __atomic_add_fetch( &g_igx_parked, 1, __ATOMIC_SEQ_CST );
        igx_suspend_log( "enter(sc)", (void *)PC_sig(ucontext), parked );
        igx_sigtrace( SIGUSR1, "wait_suspend-enter(sc)", (void *)PC_sig(ucontext), 0, NULL );
        wait_suspend( &context );
        igx_sigtrace( SIGUSR1, "wait_suspend-exit(sc)", (void *)PC_sig(ucontext), 0, NULL );
        parked = __atomic_sub_fetch( &g_igx_parked, 1, __ATOMIC_SEQ_CST );
        igx_suspend_log( "exit(sc)", (void *)PC_sig(ucontext), parked );
        if (igx_ctx_trace())
            igx_ctx_log( "[iGameCX CTX-SUSP] post(sc) tid=%04x zmask=0x%03x pc=%llx sp=%llx flags=0x%x\n",
                         (unsigned)GetCurrentThreadId(), igx_ctx_zmask( &context ),
                         (unsigned long long)context.Pc, (unsigned long long)context.Sp,
                         (unsigned)context.ContextFlags );
        NtSetContextThread( GetCurrentThread(), &context );
    }
    else
    {
        extern const ULONG_PTR call_user_mode_callback_user_stack_ptr;

        save_context( &context, ucontext );
        context.ContextFlags |= CONTEXT_EXCEPTION_REPORTING;
        if (PC_sig(ucontext) == call_user_mode_callback_user_stack_ptr)
            context.Pc = REGn_sig( 3, ucontext );
        if (igx_ctx_trace())
            igx_ctx_log( "[iGameCX CTX-SUSP] pre(jit) tid=%04x zmask=0x%03x pc=%llx sp=%llx\n",
                         (unsigned)GetCurrentThreadId(), igx_ctx_zmask( &context ),
                         (unsigned long long)context.Pc, (unsigned long long)context.Sp );
        parked = __atomic_add_fetch( &g_igx_parked, 1, __ATOMIC_SEQ_CST );
        igx_suspend_log( "enter", (void *)PC_sig(ucontext), parked );
        igx_sigtrace( SIGUSR1, "wait_suspend-enter", (void *)PC_sig(ucontext), 0, NULL );
        wait_suspend( &context );
        igx_sigtrace( SIGUSR1, "wait_suspend-exit", (void *)PC_sig(ucontext), 0, NULL );
        parked = __atomic_sub_fetch( &g_igx_parked, 1, __ATOMIC_SEQ_CST );
        igx_suspend_log( "exit", (void *)PC_sig(ucontext), parked );
        if (igx_ctx_trace())
            igx_ctx_log( "[iGameCX CTX-SUSP] post(jit) tid=%04x zmask=0x%03x pc=%llx sp=%llx flags=0x%x\n",
                         (unsigned)GetCurrentThreadId(), igx_ctx_zmask( &context ),
                         (unsigned long long)context.Pc, (unsigned long long)context.Sp,
                         (unsigned)context.ContextFlags );
        restore_context( data, &context, ucontext );
    }

}

void igamecx_replay_deferred_suspend(void)
{
    const sig_atomic_t deferred = igx_usr1_deferred;
    { struct thread_data *d = get_thread_data(); if (__builtin_expect( d && d->igx_quit_pending, 0 )) igx_quit_abort_here(); }
    if (!deferred) return;
    igx_usr1_deferred = 0;
    __atomic_sub_fetch( &igx_usr1_deferred_armed, 1, __ATOMIC_RELAXED );
    if (igx_defer_trace())
        fprintf( stderr, "[iGameCX P6-119 defer] replaying deferred suspend at syscall boundary\n" );
    pthread_kill( pthread_self(), SIGUSR1 );
}

uint64_t (*g_igx_fex_hle_probe_fault_fn)(uint64_t) = NULL;
static int igamecx_handle_hle_probe_fault( siginfo_t *siginfo, ucontext_t *context )
{
    uint64_t landing;

    if (!g_igx_fex_hle_probe_fault_fn) return 0;
    if (!(landing = g_igx_fex_hle_probe_fault_fn( (uint64_t)(ULONG_PTR)siginfo->si_addr ))) return 0;
    PC_sig(context) = landing;
    return 1;
}

static int igamecx_handle_interrupt_fault_page( siginfo_t *siginfo, ucontext_t *context )
{
    int cls;
    if (!__atomic_load_n( &igx_usr1_deferred_armed, __ATOMIC_RELAXED )) return 0;
    if (!g_igx_fex_check_intr_fault_fn) return 0;
    cls = g_igx_fex_check_intr_fault_fn( siginfo->si_addr );
    if (!cls) return 0;
    if (cls == 1)
    {
        PC_sig(context) += 4;
        return 1;
    }
    if (igx_usr1_deferred)
    {
        igx_usr1_deferred = 0;
        __atomic_sub_fetch( &igx_usr1_deferred_armed, 1, __ATOMIC_RELAXED );
        if (igx_defer_trace())
            fprintf( stderr, "[iGameCX P6-119 defer] replaying deferred suspend at section exit (pc=0x%llx)\n",
                     (unsigned long long)PC_sig(context) );
        park_in_handler( context );
    }
    return 1;
}

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
static int igamecx_probe_fault_qword( uintptr_t addr, uint64_t *value )
{
    vm_size_t copied = 0;
    if (!value || addr < 0x10000 || addr > 0x7fffffffffffULL - sizeof(*value)) return 0;
    return vm_read_overwrite( mach_task_self(), (vm_address_t)addr, sizeof(*value),
                              (vm_address_t)value, &copied ) == KERN_SUCCESS && copied == sizeof(*value);
}

static int igamecx_probe_fault_word( uintptr_t addr, uint32_t *value )
{
    vm_size_t copied = 0;
    if (!value || addr < 0x10000 || addr > 0x7fffffffffffULL - sizeof(*value)) return 0;
    return vm_read_overwrite( mach_task_self(), (vm_address_t)addr, sizeof(*value),
                              (vm_address_t)value, &copied ) == KERN_SUCCESS && copied == sizeof(*value);
}
#endif

static void segv_handler( int signal, siginfo_t *siginfo, void *sigcontext )
{
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    igamecx_xcpt_reg_receipt( signal, siginfo, sigcontext );
#endif
    {
    static int igx155_sig_once = -1;
    if (igx155_sig_once < 0) igx155_sig_once = getenv( "IGAMECX_HOST_FAULT_TRACE" ) ? 0 : 1;
    if (!igx155_sig_once++)
        fprintf( stderr, "[iGameCX P6-155] host fault #1 pid=%d ntid=%llu sig=%d addr=%p pc=%p lr=%p sp=%p\n",
                 getpid(), (unsigned long long)igamecx_p6206_native_thread_id,
                 signal, siginfo->si_addr, (void *)PC_sig((ucontext_t *)sigcontext),
                 (void *)LR_sig((ucontext_t *)sigcontext),
                 (void *)SP_sig((ucontext_t *)sigcontext) );
}
    if (!igamecx_apple_x18_read_tsd())
    {
        igx_foreign_fault( signal, siginfo, sigcontext );
        return;
    }
    IGAMECX_F9_RESTORE_X18();
    igamecx_apple_x18_fixup_frame( sigcontext );
    igx_sigtrace( signal, "enter", (void *)PC_sig( (ucontext_t *)sigcontext ),
                  siginfo ? siginfo->si_code : 0, siginfo ? siginfo->si_addr : NULL );
    igx_ctx_entry_trace( "segv", (ucontext_t *)sigcontext, 0 );
    if (igamecx_handle_interrupt_fault_page( siginfo, (ucontext_t *)sigcontext )) return;
    if (igamecx_handle_hle_probe_fault( siginfo, (ucontext_t *)sigcontext )) return;
    EXCEPTION_RECORD rec = { 0 };
    ucontext_t *context = sigcontext;
    DWORD64 esr = get_fault_esr( context );

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_usd_emulate( context, siginfo->si_addr )) return;
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    static volatile int probe_done;
    if (!probe_done && main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64)
    {
        probe_done = 1;
        Dl_info info = {0};
        unsigned int instr_word = 0;
        if (PC_sig(context)) igamecx_probe_fault_word( PC_sig(context), &instr_word );
        unsigned long long x29 = FP_sig( context );
        unsigned long long x30 = LR_sig( context );
        int dladdr_ok = dladdr( (void *)PC_sig(context), &info );
        Dl_info linfo = {0};
        int lr_ok = dladdr( (void *)(uintptr_t)x30, &linfo );
        fprintf( stderr,
                 "[iGameCX FEX SEGV] pc=0x%llx mod=%s sym=%s+0x%llx instr=0x%08x fault=0x%llx esr=0x%llx sp=0x%llx fp=0x%llx lr=0x%llx (mod=%s sym=%s)\n",
                 (unsigned long long)PC_sig(context),
                 dladdr_ok && info.dli_fname ? info.dli_fname : "?",
                 dladdr_ok && info.dli_sname ? info.dli_sname : "?",
                 dladdr_ok && info.dli_saddr ? (unsigned long long)((char *)PC_sig(context) - (char *)info.dli_saddr) : 0ULL,
                 instr_word,
                 (unsigned long long)(uintptr_t)siginfo->si_addr,
                 (unsigned long long)esr,
                 (unsigned long long)SP_sig(context),
                 x29, x30,
                 lr_ok && linfo.dli_fname ? linfo.dli_fname : "?",
                 lr_ok && linfo.dli_sname ? linfo.dli_sname : "?" );
        {
            extern void (*g_fex_p6_86_segv_dump_fn)(unsigned long long);
            if (g_fex_p6_86_segv_dump_fn)
                g_fex_p6_86_segv_dump_fn( (unsigned long long)PC_sig(context) );
        }
        {
            TEB *cur_teb = NtCurrentTeb();
            fprintf( stderr, "[iGameCX FEX SEGV thread] teb=%p tid=0x%llx\n",
                     cur_teb,
                     cur_teb ? (unsigned long long)(ULONG_PTR)cur_teb->ClientId.UniqueThread : 0ULL );
        }
        for (int r = 0; r <= 24; r += 4)
            fprintf( stderr,
                     "[iGameCX FEX SEGV regs] x%-2d=0x%016llx x%-2d=0x%016llx x%-2d=0x%016llx x%-2d=0x%016llx\n",
                     r,   (unsigned long long)REGn_sig(r,   context),
                     r+1, (unsigned long long)REGn_sig(r+1, context),
                     r+2, (unsigned long long)REGn_sig(r+2, context),
                     r+3, (unsigned long long)REGn_sig(r+3, context) );
        fprintf( stderr,
                 "[iGameCX FEX SEGV regs] x28=0x%016llx x29=0x%016llx x30=0x%016llx sp =0x%016llx\n",
                 (unsigned long long)REGn_sig(28, context),
                 (unsigned long long)FP_sig( context ),
                 (unsigned long long)LR_sig( context ),
                 (unsigned long long)SP_sig(context) );
        uint64_t fp = x29;
        for (int i = 0; i < 6 && fp && fp != 0xDEADBEEFDEADBEEFULL; i++) {
            if (fp < 0x10000 || fp >= 0x800000000000ULL) break;
            uint64_t saved_fp = 0, saved_lr = 0;
            if (!igamecx_probe_fault_qword( fp, &saved_fp ) ||
                !igamecx_probe_fault_qword( fp + 8, &saved_lr )) break;
            Dl_info finfo = {0};
            int fok = dladdr( (void *)(uintptr_t)saved_lr, &finfo );
            fprintf( stderr, "[iGameCX FEX SEGV bt#%d] fp=0x%llx lr=0x%llx (%s::%s)\n",
                     i, (unsigned long long)fp, (unsigned long long)saved_lr,
                     fok && finfo.dli_fname ? finfo.dli_fname : "?",
                     fok && finfo.dli_sname ? finfo.dli_sname : "?" );
            fp = saved_fp;
        }
        {
            uint64_t hsp = (uint64_t)SP_sig(context);
            if (hsp >= 0x10000 && hsp < 0x800000000000ULL) {
                int shown = 0;
                for (int i = 0; i < 512 && shown < 48; i++) {
                    uint64_t w = 0;
                    if (!igamecx_probe_fault_qword( hsp + i * 8, &w )) break;
                    if (w < 0x10000 || w >= 0x800000000000ULL) continue;
                    Dl_info wi = {0};
                    if (dladdr( (void *)(uintptr_t)w, &wi ) && wi.dli_fname) {
                        fprintf( stderr,
                                 "[iGameCX FEX SEGV hoststack] +0x%03x=0x%llx (%s::%s+0x%llx)\n",
                                 i * 8, (unsigned long long)w,
                                 wi.dli_fname, wi.dli_sname ? wi.dli_sname : "?",
                                 wi.dli_saddr ? (unsigned long long)((char *)(uintptr_t)w - (char *)wi.dli_saddr) : 0ULL );
                        shown++;
                    } else if (w >= 0x100000000ULL && w < 0x180000000ULL) {
                        fprintf( stderr, "[iGameCX FEX SEGV hoststack] +0x%03x=0x%llx (JIT-arena)\n",
                                 i * 8, (unsigned long long)w );
                        shown++;
                    }
                }
            }
        }
        uint32_t *pcw = (uint32_t *)PC_sig(context);
        if ((uintptr_t)pcw >= 0x1000 && (uintptr_t)pcw < 0x800000000000ULL) {
            fprintf( stderr, "[iGameCX FEX SEGV disasm] " );
            for (int i = -4; i <= 11; i++) {
                uint32_t word = 0;
                if (!igamecx_probe_fault_word( (uintptr_t)(pcw + i), &word )) break;
                fprintf( stderr, "%c0x%08x ", (i == 0 ? '*' : ' '), word );
            }
            fprintf( stderr, "\n" );
        } else {
            fprintf( stderr, "[iGameCX FEX SEGV disasm] (skipped: pc=0x%llx not a code address)\n",
                     (unsigned long long)(uintptr_t)pcw );
        }
        extern void (*g_fex_dump_guest_state_fn)(const char *);
        if (g_fex_dump_guest_state_fn) g_fex_dump_guest_state_fn( "segv-trampoline" );
        else fprintf( stderr, "[iGameCX FEX SEGV] dump fn unavailable (bridge not yet loaded?)\n" );
        extern void (*g_fex_p6_86_segv_dump_fn)(unsigned long long);
        if (g_fex_p6_86_segv_dump_fn)
            g_fex_p6_86_segv_dump_fn( (unsigned long long)PC_sig(context) );
    }
#endif

    rec.NumberParameters = 2;
    if ((esr & 0xf0000000) == 0x80000000) rec.ExceptionInformation[0] = EXCEPTION_EXECUTE_FAULT;
    else if (esr & 0x40) rec.ExceptionInformation[0] = EXCEPTION_WRITE_FAULT;
    else rec.ExceptionInformation[0] = EXCEPTION_READ_FAULT;
    rec.ExceptionInformation[1] = (ULONG_PTR)siginfo->si_addr;
    if (!virtual_handle_fault( get_thread_data(), &rec, (void *)SP_sig(context) ))
    {
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
        igamecx_smc_write_served( context, esr );
#endif
        return;
    }
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_guest_fault32_first( context, siginfo, esr, (unsigned int)rec.ExceptionCode )) return;
#endif
    if (handle_syscall_fault( get_thread_data(), context, &rec )) return;
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_try_retry_x18_fault( context, siginfo )) return;
    if (igamecx_unix_try_recovery( context, siginfo, TRUE, rec.ExceptionCode )) return;
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_try_dispatch_jit_data_av( context, siginfo, esr,
                                          (unsigned int)rec.ExceptionCode )) return;
    if (igamecx_try_dispatch_guest_fault32( context, siginfo, esr,
                                            (unsigned int)rec.ExceptionCode )) return;
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_clone_sigframe_and_dispatch( context, &rec,
                                              igamecx_dispatch_setup_exception ))
        return;
#endif
    setup_exception( context, &rec );
}


/**********************************************************************
 *		ill_handler
 *
 * Handler for SIGILL.
 */
static void ill_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    IGAMECX_F9_RESTORE_X18();
    igamecx_apple_x18_fixup_frame( sigcontext );
    EXCEPTION_RECORD rec = { EXCEPTION_ILLEGAL_INSTRUCTION };
    ucontext_t *context = sigcontext;

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    static volatile int probe_done_ill;
    if (!probe_done_ill && main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64)
    {
        probe_done_ill = 1;
        unsigned int iw = PC_sig(context) ? *(volatile unsigned int *)PC_sig(context) : 0;
        Dl_info info = {0};
        const char *sym = (dladdr((void*)PC_sig(context), &info) && info.dli_sname) ? info.dli_sname : "?";
        fprintf( stderr, "[iGameCX FEX SIGILL] pc=0x%llx instr=0x%08x sym=%s sp=0x%llx\n",
                 (unsigned long long)PC_sig(context), iw, sym, (unsigned long long)SP_sig(context) );
    }

    {
        static volatile int probe_done_ill_libm;
        uintptr_t pc = PC_sig(context);
        if (!probe_done_ill_libm && pc >= 0x180000000ULL && pc < 0x1e5934000ULL)
        {
            probe_done_ill_libm = 1;
            Dl_info info = {0};
            int dl_ok = dladdr( (void *)pc, &info );
            fprintf( stderr,
                     "[iGameCX P4-6.3R SIGILL libm] pc=0x%llx mod=%s sym=%s sp=0x%llx fp=0x%llx lr=0x%llx\n",
                     (unsigned long long)pc,
                     dl_ok && info.dli_fname ? info.dli_fname : "?",
                     dl_ok && info.dli_sname ? info.dli_sname : "?",
                     (unsigned long long)SP_sig(context),
                     (unsigned long long)FP_sig( context ),
                     (unsigned long long)LR_sig( context ) );
            uint64_t fp = FP_sig( context );
            for (int i = 0; i < 12 && fp; i++) {
                if (fp < 0x10000 || fp >= 0x800000000000ULL) break;
                uint64_t saved_fp = *(volatile uint64_t *)(uintptr_t)fp;
                uint64_t saved_lr = *(volatile uint64_t *)(uintptr_t)(fp + 8);
                Dl_info finfo = {0};
                int fok = dladdr( (void *)(uintptr_t)saved_lr, &finfo );
                fprintf( stderr,
                         "[iGameCX P4-6.3R SIGILL bt#%d] fp=0x%llx lr=0x%llx (%s::%s)\n",
                         i, (unsigned long long)fp, (unsigned long long)saved_lr,
                         fok && finfo.dli_fname ? finfo.dli_fname : "?",
                         fok && finfo.dli_sname ? finfo.dli_sname : "?" );
                fp = saved_fp;
            }
            extern void igamecx_dump_syscall_ring( const char * );
            extern void igamecx_dump_malloc_ring( const char * );
            igamecx_dump_syscall_ring( "sigill-libm" );
            igamecx_dump_malloc_ring( "sigill-libm" );
        }
    }
#endif

    if (!(PSTATE_sig( context ) & 0x10) && /* AArch64 (not WoW) */
        !(PC_sig( context ) & 3))
    {
        ULONG instr = *(ULONG *)PC_sig( sigcontext );
        /* emulate mrs xN, CurrentEL */
        if ((instr & ~0x1f) == 0xd5384240) {
            ULONG reg = instr & 0x1f;
            /* ignore writes to xzr */
            if (reg != 31) REGn_sig(reg, sigcontext) = 0;
            PC_sig(sigcontext) += 4;
            return;
        }
    }

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64)
    {
        Dl_info info = {0};
        int dl_ok = dladdr( (void *)PC_sig(context), &info );
        if (dl_ok && info.dli_fname &&
            strstr( info.dli_fname, "libsystem_malloc" ))
        {
            fprintf( stderr,
                     "[iGameCX P4-6.3] AMD64 main image SIGILL inside %s — safe terminate "
                     "(scalable_zone guard corruption, non-recoverable). pc=0x%llx exit code 0xc000001d\n",
                     info.dli_fname,
                     (unsigned long long)PC_sig(context) );
            igamecx_dump_vm_map( "ill-sigill" );
            _exit( 0xc000001d );
        }
    }
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_clone_sigframe_and_dispatch( sigcontext, &rec,
                                              igamecx_dispatch_setup_exception ))
        return;
#endif
    setup_exception( sigcontext, &rec );
}


/**********************************************************************
 *		quit_handler
 *
 * Handler for SIGQUIT.
 */
static void bus_handler( int signal, siginfo_t *siginfo, void *sigcontext )
{
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    igamecx_xcpt_reg_receipt( signal, siginfo, sigcontext );
#endif
    {
    static int igx155_sig_once = -1;
    if (igx155_sig_once < 0) igx155_sig_once = getenv( "IGAMECX_HOST_FAULT_TRACE" ) ? 0 : 1;
    if (!igx155_sig_once++)
        fprintf( stderr, "[iGameCX P6-155] host fault #1 pid=%d ntid=%llu sig=%d addr=%p pc=%p lr=%p sp=%p\n",
                 getpid(), (unsigned long long)igamecx_p6206_native_thread_id,
                 signal, siginfo->si_addr, (void *)PC_sig((ucontext_t *)sigcontext),
                 (void *)LR_sig((ucontext_t *)sigcontext),
                 (void *)SP_sig((ucontext_t *)sigcontext) );
}
    IGAMECX_F9_RESTORE_X18();
    igamecx_apple_x18_fixup_frame( sigcontext );
    igx_sigtrace( signal, "enter", (void *)PC_sig( (ucontext_t *)sigcontext ),
                  siginfo ? siginfo->si_code : 0, siginfo ? siginfo->si_addr : NULL );
    igx_ctx_entry_trace( "bus", (ucontext_t *)sigcontext, 0 );
    if (igamecx_handle_interrupt_fault_page( siginfo, (ucontext_t *)sigcontext )) return;
    if (igamecx_handle_hle_probe_fault( siginfo, (ucontext_t *)sigcontext )) return;

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    {
        extern int (*g_igx_fex_handle_scatter_fault_fn)( uint64_t, uint64_t, uint64_t, uint64_t *, void *, int * );
        if (g_igx_fex_handle_scatter_fault_fn && main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64)
        {
            ucontext_t *uc = sigcontext;
            uint64_t regs[32];
            int i, adj = 0;
            for (i = 0; i < 29; i++) regs[i] = uc->uc_mcontext->__ss.__x[i];
            regs[29] = uc->uc_mcontext->__ss.__fp;
            regs[30] = uc->uc_mcontext->__ss.__lr;
            regs[31] = uc->uc_mcontext->__ss.__sp;
            if (g_igx_fex_handle_scatter_fault_fn( regs[28], (uint64_t)PC_sig(uc),
                                                   (uint64_t)(uintptr_t)siginfo->si_addr,
                                                   regs, &uc->uc_mcontext->__ns.__v[0], &adj ))
            {
                for (i = 0; i < 29; i++) uc->uc_mcontext->__ss.__x[i] = regs[i];
                uc->uc_mcontext->__ss.__fp = regs[29];
                uc->uc_mcontext->__ss.__lr = regs[30];
                PC_sig(uc) += adj;
                return;
            }
        }
    }

    {
        extern int (*g_igx_fex_handle_unaligned_fn)( uint64_t, uint64_t, uint64_t, uint64_t *, int * );
        extern int (*g_igx_fex_query_unaligned_write_fn)( uint64_t, const uint64_t *, uint64_t *, uint64_t * );
        DWORD64 unaligned_esr = get_fault_esr( sigcontext );
        BOOL data_abort = ESR_ELx_EC(unaligned_esr) == ESR_ELx_EC_DABT_LOW ||
                          ESR_ELx_EC(unaligned_esr) == ESR_ELx_EC_DABT_CUR;
        if (g_igx_fex_handle_unaligned_fn &&
            (!data_abort || ESR_ELx_ISS_DFSC(unaligned_esr) == ESR_ELx_ISS_DFSC_ALIGN_FAULT))
        {
            ucontext_t *uc = sigcontext;
            uint64_t regs[32];
            int i, adj = 0;
            for (i = 0; i < 29; i++) regs[i] = uc->uc_mcontext->__ss.__x[i];
            regs[29] = uc->uc_mcontext->__ss.__fp;
            regs[30] = uc->uc_mcontext->__ss.__lr;
            regs[31] = uc->uc_mcontext->__ss.__sp;
            if (g_igx_fex_query_unaligned_write_fn)
            {
                uint64_t address, size;
                if (g_igx_fex_query_unaligned_write_fn( PC_sig(uc), regs, &address, &size ))
                {
                    EXCEPTION_RECORD frec = { 0 };
                    NTSTATUS status;
                    siginfo_t write_info = *siginfo;
                    DWORD64 write_esr = get_fault_esr( uc ) | 0x40;
                    extern void (*g_igx_fex_smc_set_fault_pc_fn)(UINT_PTR);
                    if (g_igx_fex_smc_set_fault_pc_fn)
                        g_igx_fex_smc_set_fault_pc_fn( PC_sig(uc) );
                    frec.ExceptionInformation[1] = (ULONG_PTR)siginfo->si_addr;
                    status = igamecx_prepare_unaligned_write( address, size, &frec, (void *)SP_sig(uc) );
                    if (status == STATUS_RETRY)
                    {
                        igamecx_smc_write_served( uc, write_esr );
                        return;
                    }
                    if (status != STATUS_SUCCESS)
                    {
                        write_info.si_addr = (void *)frec.ExceptionInformation[1];
                        if (igamecx_try_dispatch_jit_data_av( uc, &write_info, write_esr, status )) return;
                        if (igamecx_try_dispatch_guest_fault32( uc, &write_info, write_esr, status )) return;
                        if (igamecx_clone_sigframe_and_dispatch( uc, &frec, igamecx_dispatch_setup_exception )) return;
                        setup_exception( uc, &frec );
                        return;
                    }
                }
            }
            if (g_igx_fex_handle_unaligned_fn( regs[28], (uint64_t)PC_sig(uc),
                                               (uint64_t)(uintptr_t)siginfo->si_addr,
                                               regs, &adj ))
            {
                for (i = 0; i < 29; i++) uc->uc_mcontext->__ss.__x[i] = regs[i];
                uc->uc_mcontext->__ss.__fp = regs[29];
                uc->uc_mcontext->__ss.__lr = regs[30];
                uc->uc_mcontext->__ss.__sp = regs[31];
                PC_sig(uc) += adj;
                return;
            }
        }
    }
#endif

    EXCEPTION_RECORD rec = { EXCEPTION_DATATYPE_MISALIGNMENT };

    igamecx_dump_sigctx("bus_handler ENTRY", (ucontext_t *)sigcontext);

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    {
        extern int (*g_igx_softmmu_is_scattered_fn)(uint64_t);
        static volatile int igx_scat_fault_logs;
        if (g_igx_softmmu_is_scattered_fn && igx_scat_fault_logs < 16 &&
            g_igx_softmmu_is_scattered_fn( (uint64_t)(uintptr_t)siginfo->si_addr ))
        {
            ucontext_t *c = sigcontext;
            Dl_info info = {0};
            const char *sym = (dladdr((void*)PC_sig(c), &info) && info.dli_sname) ? info.dli_sname : "?";
            igx_scat_fault_logs++;
            fprintf( stderr, "[iGameCX C-scatter FAULT#%d] pc=0x%llx sym=%s fault_addr=0x%llx (SCATTERED page — unconverted perimeter site or uncovered guest op)\n",
                     igx_scat_fault_logs, (unsigned long long)PC_sig(c), sym,
                     (unsigned long long)(uintptr_t)siginfo->si_addr );
        }
    }
    if (main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64)
    {
        static struct { unsigned long long pc, page; unsigned long long n; } igx_bus_hist[16];
        static unsigned igx_bus_kinds;
        static unsigned long long igx_bus_total;
        static int igx_bus_census = -1;

        if (igx_bus_census < 0)
        {
            const char *e = getenv( "IGAMECX_SIGBUS_CENSUS" );
            igx_bus_census = (e && e[0] == '0' && e[1] == '\0') ? 0 : 1;
        }
        if (igx_bus_census)
        {
            ucontext_t *cc = sigcontext;
            unsigned long long pc = (unsigned long long)PC_sig(cc);
            unsigned long long pg = ((unsigned long long)(uintptr_t)siginfo->si_addr) & ~0xfffull;
            unsigned i, slot = 16;

            igx_bus_total++;
            for (i = 0; i < igx_bus_kinds; i++)
                if (igx_bus_hist[i].pc == pc && igx_bus_hist[i].page == pg) { slot = i; break; }
            if (slot == 16 && igx_bus_kinds < 16)
            {
                slot = igx_bus_kinds++;
                igx_bus_hist[slot].pc = pc;
                igx_bus_hist[slot].page = pg;
                igx_bus_hist[slot].n = 0;
            }
            if (slot < 16) igx_bus_hist[slot].n++;

            if ((igx_bus_total & (igx_bus_total - 1)) == 0)
            {
                Dl_info bi = {0};
                const char *bsym = (dladdr((void*)(uintptr_t)pc, &bi) && bi.dli_sname) ? bi.dli_sname : "?";
                unsigned long long off = bi.dli_saddr ? (pc - (unsigned long long)(uintptr_t)bi.dli_saddr) : 0;
                fprintf( stderr, "[iGameCX SIGBUS census] n=%llu kinds=%u%s  this: %s+0x%llx pc=0x%llx page=0x%llx\n",
                         igx_bus_total, igx_bus_kinds,
                         igx_bus_kinds == 16 ? " (TABLE FULL — further distinct sites are not counted)" : "",
                         bsym, off, pc, pg );
                for (i = 0; i < igx_bus_kinds; i++)
                {
                    Dl_info di = {0};
                    const char *dsym = (dladdr((void*)(uintptr_t)igx_bus_hist[i].pc, &di) && di.dli_sname)
                                     ? di.dli_sname : "?";
                    unsigned long long doff = di.dli_saddr
                        ? (igx_bus_hist[i].pc - (unsigned long long)(uintptr_t)di.dli_saddr) : 0;
                    fprintf( stderr, "[iGameCX SIGBUS census]   %2u: %10llu  %s+0x%llx  page=0x%llx\n",
                             i, igx_bus_hist[i].n, dsym, doff, igx_bus_hist[i].page );
                }
            }
        }
    }

    static volatile int probe_done_bus;
    if (!probe_done_bus && main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64)
    {
        probe_done_bus = 1;
        ucontext_t *c = sigcontext;
        unsigned int iw = PC_sig(c) ? *(volatile unsigned int *)PC_sig(c) : 0;
        Dl_info info = {0};
        const char *sym = (dladdr((void*)PC_sig(c), &info) && info.dli_sname) ? info.dli_sname : "?";
        {
            extern int (*g_igx_softmmu_is_scattered_fn)(uint64_t);
            int scat = g_igx_softmmu_is_scattered_fn ?
                       g_igx_softmmu_is_scattered_fn( (uint64_t)(uintptr_t)siginfo->si_addr ) : 0;
            fprintf( stderr, "[iGameCX FEX SIGBUS] pc=0x%llx instr=0x%08x sym=%s fault_addr=0x%llx sp=0x%llx scattered=%d\n",
                     (unsigned long long)PC_sig(c), iw, sym,
                     (unsigned long long)(uintptr_t)siginfo->si_addr,
                     (unsigned long long)SP_sig(c), scat );
        }

        {
            static int g_p648c_inited = 0;
            static int g_p648c_enabled = 0;
            if (!g_p648c_inited) {
                const char *e = getenv("IGAMECX_SIGBUS_REGS_TRACE");
                g_p648c_enabled = (e && *e && *e != '0') ? 1 : 0;
                if (g_p648c_enabled)
                    fprintf(stderr,
                            "[iGameCX P6-48C] SIGBUS regs trace enabled (= IGAMECX_SIGBUS_REGS_TRACE=1)\n");
                g_p648c_inited = 1;
            }
            if (g_p648c_enabled) {
                unsigned long long fp = (unsigned long long)c->uc_mcontext->__ss.__fp;
                unsigned long long lr = (unsigned long long)c->uc_mcontext->__ss.__lr;
                unsigned long tid = (unsigned long)(uintptr_t)pthread_self();
                fprintf(stderr,
                        "[iGameCX P6-48C] SIGBUS meta: tid=0x%lx fp=0x%llx lr=0x%llx\n",
                        tid, fp, lr);
                fprintf(stderr,
                        "[iGameCX P6-48C] SIGBUS X0-7: 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx\n",
                        (unsigned long long)c->uc_mcontext->__ss.__x[0],
                        (unsigned long long)c->uc_mcontext->__ss.__x[1],
                        (unsigned long long)c->uc_mcontext->__ss.__x[2],
                        (unsigned long long)c->uc_mcontext->__ss.__x[3],
                        (unsigned long long)c->uc_mcontext->__ss.__x[4],
                        (unsigned long long)c->uc_mcontext->__ss.__x[5],
                        (unsigned long long)c->uc_mcontext->__ss.__x[6],
                        (unsigned long long)c->uc_mcontext->__ss.__x[7]);
                fprintf(stderr,
                        "[iGameCX P6-48C] SIGBUS X8-15: 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx\n",
                        (unsigned long long)c->uc_mcontext->__ss.__x[8],
                        (unsigned long long)c->uc_mcontext->__ss.__x[9],
                        (unsigned long long)c->uc_mcontext->__ss.__x[10],
                        (unsigned long long)c->uc_mcontext->__ss.__x[11],
                        (unsigned long long)c->uc_mcontext->__ss.__x[12],
                        (unsigned long long)c->uc_mcontext->__ss.__x[13],
                        (unsigned long long)c->uc_mcontext->__ss.__x[14],
                        (unsigned long long)c->uc_mcontext->__ss.__x[15]);
                fprintf(stderr,
                        "[iGameCX P6-48C] SIGBUS X16-23: 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx\n",
                        (unsigned long long)c->uc_mcontext->__ss.__x[16],
                        (unsigned long long)c->uc_mcontext->__ss.__x[17],
                        (unsigned long long)c->uc_mcontext->__ss.__x[18],
                        (unsigned long long)c->uc_mcontext->__ss.__x[19],
                        (unsigned long long)c->uc_mcontext->__ss.__x[20],
                        (unsigned long long)c->uc_mcontext->__ss.__x[21],
                        (unsigned long long)c->uc_mcontext->__ss.__x[22],
                        (unsigned long long)c->uc_mcontext->__ss.__x[23]);
                fprintf(stderr,
                        "[iGameCX P6-48C] SIGBUS X24-28: 0x%llx 0x%llx 0x%llx 0x%llx 0x%llx\n",
                        (unsigned long long)c->uc_mcontext->__ss.__x[24],
                        (unsigned long long)c->uc_mcontext->__ss.__x[25],
                        (unsigned long long)c->uc_mcontext->__ss.__x[26],
                        (unsigned long long)c->uc_mcontext->__ss.__x[27],
                        (unsigned long long)c->uc_mcontext->__ss.__x[28]);
                Dl_info fa_info = {0};
                int fa_ok = dladdr((void *)(uintptr_t)siginfo->si_addr, &fa_info);
                fprintf(stderr,
                        "[iGameCX P6-48C] SIGBUS fault_addr 0x%llx: dladdr=%d mod=%s sym=%s base=%p\n",
                        (unsigned long long)(uintptr_t)siginfo->si_addr, fa_ok,
                        fa_ok && fa_info.dli_fname ? fa_info.dli_fname : "?",
                        fa_ok && fa_info.dli_sname ? fa_info.dli_sname : "?",
                        fa_ok ? fa_info.dli_fbase : NULL);
                Dl_info lr_info = {0};
                int lr_ok = dladdr((void *)(uintptr_t)lr, &lr_info);
                fprintf(stderr,
                        "[iGameCX P6-48C] SIGBUS lr 0x%llx: dladdr=%d mod=%s sym=%s\n",
                        lr, lr_ok,
                        lr_ok && lr_info.dli_fname ? lr_info.dli_fname : "?",
                        lr_ok && lr_info.dli_sname ? lr_info.dli_sname : "?");
            }
        }

        {
            extern void (*g_fex_dump_guest_state_fn)(const char *);
            const char *e = getenv("IGAMECX_P6_635_SIGBUS_GUEST_DUMP");
            if (e && *e && *e != '0' && g_fex_dump_guest_state_fn) {
                g_fex_dump_guest_state_fn( "p6-635-sigbus" );
            }
        }

        {
            const char *e = getenv("IGAMECX_P6_88_STAGEC_DUMP");
            ucontext_t *c = sigcontext;
            unsigned int iw = PC_sig(c) ? *(volatile unsigned int *)PC_sig(c) : 0;
            if (e && *e && *e != '0' && iw == 0x390001ff) {
                extern void (*g_fex_p6_86_segv_dump_fn)(unsigned long long);
                if (g_fex_p6_86_segv_dump_fn)
                    g_fex_p6_86_segv_dump_fn( (unsigned long long)PC_sig(c) );
                extern void (*g_fex_dump_guest_state_fn)(const char *);
                if (g_fex_dump_guest_state_fn)
                    g_fex_dump_guest_state_fn( "p6-88-stagec" );
                extern void (*g_fex_p6_89_dump_state_at_fn)(unsigned long long, unsigned);
                if (g_fex_p6_89_dump_state_at_fn) {
                    unsigned qw = 64;
                    const char *q = getenv("IGAMECX_P6_89_STAGEC_STACK_QWORDS");
                    if (q && *q) qw = (unsigned)atoi(q);
                    g_fex_p6_89_dump_state_at_fn( (unsigned long long)REGn_sig(28, c), qw );
                }
                if (getenv("IGAMECX_P6_88_STAGEC_VMMAP")) {
                    extern void igamecx_dump_vm_map_ext( const char * );
                    igamecx_dump_vm_map_ext( "p6-88-stagec" );
                }
            }
        }

        {
            const char *e = getenv("IGAMECX_P6_94_NPP_SIGBUS_DUMP");
            ucontext_t *c = sigcontext;
            unsigned int iw = PC_sig(c) ? *(volatile unsigned int *)PC_sig(c) : 0;
            if (e && *e && *e != '0' && iw != 0x390001ff) {
                extern void (*g_fex_p6_86_segv_dump_fn)(unsigned long long);
                if (g_fex_p6_86_segv_dump_fn)
                    g_fex_p6_86_segv_dump_fn( (unsigned long long)PC_sig(c) );
                extern void (*g_fex_p6_89_dump_state_at_fn)(unsigned long long, unsigned);
                if (g_fex_p6_89_dump_state_at_fn) {
                    unsigned qw = 128;
                    const char *q = getenv("IGAMECX_P6_94_NPP_STACK_QWORDS");
                    if (q && *q) qw = (unsigned)atoi(q);
                    g_fex_p6_89_dump_state_at_fn( (unsigned long long)REGn_sig(28, c), qw );
                }
                {
                    unsigned long long fp = (unsigned long long)FP_sig( c );
                    for (int i = 0; i < 24 && fp >= 0x10000000ULL && fp < 0x800000000000ULL; ++i) {
                        unsigned long long next = ((volatile unsigned long long *)(uintptr_t)fp)[0];
                        unsigned long long ret  = ((volatile unsigned long long *)(uintptr_t)fp)[1];
                        Dl_info hi = {0};
                        const char *m = (dladdr((void*)(uintptr_t)ret, &hi) && hi.dli_fname) ? hi.dli_fname : "?";
                        const char *s = hi.dli_sname ? hi.dli_sname : "?";
                        fprintf(stderr, "[iGameCX P6-94NPP] host bt[%d] ret=0x%llx mod=%s sym=%s\n",
                                i, ret, m, s);
                        if (next <= fp) break;
                        fp = next;
                    }
                }
            }
        }
    }

#if defined(IGAMECX_MACOS_NATIVE)
    {
        static int s_disMacBus = -1;
        if (s_disMacBus == -1) { const char *e = getenv("IGAMECX_DISABLE_MACOS_SIGBUS_FAULT"); s_disMacBus = (e && e[0]=='1' && e[1]==0) ? 1 : 0; }
        if (!s_disMacBus) {
            ucontext_t *cbus = sigcontext;
            DWORD64 esrbus = get_fault_esr( cbus );
            EXCEPTION_RECORD frec = { 0 };
            frec.NumberParameters = 2;
            if ((esrbus & 0xf0000000) == 0x80000000) frec.ExceptionInformation[0] = EXCEPTION_EXECUTE_FAULT;
            else if (esrbus & 0x40) frec.ExceptionInformation[0] = EXCEPTION_WRITE_FAULT;
            else frec.ExceptionInformation[0] = EXCEPTION_READ_FAULT;
            frec.ExceptionInformation[1] = (ULONG_PTR)siginfo->si_addr;
            if (!virtual_handle_fault( get_thread_data(), &frec, (void *)SP_sig(cbus) ))
            {
                igamecx_smc_write_served( cbus, esrbus );
                return;
            }
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
            if (igamecx_guest_fault32_first( cbus, siginfo, esrbus, (unsigned int)frec.ExceptionCode )) return;
#endif
            if (handle_syscall_fault( get_thread_data(), cbus, &frec )) return;
            if (igamecx_try_retry_x18_fault( cbus, siginfo )) return;
            if (igamecx_unix_try_recovery( cbus, siginfo, TRUE, frec.ExceptionCode )) return;
            if (igamecx_try_dispatch_jit_data_av( cbus, siginfo, esrbus,
                                                  (unsigned int)frec.ExceptionCode )) return;
            if (igamecx_try_dispatch_guest_fault32( cbus, siginfo, esrbus,
                                                    (unsigned int)frec.ExceptionCode )) return;
            if (igamecx_clone_sigframe_and_dispatch( cbus, &frec, igamecx_dispatch_setup_exception )) return;
            setup_exception( cbus, &frec );
            return;
        }
    }
#endif

#if defined(__APPLE__) && TARGET_OS_IPHONE && !defined(IGAMECX_MACOS_NATIVE)
    {
        static int s_iosBusEn = -1, s_iosBusTr = 0;
        if (s_iosBusEn == -1) {
            const char *e = getenv("IGAMECX_IOS_SIGBUS_FAULT");
            const char *t = getenv("IGAMECX_IOS_SIGBUS_FAULT_TRACE");
            s_iosBusEn = (e && *e && *e != '0') ? 1 : 0;
            s_iosBusTr = (t && *t && *t != '0') ? 1 : 0;
            if (s_iosBusEn)
                fprintf( stderr, "[iGameCX P6-120] iOS-Sim SIGBUS->virtual_handle_fault servicing enabled\n" );
        }
        if (s_iosBusEn) {
            ucontext_t *cbus = sigcontext;
            DWORD64 esrbus = get_fault_esr( cbus );
            EXCEPTION_RECORD frec = { 0 };
            frec.NumberParameters = 2;
            if ((esrbus & 0xf0000000) == 0x80000000) frec.ExceptionInformation[0] = EXCEPTION_EXECUTE_FAULT;
            else if (esrbus & 0x40) frec.ExceptionInformation[0] = EXCEPTION_WRITE_FAULT;
            else frec.ExceptionInformation[0] = EXCEPTION_READ_FAULT;
            frec.ExceptionInformation[1] = (ULONG_PTR)siginfo->si_addr;
            {
                extern void (*g_igx_fex_smc_set_fault_pc_fn)(UINT_PTR);
                if (g_igx_fex_smc_set_fault_pc_fn)
                    g_igx_fex_smc_set_fault_pc_fn( (UINT_PTR)PC_sig(cbus) );
            }
            NTSTATUS iost = virtual_handle_fault( get_thread_data(), &frec, (void *)SP_sig(cbus) );
            if (s_iosBusTr)
                fprintf( stderr,
                         "[iGameCX P6-120 IOSBUS] fa=0x%llx instr=0x%08x esr=0x%llx -> vhf=0x%x\n",
                         (unsigned long long)(uintptr_t)siginfo->si_addr,
                         PC_sig(cbus) ? *(volatile unsigned int *)PC_sig(cbus) : 0u,
                         (unsigned long long)esrbus, (unsigned)iost );
            if (iost == STATUS_SUCCESS)
            {
                igamecx_smc_write_served( cbus, esrbus );
                return;
            }
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
            if (igamecx_guest_fault32_first( cbus, siginfo, esrbus, (unsigned int)frec.ExceptionCode )) return;
#endif
            if (handle_syscall_fault( get_thread_data(), cbus, &frec )) return;
            if (igamecx_try_retry_x18_fault( cbus, siginfo )) return;
            if (igamecx_unix_try_recovery( cbus, siginfo, TRUE, frec.ExceptionCode )) return;
            if (igamecx_try_dispatch_jit_data_av( cbus, siginfo, esrbus,
                                                  (unsigned int)frec.ExceptionCode )) return;
            if (igamecx_try_dispatch_guest_fault32( cbus, siginfo, esrbus,
                                                    (unsigned int)frec.ExceptionCode )) return;
            if (igamecx_clone_sigframe_and_dispatch( cbus, &frec, igamecx_dispatch_setup_exception )) return;
            setup_exception( cbus, &frec );
            return;
        }
    }
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    {
        static int g_p688init = 0, g_p688en = 0, g_p688tr = 0;
        if (!g_p688init) {
            const char *e1 = getenv("IGAMECX_P6_88_STAGEC_FIX");
            const char *e2 = getenv("IGAMECX_P6_88_STAGEC_FIX_TRACE");
            g_p688en = (e1 && *e1 && *e1 != '0') ? 1 : 0;
            g_p688tr = (e2 && *e2 && *e2 != '0') ? 1 : 0;
            g_p688init = 1;
            if (g_p688en) fprintf(stderr, "[iGameCX P6-88SC] Stage C stack-grow fix enabled\n");
        }
        if (g_p688en) {
            ucontext_t *c = sigcontext;
            uintptr_t fa = (uintptr_t)siginfo->si_addr;
            unsigned int iw = PC_sig(c) ? *(volatile unsigned int *)PC_sig(c) : 0;
            if (iw == 0x390001ff && (fa & 0xfffULL) == 0) {
                NTSTATUS st;
                rec.NumberParameters = 2;
                rec.ExceptionInformation[0] = EXCEPTION_WRITE_FAULT;
                rec.ExceptionInformation[1] = (ULONG_PTR)fa;
                st = virtual_handle_fault( get_thread_data(), &rec, (void *)SP_sig(c) );
                if (st == STATUS_SUCCESS) {
                    if (g_p688tr)
                        fprintf(stderr,
                                "[iGameCX P6-88SC] page committed fa=0x%llx pc=0x%llx -> resume\n",
                                (unsigned long long)fa, (unsigned long long)PC_sig(c));
                    return;
                }
                if (g_p688tr)
                    fprintf(stderr,
                            "[iGameCX P6-88SC] virtual_handle_fault fa=0x%llx -> 0x%x "
                            "(dispatching correct exception code, not DATATYPE_MISALIGNMENT)\n",
                            (unsigned long long)fa, (unsigned)st);
            }
        }
    }
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    {
        static int g_p664init = 0, g_p664en = 0, g_p664tr = 0;
        if (!g_p664init) {
            const char *e1 = getenv("IGAMECX_P6_64_BUS_AS_ACCESS_VIOLATION");
            const char *e2 = getenv("IGAMECX_P6_64_BUS_AV_TRACE");
            g_p664en = (e1 && *e1 && *e1 != '0') ? 1 : 0;
            g_p664tr = (e2 && *e2 && *e2 != '0') ? 1 : 0;
            g_p664init = 1;
            if (g_p664en) fprintf(stderr, "[iGameCX P6-64] BUS2AV translation enabled\n");
        }
        if (g_p664en) {
            ucontext_t *c = sigcontext;
            uintptr_t fa = (uintptr_t)siginfo->si_addr;
            unsigned int iw = PC_sig(c) ? *(volatile unsigned int *)PC_sig(c) : 0;
            int in_guest_va = (fa >= 0x100000000ULL && fa < 0x200000000ULL);
            int page_aligned = ((fa & 0xfff) == 0);
            int signature_strb_wzr = (iw == 0x390001ff);
            if (in_guest_va && page_aligned && signature_strb_wzr) {
                rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
                rec.NumberParameters = 2;
                rec.ExceptionInformation[0] = EXCEPTION_WRITE_FAULT;
                rec.ExceptionInformation[1] = (ULONG_PTR)fa;
                if (g_p664tr)
                    fprintf(stderr,
                            "[iGameCX P6-64 BUS2AV] CONVERTED si_code=%d fa=0x%llx pc=0x%llx instr=0x%08x -> ACCESS_VIOLATION WRITE\n",
                            siginfo->si_code, (unsigned long long)fa,
                            (unsigned long long)PC_sig(c), iw);
            } else if (g_p664tr) {
                fprintf(stderr,
                        "[iGameCX P6-64 BUS2AV] NOT-CONVERTED si_code=%d fa=0x%llx pc=0x%llx instr=0x%08x "
                        "in_guest_va=%d page_aligned=%d sig=%d\n",
                        siginfo->si_code, (unsigned long long)fa,
                        (unsigned long long)PC_sig(c), iw,
                        in_guest_va, page_aligned, signature_strb_wzr);
            }
        }
    }
#endif

    if (igamecx_unix_try_recovery( sigcontext, siginfo, FALSE, STATUS_ACCESS_VIOLATION )) return;

    if (igamecx_clone_sigframe_and_dispatch( sigcontext, &rec,
                                              igamecx_dispatch_setup_exception ))
        return;
#endif

    setup_exception( sigcontext, &rec );
}


#ifdef __APPLE__
#include <sys/syscall.h>
static void (*igx_host_slot_broken)( int slot );
static void DECLSPEC_NORETURN igx_slot_host_broken( ucontext_t *context, const char *what, int was_abort )
{
    uintptr_t fp = FP_sig( context ), low = SP_sig( context );
    sigset_t set;
    Dl_info info;
    int i;

    if (igx_host_slot_broken) igx_host_slot_broken( igx_self_slot() );
    if (was_abort)
    {
        sigemptyset( &set );
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        syscall( SYS_sigprocmask, SIG_SETMASK, &set, NULL );
#pragma clang diagnostic pop
    }
    sigfillset( &set );
    pthread_sigmask( SIG_SETMASK, &set, NULL );
    fprintf( stderr, "[iGameCX] %s in a system library on a thread of slot %d (image %04x): this child ends, its slot stays unused\n",
             what, igx_self_slot(), main_image_info.Machine );
    memset( &info, 0, sizeof(info) );
    dladdr( (void *)PC_sig( context ), &info );
    fprintf( stderr, "[iGameCX]   pc %#llx %s (%s)\n", (unsigned long long)PC_sig( context ), info.dli_sname ? info.dli_sname : "?",
             info.dli_fname ? info.dli_fname : "?" );
    for (i = 0; i < 16 && fp > low && fp - low < 0x800000 && !(fp & 15); i++)
    {
        uintptr_t next = ((uintptr_t *)fp)[0], ret = ((uintptr_t *)fp)[1];
        memset( &info, 0, sizeof(info) );
        dladdr( (void *)ret, &info );
        fprintf( stderr, "[iGameCX]   #%d %#lx %s (%s)\n", i, (unsigned long)ret, info.dli_sname ? info.dli_sname : "?",
                 info.dli_fname ? info.dli_fname : "?" );
        if (next <= fp) break;
        fp = next;
    }
    for (;;) pause();
}
#endif

/**********************************************************************
 *		trap_handler
 *
 * Handler for SIGTRAP.
 */
static void trap_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    struct thread_data *data = get_thread_data();
#ifdef __APPLE__
    if (igx_self_slot() > 0 && !(PC_sig( sigcontext ) & 3) && *(const unsigned int *)PC_sig( sigcontext ) == 0xd4200020)
        igx_slot_host_broken( sigcontext, "trap", 0 );
#endif
    IGAMECX_F9_RESTORE_X18();
    igamecx_apple_x18_fixup_frame( sigcontext );
    igx_sigtrace( signal, "enter", (void *)PC_sig( (ucontext_t *)sigcontext ),
                  siginfo ? siginfo->si_code : 0, siginfo ? siginfo->si_addr : NULL );
    EXCEPTION_RECORD rec = { 0 };
    ucontext_t *context = sigcontext;
    CONTEXT ctx;
    DWORD64 esr = 0;

    save_context( &ctx, sigcontext );

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    {
        static volatile int probe_done_trap_libm;
        uintptr_t pc = PC_sig(context);
        if (!probe_done_trap_libm && pc >= 0x180000000ULL && pc < 0x1e5934000ULL)
        {
            probe_done_trap_libm = 1;
            Dl_info info = {0};
            int dl_ok = dladdr( (void *)pc, &info );
            fprintf( stderr,
                     "[iGameCX P4-6.3R TRAP libm] pc=0x%llx mod=%s sym=%s sp=0x%llx fp=0x%llx lr=0x%llx si_code=%d\n",
                     (unsigned long long)pc,
                     dl_ok && info.dli_fname ? info.dli_fname : "?",
                     dl_ok && info.dli_sname ? info.dli_sname : "?",
                     (unsigned long long)SP_sig(context),
                     (unsigned long long)FP_sig( context ),
                     (unsigned long long)LR_sig( context ),
                     siginfo->si_code );
            fprintf( stderr,
                     "[iGameCX P4-6.3R TRAP regs] x0=0x%llx x1=0x%llx x2=0x%llx x3=0x%llx x4=0x%llx x5=0x%llx x6=0x%llx x7=0x%llx x8=0x%llx x9=0x%llx\n",
                     (unsigned long long)REGn_sig(0, context),
                     (unsigned long long)REGn_sig(1, context),
                     (unsigned long long)REGn_sig(2, context),
                     (unsigned long long)REGn_sig(3, context),
                     (unsigned long long)REGn_sig(4, context),
                     (unsigned long long)REGn_sig(5, context),
                     (unsigned long long)REGn_sig(6, context),
                     (unsigned long long)REGn_sig(7, context),
                     (unsigned long long)REGn_sig(8, context),
                     (unsigned long long)REGn_sig(9, context) );
            uint64_t fp = FP_sig( context );
            for (int i = 0; i < 14 && fp; i++) {
                if (fp < 0x10000 || fp >= 0x800000000000ULL) break;
                uint64_t saved_fp = *(volatile uint64_t *)(uintptr_t)fp;
                uint64_t saved_lr = *(volatile uint64_t *)(uintptr_t)(fp + 8);
                Dl_info finfo = {0};
                int fok = dladdr( (void *)(uintptr_t)saved_lr, &finfo );
                fprintf( stderr,
                         "[iGameCX P4-6.3R TRAP bt#%d] fp=0x%llx lr=0x%llx (%s::%s)\n",
                         i, (unsigned long long)fp, (unsigned long long)saved_lr,
                         fok && finfo.dli_fname ? finfo.dli_fname : "?",
                         fok && finfo.dli_sname ? finfo.dli_sname : "?" );
                fp = saved_fp;
            }
            extern void igamecx_dump_syscall_ring( const char * );
            extern void igamecx_dump_malloc_ring( const char * );
            extern void igamecx_dump_malloc_block_history( uint64_t );
            igamecx_dump_syscall_ring( "trap-libm" );
            uint64_t corrupted_x4 = REGn_sig(4, context);
            uint64_t corrupted_x8 = REGn_sig(8, context);
            igamecx_dump_malloc_block_history( corrupted_x4 );
            if (corrupted_x8 != corrupted_x4) {
                igamecx_dump_malloc_block_history( corrupted_x8 );
            }
            igamecx_dump_malloc_ring( "trap-libm" );
        }
    }
#endif

#ifdef linux
    switch (siginfo->si_code)
    {
    case TRAP_TRACE:
        esr = make_esr( ESR_ELx_EC_SOFTSTP_CUR, 0 );
        break;
    case TRAP_BRKPT:
        if (!(PSTATE_sig( sigcontext ) & 0x10) && /* AArch64 (not WoW) */
            !(PC_sig( sigcontext ) & 3))
            esr = make_esr( ESR_ELx_EC_BRK64, *(ULONG *)PC_sig( sigcontext ) >> 5 );
        break;
    }
#else
    esr = get_fault_esr( sigcontext );
#endif

    switch (ESR_ELx_EC(esr))
    {
    case ESR_ELx_EC_SOFTSTP_LOW:
    case ESR_ELx_EC_SOFTSTP_CUR:
        rec.ExceptionCode = EXCEPTION_SINGLE_STEP;
        break;
    case ESR_ELx_EC_BRK64: /* bkpt */
        switch (ESR_ELx_ISS_BRK_COMMENT(esr))
        {
        case 0xf000:
            ctx.Pc += 4;  /* skip the brk instruction */
            rec.ExceptionCode = EXCEPTION_BREAKPOINT;
            rec.NumberParameters = 1;
            break;
        case 0xf001:
            rec.ExceptionCode = STATUS_ASSERTION_FAILURE;
            break;
        case 0xf003:
            rec.ExceptionCode = STATUS_STACK_BUFFER_OVERRUN;
            rec.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
            rec.NumberParameters = 1;
            rec.ExceptionInformation[0] = ctx.X[0];
            NtRaiseException( &rec, &ctx, FALSE );
            break;
        case 0xf004:
            rec.ExceptionCode = EXCEPTION_INT_DIVIDE_BY_ZERO;
            break;
        }
        break;
    }

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_clone_sigframe_and_dispatch_raise( sigcontext, &rec, &ctx,
                                                    igamecx_dispatch_setup_raise_exception ))
        return;
#endif
    setup_raise_exception( data, sigcontext, &rec, &ctx );
}

/**********************************************************************
 *		fpe_handler
 *
 * Handler for SIGFPE.
 */
static void fpe_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    IGAMECX_F9_RESTORE_X18();
    igamecx_apple_x18_fixup_frame( sigcontext );
    EXCEPTION_RECORD rec = { 0 };

    switch (siginfo->si_code & 0xffff )
    {
#ifdef FPE_FLTSUB
    case FPE_FLTSUB:
        rec.ExceptionCode = EXCEPTION_ARRAY_BOUNDS_EXCEEDED;
        break;
#endif
#ifdef FPE_INTDIV
    case FPE_INTDIV:
        rec.ExceptionCode = EXCEPTION_INT_DIVIDE_BY_ZERO;
        break;
#endif
#ifdef FPE_INTOVF
    case FPE_INTOVF:
        rec.ExceptionCode = EXCEPTION_INT_OVERFLOW;
        break;
#endif
#ifdef FPE_FLTDIV
    case FPE_FLTDIV:
        rec.ExceptionCode = EXCEPTION_FLT_DIVIDE_BY_ZERO;
        break;
#endif
#ifdef FPE_FLTOVF
    case FPE_FLTOVF:
        rec.ExceptionCode = EXCEPTION_FLT_OVERFLOW;
        break;
#endif
#ifdef FPE_FLTUND
    case FPE_FLTUND:
        rec.ExceptionCode = EXCEPTION_FLT_UNDERFLOW;
        break;
#endif
#ifdef FPE_FLTRES
    case FPE_FLTRES:
        rec.ExceptionCode = EXCEPTION_FLT_INEXACT_RESULT;
        break;
#endif
#ifdef FPE_FLTINV
    case FPE_FLTINV:
#endif
    default:
        rec.ExceptionCode = EXCEPTION_FLT_INVALID_OPERATION;
        break;
    }
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_clone_sigframe_and_dispatch( sigcontext, &rec,
                                              igamecx_dispatch_setup_exception ))
        return;
#endif
    setup_exception( sigcontext, &rec );
}


/**********************************************************************
 *		int_handler
 *
 * Handler for SIGINT.
 */
static void int_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    IGAMECX_F9_RESTORE_X18();
    igamecx_apple_x18_fixup_frame( sigcontext );
    HANDLE handle;

    if (!p__wine_ctrl_routine) return;
    if (!NtCreateThreadEx( &handle, THREAD_ALL_ACCESS, NULL, NtCurrentProcess(),
                           p__wine_ctrl_routine, 0 /* CTRL_C_EVENT */, 0, 0, 0, 0, NULL ))
        NtClose( handle );
}


#ifdef __APPLE__
__attribute__((visibility("default"))) void igx_slot_fatal_end( int status )
{
    if (igx_self_slot() <= 0 || !igamecx_apple_x18_read_tsd() || !get_thread_data()) return;
    abort_thread( status );
}
#endif

/**********************************************************************
 *		abrt_handler
 *
 * Handler for SIGABRT.
 */
static void abrt_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
#ifdef __APPLE__
    if (igx_self_slot() > 0) igx_slot_host_broken( sigcontext, "SIGABRT", 1 );
#endif
    if (!igamecx_apple_x18_read_tsd()) return;
    IGAMECX_F9_RESTORE_X18();
    igamecx_apple_x18_fixup_frame( sigcontext );

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    static volatile int probe_done_abrt;
    if (!probe_done_abrt)
    {
        probe_done_abrt = 1;
        ucontext_t *ctx = sigcontext;
        Dl_info info = {0};
        unsigned int instr_word = PC_sig(ctx) ? *(volatile unsigned int *)PC_sig(ctx) : 0;
        int dl_ok = dladdr( (void *)PC_sig(ctx), &info );
        fprintf( stderr,
                 "[iGameCX P4-6.3 SIGABRT] pc=0x%llx mod=%s sym=%s instr=0x%08x sp=0x%llx fp=0x%llx lr=0x%llx machine=%u\n",
                 (unsigned long long)PC_sig(ctx),
                 dl_ok && info.dli_fname ? info.dli_fname : "?",
                 dl_ok && info.dli_sname ? info.dli_sname : "?",
                 instr_word,
                 (unsigned long long)SP_sig(ctx),
                 (unsigned long long)FP_sig( ctx ),
                 (unsigned long long)LR_sig( ctx ),
                 (unsigned)main_image_info.Machine );
        uint64_t fp = FP_sig( ctx );
        for (int i = 0; i < 6 && fp; i++) {
            if (fp < 0x10000 || fp >= 0x800000000000ULL) break;
            uint64_t saved_fp = *(volatile uint64_t *)(uintptr_t)fp;
            uint64_t saved_lr = *(volatile uint64_t *)(uintptr_t)(fp + 8);
            Dl_info finfo = {0};
            int fok = dladdr( (void *)(uintptr_t)saved_lr, &finfo );
            fprintf( stderr, "[iGameCX P4-6.3 SIGABRT bt#%d] fp=0x%llx lr=0x%llx (%s::%s)\n",
                     i, (unsigned long long)fp, (unsigned long long)saved_lr,
                     fok && finfo.dli_fname ? finfo.dli_fname : "?",
                     fok && finfo.dli_sname ? finfo.dli_sname : "?" );
            fp = saved_fp;
        }
    }

    if (main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64 || main_image_info.Machine == IMAGE_FILE_MACHINE_I386)
    {
        fprintf( stderr,
                 "[iGameCX P4-6.3] main image %04x SIGABRT — safe terminate "
                 "(host SEH cannot unwind FEX JIT frames; underlying heap "
                 "corruption is non-recoverable). exit code 0x%08x\n",
                 (unsigned)main_image_info.Machine, (unsigned)EXCEPTION_WINE_ASSERTION );
        if (getenv( "IGAMECX_VM_MAP_ON_ABORT" )) igamecx_dump_vm_map( "abrt-sigabrt" );
        else igamecx_vm_summary( "abrt-sigabrt" );
        _exit( (int)EXCEPTION_WINE_ASSERTION );
    }
#endif

    EXCEPTION_RECORD rec = { EXCEPTION_WINE_ASSERTION, EXCEPTION_NONCONTINUABLE };

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (igamecx_clone_sigframe_and_dispatch( sigcontext, &rec,
                                              igamecx_dispatch_setup_exception ))
        return;
#endif
    setup_exception( sigcontext, &rec );
}



int igx_exitdbg_on;
int (*g_igx_fex_pc_in_exec_fn)(void *, uint64_t);
void (*g_igx_fex_quit_arm_fn)(void *);
static void DECLSPEC_NORETURN igx_abort_now( struct thread_data *data )
{
    struct syscall_frame *frame = get_syscall_frame( data );
    if (frame && frame->syscall_cfa) user_mode_abort_thread( 0, frame );
    abort_thread( 0 );
}

void DECLSPEC_NORETURN igx_quit_abort_here(void)
{
    struct thread_data *data = get_thread_data();
    IGX_EXITDBG( "quit-pending: abort at a safe point", 0, 0 );
    igx_abort_now( data );
}

__attribute__((visibility("default")))
const volatile UINT *igamecx_syscall_frame_restore_flags(void)
{
    return &get_syscall_frame( get_thread_data() )->restore_flags;
}

__attribute__((visibility("default"))) void igx_unix_safe_wait_begin(void) { igx_safe_wait_begin(); }
__attribute__((visibility("default"))) void igx_unix_safe_wait_end(void) { igx_safe_wait_end(); }
__attribute__((visibility("default"))) void igx_unix_quit_poll(void) { igx_quit_poll(); }

void igx_quit_warm_tls(void)
{
    g_igamecx_signal_seq = g_igamecx_signal_seq;
    igx_usr1_deferred = igx_usr1_deferred;
}

volatile int *igx_quit_attach( void *th, void **prev )
{
    struct thread_data *data = get_thread_data();
    *prev = data->igx_fex_th;
    data->igx_fex_th = th;
    return &data->igx_quit_pending;
}

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach/thread_act.h>
#include <mach/thread_info.h>
#include <stdatomic.h>
#include <time.h>

struct igx_img { uintptr_t lo, hi; const char *name; };
#define IGX_MAXIMG 1600
static struct igx_img igx_imgs[2][IGX_MAXIMG];
static int igx_nimgs[2];
static _Atomic int igx_img_cur = -1;
_Atomic uint64_t igx_exit_t, igx_term_t;
#define IGX_MAXVICT 64
static struct { uintptr_t pc, lr; unsigned tid; } igx_vict[IGX_MAXVICT];
static _Atomic int igx_nvict;

static uint64_t igx_now_us(void) { return clock_gettime_nsec_np( CLOCK_UPTIME_RAW ) / 1000; }

static void igx_img_refresh(void)
{
    int nxt = (atomic_load( &igx_img_cur ) + 1) & 1, n = 0;
    uint32_t cnt = _dyld_image_count(), i, k;
    for (i = 0; i < cnt && n < IGX_MAXIMG; i++)
    {
        const struct mach_header_64 *mh = (const void *)_dyld_get_image_header( i );
        const struct load_command *lc;
        const char *nm, *b;
        uintptr_t slide, hi = 0;
        if (!mh || mh->magic != MH_MAGIC_64) continue;
        slide = (uintptr_t)_dyld_get_image_vmaddr_slide( i );
        lc = (const void *)(mh + 1);
        for (k = 0; k < mh->ncmds; k++, lc = (const void *)((const char *)lc + lc->cmdsize))
        {
            const struct segment_command_64 *sg = (const void *)lc;
            if (lc->cmd != LC_SEGMENT_64 || strcmp( sg->segname, "__TEXT" )) continue;
            hi = (uintptr_t)mh + sg->vmsize;
            break;
        }
        if (!hi) continue;
        nm = _dyld_get_image_name( i );
        b = nm ? strrchr( nm, '/' ) : NULL;
        igx_imgs[nxt][n].lo = (uintptr_t)mh;
        igx_imgs[nxt][n].hi = hi;
        igx_imgs[nxt][n].name = b ? b + 1 : (nm ? nm : "?");
        (void)slide;
        n++;
    }
    igx_nimgs[nxt] = n;
    atomic_store( &igx_img_cur, nxt );
}

static char *igx_ps( char *o, const char *s ) { while (*s) *o++ = *s++; return o; }
static char *igx_pdec( char *o, uint64_t v )
{
    char t[24]; int n = 0;
    do { t[n++] = '0' + v % 10; v /= 10; } while (v);
    while (n) *o++ = t[--n];
    return o;
}
static char *igx_phex( char *o, uint64_t v )
{
    int sh; int started = 0;
    *o++ = '0'; *o++ = 'x';
    for (sh = 60; sh >= 0; sh -= 4)
    {
        int d = (v >> sh) & 15;
        if (d || started || sh == 0) { *o++ = "0123456789abcdef"[d]; started = 1; }
    }
    return o;
}
static char *igx_paddr( char *o, uintptr_t a )
{
    int cur = atomic_load( &igx_img_cur ), i;
    if (cur >= 0)
        for (i = 0; i < igx_nimgs[cur]; i++)
            if (a >= igx_imgs[cur][i].lo && a < igx_imgs[cur][i].hi)
            {
                o = igx_ps( o, igx_imgs[cur][i].name );
                *o++ = '+';
                return igx_phex( o, a - igx_imgs[cur][i].lo );
            }
    o = igx_ps( o, "?" );
    return igx_phex( o, a );
}
static char *igx_phead( char *o, const char *what )
{
    uint64_t us = igx_now_us();
    o = igx_ps( o, "[EXITDBG t=" );
    o = igx_pdec( o, (us / 1000000) % 100000 ); *o++ = '.';
    { uint64_t f = us % 1000000; int d; for (d = 100000; d; d /= 10) *o++ = '0' + (f / d) % 10; }
    o = igx_ps( o, " tid=" ); o = igx_phex( o, pthread_mach_thread_np( pthread_self() ));
    *o++ = ' '; o = igx_ps( o, what );
    return o;
}
static void igx_flush( char *buf, char *o ) { ssize_t r; *o++ = '\n'; r = write( 2, buf, o - buf ); (void)r; }

static char *igx_pbt( char *o, uintptr_t pc, uintptr_t lr, uintptr_t fp, int max )
{
    int i;
    o = igx_ps( o, " pc=" ); o = igx_paddr( o, pc );
    o = igx_ps( o, " lr=" ); o = igx_paddr( o, lr );
    o = igx_ps( o, " bt:" );
    for (i = 0; i < max && fp && !(fp & 15); i++)
    {
        uintptr_t fr[2]; vm_size_t got = 0;
        if (vm_read_overwrite( mach_task_self(), fp, sizeof(fr), (vm_address_t)fr, &got ) || got != sizeof(fr)) break;
        *o++ = ' '; o = igx_paddr( o, fr[1] );
        if (fr[0] <= fp) break;
        fp = fr[0];
    }
    return o;
}

void igx_exitdbg_event( const char *what, uint64_t a, uint64_t b )
{
    char buf[512], *o;
    if (!igx_exitdbg_on) return;
    o = igx_phead( buf, what );
    *o++ = ' '; o = igx_phex( o, a ); *o++ = ' '; o = igx_phex( o, b );
    igx_flush( buf, o );
}

static void igx_exitdbg_quit( ucontext_t *uc, int inside )
{
    char buf[1400], *o;
    uintptr_t pc, lr, fp;
    int n;
    if (!igx_exitdbg_on) return;
    pc = (uintptr_t)uc->uc_mcontext->__ss.__pc; lr = (uintptr_t)uc->uc_mcontext->__ss.__lr;
    fp = (uintptr_t)uc->uc_mcontext->__ss.__fp;
    n = atomic_fetch_add( &igx_nvict, 1 );
    if (n < IGX_MAXVICT) { igx_vict[n].pc = pc; igx_vict[n].lr = lr; igx_vict[n].tid = pthread_mach_thread_np( pthread_self() ); }
    { uint64_t t64 = 0; pthread_threadid_np( NULL, &t64 );
      o = igx_phead( buf, "SIGQUIT-in-victim tid64=" ); o = igx_phex( o, t64 ); o = igx_ps( o, " inside_syscall=" ); }
    o = igx_pdec( o, inside );
    o = igx_ps( o, " cpsr=" ); o = igx_phex( o, uc->uc_mcontext->__ss.__cpsr );
    o = igx_ps( o, " x0=" ); o = igx_phex( o, uc->uc_mcontext->__ss.__x[0] );
    o = igx_pbt( o, pc, lr, fp, 14 );
    igx_flush( buf, o );
}

static void igx_dump_threads( int which )
{
    thread_act_array_t th; mach_msg_type_number_t cnt, i;
    unsigned self = pthread_mach_thread_np( pthread_self() );
    char buf[1800], *o;
    o = igx_phead( buf, "DUMP-begin which=" ); o = igx_pdec( o, which ); igx_flush( buf, o );
    if (task_threads( mach_task_self(), &th, &cnt )) return;
    for (i = 0; i < cnt; i++)
    {
        thread_extended_info_data_t ei; mach_msg_type_number_t ec = THREAD_EXTENDED_INFO_COUNT;
        arm_thread_state64_t st; mach_msg_type_number_t sc = ARM_THREAD_STATE64_COUNT;
        if (th[i] == self) continue;
        memset( &ei, 0, sizeof(ei) );
        thread_info( th[i], THREAD_EXTENDED_INFO, (thread_info_t)&ei, &ec );
        thread_suspend( th[i] );
        o = igx_phead( buf, "DUMP-thread" );
        o = igx_ps( o, " who=" ); o = igx_phex( o, th[i] );
        { thread_identifier_info_data_t ii; mach_msg_type_number_t ic = THREAD_IDENTIFIER_INFO_COUNT;
          if (!thread_info( th[i], THREAD_IDENTIFIER_INFO, (thread_info_t)&ii, &ic ))
          { o = igx_ps( o, " tid64=" ); o = igx_phex( o, ii.thread_id ); } }
        o = igx_ps( o, " name=" ); o = igx_ps( o, ei.pth_name[0] ? ei.pth_name : "-" );
        o = igx_ps( o, " runstate=" ); o = igx_pdec( o, ei.pth_run_state );
        o = igx_ps( o, " cpu=" ); o = igx_pdec( o, ei.pth_cpu_usage );
        if (!thread_get_state( th[i], ARM_THREAD_STATE64, (thread_state_t)&st, &sc ))
        {
            o = igx_ps( o, " x0=" ); o = igx_phex( o, st.__x[0] );
            o = igx_ps( o, " x1=" ); o = igx_phex( o, st.__x[1] );
            o = igx_ps( o, " x2=" ); o = igx_phex( o, st.__x[2] );
            o = igx_ps( o, " x3=" ); o = igx_phex( o, st.__x[3] );
            o = igx_pbt( o, (uintptr_t)st.__pc, (uintptr_t)st.__lr, (uintptr_t)st.__fp, 22 );
        }
        igx_flush( buf, o );
        thread_resume( th[i] );
    }
    for (i = 0; i < (mach_msg_type_number_t)(atomic_load( &igx_nvict ) < IGX_MAXVICT ? atomic_load( &igx_nvict ) : IGX_MAXVICT); i++)
    {
        Dl_info di, dl;
        o = igx_phead( buf, "VICTIM-sym" );
        o = igx_ps( o, " vtid=" ); o = igx_phex( o, igx_vict[i].tid );
        if (dladdr( (void *)igx_vict[i].pc, &di ) && di.dli_sname)
        { o = igx_ps( o, " pc=" ); o = igx_ps( o, di.dli_sname ); o = igx_ps( o, "+" ); o = igx_phex( o, igx_vict[i].pc - (uintptr_t)di.dli_saddr ); }
        if (dladdr( (void *)igx_vict[i].lr, &dl ) && dl.dli_sname)
        { o = igx_ps( o, " lr=" ); o = igx_ps( o, dl.dli_sname ); o = igx_ps( o, "+" ); o = igx_phex( o, igx_vict[i].lr - (uintptr_t)dl.dli_saddr ); }
        igx_flush( buf, o );
    }
    o = igx_phead( buf, "DUMP-end" ); igx_flush( buf, o );
}

static void *igx_watchdog( void *arg )
{
    int d1 = 0, d2 = 0;
    pthread_setname_np( "igx-exitdbg" );
    for (;;)
    {
        uint64_t now = igx_now_us() / 1000, et = atomic_load( &igx_exit_t ), tt = atomic_load( &igx_term_t );
        if (!et || (tt && tt < et)) et = tt;
        usleep( 4000 );
        if (!et) { igx_img_refresh(); continue; }
        if (!d1 && now - et > 120) { d1 = 1; igx_dump_threads( 1 ); }
        if (!d2 && now - et > 380) { d2 = 1; igx_dump_threads( 2 ); }
    }
    return NULL;
}

void igx_exitdbg_init(void)
{
    const char *e = getenv( "IGAMECX_EXITDBG" );
    pthread_t t; pthread_attr_t at;
    char buf[300], *o;
    { const char *f = getenv( "IGAMECX_EXITFIX" );
      igx_exitfix_enabled = f ? atoi( f ) : IGX_EXITFIX_DEFAULT;
      if (f) { char b2[200], *q = b2; ssize_t r; int k;
               q = igx_ps( q, "[EXITFIX] IGAMECX_EXITFIX=\"" ); for (k = 0; f[k] && k < 16; k++) *q++ = f[k]; q = igx_ps( q, "\" is read as " );
               if (igx_exitfix_enabled < 0) *q++ = '-';
               q = igx_pdec( q, igx_exitfix_enabled < 0 ? -(int64_t)igx_exitfix_enabled : igx_exitfix_enabled );
               q = igx_ps( q, igx_exitfix_enabled & 1 ? ": deferral+waiter hold ACTIVE" : ": deferral OFF (original termination)" );
               q = igx_ps( q, igx_exitfix_enabled & 2 ? ", signal-safe diagnostics on\n" : ", signal-safe diagnostics off\n" );
               r = write( 2, b2, q - b2 ); (void)r; } }
    if (!e || e[0] != '1') return;
    igx_exitdbg_on = 1;
    igx_img_refresh();
    o = igx_phead( buf, "init QUIT_DEFER=" );
    { const char *q = getenv( "IGAMECX_QUIT_DEFER" ); o = igx_ps( o, q ? q : "(unset)" ); }
    o = igx_ps( o, " T1=" ); { const char *q = getenv( "IGAMECX_T1" ); o = igx_ps( o, q ? q : "(unset)" ); }
    o = igx_ps( o, " T1_CHAIN=" ); { const char *q = getenv( "IGAMECX_T1_CHAIN" ); o = igx_ps( o, q ? q : "(unset)" ); }
    o = igx_ps( o, " EXITFIX=" ); { const char *q = getenv( "IGAMECX_EXITFIX" ); o = igx_ps( o, q ? q : "(unset)" ); }
    igx_flush( buf, o );
    pthread_attr_init( &at ); pthread_attr_setstacksize( &at, 256 * 1024 );
    pthread_create( &t, &at, igx_watchdog, NULL );
    pthread_detach( t );
}
void igx_exitdbg_mark_term(void) { if (igx_exitdbg_on && !atomic_load( &igx_term_t )) atomic_store( &igx_term_t, igx_now_us() / 1000 ); }
void igx_exitdbg_mark_exit(void) { if (igx_exitdbg_on) atomic_store( &igx_exit_t, igx_now_us() / 1000 ); }
#else
void igx_exitdbg_event( const char *what, uint64_t a, uint64_t b ) {}
void igx_exitdbg_init(void) { const char *f = getenv( "IGAMECX_EXITFIX" ); if (f) igx_exitfix_enabled = atoi( f ); }
void igx_exitdbg_mark_exit(void) {}
void igx_exitdbg_mark_term(void) {}
#define igx_exitdbg_quit(uc, inside) ((void)0)
#endif


#define IGX_QMAX 128
static _Atomic uintptr_t igx_q_slot[IGX_QMAX];
static int igx_q_fd[2] = { -1, -1 };
extern int __pthread_kill( mach_port_t, int );

static void igx_quit_register(void)
{
    uintptr_t me = pthread_mach_thread_np( pthread_self() );
    int i, have = 0;
    if (igx_q_fd[1] < 0 || !me) return;
    for (i = 0; i < IGX_QMAX && !have; i++) have = atomic_load( &igx_q_slot[i] ) == me;
    if (have) return;
    for (i = 0; i < IGX_QMAX && !have; i++)
    {
        uintptr_t zero = 0;
        have = atomic_compare_exchange_strong( &igx_q_slot[i], &zero, me );
    }
    if (have) { char c = 1; ssize_t r = write( igx_q_fd[1], &c, 1 ); (void)r; }
}

void igx_quit_unregister(void)
{
    uintptr_t me = pthread_mach_thread_np( pthread_self() );
    int i;
    if (igx_usr1_deferred)
    {
        igx_usr1_deferred = 0;
        __atomic_sub_fetch( &igx_usr1_deferred_armed, 1, __ATOMIC_RELAXED );
    }
    for (i = 0; i < IGX_QMAX; i++) if (atomic_load( &igx_q_slot[i] ) == me) atomic_store( &igx_q_slot[i], 0 );
}

static int igx_q_stop;
static pthread_t igx_q_thread;
static int igx_q_running;

static void *igx_quit_watchdog( void *arg )
{
    sigset_t all;
    sigfillset( &all );
    pthread_sigmask( SIG_BLOCK, &all, NULL );
    pthread_setname_np( "igx-quit" );
    for (;;)
    {
        char b[64];
        ssize_t r = __atomic_load_n( &igx_q_stop, __ATOMIC_ACQUIRE ) ? 0 : read( igx_q_fd[0], b, sizeof(b) );
        if (__atomic_load_n( &igx_q_stop, __ATOMIC_ACQUIRE )) break;
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) usleep( 10000 );
        for (;;)
        {
            int i, n = 0;
            for (i = 0; i < IGX_QMAX; i++)
            {
                uintptr_t v = atomic_load( &igx_q_slot[i] );
                if (!v) continue;
                n++;
                if (__pthread_kill( (mach_port_t)v, SIGQUIT ) == -1 && errno == ESRCH)
                {
                    uintptr_t expected = v;
                    atomic_compare_exchange_strong( &igx_q_slot[i], &expected, 0 );
                    n--;
                }
            }
            if (!n || __atomic_load_n( &igx_q_stop, __ATOMIC_ACQUIRE )) break;
            usleep( 1000 );
        }
    }
    return NULL;
}

static void igx_quit_watchdog_start(void)
{
    static atomic_flag started = ATOMIC_FLAG_INIT;
    pthread_t t;
    pthread_attr_t at;
    if (atomic_flag_test_and_set( &started )) return;
    if (pipe( igx_q_fd )) { igx_q_fd[0] = igx_q_fd[1] = -1; return; }
    fcntl( igx_q_fd[0], F_SETFD, FD_CLOEXEC ); fcntl( igx_q_fd[1], F_SETFD, FD_CLOEXEC );
    fcntl( igx_q_fd[1], F_SETFL, O_NONBLOCK );
    pthread_attr_init( &at ); pthread_attr_setstacksize( &at, 128 * 1024 );
    if (pthread_create( &t, &at, igx_quit_watchdog, NULL )) { close( igx_q_fd[0] ); close( igx_q_fd[1] ); igx_q_fd[0] = igx_q_fd[1] = -1; return; }
    igx_q_thread = t;
    igx_q_running = 1;
}

__attribute__((visibility("default"))) void igx_slot_image_teardown(void)
{
    extern void igx_close_fd_cache(void);

    igx_close_fd_cache();
    if (!igx_q_running) return;
    __atomic_store_n( &igx_q_stop, 1, __ATOMIC_RELEASE );
    close( igx_q_fd[1] );
    pthread_join( igx_q_thread, NULL );
    close( igx_q_fd[0] );
    igx_q_fd[0] = igx_q_fd[1] = -1;
    igx_q_running = 0;
}

static void quit_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    struct thread_data *data;
    const int saved_errno = errno;
    IGAMECX_F9_RESTORE_X18();
    igamecx_apple_x18_fixup_frame( sigcontext );
    IGX_EXITDBG( "quit_handler entry: pc, thread data", PC_sig(sigcontext), (uint64_t)(uintptr_t)get_thread_data() );
    if (!(data = get_thread_data())) { errno = saved_errno; return; }
    if (data->igx_ending) { errno = saved_errno; return; }

    if (__builtin_expect( igx_exitdbg_on, 0 )) igx_exitdbg_quit( sigcontext, is_inside_syscall( data, SP_sig(sigcontext) ));
    if (!(igx_exitfix_enabled & 1))
    {
        if (is_inside_syscall( data, SP_sig(sigcontext) )) abort_thread(0);
        igx_abort_now( data );
    }
    if (data->igx_safe_wait)
    {
        IGX_EXITDBG( "SIGQUIT in a lock-free wait: abort now", 0, 0 );
        igx_abort_now( data );
    }
    if (data->igx_fex_th && g_igx_fex_pc_in_exec_fn &&
        g_igx_fex_pc_in_exec_fn( data->igx_fex_th, PC_sig(sigcontext) ))
    {
        IGX_EXITDBG( "SIGQUIT in guest code: abort now", 0, 0 );
        igx_abort_now( data );
    }
    data->igx_quit_pending = 1;
    __atomic_signal_fence( __ATOMIC_SEQ_CST );
    igx_quit_register();
    if (data->igx_fex_th && g_igx_fex_quit_arm_fn) g_igx_fex_quit_arm_fn( data->igx_fex_th );
    IGX_EXITDBG( "SIGQUIT deferred to the next safe point", 0, 0 );
    errno = saved_errno;
}


/***********************************************************************
 *           save_syscall_entry_frame
 *
 * Save the syscall frame from the syscall dispatcher entry context.
 */
static void save_syscall_entry_frame( ucontext_t *sigcontext )
{
    struct syscall_frame *frame = get_syscall_frame( get_thread_data() );
    unsigned int i;

    for (i = 18; i < 29; i++) frame->x[i] = REGn_sig( i, sigcontext );
    frame->fp = FP_sig( sigcontext );
    frame->lr = REGn_sig( 9, sigcontext );
    frame->sp = SP_sig(sigcontext);
    frame->pc = LR_sig(sigcontext);
    frame->cpsr = PSTATE_sig(sigcontext) & cpsr_user_mask;
    frame->restore_flags = 0;
    frame->syscall_id = REGn_sig( 8, sigcontext );
    save_fpu( frame->v, &frame->fpcr, &frame->fpsr, sigcontext );

    REGn_sig( 11, sigcontext ) = frame->sp;
    SP_sig(sigcontext) = (ULONG_PTR)frame;
}


/**********************************************************************
 *		usr1_handler
 *
 * Handler for SIGUSR1, used to signal a thread that it got suspended.
 */
static int (*g_igx_fex_susp_defer_fn)( void * );

volatile int *igx_susp_word(void)
{
    return &get_thread_data()->igx_susp_pending;
}

void igx_suspend_safe_point(void)
{
    struct thread_data *data = get_thread_data();
    int saved_errno = errno;
    CONTEXT context;

    data->igx_susp_pending = 0;
    memset( &context, 0, sizeof(context) );
    context.ContextFlags = CONTEXT_FULL;
    context.Pc = (ULONG_PTR)igx_suspend_safe_point;
    context.Sp = (ULONG_PTR)&context;
    context.X18 = (ULONG_PTR)NtCurrentTeb();
    data->igx_susp_exact = 1;
    wait_suspend( &context );
    data->igx_susp_exact = 0;
    errno = saved_errno;
}

void igx_suspend_at_syscall(void)
{
    struct thread_data *data = get_thread_data();
    int saved_errno = errno;
    CONTEXT context;

    data->igx_susp_pending = 0;
    memset( &context, 0, sizeof(context) );
    context.ContextFlags = CONTEXT_FULL;
    context.Pc = (ULONG_PTR)igx_suspend_at_syscall;
    context.Sp = (ULONG_PTR)&context;
    context.X18 = (ULONG_PTR)NtCurrentTeb();
    data->igx_susp_exact = 2;
    wait_suspend( &context );
    data->igx_susp_exact = 0;
    errno = saved_errno;
}

void igx_suspend_coop_register( void *set_fns, void *defer_fn )
{
    const char *e = getenv( "IGAMECX_SUSPEND_COOP" );

    if (!set_fns || !defer_fn || (e && e[0] == '0')) return;
    g_igx_fex_susp_defer_fn = (int (*)( void * ))defer_fn;
    ((void (*)( volatile int *(*)(void), void (*)(void) ))set_fns)( igx_susp_word, igx_suspend_safe_point );
}

static void igx_quit_register(void);
static void DECLSPEC_NORETURN igx_abort_now( struct thread_data *data );

static void park_in_handler( ucontext_t *sigcontext )
{
    struct thread_data *data = get_thread_data();
    const int safe = data->igx_safe_wait, keep = igx_held_sections(), saved_errno = errno;
    void *const outer = data->igx_park_jmp, *const outer_try = data->jmp_buf;
    jmp_buf jmp;

    if (!(igx_exitfix_enabled & 1))
    {
        handle_suspend_signal( sigcontext );
        return;
    }
    data->igx_safe_wait = 0;
    data->jmp_buf = NULL;
    if (_setjmp( jmp ))
    {
        data->jmp_buf = outer_try;
        igx_release_held_sections_above( keep );
        __atomic_sub_fetch( &g_igx_parked, 1, __ATOMIC_SEQ_CST );
        data->igx_park_jmp = outer;
        if (safe) igx_abort_now( data );
        data->igx_quit_pending = 1;
        __atomic_signal_fence( __ATOMIC_SEQ_CST );
        igx_quit_register();
        if (data->igx_fex_th && g_igx_fex_quit_arm_fn) g_igx_fex_quit_arm_fn( data->igx_fex_th );
        errno = saved_errno;
        return;
    }
    data->igx_park_jmp = &jmp;
    handle_suspend_signal( sigcontext );
    data->igx_park_jmp = outer;
    data->jmp_buf = outer_try;
    data->igx_safe_wait = safe;
}

void igx_park_leave(void)
{
    struct thread_data *data = get_thread_data();
    void *jmp = data->igx_park_jmp;

    if (!jmp) return;
    data->igx_park_jmp = NULL;
    _longjmp( *(jmp_buf *)jmp, 1 );
}

static void usr1_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    IGAMECX_F9_RESTORE_X18();
    igamecx_apple_x18_fixup_frame( sigcontext );

    if (g_igx_fex_susp_defer_fn)
    {
        struct thread_data *data = get_thread_data();

        if (data && data->igx_fex_th && g_igx_fex_susp_defer_fn( data->igx_fex_th ))
        {
            data->igx_susp_pending = 1;
            return;
        }
    }

    igx_sigtrace( SIGUSR1, is_inside_syscall( get_thread_data(), SP_sig( (ucontext_t *)sigcontext ) ) ? "enter(sc)" : "enter(jit)",
                  (void *)PC_sig( (ucontext_t *)sigcontext ), siginfo ? siginfo->si_code : 0,
                  siginfo ? siginfo->si_addr : NULL );
    igx_ctx_entry_trace( "usr1", (ucontext_t *)sigcontext, 1 );

    if (g_igx_fex_try_defer_signal_fn && g_igx_fex_try_defer_signal_fn())
    {
        if (!igx_usr1_deferred)
        {
            igx_usr1_deferred = 1;
            __atomic_add_fetch( &igx_usr1_deferred_armed, 1, __ATOMIC_RELAXED );
        }
        if (igx_defer_trace())
            fprintf( stderr, "[iGameCX P6-119 defer] SIGUSR1 in FEX critical section -> deferred\n" );
        igx_sigtrace( SIGUSR1, "defer-return", (void *)PC_sig( (ucontext_t *)sigcontext ), 0, NULL );
        return;
    }

    park_in_handler( (ucontext_t *)sigcontext );
}


/**********************************************************************
 *		usr2_handler
 *
 * Handler for SIGUSR2, used to set a thread context.
 */
static void usr2_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    if (!igamecx_apple_x18_read_tsd()) return;
    IGAMECX_F9_RESTORE_X18();
    igamecx_apple_x18_fixup_frame( sigcontext );
    igx_sigtrace( signal, "enter", (void *)PC_sig( (ucontext_t *)sigcontext ),
                  siginfo ? siginfo->si_code : 0, siginfo ? siginfo->si_addr : NULL );
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    ucontext_t *context = sigcontext;
    DWORD i;

    if (!is_inside_syscall( data, SP_sig(sigcontext) )) return;
    if (!frame) return;

    if (is_emulated_code( frame->pc ))
    {
        CONTEXT *user_context = (CONTEXT *)((frame->sp - sizeof(CONTEXT)) & ~15);

        data->teb->ChpeV2CpuAreaInfo->InSimulation = 1;
        user_context->ContextFlags = CONTEXT_FULL;
        NtGetContextThread( GetCurrentThread(), user_context );
        SP_sig(sigcontext) = (ULONG_PTR)user_context;
        PC_sig(sigcontext) = (ULONG_PTR)pKiUserEmulationDispatcher;
    }
    else
    {
        SP_sig(sigcontext) = frame->sp;
        PC_sig(sigcontext) = frame->pc;
    }
    FP_sig(sigcontext)     = frame->fp;
    LR_sig(sigcontext)     = frame->lr;
    PSTATE_sig(sigcontext) = (PSTATE_sig(sigcontext) & ~cpsr_user_mask) | frame->cpsr;
    for (i = 0; i <= 28; i++) REGn_sig( i, sigcontext ) = frame->x[i];

#ifdef linux
    {
        struct fpsimd_context *fp = get_fpsimd_context( sigcontext );
        if (fp)
        {
            fp->fpcr = frame->fpcr;
            fp->fpsr = frame->fpsr;
            memcpy( fp->vregs, frame->v, sizeof(fp->vregs) );
        }
    }
#elif defined(__APPLE__)
    sigcontext->uc_mcontext->__ns.__fpcr = frame->fpcr;
    sigcontext->uc_mcontext->__ns.__fpsr = frame->fpsr;
    memcpy( sigcontext->uc_mcontext->__ns.__v, frame->v, sizeof(frame->v) );
#endif
    leave_handler( data, sigcontext );
}


/**********************************************************************
 *           get_thread_ldt_entry
 */
NTSTATUS get_thread_ldt_entry( HANDLE handle, THREAD_DESCRIPTOR_INFORMATION *info, ULONG len )
{
    return STATUS_NOT_IMPLEMENTED;
}


/**********************************************************************
 *             signal_alloc_thread
 */
NTSTATUS signal_alloc_thread( TEB *teb )
{
    return STATUS_SUCCESS;
}


/**********************************************************************
 *             signal_free_thread
 */
void signal_free_thread( TEB *teb )
{
}


/**********************************************************************
 *		signal_init_process
 */
void signal_init_process( TEB *teb )
{
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    igamecx_unix_try_recovery_init();
#endif

    struct sigaction sig_act;

    alloc_syscall_frame( sizeof(struct syscall_frame) );
    signal_alloc_thread( teb );

    igamecx_apple_x18_save_tsd( NtCurrentTeb() );
    igamecx_p6206_capture_native_thread_id();
    igx_quit_warm_tls();
    igx_quit_watchdog_start();

    sig_act.sa_mask = server_block_set;
    sig_act.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;

    sig_act.sa_sigaction = int_handler;
    if (sigaction( SIGINT, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = fpe_handler;
    if (sigaction( SIGFPE, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = abrt_handler;
#ifdef __APPLE__
    igx_host_slot_broken = (void (*)( int ))dlsym( RTLD_DEFAULT, "igx_host_slot_broken" );
#endif
    if (sigaction( SIGABRT, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = quit_handler;
    if (sigaction( SIGQUIT, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = usr1_handler;
    if (sigaction( SIGUSR1, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = usr2_handler;
    if (sigaction( SIGUSR2, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = trap_handler;
    if (sigaction( SIGTRAP, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = segv_handler;
    if (sigaction( SIGBUS, &sig_act, NULL ) == -1) goto error;
    if (sigaction( SIGSEGV, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = ill_handler;
    if (sigaction( SIGILL, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = bus_handler;
    if (sigaction( SIGBUS, &sig_act, NULL ) == -1) goto error;

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    {
        const char *reg_trace = getenv("IGAMECX_XCPT_REG_TRACE");
        const char *e = getenv("IGAMECX_SIGCONTEXT_TRACE");
        igx_xcpt_reg_state.enabled = reg_trace && reg_trace[0] == '1' && !reg_trace[1];
        g_igamecx_sigcontext_trace = (e && e[0] == '1');
        if (g_igamecx_sigcontext_trace)
            fprintf(stderr, "[iGameCX SIGCTX] trace enabled by IGAMECX_SIGCONTEXT_TRACE=1\n");

        {
            const char *dcs  = getenv("IGAMECX_DEEP_COPY_SIGFRAME");
            const char *bias = getenv("IGAMECX_DARWIN_SIGNAL_FRAME_BIAS");
            const char *bg   = getenv("IGAMECX_DARWIN_SIGNAL_FRAME_BIAS_GUARD");
            if (dcs)  g_igamecx_deep_copy_sigframe = (dcs[0]  == '1');
            if (bias) g_igamecx_signal_frame_bias  = (bias[0] == '0') ? 0 : 1;
            if (bg) {
                unsigned long v = strtoul(bg, NULL, 0);
                if (v > 0) g_igamecx_signal_frame_bias_guard = (uintptr_t)v;
            }
            fprintf(stderr, "[iGameCX P6-44B2] deep_copy=%d bias=%s guard=0x%lx\n",
                g_igamecx_deep_copy_sigframe,
                g_igamecx_signal_frame_bias < 0 ? "auto" :
                    (g_igamecx_signal_frame_bias ? "always" : "off"),
                (unsigned long)g_igamecx_signal_frame_bias_guard);
        }
    }
#endif
    return;

 error:
    perror("sigaction");
    exit(1);
}


/***********************************************************************
 *           syscall_dispatcher_return_slowpath
 */
void syscall_dispatcher_return_slowpath(void)
{
#ifdef __APPLE__
    os_set_custom_x18_abi_enabled( false );
#endif
    raise( SIGUSR2 );
}

/***********************************************************************
 *           init_syscall_frame
 */
void init_syscall_frame( LPTHREAD_START_ROUTINE entry, void *arg, TEB *teb )
{
    igamecx_p6206_capture_native_thread_id();
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    CONTEXT *ctx, context = { CONTEXT_ALL };
    I386_CONTEXT *i386_context;
    ARM_CONTEXT *arm_context;

    context.X0  = (DWORD64)entry;
    context.X1  = (DWORD64)arg;
    context.X18 = (DWORD64)teb;
    context.Sp  = (DWORD64)teb->Tib.StackBase;
    context.Pc  = (DWORD64)pRtlUserThreadStart;

    if ((i386_context = get_cpu_area( data, IMAGE_FILE_MACHINE_I386 )))
    {
        XMM_SAVE_AREA32 *fpu = (XMM_SAVE_AREA32 *)i386_context->ExtendedRegisters;
        i386_context->ContextFlags = CONTEXT_I386_ALL | CONTEXT_I386_XSTATE;
        i386_context->Eax = (ULONG_PTR)entry;
        i386_context->Ebx = (arg == peb ? (ULONG_PTR)wow_peb : (ULONG_PTR)arg);
        i386_context->Esp = get_wow_teb( teb )->Tib.StackBase - 16;
        i386_context->Eip = pLdrSystemDllInitBlock->pRtlUserThreadStart;
        i386_context->SegCs = 0x23;
        i386_context->SegDs = 0x2b;
        i386_context->SegEs = 0x2b;
        i386_context->SegFs = 0x53;
        i386_context->SegGs = 0x2b;
        i386_context->SegSs = 0x2b;
        i386_context->EFlags = 0x202;
        fpu->ControlWord = 0x27f;
        fpu->MxCsr = 0x1f80;
        fpux_to_fpu( &i386_context->FloatSave, fpu );
    }
    else if ((arm_context = get_cpu_area( data, IMAGE_FILE_MACHINE_ARMNT )))
    {
        arm_context->ContextFlags = CONTEXT_ARM_ALL;
        arm_context->R0 = (ULONG_PTR)entry;
        arm_context->R1 = (arg == peb ? (ULONG_PTR)wow_peb : (ULONG_PTR)arg);
        arm_context->Sp = get_wow_teb( teb )->Tib.StackBase;
        arm_context->Pc = pLdrSystemDllInitBlock->pRtlUserThreadStart;
        if (arm_context->Pc & 1) arm_context->Cpsr |= 0x20; /* thumb mode */
    }

    if (data->suspend)
    {
        context.ContextFlags |= CONTEXT_EXCEPTION_REPORTING | CONTEXT_EXCEPTION_ACTIVE;
        wait_suspend( &context );
    }

    ctx = (CONTEXT *)((ULONG_PTR)context.Sp & ~15) - 1;
    *ctx = context;
    ctx->ContextFlags = CONTEXT_FULL | CONTEXT_ARM64_X18;
    signal_set_full_context( ctx );

    frame->sp    = (ULONG64)ctx;
    frame->x[0]  = (ULONG64)ctx;
    frame->x[18] = (ULONG64)teb;
    set_frame_pc( frame, (ULONG64)pLdrInitializeThunk );
    syscall_frame_fixup_for_fastpath( frame );

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (i386_context) igx_wow64_thread_prepare();
#endif
    pthread_sigmask( SIG_UNBLOCK, &server_block_set, NULL );
}


/***********************************************************************
 *           signal_start_thread
 */
__ASM_GLOBAL_FUNC( signal_start_thread,
                   "stp x29, x30, [sp,#-0xc0]!\n\t"
                   __ASM_CFI(".cfi_def_cfa_offset 0xc0\n\t")
                   __ASM_CFI(".cfi_offset 29,-0xc0\n\t")
                   __ASM_CFI(".cfi_offset 30,-0xb8\n\t")
                   "mov x29, sp\n\t"
                   __ASM_CFI(".cfi_def_cfa_register 29\n\t")
                   "stp x19, x20, [x29, #0x10]\n\t"
                   __ASM_CFI(".cfi_rel_offset 19,0x10\n\t")
                   __ASM_CFI(".cfi_rel_offset 20,0x18\n\t")
                   "stp x21, x22, [x29, #0x20]\n\t"
                   __ASM_CFI(".cfi_rel_offset 21,0x20\n\t")
                   __ASM_CFI(".cfi_rel_offset 22,0x28\n\t")
                   "stp x23, x24, [x29, #0x30]\n\t"
                   __ASM_CFI(".cfi_rel_offset 23,0x30\n\t")
                   __ASM_CFI(".cfi_rel_offset 24,0x38\n\t")
                   "stp x25, x26, [x29, #0x40]\n\t"
                   __ASM_CFI(".cfi_rel_offset 25,0x40\n\t")
                   __ASM_CFI(".cfi_rel_offset 26,0x48\n\t")
                   "stp x27, x28, [x29, #0x50]\n\t"
                   __ASM_CFI(".cfi_rel_offset 27,0x50\n\t")
                   __ASM_CFI(".cfi_rel_offset 28,0x58\n\t")
                   "add x5, x29, #0xc0\n\t"     /* syscall_cfa */
                   /* set syscall frame */
                   "ldr x4, [x2, #0x378]\n\t"   /* thread_data->syscall_frame */
                   "cbnz x4, 1f\n\t"
                   "sub x4, sp, #0x330\n\t"     /* sizeof(struct syscall_frame) */
                   "str x4, [x2, #0x378]\n\t"   /* thread_data->syscall_frame */
                   "1:\tstr wzr, [x4, #0x10c]\n\t" /* frame->restore_flags */
                   "stp xzr, x5, [x4, #0x110]\n\t" /* frame->prev_frame,syscall_cfa */
                   /* switch to kernel stack */
                   "mov sp, x4\n\t"
                   "bl " __ASM_NAME("init_syscall_frame") "\n\t"
                   "b " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") )


/***********************************************************************
 *           __wine_syscall_dispatcher
 */
__ASM_GLOBAL_FUNC( __wine_syscall_dispatcher,
                   "hint 34\n\t" /* bti c */
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
                   "mrs x10, TPIDRRO_EL0\n\t"
                   "and x10, x10, #~7\n\t"
                   "ldr x18, [x10, #48]\n\t"
#endif
                   "ldr x10, [x18, #0x378]\n\t" /* thread_data->syscall_frame */
                   "stp x18, x19, [x10, #0x90]\n\t"
                   "stp x20, x21, [x10, #0xa0]\n\t"
                   "stp x22, x23, [x10, #0xb0]\n\t"
                   "stp x24, x25, [x10, #0xc0]\n\t"
                   "stp x26, x27, [x10, #0xd0]\n\t"
                   "stp x28, x29, [x10, #0xe0]\n\t"
                   "mov x11, sp\n\t"
                   "stp x9, x11, [x10, #0xf0]\n\t"
                   "mrs x12, NZCV\n\t"
                   "stp x30, x12, [x10, #0x100]\n\t"
                   "str w8, [x10, #0x120]\n\t"
                   "mrs x12, FPCR\n\t"
                   "str w12, [x10, #0x128]\n\t"
                   "mrs x12, FPSR\n\t"
                   "str w12, [x10, #0x12c]\n\t"
                   "stp q0,  q1,  [x10, #0x130]\n\t"
                   "stp q2,  q3,  [x10, #0x150]\n\t"
                   "stp q4,  q5,  [x10, #0x170]\n\t"
                   "stp q6,  q7,  [x10, #0x190]\n\t"
                   "stp q8,  q9,  [x10, #0x1b0]\n\t"
                   "stp q10, q11, [x10, #0x1d0]\n\t"
                   "stp q12, q13, [x10, #0x1f0]\n\t"
                   "stp q14, q15, [x10, #0x210]\n\t"
                   "stp q16, q17, [x10, #0x230]\n\t"
                   "stp q18, q19, [x10, #0x250]\n\t"
                   "stp q20, q21, [x10, #0x270]\n\t"
                   "stp q22, q23, [x10, #0x290]\n\t"
                   "stp q24, q25, [x10, #0x2b0]\n\t"
                   "stp q26, q27, [x10, #0x2d0]\n\t"
                   "stp q28, q29, [x10, #0x2f0]\n\t"
                   "stp q30, q31, [x10, #0x310]\n\t"
                   /* switch to kernel stack */
                   "mov sp, x10\n\t"
                   /* we're now on the kernel stack, stitch unwind info with previous frame */
                   __ASM_CFI_CFA_IS_AT2(sp, 0x98, 0x02) /* frame->syscall_cfa */
                   __ASM_CFI(".cfi_offset 29, -0xc0\n\t")
                   __ASM_CFI(".cfi_offset 30, -0xb8\n\t")
                   __ASM_CFI(".cfi_offset 19, -0xb0\n\t")
                   __ASM_CFI(".cfi_offset 20, -0xa8\n\t")
                   __ASM_CFI(".cfi_offset 21, -0xa0\n\t")
                   __ASM_CFI(".cfi_offset 22, -0x98\n\t")
                   __ASM_CFI(".cfi_offset 23, -0x90\n\t")
                   __ASM_CFI(".cfi_offset 24, -0x88\n\t")
                   __ASM_CFI(".cfi_offset 25, -0x80\n\t")
                   __ASM_CFI(".cfi_offset 26, -0x78\n\t")
                   __ASM_CFI(".cfi_offset 27, -0x70\n\t")
                   __ASM_CFI(".cfi_offset 28, -0x68\n\t")
                   __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_kernel_stack") ":\n\t"
                   "mov x22, sp\n\t"
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
                   "mrs x24, TPIDRRO_EL0\n\t"
                   "and x24, x24, #~7\n\t"
                   "ldr x24, [x24, #48]\n\t"
                   "mov x18, x24\n\t"
#else
                   "mov x24, x18\n\t"
#endif
                   __ASM_CFI_CFA_IS_AT2(x22, 0x98, 0x02) /* frame->syscall_cfa */
#ifdef __APPLE__
                   "stp x0, x1, [sp, #-0x50]!\n\t"
                   "stp x2, x3, [sp, #0x10]\n\t"
                   "stp x4, x5, [sp, #0x20]\n\t"
                   "stp x6, x7, [sp, #0x30]\n\t"
                   "str x8,     [sp, #0x40]\n\t"
                   "mov x0, xzr\n\t"
                   "bl " __ASM_NAME("igx_os_set_custom_x18_abi_enabled") "\n\t"
                   "ldp x2, x3, [sp, #0x10]\n\t"
                   "ldp x4, x5, [sp, #0x20]\n\t"
                   "ldp x6, x7, [sp, #0x30]\n\t"
                   "ldr x8,     [sp, #0x40]\n\t"
                   "ldp x0, x1, [sp], #0x50\n\t"
#endif
                   "and x20, x8, #0xfff\n\t"    /* syscall number */
                   "ubfx x21, x8, #12, #2\n\t"  /* syscall table number */
                   "ldr x16, [x24, #0x370]\n\t" /* thread_data->syscall_table */
                   "add x21, x16, x21, lsl #5\n\t"
                   "ldr x16, [x21, #16]\n\t"    /* table->ServiceLimit */
                   "cmp x20, x16\n\t"
                   "bcs " __ASM_LOCAL_LABEL("bad_syscall") "\n\t"
                   "ldr x16, [x21, #24]\n\t"    /* table->ArgumentTable */
                   "ldrb w9, [x16, x20]\n\t"
                   "subs x9, x9, #64\n\t"
                   "bls 2f\n\t"
                   "sub sp, sp, x9\n\t"
                   "tbz x9, #3, 1f\n\t"
                   "sub sp, sp, #8\n"
                   "1:\tsub x9, x9, #8\n\t"
                   "ldr x10, [x11, x9]\n\t"
                   "str x10, [sp, x9]\n\t"
                   "cbnz x9, 1b\n"
                   "2:\tldr x16, [x21]\n\t"     /* table->ServiceTable */
                   "ldr x23, [x16, x20, lsl 3]\n\t"
                   "ldr w11, [x24, #0x380]\n\t" /* thread_data->syscall_trace */
                   "cbnz x11, " __ASM_LOCAL_LABEL("trace_syscall") "\n\t"
                   "blr x23\n\t"
                   "mov sp, x22\n"
                   __ASM_CFI_CFA_IS_AT2(sp, 0x98, 0x02) /* frame->syscall_cfa */
                   __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") ":\n\t"
#ifdef __APPLE__
                   "mov x21, x0\n\t"
                   "mov x0, #1\n\t"
                   "bl " __ASM_NAME("igx_os_set_custom_x18_abi_enabled") "\n\t"
                   "mov x0, x21\n\t"
#endif
                   "ldr w16, [sp, #0x10c]\n\t"  /* frame->restore_flags */
                   "tbz x16, #16, 1f\n\t"       /* RESTORE_FLAGS_EMULATION */
                   "bl " __ASM_NAME("syscall_dispatcher_return_slowpath") "\n"
                   "1:\ttbz x16, #1, 2f\n"      /* CONTEXT_INTEGER */
                   "ldp x12, x13, [sp, #0x80]\n\t" /* frame->x[16..17] */
                   "ldp x14, x15, [sp, #0xf8]\n\t" /* frame->sp, frame->pc */
                   "cmp x12, x15\n\t"              /* frame->x16 == frame->pc? */
                   "ccmp x13, x14, #0, eq\n\t"     /* frame->x17 == frame->sp? */
                   "beq 1f\n\t"                    /* take slowpath if unequal */
                   "bl " __ASM_NAME("syscall_dispatcher_return_slowpath") "\n"
                   "1:\tldp x0, x1, [sp, #0x00]\n\t"
                   "ldp x2, x3, [sp, #0x10]\n\t"
                   "ldp x4, x5, [sp, #0x20]\n\t"
                   "ldp x6, x7, [sp, #0x30]\n\t"
                   "ldp x8, x9, [sp, #0x40]\n\t"
                   "ldp x10, x11, [sp, #0x50]\n\t"
                   "ldp x12, x13, [sp, #0x60]\n\t"
                   "ldp x14, x15, [sp, #0x70]\n"
                   "2:\tldp x18, x19, [sp, #0x90]\n\t"
                   "ldp x20, x21, [sp, #0xa0]\n\t"
                   "ldp x22, x23, [sp, #0xb0]\n\t"
                   "ldp x24, x25, [sp, #0xc0]\n\t"
                   "ldp x26, x27, [sp, #0xd0]\n\t"
                   "ldp x28, x29, [sp, #0xe0]\n\t"
                   "tbz x16, #2, 1f\n\t"        /* CONTEXT_FLOATING_POINT */
                   "ldp q0,  q1,  [sp, #0x130]\n\t"
                   "ldp q2,  q3,  [sp, #0x150]\n\t"
                   "ldp q4,  q5,  [sp, #0x170]\n\t"
                   "ldp q6,  q7,  [sp, #0x190]\n\t"
                   "ldp q8,  q9,  [sp, #0x1b0]\n\t"
                   "ldp q10, q11, [sp, #0x1d0]\n\t"
                   "ldp q12, q13, [sp, #0x1f0]\n\t"
                   "ldp q14, q15, [sp, #0x210]\n\t"
                   "ldp q16, q17, [sp, #0x230]\n\t"
                   "ldp q18, q19, [sp, #0x250]\n\t"
                   "ldp q20, q21, [sp, #0x270]\n\t"
                   "ldp q22, q23, [sp, #0x290]\n\t"
                   "ldp q24, q25, [sp, #0x2b0]\n\t"
                   "ldp q26, q27, [sp, #0x2d0]\n\t"
                   "ldp q28, q29, [sp, #0x2f0]\n\t"
                   "ldp q30, q31, [sp, #0x310]\n\t"
                   "ldr w17, [sp, #0x128]\n\t"
                   "msr FPCR, x17\n\t"
                   "ldr w17, [sp, #0x12c]\n\t"
                   "msr FPSR, x17\n"
                   "1:\tldp x16, x17, [sp, #0x100]\n\t"
                   "msr NZCV, x17\n\t"
                   "ldp x30, x17, [sp, #0xf0]\n\t"
                   /* switch to user stack */
                   "mov sp, x17\n\t"
                   __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_user_stack") ":\n\t"
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
                   "br x16\n"
#else
                   "ret x16\n"
#endif

                   __ASM_LOCAL_LABEL("trace_syscall") ":\n\t"
                   "stp x0, x1, [sp, #-0x40]!\n\t"
                   "stp x2, x3, [sp, #0x10]\n\t"
                   "stp x4, x5, [sp, #0x20]\n\t"
                   "stp x6, x7, [sp, #0x30]\n\t"
                   "mov x0, x8\n\t"             /* id */
                   "mov x1, sp\n\t"             /* args */
                   "ldr x16, [x21, #24]\n\t"    /* table->ArgumentTable */
                   "ldrb w2, [x16, x20]\n\t"    /* len */
                   "bl " __ASM_NAME("trace_syscall") "\n\t"
                   "ldp x2, x3, [sp, #0x10]\n\t"
                   "ldp x4, x5, [sp, #0x20]\n\t"
                   "ldp x6, x7, [sp, #0x30]\n\t"
                   "ldp x0, x1, [sp], #0x40\n\t"
                   "blr x23\n"
                   "mov sp, x22\n"

                   __ASM_LOCAL_LABEL("trace_syscall_ret") ":\n\t"
                   "mov x21, x0\n\t"            /* retval */
                   "ldr w0, [sp, #0x120]\n\t"   /* frame->syscall_id */
                   "mov x1, x21\n\t"            /* retval */
                   "bl " __ASM_NAME("trace_sysret") "\n\t"
                   "mov x0, x21\n\t"            /* retval */
                   "b " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") "\n"

                   __ASM_LOCAL_LABEL("bad_syscall") ":\n\t"
                   "mov x0, #0xc0000000\n\t"    /* STATUS_INVALID_SYSTEM_SERVICE */
                   "movk x0, #0x001c\n\t"
                   "b " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") )

__ASM_GLOBAL_FUNC( __wine_syscall_dispatcher_return,
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
                   "mrs x10, TPIDRRO_EL0\n\t"
                   "and x10, x10, #~7\n\t"
                   "ldr x18, [x10, #48]\n\t"
#endif
                   "ldr w11, [x18, #0x380]\n\t" /* thread_data->syscall_trace */
                   "cbnz x11, " __ASM_LOCAL_LABEL("trace_syscall_ret") "\n\t"
                   "b " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") )


/***********************************************************************
 *           __wine_unix_call_dispatcher
 */
__ASM_GLOBAL_FUNC( __wine_unix_call_dispatcher,
                   "hint 34\n\t" /* bti c */
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
                   "mrs x10, TPIDRRO_EL0\n\t"
                   "and x10, x10, #~7\n\t"
                   "ldr x18, [x10, #48]\n\t"
#endif
                   "ldr x10, [x18, #0x378]\n\t" /* thread_data->syscall_frame */
                   "stp x18, x19, [x10, #0x90]\n\t"
                   "stp x20, x21, [x10, #0xa0]\n\t"
                   "stp x22, x23, [x10, #0xb0]\n\t"
                   "stp x24, x25, [x10, #0xc0]\n\t"
                   "stp x26, x27, [x10, #0xd0]\n\t"
                   "stp x28, x29, [x10, #0xe0]\n\t"
                   "stp q8,  q9,  [x10, #0x1b0]\n\t"
                   "stp q10, q11, [x10, #0x1d0]\n\t"
                   "stp q12, q13, [x10, #0x1f0]\n\t"
                   "stp q14, q15, [x10, #0x210]\n\t"
                   "mov x9, sp\n\t"
                   "stp x30, x9, [x10, #0xf0]\n\t"
                   "mrs x9, NZCV\n\t"
                   "stp x30, x9, [x10, #0x100]\n\t"
                   /* switch to kernel stack */
                   "mov sp, x10\n\t"
                   /* we're now on the kernel stack, stitch unwind info with previous frame */
                   __ASM_CFI_CFA_IS_AT2(sp, 0x98, 0x02) /* frame->syscall_cfa */
                   __ASM_CFI(".cfi_offset 29, -0xc0\n\t")
                   __ASM_CFI(".cfi_offset 30, -0xb8\n\t")
                   __ASM_CFI(".cfi_offset 19, -0xb0\n\t")
                   __ASM_CFI(".cfi_offset 20, -0xa8\n\t")
                   __ASM_CFI(".cfi_offset 21, -0xa0\n\t")
                   __ASM_CFI(".cfi_offset 22, -0x98\n\t")
                   __ASM_CFI(".cfi_offset 23, -0x90\n\t")
                   __ASM_CFI(".cfi_offset 24, -0x88\n\t")
                   __ASM_CFI(".cfi_offset 25, -0x80\n\t")
                   __ASM_CFI(".cfi_offset 26, -0x78\n\t")
                   __ASM_CFI(".cfi_offset 27, -0x70\n\t")
                   __ASM_CFI(".cfi_offset 28, -0x68\n\t")
                   __ASM_LOCAL_LABEL("__wine_unix_call_dispatcher_kernel_stack") ":\n\t"
                   "mov x19, sp\n\t"
                   __ASM_CFI_CFA_IS_AT2(x19, 0x98, 0x02) /* frame->syscall_cfa */
                   "ldr x16, [x0, x1, lsl 3]\n\t"
                   "mov x0, x2\n\t"             /* args */
#ifdef __APPLE__
                   "mov x20, x0\n\t"
                   "mov x21, x16\n\t"
                   "mov x0, xzr\n\t"
                   "bl " __ASM_NAME("igx_os_set_custom_x18_abi_enabled") "\n\t"
                   "mov x16, x21\n\t"
                   "mov x0,  x20\n\t"
#endif
                   "blr x16\n\t"
                   "ldr w16, [sp, #0x10c]\n\t"  /* frame->restore_flags */
                   "cbnz w16, " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") "\n\t"
                   __ASM_CFI_CFA_IS_AT2(sp, 0x98, 0x02) /* frame->syscall_cfa */
#ifdef __APPLE__
                   "mov x20, x0\n\t"
                   "mov x0, #1\n\t"
                   "bl " __ASM_NAME("igx_os_set_custom_x18_abi_enabled") "\n\t"
                   "mov x0,  x20\n\t"
                   "ldp x20, x21, [sp, #0xa0]\n\t"
#endif
                   "ldp x18, x19, [sp, #0x90]\n\t"
                   "ldp x16, x17, [sp, #0xf8]\n\t"
                   /* switch to user stack */
                   "mov sp, x16\n\t"
                   __ASM_LOCAL_LABEL("__wine_unix_call_dispatcher_user_stack") ":\n\t"
                   "ret x17" )

__ASM_GLOBAL_POINTER( __ASM_NAME("__wine_syscall_dispatcher_kernel_stack_ptr"),
                      __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_kernel_stack") )
__ASM_GLOBAL_POINTER( __ASM_NAME("__wine_syscall_dispatcher_user_stack"),
                      __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_user_stack") )

__ASM_GLOBAL_POINTER( __ASM_NAME("__wine_unix_call_dispatcher_kernel_stack_ptr"),
                      __ASM_LOCAL_LABEL("__wine_unix_call_dispatcher_kernel_stack") )
__ASM_GLOBAL_POINTER( __ASM_NAME("__wine_unix_call_dispatcher_user_stack"),
                      __ASM_LOCAL_LABEL("__wine_unix_call_dispatcher_user_stack") )

__ASM_GLOBAL_POINTER( __ASM_NAME("call_user_mode_callback_user_stack_ptr"),
                      __ASM_LOCAL_LABEL("call_user_mode_callback_user_stack") )

#endif  /* __aarch64__ */
