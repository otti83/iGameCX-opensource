/*
 * WoW64 syscall wrapping
 *
 * Copyright 2021 Alexandre Julliard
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

#include <stdarg.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "winnt.h"
#include "winternl.h"
#include "rtlsupportapi.h"
#include "wine/unixlib.h"
#include "wine/asm.h"
#include "wine/igamecx_exception_copy.h"
#include "wow64_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(wow);

USHORT native_machine = 0;
USHORT current_machine = 0;
ULONG_PTR args_alignment = 0;
ULONG_PTR highest_user_address = 0x7ffeffff;
ULONG_PTR default_zero_bits = 0x7fffffff;
ULONG64 igamecx_guest_base = 0;

ULONG64 __cdecl igamecx_wow64_get_guest_base(void)
{
    return igamecx_guest_base;
}
BOOL igamecx_trace_syscalls = FALSE;

static void igx_sync_init(void);

static int igx_guest_ptr_strict( void )
{
    static int strict = -1;
    if (strict < 0)
    {
        static const UNICODE_STRING n = RTL_CONSTANT_STRING( L"IGAMECX_GUEST_PTR_STRICT" );
        UNICODE_STRING v;
        WCHAR buf[8];
        v.Buffer = buf; v.MaximumLength = sizeof(buf); v.Length = 0;
        strict = !RtlQueryEnvironmentVariable_U( NULL, (UNICODE_STRING *)&n, &v );
    }
    return strict;
}

static unsigned int igx_pub_total, igx_pub_null, igx_pub_escape;

static int igx_guest_ptr_census( void )
{
    static int on = -1;
    if (on < 0)
    {
        static const UNICODE_STRING n = RTL_CONSTANT_STRING( L"IGAMECX_GUEST_PTR_CENSUS" );
        UNICODE_STRING v;
        WCHAR buf[8];
        v.Buffer = buf; v.MaximumLength = sizeof(buf); v.Length = 0;
        on = !RtlQueryEnvironmentVariable_U( NULL, (UNICODE_STRING *)&n, &v );
    }
    return on;
}

void igamecx_guest_ptr_census_dump( const char *why )
{
    ERR( "iGameCX guest-ptr census (%s): %u publications = %u in-window, %u NULL, %u ESCAPES\n",
         why, igx_pub_total, igx_pub_total - igx_pub_null - igx_pub_escape,
         igx_pub_null, igx_pub_escape );
}

ULONG igamecx_host_to_guest32( void *addr, const char *site )
{
    igx_pub_total++;
    if (igx_guest_ptr_census() && (igx_pub_total == 1 || igx_pub_total % 4096 == 0))
        igamecx_guest_ptr_census_dump( igx_pub_total == 1 ? "first publication" : "periodic" );
    if (!addr) { igx_pub_null++; return 0; }
    if (!igamecx_in_guest_window( addr ))
    {
        static const char *seen[64];
        static unsigned int seen_count;
        unsigned int i;

        igx_pub_escape++;
        for (i = 0; i < seen_count; i++) if (seen[i] == site) break;
        if (i == seen_count)
        {
            if (seen_count < ARRAY_SIZE(seen)) seen[seen_count++] = site;
            ERR( "iGameCX P6-155: guest pointer ESCAPE at %s: host %p is outside the 32-bit "
                 "guest window [%I64x,%I64x) -- narrowing it hands the guest an address that "
                 "maps to different memory (%u escapes of %u publications, %u distinct sites)\n",
                 site, addr, igamecx_guest_base, igamecx_guest_base + 0x100000000ull,
                 igx_pub_escape, igx_pub_total, seen_count );
        }
        if (igx_guest_ptr_strict())
        {
            ERR( "iGameCX: IGAMECX_GUEST_PTR_STRICT=1 -- raising on the escape at %s\n", site );
            RtlRaiseStatus( STATUS_ASSERTION_FAILURE );
        }
    }
    return PtrToUlong( addr );
}

typedef NTSTATUS (WINAPI *syscall_thunk)( UINT *args );

static const syscall_thunk syscall_thunks[] =
{
#define SYSCALL_ENTRY(id,name,args) wow64_ ## name,
    ALL_SYSCALLS32
#undef SYSCALL_ENTRY
};

static BYTE syscall_args[ARRAY_SIZE(syscall_thunks)] =
{
#define SYSCALL_ENTRY(id,name,args) args,
    ALL_SYSCALLS32
#undef SYSCALL_ENTRY
};

static const char * const igamecx_syscall_names[] =
{
#define SYSCALL_ENTRY(id,name,args) #name,
    ALL_SYSCALLS32
#undef SYSCALL_ENTRY
};

static void igamecx_dump_guest_ldr( const char *tag )
{
    const ULONG *teb32 = (const ULONG *)NtCurrentTeb32();
    ULONG peb, ldr, head, cur;
    int n = 0;

    if (!teb32) return;
    peb = teb32[0x30 / 4];
    if (!peb) { ERR( "iGameCX LDR[%s]: PEB32 = 0\n", tag ); return; }
    ldr = ((const ULONG *)guest_to_host( peb ))[0x0c / 4];
    if (!ldr) { ERR( "iGameCX LDR[%s]: PEB32->Ldr = 0 (peb=%08lx)\n", tag, (unsigned long)peb ); return; }

    head = ldr + 0x0c;
    cur  = ((const ULONG *)guest_to_host( head ))[0];
    ERR( "iGameCX LDR[%s]: peb=%08lx ldr=%08lx head=%08lx first=%08lx\n",
         tag, (unsigned long)peb, (unsigned long)ldr, (unsigned long)head, (unsigned long)cur );
    while (cur && cur != head && n < 24)
    {
        const ULONG *e = guest_to_host( cur );
        WCHAR name[64];
        char ascii[65] = {0};
        ULONG nlen = e[0x2c / 4] & 0xffff, nbuf = e[0x30 / 4];
        if (nbuf && nlen)
        {
            unsigned i, c = min( nlen / 2, 63 );
            memcpy( name, guest_to_host( nbuf ), c * 2 );
            for (i = 0; i < c; i++) ascii[i] = name[i] < 0x80 ? (char)name[i] : '?';
        }
        ERR( "iGameCX LDR[%s]  #%d entry=%08lx DllBase=%08lx EntryPoint=%08lx Size=%08lx Flags=%08lx \"%s\"\n",
             tag, n, (unsigned long)cur, (unsigned long)e[0x18 / 4], (unsigned long)e[0x1c / 4],
             (unsigned long)e[0x20 / 4], (unsigned long)e[0x34 / 4], ascii );
        cur = e[0];
        n++;
    }
}

static SYSTEM_SERVICE_TABLE syscall_tables[4] =
{
    { (ULONG_PTR *)syscall_thunks, NULL, ARRAY_SIZE(syscall_thunks), syscall_args }
};

/* header for Wow64AllocTemp blocks; probably not the right layout */
struct mem_header
{
    struct mem_header *next;
    void              *__pad;
    BYTE               data[1];
};

/* stack frame for user callbacks */
struct user_callback_frame
{
    struct user_callback_frame *prev_frame;
    struct mem_header          *temp_list;
    void                      **ret_ptr;
    ULONG                      *ret_len;
    NTSTATUS                    status;
    jmp_buf                     jmpbuf;
};

/* stack frame for user APCs */
struct user_apc_frame
{
    struct user_apc_frame *prev_frame;
    CONTEXT               *context;
    void                  *wow_context;
};

SYSTEM_DLL_INIT_BLOCK *pLdrSystemDllInitBlock = NULL;

static WOW64INFO *wow64info;
static WORD cs32_sel;
static WORD ss32_sel;

/* cpu backend dll functions */
/* the function prototypes most likely differ from Windows */
static void *   (WINAPI *pBTCpuGetBopCode)(void);
static ULONG64  (WINAPI *pBTCpuGetGuestBase)(void);
static NTSTATUS (WINAPI *pBTCpuGetContext)(HANDLE,HANDLE,void *,void *);
static BOOLEAN  (WINAPI *pBTCpuIsProcessorFeaturePresent)(UINT);
static void     (WINAPI *pBTCpuProcessInit)(void);
static NTSTATUS (WINAPI *pBTCpuSetContext)(HANDLE,HANDLE,void *,void *);
static NTSTATUS (WINAPI *pBTCpuThreadInit)(void);
static void *   (WINAPI *p__wine_get_unix_opcode)(void);
static void *   (WINAPI *pKiRaiseUserExceptionDispatcher)(void);
void     (WINAPI *pBTCpuFlushInstructionCache2)( const void *, SIZE_T ) = NULL;
void     (WINAPI *pBTCpuFlushInstructionCacheHeavy)( const void *, SIZE_T ) = NULL;
NTSTATUS (WINAPI *pBTCpuNotifyMapViewOfSection)( void *, void *, void *, SIZE_T, ULONG, ULONG ) = NULL;
void     (WINAPI *pBTCpuNotifyMemoryAlloc)( void *, SIZE_T, ULONG, ULONG, BOOL, NTSTATUS ) = NULL;
void     (WINAPI *pBTCpuNotifyMemoryDirty)( void *, SIZE_T ) = NULL;
void     (WINAPI *pBTCpuNotifyMemoryFree)( void *, SIZE_T, ULONG, BOOL, NTSTATUS ) = NULL;
void     (WINAPI *pBTCpuNotifyMemoryProtect)( void *, SIZE_T, ULONG, BOOL, NTSTATUS ) = NULL;
void     (WINAPI *pBTCpuNotifyProcessExecuteFlagsChange)(ULONG) = NULL;
void     (WINAPI *pBTCpuNotifyReadFile)( HANDLE, void *, SIZE_T, BOOL, NTSTATUS ) = NULL;
void     (WINAPI *pBTCpuNotifyUnmapViewOfSection)( void *, BOOL, NTSTATUS ) = NULL;
NTSTATUS (WINAPI *pBTCpuResetToConsistentState)( EXCEPTION_POINTERS * ) = NULL;
void     (WINAPI *pBTCpuUpdateProcessorInformation)( SYSTEM_CPU_INFORMATION * ) = NULL;
void     (WINAPI *pBTCpuSimulate)(void);
void     (WINAPI *pBTCpuProcessTerm)( HANDLE, BOOL, NTSTATUS ) = NULL;
void     (WINAPI *pBTCpuThreadTerm)( HANDLE, LONG ) = NULL;
static NTSTATUS (WINAPI *pIGXExceptionCopyV2)( ULONG phase, struct igx_exception_copy_token *token );

BOOL WINAPI DllMain( HINSTANCE inst, DWORD reason, void *reserved )
{
    if (reason == DLL_PROCESS_ATTACH) LdrDisableThreadCalloutsForDll( inst );
    return TRUE;
}

void __cdecl DECLSPEC_NORETURN __wine_spec_unimplemented_stub( const char *module, const char *function )
{
    EXCEPTION_RECORD record;

    record.ExceptionCode    = EXCEPTION_WINE_STUB;
    record.ExceptionFlags   = EXCEPTION_NONCONTINUABLE;
    record.ExceptionRecord  = NULL;
    record.ExceptionAddress = __wine_spec_unimplemented_stub;
    record.NumberParameters = 2;
    record.ExceptionInformation[0] = (ULONG_PTR)module;
    record.ExceptionInformation[1] = (ULONG_PTR)function;
    for (;;) RtlRaiseException( &record );
}

static void DECLSPEC_NORETURN stub_syscall( const char *name )
{
    __wine_spec_unimplemented_stub( "ntdll", name );
}

#define SYSCALL_STUB(name) NTSTATUS WINAPI wow64_ ## name( UINT *args ) { stub_syscall( #name ); }
ALL_SYSCALL_STUBS

static EXCEPTION_RECORD *exception_record_32to64( const EXCEPTION_RECORD32 *rec32 )
{
    EXCEPTION_RECORD *rec;
    unsigned int i;

    rec = Wow64AllocateTemp( sizeof(*rec) );
    rec->ExceptionCode = rec32->ExceptionCode;
    rec->ExceptionFlags = rec32->ExceptionFlags;
    rec->ExceptionRecord = rec32->ExceptionRecord ? exception_record_32to64( guest_to_host(rec32->ExceptionRecord) ) : NULL;
    rec->ExceptionAddress = guest_to_host( rec32->ExceptionAddress );
    rec->NumberParameters = rec32->NumberParameters;
    for (i = 0; i < EXCEPTION_MAXIMUM_PARAMETERS; i++)
        rec->ExceptionInformation[i] = rec32->ExceptionInformation[i];
    return rec;
}


static void exception_record_64to32( EXCEPTION_RECORD32 *rec32, const EXCEPTION_RECORD *rec )
{
    unsigned int i;

    rec32->ExceptionCode    = rec->ExceptionCode;
    rec32->ExceptionFlags   = rec->ExceptionFlags;
    rec32->ExceptionRecord  = PtrToUlong( rec->ExceptionRecord );
    rec32->ExceptionAddress = PtrToUlong( rec->ExceptionAddress );
    rec32->NumberParameters = rec->NumberParameters;
    for (i = 0; i < rec->NumberParameters; i++)
        rec32->ExceptionInformation[i] = rec->ExceptionInformation[i];
}

static void DECLSPEC_NOINLINE traced_exception_record_64to32( EXCEPTION_RECORD32 *rec32,
                                                             const EXCEPTION_RECORD *rec, ULONG caller )
{
    struct igx_exception_copy_token token = {0};
    token.version = IGX_EXCEPTION_COPY_VERSION;
    token.size = sizeof(token);
    token.writer = IGX_EXCEPTION_COPY_LOCAL_RECORD;
    token.caller = caller;
    token.host_dst = (ULONG_PTR)rec32;
    token.flags = rec->NumberParameters;
    if (rec->NumberParameters <= EXCEPTION_MAXIMUM_PARAMETERS)
        token.dst_size = offsetof(EXCEPTION_RECORD32, ExceptionInformation) + rec->NumberParameters * sizeof(ULONG);
    token.fingerprint_valid = rec->NumberParameters == EXCEPTION_MAXIMUM_PARAMETERS;
    if (token.fingerprint_valid)
        token.fingerprint_match = (ULONG)rec->ExceptionInformation[11] == 12 &&
                                  (ULONG)rec->ExceptionInformation[12] == 13 &&
                                  (ULONG)rec->ExceptionInformation[13] == 14 &&
                                  (ULONG)rec->ExceptionInformation[14] == 15;
    pIGXExceptionCopyV2( 0, &token );
    exception_record_64to32( rec32, rec );
    pIGXExceptionCopyV2( 1, &token );
}


