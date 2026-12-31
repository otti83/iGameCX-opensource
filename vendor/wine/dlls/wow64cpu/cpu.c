/*
 * WoW64 CPU support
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

#include "ntstatus.h"
#include "windef.h"
#include "winnt.h"
#include "winternl.h"
#include "rtlsupportapi.h"
#include "wine/asm.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(wow);

#if defined(__x86_64__)

#pragma pack(push,1)
struct thunk_32to64
{
    BYTE  ljmp;   /* jump far, absolute indirect */
    BYTE  modrm;  /* address=disp32, opcode=5 */
    DWORD op;
    DWORD addr;
    WORD  cs;
};
struct thunk_opcodes
{
    struct thunk_32to64 syscall_thunk;
    struct thunk_32to64 unix_thunk;
};
#pragma pack(pop)

static BYTE DECLSPEC_ALIGN(4096) code_buffer[0x1000];

UINT cs32_sel = 0;
UINT ss32_sel = 0;

static USHORT cs64_sel;
static USHORT ds64_sel;
static USHORT fs32_sel;

void **__wine_unix_call_dispatcher = NULL;

BOOL WINAPI DllMain( HINSTANCE inst, DWORD reason, void *reserved )
{
    if (reason == DLL_PROCESS_ATTACH) LdrDisableThreadCalloutsForDll( inst );
    return TRUE;
}

/***********************************************************************
 *           fpux_to_fpu
 *
 * Build a standard i386 FPU context from an extended one.
 */
static void fpux_to_fpu( I386_FLOATING_SAVE_AREA *fpu, const XMM_SAVE_AREA32 *fpux )
{
    unsigned int i, tag, stack_top;

    fpu->ControlWord   = fpux->ControlWord;
    fpu->StatusWord    = fpux->StatusWord;
    fpu->ErrorOffset   = fpux->ErrorOffset;
    fpu->ErrorSelector = fpux->ErrorSelector | (fpux->ErrorOpcode << 16);
    fpu->DataOffset    = fpux->DataOffset;
    fpu->DataSelector  = fpux->DataSelector;
    fpu->Cr0NpxState   = fpux->StatusWord | 0xffff0000;

    stack_top = (fpux->StatusWord >> 11) & 7;
    fpu->TagWord = 0xffff0000;
    for (i = 0; i < 8; i++)
    {
        memcpy( &fpu->RegisterArea[10 * i], &fpux->FloatRegisters[i], 10 );
        if (!(fpux->TagWord & (1 << i))) tag = 3;  /* empty */
        else
        {
            const M128A *reg = &fpux->FloatRegisters[(i - stack_top) & 7];
            if ((reg->High & 0x7fff) == 0x7fff)  /* exponent all ones */
            {
                tag = 2;  /* special */
            }
            else if (!(reg->High & 0x7fff))  /* exponent all zeroes */
            {
                if (reg->Low) tag = 2;  /* special */
                else tag = 1;  /* zero */
            }
            else
            {
                if (reg->Low >> 63) tag = 0;  /* valid */
                else tag = 2;  /* special */
            }
        }
        fpu->TagWord |= tag << (2 * i);
    }
}

/**********************************************************************
 *           copy_context_64to32
 *
 * Copy a 64-bit context corresponding to an exception happening in 32-bit mode
 * into the corresponding 32-bit context.
 */
static void copy_context_64to32( I386_CONTEXT *ctx32, DWORD flags, AMD64_CONTEXT *ctx64 )
{
    ctx32->ContextFlags = flags;
    flags &= ~CONTEXT_i386;
    if (flags & CONTEXT_I386_INTEGER)
    {
        ctx32->Eax = ctx64->Rax;
        ctx32->Ebx = ctx64->Rbx;
        ctx32->Ecx = ctx64->Rcx;
        ctx32->Edx = ctx64->Rdx;
        ctx32->Esi = ctx64->Rsi;
        ctx32->Edi = ctx64->Rdi;
    }
    if (flags & CONTEXT_I386_CONTROL)
    {
        ctx32->Esp    = ctx64->Rsp;
        ctx32->Ebp    = ctx64->Rbp;
        ctx32->Eip    = ctx64->Rip;
        ctx32->EFlags = ctx64->EFlags;
        ctx32->SegCs  = ctx64->SegCs;
        ctx32->SegSs  = ctx64->SegSs;
    }
    if (flags & CONTEXT_I386_SEGMENTS)
    {
        ctx32->SegDs = ctx64->SegDs;
        ctx32->SegEs = ctx64->SegEs;
        ctx32->SegFs = fs32_sel;
        ctx32->SegGs = ds64_sel;
    }
    if (flags & CONTEXT_I386_DEBUG_REGISTERS)
    {
        ctx32->Dr0 = ctx64->Dr0;
        ctx32->Dr1 = ctx64->Dr1;
        ctx32->Dr2 = ctx64->Dr2;
        ctx32->Dr3 = ctx64->Dr3;
        ctx32->Dr6 = ctx64->Dr6;
        ctx32->Dr7 = ctx64->Dr7;
    }
    if (flags & CONTEXT_I386_FLOATING_POINT)
    {
        fpux_to_fpu( &ctx32->FloatSave, &ctx64->FltSave );
    }
    if (flags & CONTEXT_I386_EXTENDED_REGISTERS)
    {
        *(XSAVE_FORMAT *)ctx32->ExtendedRegisters = ctx64->FltSave;
    }
    /* FIXME: xstate */
}


/**********************************************************************
 *           syscall_32to64
 *
 * Execute a 64-bit syscall from 32-bit code, then return to 32-bit.
 */
extern void WINAPI syscall_32to64(void);
__ASM_GLOBAL_FUNC( syscall_32to64,
                   /* cf. BTCpuSimulate prolog */
                   ".seh_pushreg %rbp\n\t"
                   ".seh_pushreg %rbx\n\t"
                   ".seh_pushreg %rsi\n\t"
                   ".seh_pushreg %rdi\n\t"
                   ".seh_stackalloc 0x28\n\t"
                   ".seh_endprologue\n\t"
                   "xchgq %r14,%rsp\n\t"
                   "movl %edi,0x9c(%r13)\n\t"   /* context->Edi */
                   "movl %esi,0xa0(%r13)\n\t"   /* context->Esi */
                   "movl %ebx,0xa4(%r13)\n\t"   /* context->Ebx */
                   "movl %ebp,0xb4(%r13)\n\t"   /* context->Ebp */
                   "movl (%r14),%edx\n\t"
                   "movl %edx,0xb8(%r13)\n\t"   /* context->Eip */
                   "movl cs32_sel(%rip),%edx\n\t"
                   "movl %edx,0xbc(%r13)\n\t"   /* context->SegCs */
                   "pushfq\n\t"
                   "popq %rdx\n\t"
                   "movl %edx,0xc0(%r13)\n\t"   /* context->EFlags */
                   "leaq 4(%r14),%rdx\n\t"
                   "movl %edx,0xc4(%r13)\n\t"   /* context->Esp */
                   "movq %rax,%rcx\n\t"         /* syscall number */
                   "leaq 8(%r14),%rdx\n\t"      /* parameters */
                   "call " __ASM_NAME("Wow64SystemServiceEx") "\n\t"
                   "movl %eax,0xb0(%r13)\n\t"   /* context->Eax */

                   "syscall_32to64_return:\n\t"
                   "movl 0x9c(%r13),%edi\n\t"   /* context->Edi */
                   "movl 0xa0(%r13),%esi\n\t"   /* context->Esi */
                   "movl 0xa4(%r13),%ebx\n\t"   /* context->Ebx */
                   "movl 0xb4(%r13),%ebp\n\t"   /* context->Ebp */
                   "btrl $0,-4(%r13)\n\t"       /* cpu->Flags & WOW64_CPURESERVED_FLAG_RESET_STATE */
                   "jc .Lsyscall_32to64_return\n\t"
                   "movl 0xb8(%r13),%edx\n\t"   /* context->Eip */
                   "movl %edx,(%rsp)\n\t"
                   "movl 0xbc(%r13),%edx\n\t"   /* context->SegCs */
                   "movl %edx,4(%rsp)\n\t"
                   "movl 0xc4(%r13),%r14d\n\t"  /* context->Esp */
                   "xchgq %r14,%rsp\n\t"
                   "ljmp *(%r14)\n"
                   ".Lsyscall_32to64_return:\n\t"
                   "movq %rsp,%r14\n\t"
                   "movl 0xa8(%r13),%edx\n\t"   /* context->Edx */
                   "movl 0xac(%r13),%ecx\n\t"   /* context->Ecx */
                   "movl 0xc8(%r13),%eax\n\t"   /* context->SegSs */
                   "movq %rax,0x20(%rsp)\n\t"
                   "movl 0xc4(%r13),%eax\n\t"   /* context->Esp */
                   "movq %rax,0x18(%rsp)\n\t"
                   "movl 0xc0(%r13),%eax\n\t"   /* context->EFlags */
                   "movq %rax,0x10(%rsp)\n\t"
                   "movl 0xbc(%r13),%eax\n\t"   /* context->SegCs */
                   "movq %rax,0x8(%rsp)\n\t"
                   "movl 0xb8(%r13),%eax\n\t"   /* context->Eip */
                   "movq %rax,(%rsp)\n\t"
                   "movl 0xb0(%r13),%eax\n\t"   /* context->Eax */
                   "mov 0x90(%r13),%fs\n\t"     /* context->SegFs */
                   "mov 0x94(%r13),%es\n\t"     /* context->SegEs */
                   "mov 0x98(%r13),%ds\n\t"     /* context->SegDs */
                   "iretq" )