static NTSTATUS get_context_return_value( void *wow_context )
{
    switch (current_machine)
    {
    case IMAGE_FILE_MACHINE_I386:
        return ((I386_CONTEXT *)wow_context)->Eax;
    case IMAGE_FILE_MACHINE_ARMNT:
        return ((ARM_CONTEXT *)wow_context)->R0;
    }
    return 0;
}


/**********************************************************************
 *           call_user_exception_dispatcher
 */
struct exc_stack_layout32
{
    ULONG              rec_ptr;
    ULONG              context_ptr;
    EXCEPTION_RECORD32 rec;
    I386_CONTEXT       context;
};

static void DECLSPEC_NOINLINE traced_exception_copy32( struct exc_stack_layout32 *stack,
        EXCEPTION_RECORD32 *rec, const I386_CONTEXT *ctx, ULONG flags, CONTEXT_EX *src_ex,
        ULONG guest_dst, ULONG guest_size, ULONG context_length )
{
    struct igx_exception_copy_token token = {0};
    CONTEXT_EX *context_ex;

    token.version = IGX_EXCEPTION_COPY_VERSION;
    token.size = sizeof(token);
    token.writer = IGX_EXCEPTION_COPY_GUEST_FRAME;
    token.guest_dst = guest_dst;
    token.dst_size = guest_size;
    token.guest_base = igamecx_guest_base;
    token.host_dst = (ULONG_PTR)stack;
    token.context_offset = offsetof(struct exc_stack_layout32, context);
    token.context_size = sizeof(stack->context);
    token.context_length = context_length;
    token.flags = flags;
    token.fingerprint_valid = rec->NumberParameters == EXCEPTION_MAXIMUM_PARAMETERS;
    if (token.fingerprint_valid)
        token.fingerprint_match = rec->ExceptionInformation[11] == 12 &&
                                  rec->ExceptionInformation[12] == 13 &&
                                  rec->ExceptionInformation[13] == 14 &&
                                  rec->ExceptionInformation[14] == 15;
    pIGXExceptionCopyV2( 0, &token );

    stack->rec_ptr     = PtrToUlong( &stack->rec );
    stack->context_ptr = PtrToUlong( &stack->context );
    stack->rec         = *rec;
    stack->context     = *ctx;
    RtlInitializeExtendedContext( &stack->context, flags, &context_ex );
    if (src_ex) RtlCopyExtendedContext( context_ex, WOW64_CONTEXT_XSTATE, src_ex );
    if (rec->ExceptionCode == EXCEPTION_BREAKPOINT && (wow64info->CpuFlags & WOW64_CPUFLAGS_SOFTWARE))
        stack->context.Eip--;

    pIGXExceptionCopyV2( 1, &token );
}

static void __attribute__((used)) call_user_exception_dispatcher( EXCEPTION_RECORD32 *rec, void *ctx32_ptr,
                                                                  void *ctx64_ptr )
{
    switch (current_machine)
    {
    case IMAGE_FILE_MACHINE_I386:
        {
            /* stack layout when calling 32-bit KiUserExceptionDispatcher */
            struct exc_stack_layout32 *stack;
            I386_CONTEXT ctx = { CONTEXT_I386_ALL };
            CONTEXT_EX *context_ex, *src_ex = NULL, *xex;
            ULONG esp, flags, context_length, diagnostic_guest, diagnostic_size, xlen;
            DECLSPEC_ALIGN(64) BYTE xbuf[0x800];
            WOW64_CPU_AREA_INFO cpu_area;

            C_ASSERT( offsetof(struct exc_stack_layout32, context) == 0x58 );

            pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );

            if (ctx32_ptr)
            {
                I386_CONTEXT *ctx32 = ctx32_ptr;

                if ((ctx32->ContextFlags & CONTEXT_I386_XSTATE) == CONTEXT_I386_XSTATE)
                    src_ex = (CONTEXT_EX *)(ctx32 + 1);
            }
            else if (native_machine == IMAGE_FILE_MACHINE_AMD64)
            {
                AMD64_CONTEXT *ctx64 = ctx64_ptr;

                if ((ctx64->ContextFlags & CONTEXT_AMD64_FLOATING_POINT) == CONTEXT_AMD64_FLOATING_POINT)
                    memcpy( ctx.ExtendedRegisters, &ctx64->FltSave, sizeof(ctx.ExtendedRegisters) );
                if ((ctx64->ContextFlags & CONTEXT_AMD64_XSTATE) == CONTEXT_AMD64_XSTATE)
                    src_ex = (CONTEXT_EX *)(ctx64 + 1);
            }
            else if (!RtlWow64GetCpuAreaInfo( NtCurrentTeb()->TlsSlots[WOW64_TLS_CPURESERVED], 0, &cpu_area ))
            {
                I386_CONTEXT *ctx32 = cpu_area.Context;

                if ((ctx32->ContextFlags & CONTEXT_I386_XSTATE) == CONTEXT_I386_XSTATE)
                    src_ex = (CONTEXT_EX *)(ctx32 + 1);
            }

            if (wow64info->CpuFlags & WOW64_CPUFLAGS_SOFTWARE) src_ex = NULL;
            if (!src_ex && (wow64info->CpuFlags & WOW64_CPUFLAGS_SOFTWARE) &&
                !RtlGetExtendedContextLength( CONTEXT_I386_ALL | CONTEXT_I386_XSTATE, &xlen ) && xlen <= sizeof(xbuf) &&
                !RtlInitializeExtendedContext( xbuf, CONTEXT_I386_ALL | CONTEXT_I386_XSTATE, &xex ))
            {
                I386_CONTEXT *xctx = RtlLocateLegacyContext( xex, NULL );

                RtlSetExtendedFeaturesMask( xex, XSTATE_MASK_AVX );
                if (!pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, xctx ) &&
                    (RtlGetExtendedFeaturesMask( xex ) & XSTATE_MASK_AVX))
                    src_ex = xex;
            }
            flags = ctx.ContextFlags;
            if (src_ex) flags |= CONTEXT_I386_XSTATE;

            RtlGetExtendedContextLength( flags, &context_length );

            esp = LOWORD(ctx.SegSs) != ss32_sel ? NtCurrentTeb32()->SystemReserved1[0] : ctx.Esp;
            {
                ULONG frame_size  = offsetof(struct exc_stack_layout32, context) + context_length;
                ULONG frame_guest = (esp - frame_size) & ~3;
                ULONG reserve     = 0x10000;
                ULONG stack_base  = NtCurrentTeb32()->DeallocationStack;
                ULONG stack_high  = NtCurrentTeb32()->Tib.StackBase;
                ULONG stack_low;
                BOOL  have_bounds, bad;

                if (!stack_base) stack_base = NtCurrentTeb32()->Tib.StackLimit;
                stack_low = stack_base + reserve;
                have_bounds = stack_base && stack_high && stack_low < stack_high;

                bad = !esp || frame_guest > esp;
                if (!bad && have_bounds)
                    bad = frame_guest < stack_low || frame_guest > stack_high - frame_size;

                if (bad)
                {
                    ERR( "iGameCX P6-155: cannot place the 32-bit exception frame: "
                         "esp=%08lx size=%08lx frame=%08lx usable=[%08lx,%08lx) base=%08lx "
                         "bounds=%d code=%08lx eip=%08lx -- guest stack exhausted while "
                         "delivering an exception; terminating instead of writing off the end\n",
                         esp, frame_size, frame_guest, stack_low, stack_high, stack_base,
                         have_bounds, rec->ExceptionCode, ctx.Eip );
                    NtTerminateProcess( GetCurrentProcess(), STATUS_STACK_OVERFLOW );
                    return;
                }
                stack = (struct exc_stack_layout32 *)guest_to_host( frame_guest );
                diagnostic_guest = frame_guest;
                diagnostic_size = frame_size;
            }
            if (pIGXExceptionCopyV2)
                traced_exception_copy32( stack, rec, &ctx, flags, src_ex, diagnostic_guest,
                                         diagnostic_size, context_length );
            else
            {
                stack->rec_ptr     = PtrToUlong( &stack->rec );
                stack->context_ptr = PtrToUlong( &stack->context );
                stack->rec         = *rec;
                stack->context     = ctx;
                RtlInitializeExtendedContext( &stack->context, flags, &context_ex );
                if (src_ex) RtlCopyExtendedContext( context_ex, WOW64_CONTEXT_XSTATE, src_ex );

                /* adjust Eip for breakpoints in software emulation (hardware exceptions already adjust Rip) */
                if (rec->ExceptionCode == EXCEPTION_BREAKPOINT && (wow64info->CpuFlags & WOW64_CPUFLAGS_SOFTWARE))
                    stack->context.Eip--;
            }

            ctx.Esp = PtrToUlong( stack );
            ctx.Eip = pLdrSystemDllInitBlock->pKiUserExceptionDispatcher;
            ctx.EFlags &= ~(0x100|0x400|0x40000);
            ctx.ContextFlags = CONTEXT_I386_CONTROL | CONTEXT_I386_SEGMENTS;
            ctx.SegCs = cs32_sel;
            ctx.SegDs = ctx.SegEs = ctx.SegSs = ss32_sel;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );

            TRACE( "exception %08lx dispatcher %08lx stack %08lx eip %08lx\n",
                   rec->ExceptionCode, ctx.Eip, ctx.Esp, stack->context.Eip );
        }
        break;

    case IMAGE_FILE_MACHINE_ARMNT:
        {
            struct stack_layout
            {
                ARM_CONTEXT        context;
                EXCEPTION_RECORD32 rec;
            } *stack;
            ARM_CONTEXT ctx = { CONTEXT_ARM_ALL };

            pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
            stack = (struct stack_layout *)(ULONG_PTR)(ctx.Sp & ~3) - 1;
            stack->rec = *rec;
            stack->context = ctx;

            ctx.R0 = PtrToUlong( &stack->rec );     /* first arg for KiUserExceptionDispatcher */
            ctx.R1 = PtrToUlong( &stack->context ); /* second arg for KiUserExceptionDispatcher */
            ctx.Sp = PtrToUlong( stack );
            ctx.Pc = pLdrSystemDllInitBlock->pKiUserExceptionDispatcher;
            if (ctx.Pc & 1) ctx.Cpsr |= 0x20;
            else ctx.Cpsr &= ~0x20;
            ctx.ContextFlags = CONTEXT_ARM_FULL;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );

            TRACE( "exception %08lx dispatcher %08lx stack %08lx pc %08lx\n",
                   rec->ExceptionCode, ctx.Pc, ctx.Sp, stack->context.Sp );
        }
        break;
    }
}


/**********************************************************************
 *           call_raise_user_exception_dispatcher
 */
static void __attribute__((used)) call_raise_user_exception_dispatcher( ULONG code )
{
    NtCurrentTeb32()->ExceptionCode = code;

    switch (current_machine)
    {
    case IMAGE_FILE_MACHINE_I386:
        {
            I386_CONTEXT ctx;

            ctx.ContextFlags = CONTEXT_I386_CONTROL | CONTEXT_I386_SEGMENTS;
            pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
            ctx.Esp -= sizeof(ULONG);
            *(ULONG *)guest_to_host( ctx.Esp ) = ctx.Eip;
            ctx.Eip = (ULONG_PTR)pKiRaiseUserExceptionDispatcher;
            ctx.SegCs = cs32_sel;
            ctx.SegDs = ctx.SegEs = ctx.SegSs = ss32_sel;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
        }
        break;

    case IMAGE_FILE_MACHINE_ARMNT:
        {
            ARM_CONTEXT ctx;

            ctx.ContextFlags = CONTEXT_ARM_CONTROL;
            pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
            ctx.Pc = (ULONG_PTR)pKiRaiseUserExceptionDispatcher;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
        }
        break;
    }
}


/* based on RtlRaiseException: call NtRaiseException with context setup to return to caller */
void WINAPI raise_exception( EXCEPTION_RECORD32 *rec32, void *ctx32,
                             BOOL first_chance, EXCEPTION_RECORD *rec );
#ifdef __aarch64__
__ASM_GLOBAL_FUNC( raise_exception,
                   "sub sp, sp, #0x390\n\t"    /* sizeof(context) */
                   ".seh_stackalloc 0x390\n\t"
                   "stp x29, x30, [sp, #-48]!\n\t"
                   ".seh_save_fplr_x 48\n\t"
                   ".seh_endprologue\n\t"
                   ".seh_handler raise_exception_handler, @except\n\t"
                   "stp x0, x1, [sp, #16]\n\t"
                   "stp x2, x3, [sp, #32]\n\t"
                   "add x0, sp, #48\n\t"
                   "bl RtlCaptureContext\n\t"
                   "add x1, sp, #48\n\t"       /* context */
                   "adr x2, 1f\n\t"            /* return address */
                   "str x2, [x1, #0x108]\n\t"  /* context->Pc */
                   "ldp x2, x0, [sp, #32]\n\t" /* first_chance, rec */
                   "bl NtRaiseException\n"
                   "raise_exception_ret:\n\t"
                   "ldp x0, x1, [sp, #16]\n\t" /* rec32, ctx32 */
                   "add x2, sp, #48\n\t"       /* context */
                   "bl call_user_exception_dispatcher\n"
                   "1:\tnop\n\t"
                   "ldp x29, x30, [sp], #48\n\t"
                   "add sp, sp, #0x390\n\t"
                   "ret" )
__ASM_GLOBAL_FUNC( raise_exception_handler,
                   "stp x29, x30, [sp, #-16]!\n\t"
                   ".seh_save_fplr_x 16\n\t"
                   ".seh_endprologue\n\t"
                   "ldr w4, [x0, #4]\n\t"      /* record->ExceptionFlags */
                   "tst w4, #6\n\t"            /* EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND */
                   "b.ne 1f\n\t"
                   "mov x2, x0\n\t"            /* rec */
                   "mov x0, x1\n\t"            /* frame */
                   "adr x1, raise_exception_ret\n\t"
                   "bl RtlUnwind\n"
                   "1:\tmov w0, #1\n\t"        /* ExceptionContinueSearch */
                   "ldp x29, x30, [sp], #16\n\t"
                   "ret" )