/**********************************************************************
 *           unix_call_32to64
 *
 * Execute a 64-bit Unix call from 32-bit code, then return to 32-bit.
 */
extern void WINAPI unix_call_32to64(void);
__ASM_GLOBAL_FUNC( unix_call_32to64,
                   /* cf. BTCpuSimulate prolog */
                   ".seh_pushreg %rbp\n\t"
                   ".seh_pushreg %rbx\n\t"
                   ".seh_pushreg %rsi\n\t"
                   ".seh_pushreg %rdi\n\t"
                   ".seh_stackalloc 0x28\n\t"
                   ".seh_endprologue\n\t"
                   "xchgq %r14,%rsp\n\t"
                   "movl %edi,0x9c(%r13)\n\t"   /* context->Edi */
                   "movl %esi,0xa0(%r13)\n\t"   /* context->Esi */
                   "movl %ebx,0xa4(%r13)\n\t"   /* context->Ebx */
                   "movl %ebp,0xb4(%r13)\n\t"   /* context->Ebp */
                   "movl (%r14),%edx\n\t"
                   "movl %edx,0xb8(%r13)\n\t"   /* context->Eip */
                   "movl cs32_sel(%rip),%edx\n\t"
                   "movl %edx,0xbc(%r13)\n\t"   /* context->SegCs */
                   "leaq 20(%r14),%rdx\n\t"
                   "movl %edx,0xc4(%r13)\n\t"   /* context->Esp */
                   "movq 4(%r14),%rcx\n\t"      /* handle */
                   "movl 12(%r14),%edx\n\t"     /* code */
                   "movl 16(%r14),%r8d\n\t"     /* args */
                   "callq *__wine_unix_call_dispatcher(%rip)\n\t"
                   "movl %eax,0xb0(%r13)\n\t"   /* context->Eax */
                   "btrl $0,-4(%r13)\n\t"       /* cpu->Flags & WOW64_CPURESERVED_FLAG_RESET_STATE */
                   "jc .Lsyscall_32to64_return\n\t"
                   "movl 0xb8(%r13),%edx\n\t"   /* context->Eip */
                   "movl %edx,(%rsp)\n\t"
                   "movl 0xbc(%r13),%edx\n\t"   /* context->SegCs */
                   "movl %edx,4(%rsp)\n\t"
                   "movl 0xc4(%r13),%r14d\n\t"  /* context->Esp */
                   "xchgq %r14,%rsp\n\t"
                   "ljmp *(%r14)" )


/**********************************************************************
 *           BTCpuSimulate  (wow64cpu.@)
 */
__ASM_GLOBAL_FUNC( BTCpuSimulate,
                   "pushq %rbp\n\t"
                   ".seh_pushreg %rbp\n\t"
                   "pushq %rbx\n\t"
                   ".seh_pushreg %rbx\n\t"
                   "pushq %rsi\n\t"
                   ".seh_pushreg %rsi\n\t"
                   "pushq %rdi\n\t"
                   ".seh_pushreg %rdi\n\t"
                   "subq $0x28,%rsp\n"
                   ".seh_stackalloc 0x28\n\t"
                   ".seh_endprologue\n\t"
                   "movq %gs:0x30,%r12\n\t"
                   "movq 0x1488(%r12),%rcx\n\t" /* NtCurrentTeb()->TlsSlots[WOW64_TLS_CPURESERVED] */
                   "leaq 4(%rcx),%r13\n\t"      /* cpu->Context */
                   "movl cs32_sel(%rip),%eax\n\t"
                   "movl %eax,0xbc(%r13)\n\t"   /* context->SegCs */
                   "movl ss32_sel(%rip),%eax\n\t"
                   "movl %eax,0xc8(%r13)\n\t"   /* context->SegSs */
                   "jmp syscall_32to64_return\n" )


/**********************************************************************
 *           BTCpuProcessInit  (wow64cpu.@)
 */