#else
__ASM_GLOBAL_FUNC( raise_exception,
                   "sub $0x4d8,%rsp\n\t"       /* sizeof(context) + alignment */
                   ".seh_stackalloc 0x4d8\n\t"
                   ".seh_endprologue\n\t"
                   ".seh_handler raise_exception_handler, @except\n\t"
                   "movq %rcx,0x4e0(%rsp)\n\t"
                   "movq %rdx,0x4e8(%rsp)\n\t"
                   "movq %r8,0x4f0(%rsp)\n\t"
                   "movq %r9,0x4f8(%rsp)\n\t"
                   "movq %rsp,%rcx\n\t"
                   "call RtlCaptureContext\n\t"
                   "movq %rsp,%rdx\n\t"        /* context */
                   "leaq 1f(%rip),%rax\n\t"    /* return address */
                   "movq %rax,0xf8(%rdx)\n\t"  /* context->Rip */
                   "movq 0x4f8(%rsp),%rcx\n\t" /* rec */
                   "movq 0x4f0(%rsp),%r8\n\t"  /* first_chance */
                   "call NtRaiseException\n"
                   "raise_exception_ret:\n\t"
                   "mov 0x4e0(%rsp),%rcx\n\t"  /* rec32 */
                   "mov 0x4e8(%rsp),%rdx\n\t"  /* ctx32 */
                   "movq %rsp,%r8\n\t"         /* context */
                   "call call_user_exception_dispatcher\n"
                   "1:\tnop\n\t"
                   "add $0x4d8,%rsp\n\t"
                   "ret" )
__ASM_GLOBAL_FUNC( raise_exception_handler,
                   "sub $0x28,%rsp\n\t"
                   ".seh_stackalloc 0x28\n\t"
                   ".seh_endprologue\n\t"
                   "movq %rcx,%r8\n\t"         /* rec */
                   "movq %rdx,%rcx\n\t"        /* frame */
                   "leaq raise_exception_ret(%rip),%rdx\n\t"
                   "call RtlUnwind\n\t"
                   "int3" )
#endif


/**********************************************************************
 *           wow64_NtAddAtom
 */
NTSTATUS WINAPI wow64_NtAddAtom( UINT *args )
{
    const WCHAR *name = get_ptr( &args );
    ULONG len = get_ulong( &args );
    RTL_ATOM *atom = get_ptr( &args );

    return NtAddAtom( name, len, atom );
}


/**********************************************************************
 *           wow64_NtAllocateLocallyUniqueId
 */
NTSTATUS WINAPI wow64_NtAllocateLocallyUniqueId( UINT *args )
{
    LUID *luid = get_ptr( &args );

    return NtAllocateLocallyUniqueId( luid );
}

/**********************************************************************
 *           wow64_NtAllocateReserveObject
 */
NTSTATUS WINAPI wow64_NtAllocateReserveObject( UINT *args )
{
    ULONG *handle_ptr = get_ptr( &args );
    OBJECT_ATTRIBUTES32 *attr32 = get_ptr( &args );
    MEMORY_RESERVE_OBJECT_TYPE type = get_ulong( &args );
    NTSTATUS status;

    struct object_attr64 attr;
    HANDLE handle = 0;

    status = NtAllocateReserveObject( &handle, objattr_32to64( &attr, attr32 ), type );
    put_handle( handle_ptr, handle );
    return status;
}

/**********************************************************************
 *           wow64_NtAllocateUuids
 */
NTSTATUS WINAPI wow64_NtAllocateUuids( UINT *args )
{
    ULARGE_INTEGER *time = get_ptr( &args );
    ULONG *delta = get_ptr( &args );
    ULONG *sequence = get_ptr( &args );
    UCHAR *seed = get_ptr( &args );

    return NtAllocateUuids( time, delta, sequence, seed );
}

/**********************************************************************
 *           wow64_NtAlpcAcceptConnectPort
 */
NTSTATUS WINAPI wow64_NtAlpcAcceptConnectPort( UINT *args )
{
    ULONG *communication_port_ptr = get_ptr( &args );
    HANDLE connection_port = get_handle( &args );
    ULONG flags = get_ulong( &args );
    OBJECT_ATTRIBUTES32 *attr32 = get_ptr( &args );
    ALPC_PORT_ATTRIBUTES32 *port_attr32 = get_ptr( &args );
    void *context = get_ptr( &args );
    ALPC_PORT_MESSAGE32 *msg32 = get_ptr( &args );
    ALPC_MESSAGE_ATTRIBUTES32 *msg_attr32 = get_ptr( &args );
    BOOLEAN accept = get_ulong( &args );
    NTSTATUS status;

    HANDLE communication_port = 0;
    struct object_attr64 attr;
    ALPC_PORT_ATTRIBUTES port_attr;
    ALPC_PORT_MESSAGE *msg;
    ALPC_MESSAGE_ATTRIBUTES *msg_attr;

    status = NtAlpcAcceptConnectPort( communication_port_ptr ? &communication_port : NULL,
                                      connection_port, flags, objattr_32to64( &attr, attr32 ),
                                      alpc_port_attributes_32to64( &port_attr, port_attr32 ), context,
                                      alpc_port_message_32to64( &msg, msg32 ? (sizeof(*msg) + msg32->DataLength) : 0, msg32, TRUE ),
                                      alpc_port_message_attributes_32to64( &msg_attr, msg_attr32, TRUE ),
                                      accept);
    if (status == STATUS_SUCCESS && accept && communication_port_ptr)
        put_handle( communication_port_ptr, communication_port );
    return status;
}

/**********************************************************************
 *           wow64_NtAlpcConnectPort
 */
NTSTATUS WINAPI wow64_NtAlpcConnectPort( UINT *args )
{
    ULONG *handle_ptr = get_ptr( &args );
    UNICODE_STRING32 *str32 = get_ptr( &args );
    OBJECT_ATTRIBUTES32 *attr32 = get_ptr( &args );
    ALPC_PORT_ATTRIBUTES32 *port_attr32 = get_ptr( &args );
    ULONG flags = get_ulong( &args );
    SID *sid = get_ptr( &args );
    ALPC_PORT_MESSAGE32 *msg32 = get_ptr( &args );
    ULONG *size32 = get_ptr( &args );
    ALPC_MESSAGE_ATTRIBUTES32 *send_msg_attr32 = get_ptr( &args );
    ALPC_MESSAGE_ATTRIBUTES32 *recv_msg_attr32 = get_ptr( &args );
    LARGE_INTEGER *timeout = get_ptr( &args );
    NTSTATUS status;

    HANDLE handle = 0;
    UNICODE_STRING str;
    struct object_attr64 attr;
    ALPC_PORT_ATTRIBUTES port_attr;
    ALPC_PORT_MESSAGE *msg;
    SIZE_T size = size32 ? (*size32 + sizeof(ALPC_PORT_MESSAGE) - sizeof(ALPC_PORT_MESSAGE32)) : 65535;
    ALPC_MESSAGE_ATTRIBUTES *send_msg_attr;
    ALPC_MESSAGE_ATTRIBUTES *recv_msg_attr;

    if (!handle_ptr) return STATUS_OBJECT_NAME_NOT_FOUND;

    if (port_attr32 && (!port_attr32->MaxMessageLength
                        || port_attr32->MaxMessageLength > (65535 - (sizeof(ALPC_PORT_MESSAGE) - sizeof(ALPC_PORT_MESSAGE32)))))
        return STATUS_INVALID_PARAMETER;

    status = NtAlpcConnectPort( &handle, unicode_str_32to64( &str, str32 ), objattr_32to64( &attr, attr32 ),
                                alpc_port_attributes_32to64( &port_attr, port_attr32 ), flags, sid,
                                alpc_port_message_32to64( &msg, size, msg32, TRUE ), &size,
                                alpc_port_message_attributes_32to64( &send_msg_attr, send_msg_attr32, TRUE ),
                                alpc_port_message_attributes_32to64( &recv_msg_attr, recv_msg_attr32, FALSE ), timeout);
    if (status == STATUS_SUCCESS)
    {
        put_handle( handle_ptr, handle );
        alpc_port_message_64to32( msg32, msg );
        alpc_port_message_attributes_64to32( recv_msg_attr32, recv_msg_attr );
    }
    else if (status == STATUS_BUFFER_TOO_SMALL && size32)
    {
        put_size( size32, size - (sizeof(ALPC_PORT_MESSAGE) - sizeof(ALPC_PORT_MESSAGE32)));
    }
    return status;
}

/**********************************************************************
 *           wow64_NtAlpcCreatePort
 */
NTSTATUS WINAPI wow64_NtAlpcCreatePort( UINT *args )
{
    ULONG *handle_ptr = get_ptr( &args );
    OBJECT_ATTRIBUTES32 *attr32 = get_ptr( &args );
    ALPC_PORT_ATTRIBUTES32 *port_attr32 = get_ptr( &args );
    NTSTATUS status;

    struct object_attr64 attr;
    ALPC_PORT_ATTRIBUTES port_attr;
    HANDLE handle = 0;

    if (!handle_ptr) return STATUS_ACCESS_VIOLATION;

    status = NtAlpcCreatePort( &handle, objattr_32to64( &attr, attr32 ),
                               alpc_port_attributes_32to64( &port_attr, port_attr32 ) );
    if (!status) put_handle( handle_ptr, handle );
    return status;
}

/**********************************************************************
 *           wow64_NtAlpcDisconnectPort
 */
NTSTATUS WINAPI wow64_NtAlpcDisconnectPort( UINT *args )
{
    HANDLE handle = get_handle( &args );
    ULONG flags = get_ulong( &args );

    return NtAlpcDisconnectPort( handle, flags );
}

/**********************************************************************
 *           wow64_NtAlpcImpersonateClientOfPort
 */
NTSTATUS WINAPI wow64_NtAlpcImpersonateClientOfPort( UINT *args )
{
    HANDLE handle = get_handle( &args );
    ALPC_PORT_MESSAGE32 *msg32 = get_ptr( &args );
    void *reserved = get_ptr( &args );

    ALPC_PORT_MESSAGE *msg;

    return NtAlpcImpersonateClientOfPort( handle, alpc_port_message_32to64( &msg, msg32 ? (sizeof(*msg) + msg32->DataLength) : 0, msg32, TRUE ), reserved );
}

/**********************************************************************
 *           wow64_NtAlpcSendWaitReceivePort
 */
NTSTATUS WINAPI wow64_NtAlpcSendWaitReceivePort( UINT *args )
{
    HANDLE handle = get_handle( &args );
    ULONG flags = get_ulong( &args );
    ALPC_PORT_MESSAGE32 *send_msg32 = get_ptr( &args );
    ALPC_MESSAGE_ATTRIBUTES32 *send_msg_attr32 = get_ptr( &args );
    ALPC_PORT_MESSAGE32 *recv_msg32 = get_ptr( &args );
    ULONG *size32 = get_ptr( &args );
    ALPC_MESSAGE_ATTRIBUTES32 *recv_msg_attr32 = get_ptr( &args );
    LARGE_INTEGER *timeout = get_ptr( &args );
    NTSTATUS status;

    ALPC_PORT_MESSAGE *send_msg;
    ALPC_MESSAGE_ATTRIBUTES *send_msg_attr;
    ALPC_PORT_MESSAGE *recv_msg;
    ALPC_MESSAGE_ATTRIBUTES *recv_msg_attr;
    SIZE_T size = size32 ? (*size32 + sizeof(ALPC_PORT_MESSAGE) - sizeof(ALPC_PORT_MESSAGE32)) : 65535;

    status = NtAlpcSendWaitReceivePort( handle, flags, alpc_port_message_32to64( &send_msg, send_msg32 ? (sizeof(*send_msg) + send_msg32->DataLength) : 0, send_msg32, TRUE ),
                                        alpc_port_message_attributes_32to64( &send_msg_attr, send_msg_attr32, TRUE ),
                                        alpc_port_message_32to64( &recv_msg, size, recv_msg32, FALSE ), &size,
                                        alpc_port_message_attributes_32to64( &recv_msg_attr, recv_msg_attr32, FALSE ), timeout );
    if (status == STATUS_SUCCESS)
    {
        alpc_port_message_64to32( recv_msg32, recv_msg );
        alpc_port_message_attributes_64to32( recv_msg_attr32, recv_msg_attr );
    }
    else if (status == STATUS_BUFFER_TOO_SMALL && size32)
    {
        put_size( size32, size - (sizeof(ALPC_PORT_MESSAGE) - sizeof(ALPC_PORT_MESSAGE32)) );
    }
    return status;
}

/***********************************************************************
 *           wow64_NtCallbackReturn
 */
NTSTATUS WINAPI wow64_NtCallbackReturn( UINT *args )
{
    void *ret_ptr = get_ptr( &args );
    ULONG ret_len = get_ulong( &args );
    NTSTATUS status = get_ulong( &args );

    struct user_callback_frame *frame = NtCurrentTeb()->TlsSlots[WOW64_TLS_USERCALLBACKDATA];

    if (!frame) return STATUS_NO_CALLBACK_ACTIVE;

    *frame->ret_ptr = ret_ptr;
    *frame->ret_len = ret_len;
    frame->status = status;
    longjmp( frame->jmpbuf, 1 );
    return STATUS_SUCCESS;
}


/**********************************************************************
 *           wow64_NtClose
 */
NTSTATUS WINAPI wow64_NtClose( UINT *args )
{
    HANDLE handle = get_handle( &args );

    return NtClose( handle );
}


/**********************************************************************
 *           wow64_NtContinueEx
 */
NTSTATUS WINAPI wow64_NtContinueEx( UINT *args )
{
    void *context = get_ptr( &args );
    ULONG cont_args32 = get_ulong( &args );
    KCONTINUE_ARGUMENT *cont_args = (cont_args32 > 0xff) ? guest_to_host( cont_args32 )
                                                         : (KCONTINUE_ARGUMENT *)(ULONG_PTR)cont_args32;

    NTSTATUS status = get_context_return_value( context );
    struct user_apc_frame *frame = NtCurrentTeb()->TlsSlots[WOW64_TLS_APCLIST];
    BOOL alertable;

    if (pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, context ) == STATUS_INVALID_PARAMETER)
        return STATUS_INVALID_PARAMETER;

    while (frame && frame->wow_context != context) frame = frame->prev_frame;
    NtCurrentTeb()->TlsSlots[WOW64_TLS_APCLIST] = frame ? frame->prev_frame : NULL;
    if (frame) NtContinueEx( frame->context, cont_args );

    if (cont_args32 > 0xff)
        alertable = cont_args->ContinueFlags & KCONTINUE_FLAG_TEST_ALERT;
    else
        alertable = !!cont_args32;

    if (alertable) NtTestAlert();
    return status;
}


/**********************************************************************
 *           wow64_NtContinue
 */
NTSTATUS WINAPI wow64_NtContinue( UINT *args )
{
    return wow64_NtContinueEx( args );
}


/**********************************************************************
 *           wow64_NtDeleteAtom
 */
NTSTATUS WINAPI wow64_NtDeleteAtom( UINT *args )
{
    RTL_ATOM atom = get_ulong( &args );

    return NtDeleteAtom( atom );
}