NTSTATUS WINAPI BTCpuProcessInit(void)
{
    struct thunk_opcodes *thunk = (struct thunk_opcodes *)code_buffer;
    SIZE_T size = sizeof(*thunk);
    ULONG old_prot;
    CONTEXT context;
    I386_CONTEXT context_i386;
    HMODULE module;
    UNICODE_STRING str = RTL_CONSTANT_STRING( L"ntdll.dll" );
    void **p__wine_unix_call_dispatcher;
    WOW64INFO *wow64info = NtCurrentTeb()->TlsSlots[WOW64_TLS_WOW64INFO];

    if ((ULONG_PTR)syscall_32to64 >> 32)
    {
        ERR( "wow64cpu loaded above 4G, disabling\n" );
        return STATUS_INVALID_ADDRESS;
    }

    wow64info->CpuFlags |= WOW64_CPUFLAGS_MSFT64;

    LdrGetDllHandle( NULL, 0, &str, &module );
    p__wine_unix_call_dispatcher = RtlFindExportedRoutineByName( module, "__wine_unix_call_dispatcher" );
    __wine_unix_call_dispatcher = *p__wine_unix_call_dispatcher;

    RtlCaptureContext( &context );
    cs64_sel = context.SegCs;
    ds64_sel = context.SegDs;
    fs32_sel = context.SegFs;

    context_i386.ContextFlags = CONTEXT_I386_CONTROL;
    RtlWow64GetThreadContext( GetCurrentThread(), &context_i386 );
    cs32_sel = context_i386.SegCs;
    ss32_sel = context_i386.SegSs;

    thunk->syscall_thunk.ljmp  = 0xff;
    thunk->syscall_thunk.modrm = 0x2d;
    thunk->syscall_thunk.op    = PtrToUlong( &thunk->syscall_thunk.addr );
    thunk->syscall_thunk.addr  = PtrToUlong( syscall_32to64 );
    thunk->syscall_thunk.cs    = cs64_sel;

    thunk->unix_thunk.ljmp  = 0xff;
    thunk->unix_thunk.modrm = 0x2d;
    thunk->unix_thunk.op    = PtrToUlong( &thunk->unix_thunk.addr );
    thunk->unix_thunk.addr  = PtrToUlong( unix_call_32to64 );
    thunk->unix_thunk.cs    = cs64_sel;

    NtProtectVirtualMemory( GetCurrentProcess(), (void **)&thunk, &size, PAGE_EXECUTE_READ, &old_prot );
    return STATUS_SUCCESS;
}


/**********************************************************************
 *           BTCpuGetBopCode  (wow64cpu.@)
 */
void * WINAPI BTCpuGetBopCode(void)
{
    struct thunk_opcodes *thunk = (struct thunk_opcodes *)code_buffer;

    return &thunk->syscall_thunk;
}


/**********************************************************************
 *           __wine_get_unix_opcode  (wow64cpu.@)
 */
void * WINAPI __wine_get_unix_opcode(void)
{
    struct thunk_opcodes *thunk = (struct thunk_opcodes *)code_buffer;

    return &thunk->unix_thunk;
}


/**********************************************************************
 *           BTCpuIsProcessorFeaturePresent  (wow64cpu.@)
 */
BOOLEAN WINAPI BTCpuIsProcessorFeaturePresent( UINT feature )
{
    /* assume CPU features are the same for 32- and 64-bit */
    return RtlIsProcessorFeaturePresent( feature );
}


/**********************************************************************
 *           BTCpuGetContext  (wow64cpu.@)
 */
NTSTATUS WINAPI BTCpuGetContext( HANDLE thread, HANDLE process, void *unknown, I386_CONTEXT *ctx )
{
    return RtlWow64GetThreadContext( thread, ctx );
}


/**********************************************************************
 *           BTCpuSetContext  (wow64cpu.@)
 */
NTSTATUS WINAPI BTCpuSetContext( HANDLE thread, HANDLE process, void *unknown, I386_CONTEXT *ctx )
{
    return RtlWow64SetThreadContext( thread, ctx );
}


/**********************************************************************
 *           BTCpuResetToConsistentState  (wow64cpu.@)
 */
NTSTATUS WINAPI BTCpuResetToConsistentState( EXCEPTION_POINTERS *ptrs )
{
    CONTEXT *context = ptrs->ContextRecord;
    I386_CONTEXT wow_context;
    struct machine_frame
    {
        ULONG64 rip;
        ULONG64 cs;
        ULONG64 eflags;
        ULONG64 rsp;
        ULONG64 ss;
    } *machine_frame;

    if (context->SegCs == cs64_sel) return STATUS_SUCCESS;  /* exception in 64-bit code, nothing to do */

    copy_context_64to32( &wow_context, CONTEXT_I386_ALL, context );
    wow_context.EFlags &= ~(0x100|0x40000);
    BTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &wow_context );

    /* fixup context to pretend that we jumped to 64-bit mode */
    context->Rip = (ULONG64)syscall_32to64;
    context->SegCs = cs64_sel;
    context->Rsp = context->R14;
    context->SegSs = ds64_sel;
    /* fixup machine frame */
    machine_frame = (struct machine_frame *)(((ULONG_PTR)(ptrs->ExceptionRecord + 1) + 15) & ~15);
    machine_frame->rip = context->Rip;
    machine_frame->rsp = context->Rsp;
    return STATUS_SUCCESS;
}


/**********************************************************************
 *           BTCpuTurboThunkControl  (wow64cpu.@)
 */
NTSTATUS WINAPI BTCpuTurboThunkControl( ULONG enable )
{
    if (enable) return STATUS_NOT_SUPPORTED;
    /* we don't have turbo thunks yet */
    return STATUS_SUCCESS;
}