/**********************************************************************
 *           wow64_NtFindAtom
 */
NTSTATUS WINAPI wow64_NtFindAtom( UINT *args )
{
    const WCHAR *name = get_ptr( &args );
    ULONG len = get_ulong( &args );
    RTL_ATOM *atom = get_ptr( &args );

    return NtFindAtom( name, len, atom );
}


/**********************************************************************
 *           wow64_NtGetContextThread
 */
NTSTATUS WINAPI wow64_NtGetContextThread( UINT *args )
{
    HANDLE handle = get_handle( &args );
    WOW64_CONTEXT *context = get_ptr( &args );

    return RtlWow64GetThreadContext( handle, context );
}


/**********************************************************************
 *           wow64_NtGetCurrentProcessorNumber
 */
NTSTATUS WINAPI wow64_NtGetCurrentProcessorNumber( UINT *args )
{
    return NtGetCurrentProcessorNumber();
}


/**********************************************************************
 *           wow64_NtQueryDefaultLocale
 */
NTSTATUS WINAPI wow64_NtQueryDefaultLocale( UINT *args )
{
    BOOLEAN user = get_ulong( &args );
    LCID *lcid = get_ptr( &args );

    return NtQueryDefaultLocale( user, lcid );
}


/**********************************************************************
 *           wow64_NtQueryDefaultUILanguage
 */
NTSTATUS WINAPI wow64_NtQueryDefaultUILanguage( UINT *args )
{
    LANGID *lang = get_ptr( &args );

    return NtQueryDefaultUILanguage( lang );
}


/**********************************************************************
 *           wow64_NtQueryInformationAtom
 */
NTSTATUS WINAPI wow64_NtQueryInformationAtom( UINT *args )
{
    RTL_ATOM atom = get_ulong( &args );
    ATOM_INFORMATION_CLASS class = get_ulong( &args );
    void *info = get_ptr( &args );
    ULONG len = get_ulong( &args );
    ULONG *retlen = get_ptr( &args );

    if (class != AtomBasicInformation) FIXME( "class %u not supported\n", class );
    return NtQueryInformationAtom( atom, class, info, len, retlen );
}


/**********************************************************************
 *           wow64_NtQueryInstallUILanguage
 */
NTSTATUS WINAPI wow64_NtQueryInstallUILanguage( UINT *args )
{
    LANGID *lang = get_ptr( &args );

    return NtQueryInstallUILanguage( lang );
}


/**********************************************************************
 *           wow64_NtRaiseException
 */
NTSTATUS WINAPI wow64_NtRaiseException( UINT *args )
{
    EXCEPTION_RECORD32 *rec32 = get_ptr( &args );
    void *context32 = get_ptr( &args );
    BOOL first_chance = get_ulong( &args );

    if (pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, context32 ) == STATUS_INVALID_PARAMETER)
        return STATUS_INVALID_PARAMETER;
    raise_exception( rec32, context32, first_chance, exception_record_32to64( rec32 ));
    return STATUS_SUCCESS;
}


/**********************************************************************
 *           wow64_NtSetContextThread
 */
NTSTATUS WINAPI wow64_NtSetContextThread( UINT *args )
{
    HANDLE handle = get_handle( &args );
    WOW64_CONTEXT *context = get_ptr( &args );

    return RtlWow64SetThreadContext( handle, context );
}


/**********************************************************************
 *           wow64_NtSetDebugFilterState
 */
NTSTATUS WINAPI wow64_NtSetDebugFilterState( UINT *args )
{
    ULONG component_id = get_ulong( &args );
    ULONG level = get_ulong( &args );
    BOOLEAN state = get_ulong( &args );

    return NtSetDebugFilterState( component_id, level, state );
}


/**********************************************************************
 *           wow64_NtSetDefaultLocale
 */
NTSTATUS WINAPI wow64_NtSetDefaultLocale( UINT *args )
{
    BOOLEAN user = get_ulong( &args );
    LCID lcid = get_ulong( &args );

    return NtSetDefaultLocale( user, lcid );
}


/**********************************************************************
 *           wow64_NtSetDefaultUILanguage
 */
NTSTATUS WINAPI wow64_NtSetDefaultUILanguage( UINT *args )
{
    LANGID lang = get_ulong( &args );

    return NtSetDefaultUILanguage( lang );
}


/**********************************************************************
 *           wow64_NtWow64IsProcessorFeaturePresent
 */
NTSTATUS WINAPI wow64_NtWow64IsProcessorFeaturePresent( UINT *args )
{
    UINT feature = get_ulong( &args );

    return pBTCpuIsProcessorFeaturePresent && pBTCpuIsProcessorFeaturePresent( feature );
}


/**********************************************************************
 *           init_image_mapping
 */
void init_image_mapping( HMODULE module )
{
    ULONG *ptr = RtlFindExportedRoutineByName( module, "Wow64Transition" );

    if (ptr) *ptr = PtrToUlong( pBTCpuGetBopCode() );
}


/**********************************************************************
 *           load_64bit_module
 */
static HMODULE load_64bit_module( const WCHAR *name )
{
    NTSTATUS status;
    HMODULE module;
    UNICODE_STRING str;
    WCHAR path[MAX_PATH];
    const WCHAR *dir = get_machine_wow64_dir( IMAGE_FILE_MACHINE_TARGET_HOST );

    swprintf( path, MAX_PATH, L"%s\\%s", dir, name );
    RtlInitUnicodeString( &str, path );
    if ((status = LdrLoadDll( dir, 0, &str, &module )))
    {
        ERR( "failed to load dll %lx\n", status );
        NtTerminateProcess( GetCurrentProcess(), status );
    }
    return module;
}


/**********************************************************************
 *           get_cpu_dll_name
 */
static const WCHAR *get_cpu_dll_name(void)
{
    static ULONG buffer[32];
    KEY_VALUE_PARTIAL_INFORMATION *info = (KEY_VALUE_PARTIAL_INFORMATION *)buffer;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING nameW;
    const WCHAR *ret;
    HANDLE key;
    ULONG size;

    switch (current_machine)
    {
    case IMAGE_FILE_MACHINE_I386:
        RtlInitUnicodeString( &nameW, L"\\Registry\\Machine\\Software\\Microsoft\\Wow64\\x86" );
        ret = (native_machine == IMAGE_FILE_MACHINE_ARM64 ? L"xtajit.dll" : L"wow64cpu.dll");
        break;
    case IMAGE_FILE_MACHINE_ARMNT:
        RtlInitUnicodeString( &nameW, L"\\Registry\\Machine\\Software\\Microsoft\\Wow64\\arm" );
        ret = L"wowarmhw.dll";
        break;
    default:
        ERR( "unsupported machine %04x\n", current_machine );
        RtlExitUserProcess( 1 );
    }
    InitializeObjectAttributes( &attr, &nameW, OBJ_CASE_INSENSITIVE, 0, NULL );
    if (NtOpenKey( &key, KEY_READ | KEY_WOW64_64KEY, &attr )) return ret;
    RtlInitUnicodeString( &nameW, L"" );
    size = sizeof(buffer) - sizeof(WCHAR);
    if (!NtQueryValueKey( key, &nameW, KeyValuePartialInformation, buffer, size, &size ) && info->Type == REG_SZ)
    {
        ((WCHAR *)info->Data)[info->DataLength / sizeof(WCHAR)] = 0;
        ret = (WCHAR *)info->Data;
    }
    NtClose( key );
    return ret;
}


/**********************************************************************
 *           create_cross_process_work_list
 */
static NTSTATUS create_cross_process_work_list( WOW64INFO *wow64info )
{
    SIZE_T map_size = 0x4000;
    LARGE_INTEGER size;
    NTSTATUS status;
    HANDLE section;
    CROSS_PROCESS_WORK_LIST *list = NULL;
    CROSS_PROCESS_WORK_ENTRY *end;
    UINT i;

    size.QuadPart = map_size;
    status = NtCreateSection( &section, SECTION_ALL_ACCESS, NULL, &size, PAGE_READWRITE, SEC_COMMIT, 0 );
    if (status) return status;
    status = NtMapViewOfSection( section, GetCurrentProcess(), (void **)&list, default_zero_bits, 0, NULL,
                                 &map_size, ViewShare, MEM_TOP_DOWN, PAGE_READWRITE );
    if (status)
    {
        NtClose( section );
        return status;
    }

    end = (CROSS_PROCESS_WORK_ENTRY *)((char *)list + map_size);
    for (i = 0; list->entries + i + 1 <= end; i++)
        RtlWow64PushCrossProcessWorkOntoFreeList( &list->free_list, &list->entries[i] );

    wow64info->SectionHandle = (ULONG_PTR)section;
    wow64info->CrossProcessWorkList = (ULONG_PTR)list;
    return STATUS_SUCCESS;
}


/**********************************************************************
 *           process_init
 */
static DWORD WINAPI process_init( RTL_RUN_ONCE *once, void *param, void **context )
{
    PEB32 *peb32;
    HMODULE module;
    UNICODE_STRING str = RTL_CONSTANT_STRING( L"ntdll.dll" );
    SYSTEM_BASIC_INFORMATION info;
    ULONG *p__wine_syscall_dispatcher, *p__wine_unix_call_dispatcher;
    const SYSTEM_SERVICE_TABLE *psdwhwin32;

    RtlWow64GetProcessMachines( GetCurrentProcess(), &current_machine, &native_machine );
    if (!current_machine) current_machine = native_machine;
    args_alignment = (current_machine == IMAGE_FILE_MACHINE_I386) ? sizeof(ULONG) : sizeof(ULONG64);
    NtQuerySystemInformation( SystemEmulationBasicInformation, &info, sizeof(info), NULL );
    highest_user_address = (ULONG_PTR)info.HighestUserAddress;
    default_zero_bits = (ULONG_PTR)info.HighestUserAddress | 0x7fffffff;
    NtQueryInformationProcess( GetCurrentProcess(), ProcessWow64Information, &peb32, sizeof(peb32), NULL );
    wow64info = (WOW64INFO *)(peb32 + 1);
    wow64info->NativeSystemPageSize = 0x1000;
    wow64info->NativeMachineType    = native_machine;
    wow64info->EmulatedMachineType  = current_machine;
    NtCurrentTeb()->TlsSlots[WOW64_TLS_WOW64INFO] = wow64info;

#define GET_PTR(name) p ## name = RtlFindExportedRoutineByName( module, #name )

    LdrGetDllHandle( NULL, 0, &str, &module );
    GET_PTR( LdrSystemDllInitBlock );

    module = load_64bit_module( get_cpu_dll_name() );
    GET_PTR( BTCpuGetBopCode );
    GET_PTR( BTCpuGetContext );
    GET_PTR( BTCpuIsProcessorFeaturePresent );
    GET_PTR( BTCpuProcessInit );
    GET_PTR( BTCpuThreadInit );
    GET_PTR( BTCpuResetToConsistentState );
    GET_PTR( BTCpuSetContext );
    GET_PTR( BTCpuSimulate );
    GET_PTR( BTCpuFlushInstructionCache2 );
    GET_PTR( BTCpuFlushInstructionCacheHeavy );
    GET_PTR( BTCpuNotifyMapViewOfSection );
    GET_PTR( BTCpuNotifyMemoryAlloc );
    GET_PTR( BTCpuNotifyMemoryDirty );
    GET_PTR( BTCpuNotifyMemoryFree );
    GET_PTR( BTCpuNotifyMemoryProtect );
    GET_PTR( BTCpuNotifyProcessExecuteFlagsChange );
    GET_PTR( BTCpuNotifyReadFile );
    GET_PTR( BTCpuNotifyUnmapViewOfSection );
    GET_PTR( BTCpuUpdateProcessorInformation );
    GET_PTR( BTCpuProcessTerm );
    GET_PTR( BTCpuThreadTerm );
    GET_PTR( __wine_get_unix_opcode );
    GET_PTR( BTCpuGetGuestBase );
    {
        static const UNICODE_STRING n = RTL_CONSTANT_STRING( L"IGAMECX_CALLBACK_BOUNDARY_TRACE" );
        static const char marker[] = IGX_EXCEPTION_COPY_MARKER;
        UNICODE_STRING v;
        WCHAR buf[8];
        v.Buffer = buf; v.MaximumLength = sizeof(buf); v.Length = 0;
        if (!RtlQueryEnvironmentVariable_U( NULL, (UNICODE_STRING *)&n, &v ) &&
            v.Length == sizeof(WCHAR) && buf[0] == '1')
        {
            GET_PTR( IGXExceptionCopyV2 );
            if (!pIGXExceptionCopyV2) WARN( "%s: CPU observer unavailable\n", marker );
        }
    }

    module = load_64bit_module( L"wow64win.dll" );
    GET_PTR( sdwhwin32 );
    syscall_tables[1] = *psdwhwin32;

    pBTCpuProcessInit();

    if (pBTCpuGetGuestBase) igamecx_guest_base = pBTCpuGetGuestBase();
    {
        static const UNICODE_STRING n = RTL_CONSTANT_STRING( L"IGAMECX_WOW64_SYSCALL_TRACE" );
        UNICODE_STRING v;
        WCHAR buf[8];
        v.Buffer = buf; v.MaximumLength = sizeof(buf); v.Length = 0;
        igamecx_trace_syscalls = !RtlQueryEnvironmentVariable_U( NULL, (UNICODE_STRING *)&n, &v );
    }
    igx_sync_init();

    module = (HMODULE)(ULONG_PTR)pLdrSystemDllInitBlock->ntdll_handle;
    init_image_mapping( module );
    GET_PTR( KiRaiseUserExceptionDispatcher );
    GET_PTR( __wine_syscall_dispatcher );
    GET_PTR( __wine_unix_call_dispatcher );

    *p__wine_syscall_dispatcher = PtrToUlong( pBTCpuGetBopCode() );
    *p__wine_unix_call_dispatcher = PtrToUlong( p__wine_get_unix_opcode() );
    ERR( "iGameCX P6-155 BOP publication: syscall slot %p = %#lx (from BTCpuGetBopCode %p), "
         "unixcall slot %p = %#lx (from __wine_get_unix_opcode %p)\n",
         p__wine_syscall_dispatcher, (unsigned long)*p__wine_syscall_dispatcher,
         pBTCpuGetBopCode ? pBTCpuGetBopCode() : NULL,
         p__wine_unix_call_dispatcher, (unsigned long)*p__wine_unix_call_dispatcher,
         p__wine_get_unix_opcode ? p__wine_get_unix_opcode() : NULL );

    if (wow64info->CpuFlags & WOW64_CPUFLAGS_SOFTWARE) create_cross_process_work_list( wow64info );

    if (current_machine == IMAGE_FILE_MACHINE_I386)
    {
        I386_CONTEXT ctx = { CONTEXT_I386_CONTROL };
        RtlWow64GetThreadContext( GetCurrentThread(), &ctx );
        cs32_sel = ctx.SegCs;
        ss32_sel = ctx.SegSs;
    }

    init_file_redirects();
    return TRUE;

#undef GET_PTR
}