#elif defined(__aarch64__) || defined(__arm64__)

#include "wine/unixlib.h"
#include "unixlib.h"

#define WOW64CPU_CALL(func,args) WINE_UNIX_CALL( unix_##func, (args) )

NTSTATUS WINAPI IGXExceptionCopyV2( ULONG phase, struct igx_exception_copy_token *token )
{
    static const char marker[] = IGX_EXCEPTION_COPY_MARKER;
    struct igx_exception_copy_call call = {phase, IGX_EXCEPTION_COPY_VERSION,
                                          sizeof(call), 0, (ULONG_PTR)token};
    if (phase > 1 || !token) return STATUS_INVALID_PARAMETER;
    if (!phase && (token->version != IGX_EXCEPTION_COPY_VERSION || token->size != sizeof(*token)))
    {
        ERR( "%s: invalid token ABI\n", marker );
        return STATUS_INVALID_PARAMETER;
    }
    return WOW64CPU_CALL( exception_copy_v2, &call );
}

static BYTE *bop_page;

#define BOP_SYSCALL_OFF   0
#define BOP_UNIXCALL_OFF  16

static WOW64INFO *wow64info;
static ULONG64 igx_guest_base;
static BOOL igx_trace_syscalls;

BOOL WINAPI DllMain( HINSTANCE inst, DWORD reason, void *reserved )
{
    if (reason == DLL_PROCESS_ATTACH) LdrDisableThreadCalloutsForDll( inst );
    return TRUE;
}

/**********************************************************************
 *           BTCpuProcessInit  (wow64cpu.@)
 */
NTSTATUS WINAPI BTCpuProcessInit(void)
{
    struct igx_wow64_process_init params;
    SIZE_T size = 0x1000;
    void *addr = NULL;
    NTSTATUS status;

    if ((status = __wine_init_unix_call()))
    {
        ERR( "iGameCX: wow64cpu.so not available: %#x\n", (int)status );
        return status;
    }

    if ((status = NtAllocateVirtualMemory( GetCurrentProcess(), &addr, 0x7fffffff, &size,
                                           MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE )))
    {
        ERR( "iGameCX: could not allocate the BOP page in guest space: %#x\n", (int)status );
        return status;
    }
    bop_page = addr;

    memset( bop_page, 0xf4, 0x1000 );

    wow64info = NtCurrentTeb()->TlsSlots[WOW64_TLS_WOW64INFO];
    if (wow64info) wow64info->CpuFlags |= WOW64_CPUFLAGS_SOFTWARE;

    params.bop_syscall  = PtrToUlong( bop_page + BOP_SYSCALL_OFF );
    params.bop_unixcall = PtrToUlong( bop_page + BOP_UNIXCALL_OFF );
    params.guest_base   = 0;
    if ((status = WOW64CPU_CALL( process_init, &params )))
    {
        ERR( "iGameCX: wow64cpu unix process_init failed: %#x\n", (int)status );
        return status;
    }
    igx_guest_base = params.guest_base;
    {
        static const UNICODE_STRING n = RTL_CONSTANT_STRING( L"IGAMECX_WOW64_SYSCALL_TRACE" );
        UNICODE_STRING v;
        WCHAR buf[8];
        v.Buffer = buf; v.MaximumLength = sizeof(buf); v.Length = 0;
        igx_trace_syscalls = !RtlQueryEnvironmentVariable_U( NULL, (UNICODE_STRING *)&n, &v );
    }
    TRACE( "iGameCX: i386 backend ready (BOP page guest %#lx, host %p, window %#llx)\n",
           (unsigned long)PtrToUlong( bop_page ), bop_page, (unsigned long long)igx_guest_base );
    return STATUS_SUCCESS;
}

/**********************************************************************
 *           BTCpuGetBopCode  (wow64cpu.@)
 */
void * WINAPI BTCpuGetBopCode(void)
{
    return bop_page + BOP_SYSCALL_OFF;
}

/**********************************************************************
 *           __wine_get_unix_opcode  (wow64cpu.@)
 */
void * WINAPI __wine_get_unix_opcode(void)
{
    return bop_page + BOP_UNIXCALL_OFF;
}

ULONG64 WINAPI BTCpuGetGuestBase(void)
{
    return igx_guest_base;
}

NTSTATUS WINAPI BTCpuSetContext( HANDLE thread, HANDLE process, void *unknown, I386_CONTEXT *ctx );