/**********************************************************************
 *           thread_init
 */
static void thread_init(void)
{
    NtCurrentTeb32()->WOW32Reserved = PtrToUlong( pBTCpuGetBopCode() );
    NtCurrentTeb()->TlsSlots[WOW64_TLS_WOW64INFO] = wow64info;
    if (pBTCpuThreadInit)
    {
        NTSTATUS status = pBTCpuThreadInit();
        if (((ULONG)status >> 30) == 3)
        {
            ERR( "CPU backend thread init failed: %#lx, ending thread\n", (long)status );
            for (;;) NtTerminateThread( GetCurrentThread(), status );
        }
    }

    /* update initial context to jump to 32-bit LdrInitializeThunk (cf. 32-bit call_init_thunk) */
    switch (current_machine)
    {
    case IMAGE_FILE_MACHINE_I386:
        {
            I386_CONTEXT *ctx_ptr, ctx = { CONTEXT_I386_FULL };
            ULONG *stack;

            pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
            ctx_ptr = (I386_CONTEXT *)guest_to_host( ctx.Esp ) - 1;
            *ctx_ptr = ctx;
            stack = (ULONG *)ctx_ptr;
            *(--stack) = 0;
            *(--stack) = 0;
            *(--stack) = 0;
            *(--stack) = PtrToUlong( ctx_ptr );
            *(--stack) = 0xdeadbabe;
            ctx.Esp = PtrToUlong( stack );
            ctx.Eip = pLdrSystemDllInitBlock->pLdrInitializeThunk;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
        }
        break;

    case IMAGE_FILE_MACHINE_ARMNT:
        {
            ARM_CONTEXT *ctx_ptr, ctx = { CONTEXT_ARM_FULL };

            pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
            ctx_ptr = (ARM_CONTEXT *)guest_to_host( ctx.Sp & ~15 ) - 1;
            *ctx_ptr = ctx;

            ctx.R0 = PtrToUlong( ctx_ptr );
            ctx.Sp = PtrToUlong( ctx_ptr );
            ctx.Pc = pLdrSystemDllInitBlock->pLdrInitializeThunk;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
        }
        break;

    default:
        ERR( "not supported machine %x\n", current_machine );
        NtTerminateProcess( GetCurrentProcess(), STATUS_INVALID_IMAGE_FORMAT );
    }
}


/**********************************************************************
 *           free_temp_data
 */
static void free_temp_data(void)
{
    struct mem_header *next, *mem;

    for (mem = NtCurrentTeb()->TlsSlots[WOW64_TLS_TEMPLIST]; mem; mem = next)
    {
        next = mem->next;
        RtlFreeHeap( GetProcessHeap(), 0, mem );
    }
    NtCurrentTeb()->TlsSlots[WOW64_TLS_TEMPLIST] = NULL;
}


/**********************************************************************
 *           wow64_syscall
 */
#ifdef __aarch64__
NTSTATUS wow64_syscall( UINT *args, ULONG_PTR thunk );
__ASM_GLOBAL_FUNC( wow64_syscall,
                   "stp x29, x30, [sp, #-16]!\n\t"
                   ".seh_save_fplr_x 16\n\t"
                   ".seh_endprologue\n\t"
                   ".seh_handler wow64_syscall_handler, @except\n"
                   "blr x1\n\t"
                   "b 1f\n"
                   "wow64_syscall_ret:\n\t"
                   "eor w1, w0, #0xc0000000\n\t"
                   "cmp w1, #8\n\t"                /* STATUS_INVALID_HANDLE */
                   "b.ne 1f\n\t"
                   "bl call_raise_user_exception_dispatcher\n"
                   "1:\tldp x29, x30, [sp], #16\n\t"
                   "ret" )
__ASM_GLOBAL_FUNC( wow64_syscall_handler,
                   "stp x29, x30, [sp, #-16]!\n\t"
                   ".seh_save_fplr_x 16\n\t"
                   ".seh_endprologue\n\t"
                   "ldr w4, [x0, #4]\n\t"          /* record->ExceptionFlags */
                   "tst w4, #6\n\t"                /* EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND */
                   "b.ne 1f\n\t"
                   "mov x2, x0\n\t"                /* record */
                   "mov x0, x1\n\t"                /* frame */
                   "adr x1, wow64_syscall_ret\n\t" /* target */
                   "ldr w3, [x2]\n\t"              /* retval = record->ExceptionCode */
                   "bl RtlUnwind\n\t"
                   "1:\tmov w0, #1\n\t"            /* ExceptionContinueSearch */
                   "ldp x29, x30, [sp], #16\n\t"
                   "ret" )
#else
NTSTATUS wow64_syscall( UINT *args, ULONG_PTR thunk );
__ASM_GLOBAL_FUNC( wow64_syscall,
                   "subq $0x28, %rsp\n\t"
                   ".seh_stackalloc 0x28\n\t"
                   ".seh_endprologue\n\t"
                   ".seh_handler wow64_syscall_handler, @except\n\t"
                   "call *%rdx\n\t"
                   "jmp 1f\n"
                   "wow64_syscall_ret:\n\t"
                   "cmpl $0xc0000008,%eax\n\t"     /* STATUS_INVALID_HANDLE */
                   "jne 1f\n\t"
                   "movl %eax,%ecx\n\t"
                   "call call_raise_user_exception_dispatcher\n"
                   "1:\taddq $0x28, %rsp\n\t"
                   "ret" )
__ASM_GLOBAL_FUNC( wow64_syscall_handler,
                   "subq $0x28,%rsp\n\t"
                   ".seh_stackalloc 0x28\n\t"
                   ".seh_endprologue\n\t"
                   "movl (%rcx),%r9d\n\t"          /* retval = rec->ExceptionCode */
                   "movq %rcx,%r8\n\t"             /* rec */
                   "movq %rdx,%rcx\n\t"            /* frame */
                   "leaq wow64_syscall_ret(%rip),%rdx\n\t"
                   "call RtlUnwind\n\t"
                   "int3" )
#endif


#define IGX_SYNC_THREADS 64
#define IGX_SYNC_OBJS    256
#define IGX_SYNC_MODS    96

enum igx_sync_kind
{
    IGX_SC_NONE = 0, IGX_SC_WAIT, IGX_SC_WAITN, IGX_SC_WAITA,
    IGX_SC_SLEEP, IGX_SC_SIGNAL, IGX_SC_ALERT, IGX_SC_SPAWN
};

struct igx_sync_thread
{
    ULONG    tid;
    ULONG64  calls;
    ULONG    cur_num;
    BYTE     cur_kind;
    ULONG    cur_key;
    ULONG    cur_eip;
    ULONG    cur_esp;
    ULONG64  cur_since;
    ULONG64  waits, wait_ok, wait_to, wait_err;
    ULONG    start_eip;
    ULONG    last_num;
    NTSTATUS last_status;
    ULONG    ring_num[12];
    NTSTATUS ring_st[12];
    ULONG    ring_eip[12];
    unsigned ring_pos;
    ULONG64  prev_calls;
    ULONG    spin_addr[6];
    ULONG    spin_hits[6];
};
static struct igx_sync_thread igx_sync_threads[IGX_SYNC_THREADS];
static LONG igx_sync_nthreads;

#define IGX_SYNC_HIST 1024
static ULONG igx_sync_hist[IGX_SYNC_THREADS][IGX_SYNC_HIST];

static ULONG    igx_sync_fail[IGX_SYNC_HIST];
static NTSTATUS igx_sync_fail_first[IGX_SYNC_HIST];

static const char *igx_sync_hist_name( unsigned slot, char *buf, size_t len )
{
    if (slot < 0x200)
    {
        if (slot < ARRAY_SIZE(igamecx_syscall_names)) return igamecx_syscall_names[slot];
        snprintf( buf, len, "nt#%03x", slot );
    }
    else snprintf( buf, len, "win32u#%03x", slot - 0x200 );
    return buf;
}

struct igx_sync_obj
{
    ULONG   key;
    ULONG64 waits, wakes, signals;
    ULONG   last_signal_tid;
    ULONG   last_signal_num;
};
static struct igx_sync_obj igx_sync_objs[IGX_SYNC_OBJS];
static LONG igx_sync_nobjs;

struct igx_sync_spawn { ULONG start, param, tid, order; };
static struct igx_sync_spawn igx_sync_spawns[IGX_SYNC_THREADS];
static LONG igx_sync_nspawns;

static BOOL  igx_sync_census;
static ULONG igx_sync_every_ms = 15000;
static BYTE  igx_sync_kind_of[ARRAY_SIZE(syscall_thunks)];
static BYTE  igx_sync_keyarg[ARRAY_SIZE(syscall_thunks)];
static ULONG64 igx_sync_t0, igx_sync_last_dump;

struct igx_mod { ULONG base, size; char name[40]; };
static struct igx_mod igx_sync_mods[IGX_SYNC_MODS];
static int igx_sync_nmods, igx_sync_mods_shown;

static ULONG64 igx_now(void)
{
    LARGE_INTEGER li;
    NtQuerySystemTime( &li );
    return li.QuadPart;
}

static void igx_sync_refresh_mods(void)
{
    const ULONG *teb32 = (const ULONG *)NtCurrentTeb32();
    ULONG peb, ldr, head, cur;
    int n = 0;

    igx_sync_nmods = 0;
    if (!teb32) return;
    if (!(peb = teb32[0x30 / 4])) return;
    if (!(ldr = ((const ULONG *)guest_to_host( peb ))[0x0c / 4])) return;
    head = ldr + 0x0c;
    cur  = ((const ULONG *)guest_to_host( head ))[0];
    while (cur && cur != head && n < IGX_SYNC_MODS)
    {
        const ULONG *e = guest_to_host( cur );
        ULONG nlen = e[0x2c / 4] & 0xffff, nbuf = e[0x30 / 4];
        struct igx_mod *m = &igx_sync_mods[n];

        m->base = e[0x18 / 4];
        m->size = e[0x20 / 4];
        m->name[0] = 0;
        if (nbuf && nlen)
        {
            const WCHAR *w = guest_to_host( nbuf );
            unsigned i, c = min( nlen / 2, sizeof(m->name) - 1 );
            for (i = 0; i < c; i++) m->name[i] = w[i] < 0x80 ? (char)w[i] : '?';
            m->name[c] = 0;
        }
        if (m->base && m->size) n++;
        cur = e[0];
    }
    igx_sync_nmods = n;
}

static const char *igx_sync_sym( ULONG addr, char *buf, size_t len )
{
    int i;

    if (!addr) { buf[0] = '-'; buf[1] = 0; return buf; }
    for (i = 0; i < igx_sync_nmods; i++)
    {
        const struct igx_mod *m = &igx_sync_mods[i];
        if (addr >= m->base && addr < m->base + m->size)
        {
            snprintf( buf, len, "%s+%#lx", m->name, (unsigned long)(addr - m->base) );
            return buf;
        }
    }
    snprintf( buf, len, "%08lx", (unsigned long)addr );
    return buf;
}

static ULONG igx_sync_caller( ULONG esp )
{
    const ULONG *sp;
    int i, k;

    if (!esp) return 0;
    if (!igx_sync_nmods) igx_sync_refresh_mods();
    sp = guest_to_host( esp );
    for (i = 0; i < 64; i++)
    {
        ULONG v = sp[i];
        if (v < 0x10000) continue;
        for (k = 0; k < igx_sync_nmods; k++)
        {
            const struct igx_mod *m = &igx_sync_mods[k];
            if (v < m->base || v >= m->base + m->size) continue;
            if (!_strnicmp( m->name, "ntdll", 5 ) ||
                !_strnicmp( m->name, "kernelbase", 10 ) ||
                !_strnicmp( m->name, "kernel32", 8 )) break;
            return v;
        }
    }
    return 0;
}

static int igx_sync_stack( ULONG esp, ULONG *out, int max )
{
    const ULONG *sp;
    int i, k, n = 0;

    if (!esp || !max) return 0;
    if (!igx_sync_nmods) igx_sync_refresh_mods();
    sp = guest_to_host( esp );
    for (i = 0; i < 256 && n < max; i++)
    {
        ULONG v = sp[i];
        if (v < 0x10000) continue;
        for (k = 0; k < igx_sync_nmods; k++)
        {
            const struct igx_mod *m = &igx_sync_mods[k];
            if (v < m->base || v >= m->base + m->size) continue;
            if (n && out[n - 1] == v) break;
            out[n++] = v;
            break;
        }
    }
    return n;
}

static struct igx_sync_thread *igx_sync_slot(void)
{
    ULONG tid = HandleToULong( NtCurrentTeb()->ClientId.UniqueThread );
    LONG i, n = igx_sync_nthreads;

    for (i = 0; i < n; i++) if (igx_sync_threads[i].tid == tid) return &igx_sync_threads[i];
    i = InterlockedIncrement( &igx_sync_nthreads ) - 1;
    if (i >= IGX_SYNC_THREADS) return NULL;
    igx_sync_threads[i].tid = tid;
    igx_sync_threads[i].cur_num = ~0u;
    return &igx_sync_threads[i];
}

static struct igx_sync_obj *igx_sync_obj( ULONG key )
{
    LONG i, n = igx_sync_nobjs;

    if (!key) return NULL;
    for (i = 0; i < n; i++) if (igx_sync_objs[i].key == key) return &igx_sync_objs[i];
    i = InterlockedIncrement( &igx_sync_nobjs ) - 1;
    if (i >= IGX_SYNC_OBJS) return NULL;
    igx_sync_objs[i].key = key;
    return &igx_sync_objs[i];
}

static void igx_sync_describe( ULONG key, char *buf, size_t len )
{
    HANDLE h = LongToHandle( key );
    char type[64] = "?";
    ULONG retlen;
    struct { OBJECT_TYPE_INFORMATION info; WCHAR pad[64]; } ti;
    EVENT_BASIC_INFORMATION ebi;

    if (!NtQueryObject( h, ObjectTypeInformation, &ti, sizeof(ti), &retlen ) && ti.info.TypeName.Buffer)
    {
        unsigned i, c = min( ti.info.TypeName.Length / 2, sizeof(type) - 1 );
        for (i = 0; i < c; i++) type[i] = (char)ti.info.TypeName.Buffer[i];
        type[c] = 0;
    }
    if (!NtQueryEvent( h, EventBasicInformation, &ebi, sizeof(ebi), NULL ))
        snprintf( buf, len, "%s/%s %s", type,
                  ebi.EventType == NotificationEvent ? "manual" : "auto",
                  ebi.EventState ? "SIGNALLED" : "nonsignalled" );
    else
        snprintf( buf, len, "%s", type );
}