NTSTATUS WINAPI BTCpuThreadInit(void)
{
    struct igx_wow64_thread_init params;
    I386_CONTEXT ctx = { CONTEXT_I386_FULL };
    NTSTATUS status;

    if ((status = RtlWow64GetThreadContext( GetCurrentThread(), &ctx ))) return status;

    params.eip = ctx.Eip;
    params.esp = ctx.Esp;
    params.teb = PtrToUlong( (char *)NtCurrentTeb() + NtCurrentTeb()->WowTebOffset );
    TRACE( "iGameCX: teb64=%p wowoff=%d teb32_host=%p -> guest %#lx (window %#llx, %s)\n",
         NtCurrentTeb(), (int)NtCurrentTeb()->WowTebOffset,
         (char *)NtCurrentTeb() + NtCurrentTeb()->WowTebOffset, (unsigned long)params.teb,
         (unsigned long long)igx_guest_base,
         ((ULONG_PTR)((char *)NtCurrentTeb() + NtCurrentTeb()->WowTebOffset) - igx_guest_base) < 0x100000000ull
             ? "IN WINDOW" : "OUTSIDE WINDOW" );
    if ((status = WOW64CPU_CALL( thread_init, &params ))) return status;

    return BTCpuSetContext( GetCurrentThread(), GetCurrentProcess(), NULL, &ctx );
}

void WINAPI BTCpuThreadTerm( HANDLE thread, LONG exit_code )
{
    if (thread != GetCurrentThread())
    {
        THREAD_BASIC_INFORMATION info;

        if (!thread || NtQueryInformationThread( thread, ThreadBasicInformation, &info, sizeof(info), NULL ) ||
            info.ClientId.UniqueThread != NtCurrentTeb()->ClientId.UniqueThread) return;
    }
    WOW64CPU_CALL( thread_term, NULL );
}

/**********************************************************************
 *           BTCpuGetContext  (wow64cpu.@)
 */
NTSTATUS WINAPI BTCpuGetContext( HANDLE thread, HANDLE process, void *unknown, I386_CONTEXT *ctx )
{
    struct igx_wow64_context params;

    if (thread != GetCurrentThread()) return RtlWow64GetThreadContext( thread, ctx );
    {
        const BOOL xstate = (ctx->ContextFlags & CONTEXT_I386_XSTATE) == CONTEXT_I386_XSTATE;
        const ULONG flags = ctx->ContextFlags;
        NTSTATUS status;

        if (xstate) ctx->ContextFlags &= ~(CONTEXT_I386_XSTATE & ~CONTEXT_i386);
        RtlWow64GetThreadContext( thread, ctx );
        ctx->ContextFlags = flags;
        params.ctx = (ULONG64)(ULONG_PTR)ctx;
        params.xstate = xstate;
        status = WOW64CPU_CALL( get_context, &params );
        if (xstate)
        {
            CONTEXT_EX *ex = (CONTEXT_EX *)(ctx + 1);
            XSTATE *xs;

            if (status || !params.xstate || ex->XState.Offset < 0x18 || ex->XState.Offset > 0x10000 ||
                ex->XState.Length < offsetof(XSTATE, YmmContext)) return status;
            xs = (XSTATE *)((char *)ex + ex->XState.Offset);
            xs->CompactionMask = 0;
            xs->Mask &= XSTATE_MASK_AVX;
            if (ex->XState.Length < sizeof(XSTATE)) xs->Mask = 0;
            if (xs->Mask) memcpy( &xs->YmmContext, params.ymm_high, sizeof(xs->YmmContext) );
        }
        return status;
    }
}

/**********************************************************************
 *           BTCpuSetContext  (wow64cpu.@)
 */
NTSTATUS WINAPI BTCpuSetContext( HANDLE thread, HANDLE process, void *unknown, I386_CONTEXT *ctx )
{
    struct igx_wow64_context params;

    if (thread != GetCurrentThread()) return RtlWow64SetThreadContext( thread, ctx );
    params.ctx = (ULONG64)(ULONG_PTR)ctx;
    params.xstate = 0;
    if ((ctx->ContextFlags & CONTEXT_I386_XSTATE) == CONTEXT_I386_XSTATE && (RtlGetEnabledExtendedFeatures( ~(ULONG64)0 ) & XSTATE_MASK_AVX))
    {
        const CONTEXT_EX *ex = (const CONTEXT_EX *)(ctx + 1);
        const XSTATE *xs;

        if (ex->XState.Offset < 0x18 || ex->XState.Offset > 0x10000 ||
            ex->XState.Length < offsetof(XSTATE, YmmContext) || ex->XState.Length > 0x10000)
        {
            ERR( "iGameCX: 32-bit context %p refused: XState offset %ld length %lu\n", ctx, (long)ex->XState.Offset, (unsigned long)ex->XState.Length );
            return STATUS_INVALID_PARAMETER;
        }
        xs = (const XSTATE *)((const char *)ex + ex->XState.Offset);
        if (xs->CompactionMask || (xs->Mask & ~(ULONG64)7) || ((xs->Mask & XSTATE_MASK_AVX) && ex->XState.Length < sizeof(XSTATE)))
        {
            ERR( "iGameCX: 32-bit context %p refused: XState mask %s compaction %s length %lu\n", ctx, wine_dbgstr_longlong(xs->Mask),
                 wine_dbgstr_longlong(xs->CompactionMask), (unsigned long)ex->XState.Length );
            return STATUS_INVALID_PARAMETER;
        }
        if (xs->Mask & XSTATE_MASK_AVX)
        {
            memcpy( params.ymm_high, &xs->YmmContext, sizeof(xs->YmmContext) );
        }
        else memset( params.ymm_high, 0, sizeof(params.ymm_high) );
        params.xstate = 1;
    }
    return WOW64CPU_CALL( set_context, &params );
}