static void igx_sync_dump( ULONG64 now )
{
    LONG i, n;
    char sym[80], desc[128];

    igx_sync_refresh_mods();
    ERR( "iGameCX [sync census] +%lu.%01lus  threads=%ld objects=%ld spawns=%ld modules=%d\n",
         (unsigned long)((now - igx_sync_t0) / 10000000),
         (unsigned long)(((now - igx_sync_t0) / 1000000) % 10),
         (long)igx_sync_nthreads, (long)igx_sync_nobjs, (long)igx_sync_nspawns, igx_sync_nmods );

    n = min( igx_sync_nthreads, IGX_SYNC_THREADS );
    for (i = 0; i < n; i++)
    {
        struct igx_sync_thread *st = &igx_sync_threads[i];
        ULONG cur = st->cur_num;
        char other[32];
        const char *nm;
        ULONG64 in_ms = (cur != ~0u && st->cur_since) ? (now - st->cur_since) / 10000 : 0;

        if (cur == ~0u) nm = "(running guest)";
        else if (!((cur >> 12) & 3) && (cur & 0xfff) < ARRAY_SIZE(igamecx_syscall_names))
            nm = igamecx_syscall_names[cur & 0xfff];
        else
        {
            snprintf( other, sizeof(other), "win32u#%03lx", (unsigned long)(cur & 0xfff) );
            nm = other;
        }

        desc[0] = 0;
        if (st->cur_kind == IGX_SC_WAIT || st->cur_kind == IGX_SC_WAITN)
            igx_sync_describe( st->cur_key, desc, sizeof(desc) );

        ERR( "iGameCX [sync census]  tid=%04lx calls=%I64u in=%-28s key=%08lx for=%I64u.%03I64us "
             "eip=%s waits=%I64u ok=%I64u to=%I64u err=%I64u start=%08lx %s\n",
             (unsigned long)st->tid, st->calls, nm, (unsigned long)st->cur_key,
             in_ms / 1000, in_ms % 1000, igx_sync_sym( st->cur_eip, sym, sizeof(sym) ),
             st->waits, st->wait_ok, st->wait_to, st->wait_err,
             (unsigned long)st->start_eip, desc );

        {
            char line[240], nb[32];
            int k, pos = 0;
            unsigned best[4] = { 0, 0, 0, 0 };
            int nbest = 0, s;

            for (s = 0; s < IGX_SYNC_HIST; s++)
            {
                ULONG c = igx_sync_hist[i][s];
                if (!c) continue;
                for (k = 0; k < 4; k++)
                    if (k >= nbest || c > igx_sync_hist[i][best[k]])
                    {
                        int m;
                        for (m = min( nbest, 3 ); m > k; m--) best[m] = best[m - 1];
                        best[k] = s;
                        if (nbest < 4) nbest++;
                        break;
                    }
            }
            for (k = 0; k < nbest && pos < (int)sizeof(line) - 40; k++)
                pos += snprintf( line + pos, sizeof(line) - pos, "  %s=%lu",
                                 igx_sync_hist_name( best[k], nb, sizeof(nb) ),
                                 (unsigned long)igx_sync_hist[i][best[k]] );
            if (pos) ERR( "iGameCX [sync census]    tid=%04lx top:%s\n", (unsigned long)st->tid, line );
        }

        if (st->spin_addr[0])
        {
            char line[240];
            int pos = 0;
            unsigned k;
            for (k = 0; k < ARRAY_SIZE(st->spin_addr) && st->spin_addr[k] && pos < (int)sizeof(line) - 48; k++)
                pos += snprintf( line + pos, sizeof(line) - pos, "  %s=%lu",
                                 igx_sync_sym( st->spin_addr[k], sym, sizeof(sym) ),
                                 (unsigned long)st->spin_hits[k] );
            ERR( "iGameCX [sync census]    tid=%04lx spin:%s\n", (unsigned long)st->tid, line );
        }

        if (in_ms >= 2000 && st->cur_esp)
        {
            ULONG frames[10];
            int nf = igx_sync_stack( st->cur_esp, frames, ARRAY_SIZE(frames) );
            char line[400];
            int pos = 0, k;

            for (k = 0; k < nf && pos < (int)sizeof(line) - 44; k++)
                pos += snprintf( line + pos, sizeof(line) - pos, " %s",
                                 igx_sync_sym( frames[k], sym, sizeof(sym) ) );
            if (pos) ERR( "iGameCX [sync census]    tid=%04lx stack:%s\n",
                          (unsigned long)st->tid, line );
        }

        if (st->calls == st->prev_calls && st->ring_pos)
        {
            char line[240], nb[32];
            int pos = 0;
            unsigned k, n2 = min( st->ring_pos, ARRAY_SIZE(st->ring_num) );

            for (k = 0; k < n2 && pos < (int)sizeof(line) - 48; k++)
            {
                unsigned r = (st->ring_pos - n2 + k) % ARRAY_SIZE(st->ring_num);
                ULONG rn = st->ring_num[r];
                unsigned slot = (((rn >> 12) & 3) ? 0x200 : 0) + (rn & 0x1ff);
                pos += snprintf( line + pos, sizeof(line) - pos, " %s=%lx@%lx",
                                 igx_sync_hist_name( slot, nb, sizeof(nb) ),
                                 (unsigned long)st->ring_st[r], (unsigned long)st->ring_eip[r] );
            }
            ERR( "iGameCX [sync census]    tid=%04lx last:%s\n", (unsigned long)st->tid, line );
        }
        st->prev_calls = st->calls;
    }

    if (igx_sync_nmods != igx_sync_mods_shown)
    {
        int k;
        igx_sync_mods_shown = igx_sync_nmods;
        for (k = 0; k < igx_sync_nmods; k++)
            ERR( "iGameCX [sync census]   mod %08lx..%08lx %s\n",
                 (unsigned long)igx_sync_mods[k].base,
                 (unsigned long)(igx_sync_mods[k].base + igx_sync_mods[k].size),
                 igx_sync_mods[k].name );
    }

    {
        char nb[32], line[240];
        int pos = 0, k, s;
        unsigned best[8];
        int nbest = 0;

        for (s = 0; s < IGX_SYNC_HIST; s++)
        {
            if (!igx_sync_fail[s]) continue;
            for (k = 0; k < 8; k++)
                if (k >= nbest || igx_sync_fail[s] > igx_sync_fail[best[k]])
                {
                    int m;
                    for (m = min( nbest, 7 ); m > k; m--) best[m] = best[m - 1];
                    best[k] = s;
                    if (nbest < 8) nbest++;
                    break;
                }
        }
        for (k = 0; k < nbest && pos < (int)sizeof(line) - 40; k++)
            pos += snprintf( line + pos, sizeof(line) - pos, "  %s=%lu(%08lx)",
                             igx_sync_hist_name( best[k], nb, sizeof(nb) ),
                             (unsigned long)igx_sync_fail[best[k]],
                             (unsigned long)igx_sync_fail_first[best[k]] );
        if (pos) ERR( "iGameCX [sync census]   failing:%s\n", line );
    }

    n = min( igx_sync_nobjs, IGX_SYNC_OBJS );
    for (i = 0; i < n; i++)
    {
        struct igx_sync_obj *ob = &igx_sync_objs[i];
        const char *snm;

        if (!ob->waits && !ob->signals) continue;
        snm = (!((ob->last_signal_num >> 12) & 3) && (ob->last_signal_num & 0xfff) < ARRAY_SIZE(igamecx_syscall_names))
              ? igamecx_syscall_names[ob->last_signal_num & 0xfff] : "-";
        igx_sync_describe( ob->key, desc, sizeof(desc) );
        ERR( "iGameCX [sync census]   obj=%08lx waits=%I64u wakes=%I64u signals=%I64u lastsig=%s(tid=%04lx) %s\n",
             (unsigned long)ob->key, ob->waits, ob->wakes, ob->signals,
             ob->signals ? snm : "-", (unsigned long)ob->last_signal_tid, desc );
    }

    n = min( igx_sync_nspawns, IGX_SYNC_THREADS );
    for (i = 0; i < n; i++)
    {
        struct igx_sync_spawn *sp = &igx_sync_spawns[i];
        ERR( "iGameCX [sync census]   spawn#%ld tid=%04lx start=%s param=%08lx\n",
             (long)i, (unsigned long)sp->tid, igx_sync_sym( sp->start, sym, sizeof(sym) ),
             (unsigned long)sp->param );
    }
}

static void igx_sync_init(void)
{
    static const UNICODE_STRING on = RTL_CONSTANT_STRING( L"IGAMECX_WOW64_SYNC_CENSUS" );
    static const UNICODE_STRING iv = RTL_CONSTANT_STRING( L"IGAMECX_WOW64_SYNC_CENSUS_EVERY" );
    static const struct { const char *name; BYTE kind, keyarg; } ops[] =
    {
        { "NtWaitForSingleObject",          IGX_SC_WAIT,   0 },
        { "NtWaitForMultipleObjects",       IGX_SC_WAITN,  1 },
        { "NtSignalAndWaitForSingleObject", IGX_SC_WAIT,   1 },
        { "NtWaitForKeyedEvent",            IGX_SC_WAIT,   0 },
        { "NtRemoveIoCompletion",           IGX_SC_WAIT,   0 },
        { "NtRemoveIoCompletionEx",         IGX_SC_WAIT,   0 },
        { "NtWaitForAlertByThreadId",       IGX_SC_WAITA,  0 },
        { "NtDelayExecution",               IGX_SC_SLEEP,  0 },
        { "NtSetEvent",                     IGX_SC_SIGNAL, 0 },
        { "NtSetEventBoostPriority",        IGX_SC_SIGNAL, 0 },
        { "NtPulseEvent",                   IGX_SC_SIGNAL, 0 },
        { "NtReleaseSemaphore",             IGX_SC_SIGNAL, 0 },
        { "NtReleaseMutant",                IGX_SC_SIGNAL, 0 },
        { "NtReleaseKeyedEvent",            IGX_SC_SIGNAL, 0 },
        { "NtSetIoCompletion",              IGX_SC_SIGNAL, 0 },
        { "NtSetIoCompletionEx",            IGX_SC_SIGNAL, 0 },
        { "NtAlertThreadByThreadId",        IGX_SC_ALERT,  0 },
        { "NtAlertThread",                  IGX_SC_ALERT,  0 },
        { "NtQueueApcThread",               IGX_SC_ALERT,  0 },
        { "NtResumeThread",                 IGX_SC_ALERT,  0 },
        { "NtCreateThreadEx",               IGX_SC_SPAWN,  0 },
    };
    UNICODE_STRING v;
    WCHAR buf[16];
    unsigned i, j;

    v.Buffer = buf; v.MaximumLength = sizeof(buf); v.Length = 0;
    igx_sync_census = !RtlQueryEnvironmentVariable_U( NULL, (UNICODE_STRING *)&on, &v );
    if (!igx_sync_census) return;

    v.Buffer = buf; v.MaximumLength = sizeof(buf); v.Length = 0;
    if (!RtlQueryEnvironmentVariable_U( NULL, (UNICODE_STRING *)&iv, &v ))
    {
        ULONG ms = 0;
        for (i = 0; i < v.Length / 2; i++)
            if (buf[i] >= '0' && buf[i] <= '9') ms = ms * 10 + (buf[i] - '0');
        if (ms >= 1000) igx_sync_every_ms = ms;
    }

    for (i = 0; i < ARRAY_SIZE(ops); i++)
        for (j = 0; j < ARRAY_SIZE(igamecx_syscall_names); j++)
            if (!strcmp( ops[i].name, igamecx_syscall_names[j] ))
            {
                igx_sync_kind_of[j] = ops[i].kind;
                igx_sync_keyarg[j]  = ops[i].keyarg;
                break;
            }

    igx_sync_t0 = igx_sync_last_dump = igx_now();
    ERR( "iGameCX [sync census] ON, dumping every %lu ms\n", (unsigned long)igx_sync_every_ms );
}

static struct igx_sync_thread *igx_sync_enter( UINT num, UINT id, UINT *args )
{
    struct igx_sync_thread *st = igx_sync_slot();
    BYTE kind;

    if (!st) return NULL;
    st->calls++;
    igx_sync_hist[st - igx_sync_threads][(((num >> 12) & 3) ? 0x200 : 0) + (id & 0x1ff)]++;
    kind = ((num >> 12) & 3) ? IGX_SC_NONE : igx_sync_kind_of[id];
    st->cur_num  = num;
    st->cur_kind = kind;
    st->cur_key  = 0;
    st->cur_eip  = 0;
    st->cur_esp  = 0;
    st->cur_since = 0;
    if (kind == IGX_SC_NONE)
    {
        if ((num >> 12) & 3)
        {
            I386_CONTEXT wctx = { CONTEXT_I386_CONTROL };
            st->cur_since = igx_now();
            if (current_machine == IMAGE_FILE_MACHINE_I386 && pBTCpuGetContext &&
                !pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &wctx ))
            {
                st->cur_eip = wctx.Eip;
                st->cur_esp = wctx.Esp;
            }
        }
        return st;
    }

    switch (kind)
    {
    case IGX_SC_WAITN:
        if (args[0] && args[1]) st->cur_key = ((const ULONG *)guest_to_host( args[1] ))[0];
        break;
    default:
        st->cur_key = args[igx_sync_keyarg[id]];
        break;
    }
    {
        I386_CONTEXT ctx = { CONTEXT_I386_CONTROL };
        if (current_machine == IMAGE_FILE_MACHINE_I386 && pBTCpuGetContext &&
            !pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx ))
        {
            st->cur_eip = ctx.Eip;
            st->cur_esp = ctx.Esp;
            if (kind == IGX_SC_SLEEP && !(st->calls & 0xffff))
            {
                ULONG c = igx_sync_caller( ctx.Esp );
                if (c)
                {
                    unsigned k;
                    for (k = 0; k < ARRAY_SIZE(st->spin_addr); k++)
                    {
                        if (st->spin_addr[k] == c) { st->spin_hits[k]++; break; }
                        if (!st->spin_addr[k]) { st->spin_addr[k] = c; st->spin_hits[k] = 1; break; }
                    }
                }
            }
        }
    }
    st->cur_since = igx_now();

    if (kind == IGX_SC_WAIT || kind == IGX_SC_WAITN)
    {
        struct igx_sync_obj *ob = igx_sync_obj( st->cur_key );
        st->waits++;
        if (ob) ob->waits++;
    }
    else if (kind == IGX_SC_SIGNAL || kind == IGX_SC_ALERT)
    {
        struct igx_sync_obj *ob = igx_sync_obj( st->cur_key );
        if (ob)
        {
            ob->signals++;
            ob->last_signal_tid = st->tid;
            ob->last_signal_num = num;
        }
    }
    return st;
}