void WINAPI BTCpuSimulate(void)
{
    struct igx_wow64_run run;

    memset( &run, 0, sizeof(run) );
    for (;;)
    {
        NTSTATUS status = WOW64CPU_CALL( run, &run );

        if (run.direct)
        {
            if (run.direct == IGX_DIRECT_RUNNING) run.result = status;
            run.direct = 0;
            continue;
        }
        if (status)
        {
            ERR( "iGameCX: guest run failed: %#x — ending this thread. "
                 "(last event=%u eip=%#lx esp=%#lx; %s)\n",
                 (int)status, (unsigned)run.event,
                 (unsigned long)run.eip, (unsigned long)run.esp,
                 status == STATUS_INVALID_DEVICE_STATE
                     ? "no FEX thread on this host thread — it either finished or was never created"
                     : "the emulator refused the run" );
            RtlExitUserThread( status );
        }
        switch (run.event)
        {
        case IGX_EVENT_SYSCALL:
            if (igx_trace_syscalls)
            {
                static ULONG n;
                ULONG caller = 0;
                if (igx_guest_base && run.esp)
                {
                    const ULONG *stk = (const ULONG *)(ULONG_PTR)(igx_guest_base + run.esp);
                    unsigned i;
                    for (i = 0; i < 32; i++)
                        if (stk[i] >= 0x400000 && stk[i] < 0x800000) { caller = stk[i]; break; }
                }
                ERR( "iGameCX syscall #%lu nr=%#lx eip=%#lx esp=%#lx caller=%#lx\n",
                     (unsigned long)++n, (unsigned long)run.syscall_nr,
                     (unsigned long)run.eip, (unsigned long)run.esp,
                     (unsigned long)caller );
            }
            run.result = Wow64SystemServiceEx( run.syscall_nr, (UINT *)(ULONG_PTR)run.args );
            if (igx_trace_syscalls && run.result)
                ERR( "iGameCX syscall nr=%#lx -> %#lx\n",
                     (unsigned long)run.syscall_nr, (unsigned long)run.result );
            if (run.result == STATUS_ACCESS_VIOLATION)
            {
                static ULONG av_count;
                if (++av_count <= 24)
                    ERR( "iGameCX P6-155 SYSCALL-AV #%lu: nr=%#lx returned c0000005 "
                         "(guest eip=%#lx esp=%#lx) — the guest will most likely use the "
                         "buffer it never received\n",
                         (unsigned long)av_count, (unsigned long)run.syscall_nr,
                         (unsigned long)run.eip, (unsigned long)run.esp );
            }
            break;
        case IGX_EVENT_UNIXCALL:
            run.result = __wine_unix_call( run.unix_handle, run.unix_id, (void *)(ULONG_PTR)run.unix_args );
            break;
        case IGX_EVENT_FAULT:
        {
            EXCEPTION_RECORD rec;
            EXCEPTION_POINTERS ptrs;
            CONTEXT native;

            memset( &rec, 0, sizeof(rec) );
            rec.ExceptionCode = run.fault_code ? run.fault_code : STATUS_ACCESS_VIOLATION;
            rec.ExceptionFlags = 0;
            rec.ExceptionAddress = (void *)(ULONG_PTR)run.eip;
            rec.NumberParameters = run.fault_nparams;
            if (run.fault_nparams >= 1) rec.ExceptionInformation[0] = run.fault_access;
            if (run.fault_nparams >= 2) rec.ExceptionInformation[1] = run.fault_addr;

            RtlCaptureContext( &native );
            ptrs.ExceptionRecord = &rec;
            ptrs.ContextRecord = &native;
            {
                static ULONG faults;
                if (faults < 4)
                {
                    faults++;
                    ERR( "iGameCX guest fault #%lu eip=%#lx code=%#lx addr=%#lx access=%lu esp=%#lx\n",
                         (unsigned long)faults, (unsigned long)run.eip,
                         (unsigned long)rec.ExceptionCode, (unsigned long)run.fault_addr,
                         (unsigned long)run.fault_access, (unsigned long)run.esp );
                    ERR( "iGameCX guest fault #%lu regs eax=%08lx ecx=%08lx edx=%08lx ebx=%08lx "
                         "esi=%08lx edi=%08lx ebp=%08lx\n",
                         (unsigned long)faults, (unsigned long)run.fault_eax,
                         (unsigned long)run.fault_ecx, (unsigned long)run.fault_edx,
                         (unsigned long)run.fault_ebx, (unsigned long)run.fault_esi,
                         (unsigned long)run.fault_edi, (unsigned long)run.fault_ebp );
                    if (igx_guest_base && run.esp)
                    {
                        static const char hex[] = "0123456789abcdef";
                        const ULONG *stk = (const ULONG *)(ULONG_PTR)(igx_guest_base + run.esp);
                        char line[256];
                        unsigned i, n = 0, pos = 0;
                        for (i = 0; i < 256 && n < 12 && pos + 20 < sizeof(line); i++)
                        {
                            int s;
                            if (stk[i] < 0x10000 || stk[i] >= 0x80000000) continue;
                            line[pos++] = ' ';
                            line[pos++] = '+';
                            line[pos++] = hex[(i * 4 >> 4) & 0xf];
                            line[pos++] = hex[(i * 4) & 0xf];
                            line[pos++] = '=';
                            for (s = 28; s >= 0; s -= 4) line[pos++] = hex[(stk[i] >> s) & 0xf];
                            n++;
                        }
                        line[pos] = 0;
                        ERR( "iGameCX guest fault #%lu stack scan:%s\n",
                             (unsigned long)faults, n ? line : " (nothing plausible)" );
                    }
                }
            }
            if (igx_trace_syscalls)
                ERR( "iGameCX guest fault eip=%#lx code=%#lx addr=%#lx -> guest dispatcher\n",
                     (unsigned long)run.eip, (unsigned long)rec.ExceptionCode,
                     (unsigned long)run.fault_addr );
            Wow64PassExceptionToGuest( &ptrs );
            run.event = IGX_EVENT_NONE;
            break;
        }
        case IGX_EVENT_EXIT:
        default:
            ERR( "iGameCX: guest thread finished at eip=%#lx (event=%u) — ending this thread\n",
                 (unsigned long)run.eip, (unsigned)run.event );
            RtlExitUserThread( 0 );
        }
    }
}

/**********************************************************************
 *           BTCpuResetToConsistentState  (wow64cpu.@)
 */
NTSTATUS WINAPI BTCpuResetToConsistentState( EXCEPTION_POINTERS *ptrs )
{
    return STATUS_SUCCESS;
}

void WINAPI BTCpuFlushInstructionCache2( const void *addr, SIZE_T size )
{
    struct igx_wow64_invalidate params;

    params.addr = PtrToUlong( addr );
    params.size = (ULONG)size;
    WOW64CPU_CALL( invalidate, &params );
}

void WINAPI BTCpuNotifyMemoryDirty( void *addr, SIZE_T size )
{
    BTCpuFlushInstructionCache2( addr, size );
}

/**********************************************************************
 *           BTCpuTurboThunkControl  (wow64cpu.@)
 */
NTSTATUS WINAPI BTCpuTurboThunkControl( ULONG enable )
{
    if (enable) return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

/**********************************************************************
 *           BTCpuIsProcessorFeaturePresent  (wow64cpu.@)
 */
BOOLEAN WINAPI BTCpuIsProcessorFeaturePresent( UINT feature )
{
    switch (feature)
    {
    case PF_COMPARE_EXCHANGE_DOUBLE:
    case PF_MMX_INSTRUCTIONS_AVAILABLE:
    case PF_XMMI_INSTRUCTIONS_AVAILABLE:
    case PF_XMMI64_INSTRUCTIONS_AVAILABLE:
    case PF_SSE3_INSTRUCTIONS_AVAILABLE:
    case PF_SSSE3_INSTRUCTIONS_AVAILABLE:
    case PF_COMPARE_EXCHANGE128:
    case PF_NX_ENABLED:
    case PF_FASTFAIL_AVAILABLE:
    case PF_RDTSC_INSTRUCTION_AVAILABLE:
    case PF_SSE4_1_INSTRUCTIONS_AVAILABLE:
    case PF_SSE4_2_INSTRUCTIONS_AVAILABLE:
        return TRUE;
    case PF_XSAVE_ENABLED:
    case PF_AVX_INSTRUCTIONS_AVAILABLE:
    case PF_AVX2_INSTRUCTIONS_AVAILABLE:
    {
        static const WCHAR nameW[] = L"IGAMECX_FEX_AVX";
        WCHAR buf[4];
        UNICODE_STRING name, val;

        RtlInitUnicodeString( &name, nameW );
        val.Buffer = buf; val.Length = 0; val.MaximumLength = sizeof(buf);
        if (!RtlQueryEnvironmentVariable_U( NULL, &name, &val ) && val.Length >= sizeof(WCHAR) && buf[0] == '0') return FALSE;
        return TRUE;
    }
    default:
        return FALSE;
    }
}

#else
#error "wow64cpu: unsupported host architecture"
#endif