static void igx_sync_leave( struct igx_sync_thread *st, UINT num, UINT id, UINT *args, NTSTATUS status )
{
    ULONG64 now;

    if (st->cur_kind == IGX_SC_WAIT || st->cur_kind == IGX_SC_WAITN)
    {
        struct igx_sync_obj *ob = igx_sync_obj( st->cur_key );
        if (!status) { st->wait_ok++; if (ob) ob->wakes++; }
        else if (status == STATUS_TIMEOUT) st->wait_to++;
        else st->wait_err++;
    }
    else if (st->cur_kind == IGX_SC_SPAWN && !status && args[0])
    {
        LONG i = InterlockedIncrement( &igx_sync_nspawns ) - 1;
        if (i < IGX_SYNC_THREADS)
        {
            HANDLE h = LongToHandle( ((const ULONG *)guest_to_host( args[0] ))[0] );
            THREAD_BASIC_INFORMATION tbi;

            igx_sync_spawns[i].start = args[4];
            igx_sync_spawns[i].param = args[5];
            if (!NtQueryInformationThread( h, ThreadBasicInformation, &tbi, sizeof(tbi), NULL ))
                igx_sync_spawns[i].tid = HandleToULong( tbi.ClientId.UniqueThread );
        }
    }
    {
        unsigned slot = (((num >> 12) & 3) ? 0x200 : 0) + (id & 0x1ff);
        unsigned r = st->ring_pos % ARRAY_SIZE(st->ring_num);
        st->ring_num[r] = num;
        st->ring_st[r]  = status;
        st->ring_eip[r] = st->cur_eip;
        st->ring_pos++;
        if ((ULONG)status & 0x80000000)
        {
            if (!igx_sync_fail[slot]) igx_sync_fail_first[slot] = status;
            igx_sync_fail[slot]++;
        }
    }
    st->last_num = num;
    st->last_status = status;
    st->cur_num = ~0u;
    st->cur_kind = IGX_SC_NONE;

    if (st->cur_since) now = igx_now();
    else if (!(st->calls & 0xfff)) now = igx_now();
    else return;

    if (now - igx_sync_last_dump >= (ULONG64)igx_sync_every_ms * 10000)
    {
        igx_sync_last_dump = now;
        igx_sync_dump( now );
    }
}


/**********************************************************************
 *           Wow64SystemServiceEx  (wow64.@)
 */
NTSTATUS WINAPI Wow64SystemServiceEx( UINT num, UINT *args )
{
    NTSTATUS status;
    UINT id = num & 0xfff;
    const SYSTEM_SERVICE_TABLE *table = &syscall_tables[(num >> 12) & 3];

    if (id >= table->ServiceLimit)
    {
        ERR( "unsupported syscall %04x\n", num );
        return STATUS_INVALID_SYSTEM_SERVICE;
    }
    if (igamecx_trace_syscalls)
    {
        const char *nm = (!((num >> 12) & 3) && id < ARRAY_SIZE(igamecx_syscall_names))
                         ? igamecx_syscall_names[id] : "?";
        ERR( "iGameCX sc-> %04x %s\n", num, nm );
    }
    if (igx_sync_census)
    {
        struct igx_sync_thread *st = igx_sync_enter( num, id, args );
        status = wow64_syscall( args, table->ServiceTable[id] );
        if (st) igx_sync_leave( st, num, id, args, status );
    }
    else status = wow64_syscall( args, table->ServiceTable[id] );
    if (igamecx_trace_syscalls)
    {
        static ULONG n;
        const char *name = (!((num >> 12) & 3) && id < ARRAY_SIZE(igamecx_syscall_names))
                           ? igamecx_syscall_names[id] : "?";
        ERR( "iGameCX sc#%lu %04x %-28s -> %08lx  args=%08x %08x %08x %08x %08x\n",
             (unsigned long)++n, num, name, (unsigned long)status,
             args[0], args[1], args[2], args[3], args[4] );
        if (n % 60 == 0 && n <= 420)
        {
            char t[16];
            sprintf( t, "sc%lu", (unsigned long)n );
            igamecx_dump_guest_ldr( t );
        }
        if (id == 0x50 && args[1] && args[2])
        {
            ULONG a = *(ULONG *)guest_to_host( args[1] );
            const ULONG *pg = guest_to_host( a );
            ERR( "iGameCX sc#%lu   -> addr=%08x size=%08x newprot=%x  page: %08x %08x %08x %08x\n",
                 (unsigned long)n, a, *(ULONG *)guest_to_host( args[2] ), args[3],
                 pg[0], pg[1], pg[2], pg[3] );
        }
        if (id == 0x18 || id == 0x1e)
        {
            const ULONG size32 = (id == 0x18) ? args[3] : args[2];
            const ULONG type   = (id == 0x18) ? args[4] : args[3];
            if (args[1] && size32)
                ERR( "iGameCX sc#%lu   -> base=%08x size=%08x type=%08x\n",
                     (unsigned long)n, *(ULONG *)guest_to_host( args[1] ),
                     *(ULONG *)guest_to_host( size32 ), type );
        }
    }
    free_temp_data();
    return status;
}


/**********************************************************************
 *           cpu_simulate
 */
#ifdef __aarch64__
extern void DECLSPEC_NORETURN cpu_simulate(void);
__ASM_GLOBAL_FUNC( cpu_simulate,
                   "stp x29, x30, [sp, #-16]!\n\t"
                   ".seh_save_fplr_x 16\n\t"
                   ".seh_endprologue\n\t"
                   ".seh_handler cpu_simulate_handler, @except\n"
                   ".Lcpu_simulate_loop:\n\t"
                   "adrp x16, pBTCpuSimulate\n\t"
                   "ldr x16, [x16, :lo12:pBTCpuSimulate]\n\t"
                   "blr x16\n\t"
                   "b .Lcpu_simulate_loop" )
__ASM_GLOBAL_FUNC( cpu_simulate_handler,
                   "stp x29, x30, [sp, #-48]!\n\t"
                   ".seh_save_fplr_x 48\n\t"
                   "stp x19, x20, [sp, #16]\n\t"
                   ".seh_save_regp x19, 16\n\t"
                   ".seh_endprologue\n\t"
                   "mov x19, x0\n\t"            /* record */
                   "mov x20, x1\n\t"            /* frame */
                   "ldr w4, [x0, #4]\n\t"       /* record->ExceptionFlags */
                   "tst w4, #6\n\t"             /* EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND */
                   "b.ne 1f\n\t"
                   "stp x0, x2, [sp, #32]\n\t"  /* record, context */
                   "add x0, sp, #32\n\t"
                   "bl Wow64PassExceptionToGuest\n\t"
                   "mov x0, x20\n\t"            /* frame */
                   "adr x1, .Lcpu_simulate_loop\n\t" /* target */
                   "mov x2, x19\n\t"            /* record */
                   "bl RtlUnwind\n\t"
                   "1:\tmov w0, #1\n\t"         /* ExceptionContinueSearch */
                   "ldp x19, x20, [sp, #16]\n\t"
                   "ldp x29, x30, [sp], #48\n\t"
                   "ret" )
#else
extern void DECLSPEC_NORETURN cpu_simulate(void);
__ASM_GLOBAL_FUNC( cpu_simulate,
                   "subq $0x28, %rsp\n\t"
                   ".seh_stackalloc 0x28\n\t"
                   ".seh_endprologue\n\t"
                   ".seh_handler cpu_simulate_handler, @except\n\t"
                   ".Lcpu_simulate_loop:\n\t"
                   "call *pBTCpuSimulate(%rip)\n\t"
                   "jmp .Lcpu_simulate_loop" )
__ASM_GLOBAL_FUNC( cpu_simulate_handler,
                   "subq $0x38, %rsp\n\t"
                   ".seh_stackalloc 0x38\n\t"
                   ".seh_endprologue\n\t"
                   "movq %rcx,%rsi\n\t"         /* record */
                   "movq %rcx,0x20(%rsp)\n\t"
                   "movq %rdx,%rdi\n\t"         /* frame */
                   "movq %r8,0x28(%rsp)\n\t"    /* context */
                   "leaq 0x20(%rsp),%rcx\n\t"
                   "call Wow64PassExceptionToGuest\n\t"
                   "movq %rdi,%rcx\n\t"         /* frame */
                   "leaq .Lcpu_simulate_loop(%rip), %rdx\n\t"  /* target */
                   "movq %rsi,%r8\n\t"          /* record */
                   "call RtlUnwind\n\t"
                   "int3" )
#endif


/**********************************************************************
 *           Wow64AllocateTemp  (wow64.@)
 *
 * FIXME: probably not 100% compatible.
 */
void * WINAPI Wow64AllocateTemp( SIZE_T size )
{
    struct mem_header *mem;

    if (!(mem = RtlAllocateHeap( GetProcessHeap(), 0, offsetof( struct mem_header, data[size] ))))
        return NULL;
    mem->next = NtCurrentTeb()->TlsSlots[WOW64_TLS_TEMPLIST];
    NtCurrentTeb()->TlsSlots[WOW64_TLS_TEMPLIST] = mem;
    return mem->data;
}


/**********************************************************************
 *           Wow64ApcRoutine  (wow64.@)
 */
void WINAPI Wow64ApcRoutine( ULONG_PTR arg1, ULONG_PTR arg2, ULONG_PTR arg3, CONTEXT *context )
{
    struct user_apc_frame frame;

    frame.prev_frame = NtCurrentTeb()->TlsSlots[WOW64_TLS_APCLIST];
    frame.context    = context;
    NtCurrentTeb()->TlsSlots[WOW64_TLS_APCLIST] = &frame;

    /* cf. 32-bit call_user_apc_dispatcher */
    switch (current_machine)
    {
    case IMAGE_FILE_MACHINE_I386:
        {
            /* stack layout when calling 32-bit KiUserApcDispatcher */
            struct apc_stack_layout32
            {
                ULONG             func;          /* 000 */
                UINT              arg1;          /* 004 */
                UINT              arg2;          /* 008 */
                UINT              arg3;          /* 00c */
                UINT              alertable;     /* 010 */
                I386_CONTEXT      context;       /* 014 */
                CONTEXT_EX32      xctx;          /* 2e0 */
                UINT              unk2[4];       /* 2f8 */
            } *stack;
            I386_CONTEXT ctx = { CONTEXT_I386_FULL };
            DECLSPEC_ALIGN(64) BYTE xbuf[0x800];
            CONTEXT_EX *xex = NULL;
            ULONG xlen, xs_guest = 0;

            C_ASSERT( offsetof(struct apc_stack_layout32, context) == 0x14 );
            C_ASSERT( sizeof(struct apc_stack_layout32) == 0x308 );

            if (wow64info->CpuFlags & WOW64_CPUFLAGS_SOFTWARE) ctx.ContextFlags |= CONTEXT_I386_EXTENDED_REGISTERS;
            pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );

            if ((wow64info->CpuFlags & WOW64_CPUFLAGS_SOFTWARE) &&
                !RtlGetExtendedContextLength( CONTEXT_I386_FULL | CONTEXT_I386_XSTATE, &xlen ) && xlen <= sizeof(xbuf) &&
                !RtlInitializeExtendedContext( xbuf, CONTEXT_I386_FULL | CONTEXT_I386_XSTATE, &xex ))
            {
                RtlSetExtendedFeaturesMask( xex, XSTATE_MASK_AVX );
                if (pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, RtlLocateLegacyContext( xex, NULL ) ) ||
                    !(RtlGetExtendedFeaturesMask( xex ) & XSTATE_MASK_AVX))
                    xex = NULL;
            }
            else xex = NULL;

            if (xex && (ctx.Esp & ~3) > 0x10000 + sizeof(XSTATE) + sizeof(*stack))
            {
                xs_guest = ((ctx.Esp & ~3) - sizeof(XSTATE)) & ~63;
                stack = (struct apc_stack_layout32 *)guest_to_host( (xs_guest - 0x28 - offsetof(struct apc_stack_layout32, unk2)) & ~3 );
            }
            else
            stack = (struct apc_stack_layout32 *)guest_to_host( ctx.Esp & ~3 ) - 1;
            stack->func      = arg1 >> 32;
            stack->arg1      = arg1;
            stack->arg2      = arg2;
            stack->arg3      = arg3;
            stack->alertable = TRUE;
            stack->context   = ctx;
            stack->xctx.Legacy.Offset = -(LONG)sizeof(stack->context);
            stack->xctx.Legacy.Length = sizeof(stack->context);
            stack->xctx.All.Offset    = -(LONG)sizeof(stack->context);
            stack->xctx.All.Length    = sizeof(stack->context) + sizeof(stack->xctx);
            stack->xctx.XState.Offset = 25;
            stack->xctx.XState.Length = 0;
            if (xs_guest)
            {
                XSTATE *xs = (XSTATE *)guest_to_host( xs_guest );
                const XSTATE *src = (const XSTATE *)((const char *)xex + xex->XState.Offset);

                stack->context.ContextFlags |= CONTEXT_I386_XSTATE;
                stack->xctx.XState.Offset = (char *)xs - (char *)&stack->xctx;
                stack->xctx.XState.Length = sizeof(XSTATE);
                stack->xctx.All.Length    = (char *)(xs + 1) - (char *)&stack->context;
                memset( xs, 0, sizeof(*xs) );
                xs->Mask = XSTATE_MASK_AVX;
                xs->YmmContext = src->YmmContext;
            }

            ctx.Esp = PtrToUlong( stack );
            ctx.Eip = pLdrSystemDllInitBlock->pKiUserApcDispatcher;
            ctx.SegCs = cs32_sel;
            ctx.SegDs = ctx.SegEs = ctx.SegSs = ss32_sel;
            frame.wow_context = &stack->context;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
            cpu_simulate();
        }
        break;

    case IMAGE_FILE_MACHINE_ARMNT:
        {
            struct apc_stack_layout
            {
                ULONG       func;
                ULONG       align[3];
                ARM_CONTEXT context;
            } *stack;
            ARM_CONTEXT ctx = { CONTEXT_ARM_FULL };

            pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
            stack = (struct apc_stack_layout *)guest_to_host( ctx.Sp & ~15 ) - 1;
            stack->func = arg1 >> 32;
            stack->context = ctx;
            ctx.Sp = PtrToUlong( stack );
            ctx.Pc = pLdrSystemDllInitBlock->pKiUserApcDispatcher;
            ctx.R0 = PtrToUlong( &stack->context );
            ctx.R1 = arg1;
            ctx.R2 = arg2;
            ctx.R3 = arg3;
            frame.wow_context = &stack->context;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
            cpu_simulate();
        }
        break;
    }
}


/**********************************************************************
 *           Wow64KiUserCallbackDispatcher  (wow64.@)
 */
NTSTATUS WINAPI Wow64KiUserCallbackDispatcher( ULONG id, void *args, ULONG len,
                                               void **ret_ptr, ULONG *ret_len )
{
    WOW64_CPURESERVED *cpu = NtCurrentTeb()->TlsSlots[WOW64_TLS_CPURESERVED];
    TEB32 *teb32 = NtCurrentTeb32();
    ULONG teb_frame = teb32->Tib.ExceptionList;
    struct user_callback_frame frame;
    USHORT flags = cpu->Flags;

    frame.prev_frame = NtCurrentTeb()->TlsSlots[WOW64_TLS_USERCALLBACKDATA];
    frame.temp_list  = NtCurrentTeb()->TlsSlots[WOW64_TLS_TEMPLIST];
    frame.ret_ptr    = ret_ptr;
    frame.ret_len    = ret_len;

    NtCurrentTeb()->TlsSlots[WOW64_TLS_USERCALLBACKDATA] = &frame;
    NtCurrentTeb()->TlsSlots[WOW64_TLS_TEMPLIST] = NULL;

    /* cf. 32-bit KeUserModeCallback */
    switch (current_machine)
    {
    case IMAGE_FILE_MACHINE_I386:
        {
            /* stack layout when calling 32-bit KiUserCallbackDispatcher */
            struct callback_stack_layout32
            {
                ULONG             eip;           /* 000 */
                ULONG             id;            /* 004 */
                ULONG             args;          /* 008 */
                ULONG             len;           /* 00c */
                ULONG             unk[2];        /* 010 */
                ULONG             esp;           /* 018 */
                BYTE              args_data[0];  /* 01c */
            } *stack;
            I386_CONTEXT orig_ctx, ctx = { CONTEXT_I386_FULL };

            C_ASSERT( sizeof(struct callback_stack_layout32) == 0x1c );

            pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
            orig_ctx = ctx;

            stack = guest_to_host( (ctx.Esp - offsetof(struct callback_stack_layout32,args_data[len])) & ~15 );
            stack->eip  = ctx.Eip;
            stack->id   = id;
            stack->args = PtrToUlong( stack->args_data );
            stack->len  = len;
            stack->esp  = ctx.Esp;
            memcpy( stack->args_data, args, len );

            ctx.Esp = PtrToUlong( stack );
            ctx.Eip = pLdrSystemDllInitBlock->pKiUserCallbackDispatcher;
            ctx.SegCs = cs32_sel;
            ctx.SegDs = ctx.SegEs = ctx.SegSs = ss32_sel;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );

            if (!setjmp( frame.jmpbuf ))
                cpu_simulate();
            else
                pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &orig_ctx );
        }
        break;

    case IMAGE_FILE_MACHINE_ARMNT:
        {
            ARM_CONTEXT orig_ctx, ctx = { CONTEXT_ARM_FULL };
            void *args_data;

            pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
            orig_ctx = ctx;

            args_data = guest_to_host( (ctx.Sp - len) & ~15 );
            memcpy( args_data, args, len );

            ctx.R0 = id;
            ctx.R1 = PtrToUlong( args_data );
            ctx.R2 = len;
            ctx.Sp = PtrToUlong( args_data );
            ctx.Pc = pLdrSystemDllInitBlock->pKiUserCallbackDispatcher;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );

            if (!setjmp( frame.jmpbuf ))
                cpu_simulate();
            else
                pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &orig_ctx );
        }
        break;
    }

    teb32->Tib.ExceptionList = teb_frame;
    NtCurrentTeb()->TlsSlots[WOW64_TLS_USERCALLBACKDATA] = frame.prev_frame;
    NtCurrentTeb()->TlsSlots[WOW64_TLS_TEMPLIST] = frame.temp_list;
    cpu->Flags = flags;
    return frame.status;
}


/**********************************************************************
 *           Wow64LdrpInitialize  (wow64.@)
 */
void WINAPI Wow64LdrpInitialize( CONTEXT *context )
{
    static RTL_RUN_ONCE init_done;

    RtlRunOnceExecuteOnce( &init_done, process_init, NULL, NULL );
    thread_init();
    cpu_simulate();
}


/**********************************************************************
 *           Wow64PrepareForException  (wow64.@)
 */
#ifdef __x86_64__
__ASM_GLOBAL_FUNC( Wow64PrepareForException,
                   "sub $0x38,%rsp\n\t"
                   "mov %rcx,%r10\n\t"           /* rec */
                   "movw %cs,%ax\n\t"
                   "cmpw %ax,0x38(%rdx)\n\t"     /* context->SegCs */
                   "je 1f\n\t"                   /* already in 64-bit mode? */
                   /* copy arguments to 64-bit stack */
                   "mov %rsp,%rsi\n\t"
                   "movl $0x5c0,%ecx\n"          /* cf. KiUserExceptionDispatcher */
                   "movl 0x4d4(%rdx),%edi\n\t"   /* context_ex->All.Length */
                   "cmp %edi,%ecx\n\t"
                   "cmovl %edi,%ecx\n\t"         /* max( 0x5c0, context_ex->All.Length ) */
                   "add %rdx,%rcx\n\t"
                   "sub %rsi,%rcx\n\t"           /* stack size */
                   "sub %rcx,%r14\n\t"           /* reserve same size on 64-bit stack */
                   "and $~0x0f,%r14\n\t"
                   "mov %r14,%rdi\n\t"
                   "shr $3,%rcx\n\t"
                   "rep; movsq\n\t"
                   /* update arguments to point to the new stack */
                   "mov %r14,%rax\n\t"
                   "sub %rsp,%rax\n\t"
                   "add %rax,%r10\n\t"           /* rec */
                   "add %rax,%rdx\n\t"           /* context */
                   /* switch to 64-bit stack */
                   "mov %r14,%rsp\n"
                   /* build EXCEPTION_POINTERS structure and call BTCpuResetToConsistentState */
                   "1:\tlea 0x20(%rsp),%rcx\n\t" /* pointers */
                   "mov %r10,(%rcx)\n\t"         /* rec */
                   "mov %rdx,8(%rcx)\n\t"        /* context */
                   "mov " __ASM_NAME("pBTCpuResetToConsistentState") "(%rip),%rax\n\t"
                   "call *%rax\n\t"
                   "add $0x38,%rsp\n\t"
                   "ret" )
#else
void WINAPI Wow64PrepareForException( EXCEPTION_RECORD *rec, CONTEXT *context )
{
    EXCEPTION_POINTERS ptrs = { rec, context };

    pBTCpuResetToConsistentState( &ptrs );
}
#endif


/**********************************************************************
 *           Wow64PassExceptionToGuest  (wow64.@)
 */
void WINAPI Wow64PassExceptionToGuest( EXCEPTION_POINTERS *ptrs )
{
    EXCEPTION_RECORD32 rec32;

    if (pIGXExceptionCopyV2)
        traced_exception_record_64to32( &rec32, ptrs->ExceptionRecord, IGX_EXCEPTION_COPY_PASS_TO_GUEST );
    else exception_record_64to32( &rec32, ptrs->ExceptionRecord );
    call_user_exception_dispatcher( &rec32, NULL, ptrs->ContextRecord );
}


/**********************************************************************
 *           Wow64ProcessPendingCrossProcessItems  (wow64.@)
 */
void WINAPI Wow64ProcessPendingCrossProcessItems(void)
{
    CROSS_PROCESS_WORK_LIST *list = (void *)wow64info->CrossProcessWorkList;
    CROSS_PROCESS_WORK_ENTRY *entry;
    BOOLEAN flush = FALSE;
    UINT next;

    if (!list) return;
    entry = RtlWow64PopAllCrossProcessWorkFromWorkList( &list->work_list, &flush );

    if (flush)
    {
        if (pBTCpuFlushInstructionCacheHeavy) pBTCpuFlushInstructionCacheHeavy( NULL, 0 );
        while (entry)
        {
            next = entry->next;
            RtlWow64PushCrossProcessWorkOntoFreeList( &list->free_list, entry );
            entry = next ? CROSS_PROCESS_LIST_ENTRY( &list->work_list, next ) : NULL;
        }
        return;
    }

    while (entry)
    {
        switch (entry->id)
        {
        case CrossProcessPreVirtualAlloc:
        case CrossProcessPostVirtualAlloc:
            if (!pBTCpuNotifyMemoryAlloc) break;
            pBTCpuNotifyMemoryAlloc( (void *)entry->addr, entry->size, entry->args[0], entry->args[1],
                                     entry->id == CrossProcessPostVirtualAlloc, entry->args[2] );
            break;
        case CrossProcessPreVirtualFree:
        case CrossProcessPostVirtualFree:
            if (!pBTCpuNotifyMemoryFree) break;
            pBTCpuNotifyMemoryFree( (void *)entry->addr, entry->size, entry->args[0],
                                     entry->id == CrossProcessPostVirtualFree, entry->args[1] );
            break;
        case CrossProcessPreVirtualProtect:
        case CrossProcessPostVirtualProtect:
            if (!pBTCpuNotifyMemoryProtect) break;
            pBTCpuNotifyMemoryProtect( (void *)entry->addr, entry->size, entry->args[0],
                                       entry->id == CrossProcessPostVirtualProtect, entry->args[1] );
            break;
        case CrossProcessFlushCache:
            if (!pBTCpuFlushInstructionCache2) break;
            pBTCpuFlushInstructionCache2( (void *)entry->addr, entry->size );
            break;
        case CrossProcessFlushCacheHeavy:
            if (!pBTCpuFlushInstructionCacheHeavy) break;
            pBTCpuFlushInstructionCacheHeavy( (void *)entry->addr, entry->size );
            break;
        case CrossProcessMemoryWrite:
            if (!pBTCpuNotifyMemoryDirty) break;
            pBTCpuNotifyMemoryDirty( (void *)entry->addr, entry->size );
            break;
        }
        next = entry->next;
        RtlWow64PushCrossProcessWorkOntoFreeList( &list->free_list, entry );
        entry = next ? CROSS_PROCESS_LIST_ENTRY( &list->work_list, next ) : NULL;
    }
}


/**********************************************************************
 *           Wow64RaiseException  (wow64.@)
 */
NTSTATUS WINAPI Wow64RaiseException( int code, EXCEPTION_RECORD *rec )
{
    EXCEPTION_RECORD32 rec32;
    BOOL first_chance = TRUE;
    union
    {
        I386_CONTEXT i386;
        ARM_CONTEXT arm;
    } ctx32 = { 0 };

    switch (current_machine)
    {
    case IMAGE_FILE_MACHINE_I386:
    {
        EXCEPTION_RECORD int_rec = { 0 };

        ctx32.i386.ContextFlags = CONTEXT_I386_ALL;
        pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx32.i386 );
        if (code == -1) break;
        int_rec.ExceptionAddress = (void *)(ULONG_PTR)ctx32.i386.Eip;
        switch (code)
        {
        case 0x00:  /* division by zero */
            int_rec.ExceptionCode = EXCEPTION_INT_DIVIDE_BY_ZERO;
            break;
        case 0x01:  /* single-step */
            ctx32.i386.EFlags &= ~0x100;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx32.i386 );
            int_rec.ExceptionCode = EXCEPTION_SINGLE_STEP;
            break;
        case 0x03:  /* breakpoint */
            int_rec.ExceptionCode = EXCEPTION_BREAKPOINT;
            int_rec.ExceptionAddress = (void *)(ULONG_PTR)(ctx32.i386.Eip - 1);
            int_rec.NumberParameters = 1;
            break;
        case 0x04:  /* overflow */
            int_rec.ExceptionCode = EXCEPTION_INT_OVERFLOW;
            break;
        case 0x05:  /* array bounds */
            int_rec.ExceptionCode = EXCEPTION_ARRAY_BOUNDS_EXCEEDED;
            break;
        case 0x06:  /* invalid opcode */
            int_rec.ExceptionCode = EXCEPTION_ILLEGAL_INSTRUCTION;
            break;
        case 0x09:   /* coprocessor segment overrun */
            int_rec.ExceptionCode = EXCEPTION_FLT_INVALID_OPERATION;
            break;
        case 0x0c:  /* stack fault */
            int_rec.ExceptionCode = EXCEPTION_STACK_OVERFLOW;
            break;
        case 0x0d:  /* general protection fault */
            int_rec.ExceptionCode = EXCEPTION_PRIV_INSTRUCTION;
            break;
        case 0x29:  /* __fastfail */
            int_rec.ExceptionCode = STATUS_STACK_BUFFER_OVERRUN;
            int_rec.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
            int_rec.NumberParameters = 1;
            int_rec.ExceptionInformation[0] = ctx32.i386.Ecx;
            first_chance = FALSE;
            break;
        case 0x2d:  /* debug service */
            ctx32.i386.Eip += 3;
            pBTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx32.i386 );
            int_rec.ExceptionCode    = EXCEPTION_BREAKPOINT;
            int_rec.ExceptionAddress = (void *)(ULONG_PTR)ctx32.i386.Eip;
            int_rec.NumberParameters = 1;
            int_rec.ExceptionInformation[0] = ctx32.i386.Eax;
            break;
        default:
            int_rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
            int_rec.ExceptionAddress = (void *)(ULONG_PTR)ctx32.i386.Eip;
            int_rec.NumberParameters = 2;
            int_rec.ExceptionInformation[1] = 0xffffffff;
            break;
        }
        *rec = int_rec;
        break;
    }

    case IMAGE_FILE_MACHINE_ARMNT:
        ctx32.arm.ContextFlags = CONTEXT_ARM_ALL;
        pBTCpuGetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx32.arm );
        break;
    }

    if (pIGXExceptionCopyV2)
        traced_exception_record_64to32( &rec32, rec, IGX_EXCEPTION_COPY_RAISE );
    else exception_record_64to32( &rec32, rec );
    raise_exception( &rec32, &ctx32, first_chance, rec );

    return STATUS_SUCCESS;
}
