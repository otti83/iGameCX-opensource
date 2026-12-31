/*
 * NT threads support
 *
 * Copyright 1996, 2003 Alexandre Julliard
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
#include "wine/igamecx_role_census.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <signal.h>
#include <sys/types.h>
#include <unistd.h>
#include <sys/mman.h>
#ifdef HAVE_SCHED_H
#include <sched.h>
#endif
#ifdef HAVE_SYS_TIMES_H
#include <sys/times.h>
#endif
#ifdef HAVE_SYS_SYSCALL_H
#include <sys/syscall.h>
#endif
#ifdef HAVE_SYS_SYSCTL_H
#include <sys/sysctl.h>
#endif
#ifdef HAVE_SYS_PARAM_H
#include <sys/param.h>
#endif
#ifdef HAVE_SYS_QUEUE_H
#include <sys/queue.h>
#endif
#ifdef HAVE_SYS_USER_H
#include <sys/user.h>
#endif
#ifdef HAVE_LIBPROCSTAT_H
#include <libprocstat.h>
#endif

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach.h>
#endif
#ifdef __FreeBSD__
#include <sys/thr.h>
#endif

#include "ntstatus.h"
#include "winternl.h"
#include "ddk/wdm.h"
#include "wine/server.h"
#include "wine/debug.h"
#include "unix_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(thread);
WINE_DECLARE_DEBUG_CHANNEL(seh);
WINE_DECLARE_DEBUG_CHANNEL(threadname);

static LONG nb_threads = 1;

static inline int get_unix_exit_code( NTSTATUS status )
{
    /* prevent a nonzero exit code to end up truncated to zero in unix */
    if (status && !(status & 0xff)) return 1;
    return status;
}


/***********************************************************************
 *           fpux_to_fpu
 *
 * Build a standard i386 FPU context from an extended one.
 */
void fpux_to_fpu( I386_FLOATING_SAVE_AREA *fpu, const XMM_SAVE_AREA32 *fpux )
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


/***********************************************************************
 *           fpu_to_fpux
 *
 * Fill extended i386 FPU context from standard one.
 */
void fpu_to_fpux( XMM_SAVE_AREA32 *fpux, const I386_FLOATING_SAVE_AREA *fpu )
{
    unsigned int i;

    fpux->ControlWord   = fpu->ControlWord;
    fpux->StatusWord    = fpu->StatusWord;
    fpux->ErrorOffset   = fpu->ErrorOffset;
    fpux->ErrorSelector = fpu->ErrorSelector;
    fpux->ErrorOpcode   = fpu->ErrorSelector >> 16;
    fpux->DataOffset    = fpu->DataOffset;
    fpux->DataSelector  = fpu->DataSelector;
    fpux->TagWord       = 0;
    for (i = 0; i < 8; i++)
    {
        if (((fpu->TagWord >> (i * 2)) & 3) != 3) fpux->TagWord |= 1 << i;
        memcpy( &fpux->FloatRegisters[i], &fpu->RegisterArea[10 * i], 10 );
    }
}


/***********************************************************************
 *           get_server_context_flags
 */
static unsigned int get_server_context_flags( const void *context, USHORT machine )
{
    unsigned int flags = 0, ret = 0;

    switch (machine)
    {
    case IMAGE_FILE_MACHINE_I386:
        flags = ((const I386_CONTEXT *)context)->ContextFlags & ~CONTEXT_i386;
        if (flags & CONTEXT_I386_CONTROL) ret |= SERVER_CTX_CONTROL;
        if (flags & CONTEXT_I386_INTEGER) ret |= SERVER_CTX_INTEGER;
        if (flags & CONTEXT_I386_SEGMENTS) ret |= SERVER_CTX_SEGMENTS;
        if (flags & CONTEXT_I386_FLOATING_POINT) ret |= SERVER_CTX_FLOATING_POINT;
        if (flags & CONTEXT_I386_DEBUG_REGISTERS) ret |= SERVER_CTX_DEBUG_REGISTERS;
        if (flags & CONTEXT_I386_EXTENDED_REGISTERS) ret |= SERVER_CTX_EXTENDED_REGISTERS | SERVER_CTX_FLOATING_POINT;
        if (flags & CONTEXT_I386_XSTATE) ret |= SERVER_CTX_VECTOR_REGISTERS;
        break;
    case IMAGE_FILE_MACHINE_AMD64:
        flags = ((const AMD64_CONTEXT *)context)->ContextFlags & ~CONTEXT_AMD64;
        if (flags & CONTEXT_AMD64_CONTROL) ret |= SERVER_CTX_CONTROL;
        if (flags & CONTEXT_AMD64_INTEGER) ret |= SERVER_CTX_INTEGER;
        if (flags & CONTEXT_AMD64_SEGMENTS) ret |= SERVER_CTX_SEGMENTS;
        if (flags & CONTEXT_AMD64_FLOATING_POINT) ret |= SERVER_CTX_FLOATING_POINT;
        if (flags & CONTEXT_AMD64_DEBUG_REGISTERS) ret |= SERVER_CTX_DEBUG_REGISTERS;
        if (flags & CONTEXT_AMD64_XSTATE) ret |= SERVER_CTX_VECTOR_REGISTERS;
        break;
    case IMAGE_FILE_MACHINE_ARMNT:
        flags = ((const ARM_CONTEXT *)context)->ContextFlags & ~CONTEXT_ARM;
        if (flags & CONTEXT_ARM_CONTROL) ret |= SERVER_CTX_CONTROL;
        if (flags & CONTEXT_ARM_INTEGER) ret |= SERVER_CTX_INTEGER;
        if (flags & CONTEXT_ARM_FLOATING_POINT) ret |= SERVER_CTX_FLOATING_POINT;
        if (flags & CONTEXT_ARM_DEBUG_REGISTERS) ret |= SERVER_CTX_DEBUG_REGISTERS;
        break;
    case IMAGE_FILE_MACHINE_ARM64:
        flags = ((const ARM64_NT_CONTEXT *)context)->ContextFlags & ~CONTEXT_ARM64;
        if (flags & CONTEXT_ARM64_CONTROL) ret |= SERVER_CTX_CONTROL;
        if (flags & CONTEXT_ARM64_INTEGER) ret |= SERVER_CTX_INTEGER;
        if (flags & (CONTEXT_ARM64_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_LOW)) ret |= SERVER_CTX_FLOATING_POINT;
        if (flags & (CONTEXT_ARM64_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_HIGH)) ret |= SERVER_CTX_VECTOR_REGISTERS;
        if (flags & CONTEXT_ARM64_X18) ret |= SERVER_CTX_TLS;
        if (flags & CONTEXT_ARM64_DEBUG_REGISTERS) ret |= SERVER_CTX_DEBUG_REGISTERS;
        break;
    }
    if (flags & CONTEXT_EXCEPTION_REQUEST) ret |= SERVER_CTX_EXEC_SPACE;
    return ret;
}


/***********************************************************************
 *           get_native_context_flags
 *
 * Get flags for registers that are set from the native context in WoW mode.
 */
static unsigned int get_native_context_flags( USHORT native_machine, USHORT wow_machine )
{
    switch (MAKELONG( native_machine, wow_machine ))
    {
    case MAKELONG( IMAGE_FILE_MACHINE_AMD64, IMAGE_FILE_MACHINE_I386 ):
    case MAKELONG( IMAGE_FILE_MACHINE_ARM64, IMAGE_FILE_MACHINE_ARMNT ):
        return SERVER_CTX_DEBUG_REGISTERS | SERVER_CTX_FLOATING_POINT | SERVER_CTX_VECTOR_REGISTERS | SERVER_CTX_EXEC_SPACE;
    default:
        return SERVER_CTX_EXEC_SPACE;
    }
}


/***********************************************************************
 *           xstate_to_server
 *
 * Copy xstate to the server format.
 */
static void xstate_to_server( struct context_data *to, const CONTEXT_EX *xctx )
{
    const XSTATE *xs = (const XSTATE *)((const char *)xctx + xctx->XState.Offset);

    if (xs->CompactionMask && !(xs->CompactionMask & 4)) return;
    to->flags |= SERVER_CTX_VECTOR_REGISTERS;
    if (xs->Mask & 4) memcpy( &to->vector.ymm_regs.ymm_high, &xs->YmmContext, sizeof(xs->YmmContext) );
}


/***********************************************************************
 *           exception_request_flags_to_server
 *
 * Copy exception reporting flags to the server format.
 */
static void exception_request_flags_to_server( struct context_data *to, DWORD context_flags )
{
    if (!(context_flags & CONTEXT_EXCEPTION_REPORTING)) return;
    to->flags |= SERVER_CTX_EXEC_SPACE;
    if (context_flags & CONTEXT_SERVICE_ACTIVE)        to->exec_space.space.space = EXEC_SPACE_SYSCALL;
    else if (context_flags & CONTEXT_EXCEPTION_ACTIVE) to->exec_space.space.space = EXEC_SPACE_EXCEPTION;
    else                                               to->exec_space.space.space = EXEC_SPACE_USERMODE;
}


/***********************************************************************
 *           context_to_server
 *
 * Convert a register context to the server format.
 */
static NTSTATUS context_to_server( struct context_data *to, USHORT to_machine, const void *src, USHORT from_machine )
{
    DWORD i, flags;

    memset( to, 0, sizeof(*to) );
    to->machine = to_machine;

    switch (MAKELONG( from_machine, to_machine ))
    {
    case MAKELONG( IMAGE_FILE_MACHINE_I386, IMAGE_FILE_MACHINE_I386 ):
    {
        const I386_CONTEXT *from = src;

        flags = from->ContextFlags & ~CONTEXT_i386;
        if (flags & CONTEXT_I386_CONTROL)
        {
            to->flags |= SERVER_CTX_CONTROL;
            to->ctl.i386_regs.ebp    = from->Ebp;
            to->ctl.i386_regs.esp    = from->Esp;
            to->ctl.i386_regs.eip    = from->Eip;
            to->ctl.i386_regs.cs     = from->SegCs;
            to->ctl.i386_regs.ss     = from->SegSs;
            to->ctl.i386_regs.eflags = from->EFlags;
        }
        if (flags & CONTEXT_I386_INTEGER)
        {
            to->flags |= SERVER_CTX_INTEGER;
            to->integer.i386_regs.eax = from->Eax;
            to->integer.i386_regs.ebx = from->Ebx;
            to->integer.i386_regs.ecx = from->Ecx;
            to->integer.i386_regs.edx = from->Edx;
            to->integer.i386_regs.esi = from->Esi;
            to->integer.i386_regs.edi = from->Edi;
        }
        if (flags & CONTEXT_I386_SEGMENTS)
        {
            to->flags |= SERVER_CTX_SEGMENTS;
            to->seg.i386_regs.ds = from->SegDs;
            to->seg.i386_regs.es = from->SegEs;
            to->seg.i386_regs.fs = from->SegFs;
            to->seg.i386_regs.gs = from->SegGs;
        }
        if (flags & CONTEXT_I386_FLOATING_POINT)
        {
            to->flags |= SERVER_CTX_FLOATING_POINT;
            to->fp.i386_regs.ctrl     = from->FloatSave.ControlWord;
            to->fp.i386_regs.status   = from->FloatSave.StatusWord;
            to->fp.i386_regs.tag      = from->FloatSave.TagWord;
            to->fp.i386_regs.err_off  = from->FloatSave.ErrorOffset;
            to->fp.i386_regs.err_sel  = from->FloatSave.ErrorSelector;
            to->fp.i386_regs.data_off = from->FloatSave.DataOffset;
            to->fp.i386_regs.data_sel = from->FloatSave.DataSelector;
            to->fp.i386_regs.cr0npx   = from->FloatSave.Cr0NpxState;
            memcpy( to->fp.i386_regs.regs, from->FloatSave.RegisterArea, sizeof(to->fp.i386_regs.regs) );
        }
        if (flags & CONTEXT_I386_DEBUG_REGISTERS)
        {
            to->flags |= SERVER_CTX_DEBUG_REGISTERS;
            to->debug.i386_regs.dr0 = from->Dr0;
            to->debug.i386_regs.dr1 = from->Dr1;
            to->debug.i386_regs.dr2 = from->Dr2;
            to->debug.i386_regs.dr3 = from->Dr3;
            to->debug.i386_regs.dr6 = from->Dr6;
            to->debug.i386_regs.dr7 = from->Dr7;
        }
        if (flags & CONTEXT_I386_EXTENDED_REGISTERS)
        {
            to->flags |= SERVER_CTX_EXTENDED_REGISTERS;
            memcpy( to->ext.i386_regs, from->ExtendedRegisters, sizeof(to->ext.i386_regs) );
        }
        if (flags & CONTEXT_I386_XSTATE)
            xstate_to_server( to, (const CONTEXT_EX *)(from + 1) );
        exception_request_flags_to_server( to, flags );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_I386, IMAGE_FILE_MACHINE_AMD64 ):
    {
        const I386_CONTEXT *from = src;

        flags = from->ContextFlags & ~CONTEXT_i386;
        if (flags & CONTEXT_I386_CONTROL)
        {
            to->flags |= SERVER_CTX_CONTROL;
            to->ctl.x86_64_regs.rsp    = from->Esp;
            to->ctl.x86_64_regs.rip    = from->Eip;
            to->ctl.x86_64_regs.cs     = from->SegCs;
            to->ctl.x86_64_regs.ss     = from->SegSs;
            to->ctl.x86_64_regs.flags  = from->EFlags;

            to->integer.x86_64_regs.rbp = from->Ebp;
        }
        if (flags & CONTEXT_I386_INTEGER)
        {
            to->flags |= SERVER_CTX_INTEGER;
            to->integer.x86_64_regs.rax = from->Eax;
            to->integer.x86_64_regs.rbx = from->Ebx;
            to->integer.x86_64_regs.rcx = from->Ecx;
            to->integer.x86_64_regs.rdx = from->Edx;
            to->integer.x86_64_regs.rsi = from->Esi;
            to->integer.x86_64_regs.rdi = from->Edi;
        }
        if (flags & CONTEXT_I386_SEGMENTS)
        {
            to->flags |= SERVER_CTX_SEGMENTS;
            to->seg.x86_64_regs.ds = from->SegDs;
            to->seg.x86_64_regs.es = from->SegEs;
            to->seg.x86_64_regs.fs = from->SegFs;
            to->seg.x86_64_regs.gs = from->SegGs;
        }
        if (flags & CONTEXT_I386_DEBUG_REGISTERS)
        {
            to->flags |= SERVER_CTX_DEBUG_REGISTERS;
            to->debug.x86_64_regs.dr0 = from->Dr0;
            to->debug.x86_64_regs.dr1 = from->Dr1;
            to->debug.x86_64_regs.dr2 = from->Dr2;
            to->debug.x86_64_regs.dr3 = from->Dr3;
            to->debug.x86_64_regs.dr6 = from->Dr6;
            to->debug.x86_64_regs.dr7 = from->Dr7;
        }
        if (flags & CONTEXT_I386_EXTENDED_REGISTERS)
        {
            to->flags |= SERVER_CTX_FLOATING_POINT;
            memcpy( to->fp.x86_64_regs.fpregs, from->ExtendedRegisters, sizeof(to->fp.x86_64_regs.fpregs) );
        }
        else if (flags & CONTEXT_I386_FLOATING_POINT)
        {
            to->flags |= SERVER_CTX_FLOATING_POINT;
            fpu_to_fpux( (XMM_SAVE_AREA32 *)to->fp.x86_64_regs.fpregs, &from->FloatSave );
        }
        if (flags & CONTEXT_I386_XSTATE)
            xstate_to_server( to, (const CONTEXT_EX *)(from + 1) );
        exception_request_flags_to_server( to, flags );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_AMD64, IMAGE_FILE_MACHINE_AMD64 ):
    {
        const AMD64_CONTEXT *from = src;

        flags = from->ContextFlags & ~CONTEXT_AMD64;
        if (flags & CONTEXT_AMD64_CONTROL)
        {
            to->flags |= SERVER_CTX_CONTROL;
            to->ctl.x86_64_regs.rip   = from->Rip;
            to->ctl.x86_64_regs.rsp   = from->Rsp;
            to->ctl.x86_64_regs.cs    = from->SegCs;
            to->ctl.x86_64_regs.ss    = from->SegSs;
            to->ctl.x86_64_regs.flags = from->EFlags;
        }
        if (flags & CONTEXT_AMD64_INTEGER)
        {
            to->flags |= SERVER_CTX_INTEGER;
            to->integer.x86_64_regs.rax = from->Rax;
            to->integer.x86_64_regs.rcx = from->Rcx;
            to->integer.x86_64_regs.rdx = from->Rdx;
            to->integer.x86_64_regs.rbx = from->Rbx;
            to->integer.x86_64_regs.rbp = from->Rbp;
            to->integer.x86_64_regs.rsi = from->Rsi;
            to->integer.x86_64_regs.rdi = from->Rdi;
            to->integer.x86_64_regs.r8  = from->R8;
            to->integer.x86_64_regs.r9  = from->R9;
            to->integer.x86_64_regs.r10 = from->R10;
            to->integer.x86_64_regs.r11 = from->R11;
            to->integer.x86_64_regs.r12 = from->R12;
            to->integer.x86_64_regs.r13 = from->R13;
            to->integer.x86_64_regs.r14 = from->R14;
            to->integer.x86_64_regs.r15 = from->R15;
        }
        if (flags & CONTEXT_AMD64_SEGMENTS)
        {
            to->flags |= SERVER_CTX_SEGMENTS;
            to->seg.x86_64_regs.ds = from->SegDs;
            to->seg.x86_64_regs.es = from->SegEs;
            to->seg.x86_64_regs.fs = from->SegFs;
            to->seg.x86_64_regs.gs = from->SegGs;
        }
        if (flags & CONTEXT_AMD64_FLOATING_POINT)
        {
            to->flags |= SERVER_CTX_FLOATING_POINT;
            memcpy( to->fp.x86_64_regs.fpregs, &from->FltSave, sizeof(to->fp.x86_64_regs.fpregs) );
            ((XSAVE_FORMAT *)to->fp.x86_64_regs.fpregs)->MxCsr = from->MxCsr;
        }
        if (flags & CONTEXT_AMD64_DEBUG_REGISTERS)
        {
            to->flags |= SERVER_CTX_DEBUG_REGISTERS;
            to->debug.x86_64_regs.dr0 = from->Dr0;
            to->debug.x86_64_regs.dr1 = from->Dr1;
            to->debug.x86_64_regs.dr2 = from->Dr2;
            to->debug.x86_64_regs.dr3 = from->Dr3;
            to->debug.x86_64_regs.dr6 = from->Dr6;
            to->debug.x86_64_regs.dr7 = from->Dr7;
        }
        if (flags & CONTEXT_AMD64_XSTATE)
            xstate_to_server( to, (const CONTEXT_EX *)(from + 1) );
        exception_request_flags_to_server( to, flags );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_AMD64, IMAGE_FILE_MACHINE_I386 ):
    {
        const AMD64_CONTEXT *from = src;

        flags = from->ContextFlags & ~CONTEXT_AMD64;
        if (flags & CONTEXT_AMD64_CONTROL)
        {
            to->flags |= SERVER_CTX_CONTROL;
            to->ctl.i386_regs.eip    = from->Rip;
            to->ctl.i386_regs.esp    = from->Rsp;
            to->ctl.i386_regs.cs     = from->SegCs;
            to->ctl.i386_regs.ss     = from->SegSs;
            to->ctl.i386_regs.eflags = from->EFlags;
        }
        if (flags & CONTEXT_AMD64_INTEGER)
        {
            to->flags |= SERVER_CTX_INTEGER;
            to->integer.i386_regs.eax = from->Rax;
            to->integer.i386_regs.ecx = from->Rcx;
            to->integer.i386_regs.edx = from->Rdx;
            to->integer.i386_regs.ebx = from->Rbx;
            to->integer.i386_regs.esi = from->Rsi;
            to->integer.i386_regs.edi = from->Rdi;

            to->ctl.i386_regs.ebp = from->Rbp;
        }
        if (flags & CONTEXT_AMD64_SEGMENTS)
        {
            to->flags |= SERVER_CTX_SEGMENTS;
            to->seg.i386_regs.ds = from->SegDs;
            to->seg.i386_regs.es = from->SegEs;
            to->seg.i386_regs.fs = from->SegFs;
            to->seg.i386_regs.gs = from->SegGs;
        }
        if (flags & CONTEXT_AMD64_FLOATING_POINT)
        {
            I386_FLOATING_SAVE_AREA fpu;

            to->flags |= SERVER_CTX_EXTENDED_REGISTERS | SERVER_CTX_FLOATING_POINT;
            memcpy( to->ext.i386_regs, &from->FltSave, sizeof(to->ext.i386_regs) );
            fpux_to_fpu( &fpu, &from->FltSave );
            to->fp.i386_regs.ctrl     = fpu.ControlWord;
            to->fp.i386_regs.status   = fpu.StatusWord;
            to->fp.i386_regs.tag      = fpu.TagWord;
            to->fp.i386_regs.err_off  = fpu.ErrorOffset;
            to->fp.i386_regs.err_sel  = fpu.ErrorSelector;
            to->fp.i386_regs.data_off = fpu.DataOffset;
            to->fp.i386_regs.data_sel = fpu.DataSelector;
            to->fp.i386_regs.cr0npx   = fpu.Cr0NpxState;
            memcpy( to->fp.i386_regs.regs, fpu.RegisterArea, sizeof(to->fp.i386_regs.regs) );
        }
        if (flags & CONTEXT_AMD64_DEBUG_REGISTERS)
        {
            to->flags |= SERVER_CTX_DEBUG_REGISTERS;
            to->debug.i386_regs.dr0 = from->Dr0;
            to->debug.i386_regs.dr1 = from->Dr1;
            to->debug.i386_regs.dr2 = from->Dr2;
            to->debug.i386_regs.dr3 = from->Dr3;
            to->debug.i386_regs.dr6 = from->Dr6;
            to->debug.i386_regs.dr7 = from->Dr7;
        }
        if (flags & CONTEXT_AMD64_XSTATE)
            xstate_to_server( to, (const CONTEXT_EX *)(from + 1) );
        exception_request_flags_to_server( to, flags );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_ARMNT, IMAGE_FILE_MACHINE_ARMNT ):
    {
        const ARM_CONTEXT *from = src;

        flags = from->ContextFlags & ~CONTEXT_ARM;
        if (flags & CONTEXT_ARM_CONTROL)
        {
            to->flags |= SERVER_CTX_CONTROL;
            to->ctl.arm_regs.sp   = from->Sp;
            to->ctl.arm_regs.lr   = from->Lr;
            to->ctl.arm_regs.pc   = from->Pc;
            to->ctl.arm_regs.cpsr = from->Cpsr;
        }
        if (flags & CONTEXT_ARM_INTEGER)
        {
            to->flags |= SERVER_CTX_INTEGER;
            to->integer.arm_regs.r[0]  = from->R0;
            to->integer.arm_regs.r[1]  = from->R1;
            to->integer.arm_regs.r[2]  = from->R2;
            to->integer.arm_regs.r[3]  = from->R3;
            to->integer.arm_regs.r[4]  = from->R4;
            to->integer.arm_regs.r[5]  = from->R5;
            to->integer.arm_regs.r[6]  = from->R6;
            to->integer.arm_regs.r[7]  = from->R7;
            to->integer.arm_regs.r[8]  = from->R8;
            to->integer.arm_regs.r[9]  = from->R9;
            to->integer.arm_regs.r[10] = from->R10;
            to->integer.arm_regs.r[11] = from->R11;
            to->integer.arm_regs.r[12] = from->R12;
        }
        if (flags & CONTEXT_ARM_FLOATING_POINT)
        {
            to->flags |= SERVER_CTX_FLOATING_POINT;
            for (i = 0; i < 32; i++) to->fp.arm_regs.d[i] = from->D[i];
            to->fp.arm_regs.fpscr = from->Fpscr;
        }
        if (flags & CONTEXT_ARM_DEBUG_REGISTERS)
        {
            to->flags |= SERVER_CTX_DEBUG_REGISTERS;
            for (i = 0; i < ARM_MAX_BREAKPOINTS; i++) to->debug.arm_regs.bvr[i] = from->Bvr[i];
            for (i = 0; i < ARM_MAX_BREAKPOINTS; i++) to->debug.arm_regs.bcr[i] = from->Bcr[i];
            for (i = 0; i < ARM_MAX_WATCHPOINTS; i++) to->debug.arm_regs.wvr[i] = from->Wvr[i];
            for (i = 0; i < ARM_MAX_WATCHPOINTS; i++) to->debug.arm_regs.wcr[i] = from->Wcr[i];
        }
        exception_request_flags_to_server( to, flags );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_ARM64, IMAGE_FILE_MACHINE_ARM64 ):
    {
        const ARM64_NT_CONTEXT *from = src;

        flags = from->ContextFlags & ~CONTEXT_ARM64;
        if (flags & CONTEXT_ARM64_CONTROL)
        {
            to->flags |= SERVER_CTX_CONTROL;
            to->integer.arm64_regs.x19[10] = from->Fp;
            to->integer.arm64_regs.x19[11] = from->Lr;
            to->ctl.arm64_regs.sp     = from->Sp;
            to->ctl.arm64_regs.pc     = from->Pc;
            to->ctl.arm64_regs.pstate = from->Cpsr & cpsr_user_mask;
        }
        if (flags & CONTEXT_ARM64_INTEGER)
        {
            to->flags |= SERVER_CTX_INTEGER;
            for (i = 0; i < 18; i++) to->integer.arm64_regs.x0[i] = from->X[i];
            for (i = 19; i <= 28; i++) to->integer.arm64_regs.x19[i - 19] = from->X[i];
        }
        if (flags & (CONTEXT_ARM64_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_LOW))
        {
            to->flags |= SERVER_CTX_FLOATING_POINT;
            for (i = 0; i < 16; i++)
            {
                to->fp.arm64_regs.q[i].low = from->V[i].Low;
                to->fp.arm64_regs.q[i].high = from->V[i].High;
            }
            to->fp.arm64_regs.fpcr = from->Fpcr;
            to->fp.arm64_regs.fpsr = from->Fpsr;
        }
        if (flags & (CONTEXT_ARM64_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_HIGH))
        {
            to->flags |= SERVER_CTX_VECTOR_REGISTERS;
            for (i = 0; i < 16; i++)
            {
                to->vector.arm64_regs.q16[i].low = from->V[i + 16].Low;
                to->vector.arm64_regs.q16[i].high = from->V[i + 16].High;
            }
        }
        if (flags & CONTEXT_ARM64_X18)
        {
            to->flags |= SERVER_CTX_TLS;
            to->tls.arm64_x18 = from->X[18];
        }
        if (flags & CONTEXT_ARM64_DEBUG_REGISTERS)
        {
            to->flags |= SERVER_CTX_DEBUG_REGISTERS;
            for (i = 0; i < ARM64_MAX_BREAKPOINTS; i++) to->debug.arm64_regs.bcr[i] = from->Bcr[i];
            for (i = 0; i < ARM64_MAX_BREAKPOINTS; i++) to->debug.arm64_regs.bvr[i] = from->Bvr[i];
            for (i = 0; i < ARM64_MAX_WATCHPOINTS; i++) to->debug.arm64_regs.wcr[i] = from->Wcr[i];
            for (i = 0; i < ARM64_MAX_WATCHPOINTS; i++) to->debug.arm64_regs.wvr[i] = from->Wvr[i];
        }
        exception_request_flags_to_server( to, flags );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_ARM64, IMAGE_FILE_MACHINE_I386 ):
    case MAKELONG( IMAGE_FILE_MACHINE_I386, IMAGE_FILE_MACHINE_ARM64 ):
        return STATUS_SUCCESS;

    default:
        return STATUS_INVALID_PARAMETER;
    }
}


/***********************************************************************
 *           xstate_from_server
 *
 * Copy xstate from the server format.
 */
static void xstate_from_server( CONTEXT_EX *xctx, const struct context_data *from )
{
    XSTATE *xs = (XSTATE *)((char *)xctx + xctx->XState.Offset);
    unsigned int i;

    xs->Mask &= ~(ULONG64)4;

    if (xs->CompactionMask)
    {
        xs->CompactionMask &= ~(UINT64)3;
        if (!(xs->CompactionMask & 4)) return;
    }

    for (i = 0; i < ARRAY_SIZE( from->vector.ymm_regs.ymm_high); i++)
    {
        if (!from->vector.ymm_regs.ymm_high[i].low && !from->vector.ymm_regs.ymm_high[i].high) continue;
        memcpy( &xs->YmmContext, &from->vector.ymm_regs, sizeof(xs->YmmContext) );
        xs->Mask |= 4;
        break;
    }
}


/***********************************************************************
 *           exception_request_flags_from_server
 *
 * Copy exception reporting flags from the server format.
 */
static void exception_request_flags_from_server( DWORD *context_flags, const struct context_data *from )
{
    if (!(*context_flags & CONTEXT_EXCEPTION_REQUEST) || !(from->flags & SERVER_CTX_EXEC_SPACE)) return;
    *context_flags = (*context_flags & ~(CONTEXT_SERVICE_ACTIVE | CONTEXT_EXCEPTION_ACTIVE)) | CONTEXT_EXCEPTION_REPORTING;
    if (from->exec_space.space.space == EXEC_SPACE_SYSCALL)        *context_flags |= CONTEXT_SERVICE_ACTIVE;
    else if (from->exec_space.space.space == EXEC_SPACE_EXCEPTION) *context_flags |= CONTEXT_EXCEPTION_ACTIVE;
}


/***********************************************************************
 *           context_from_server
 *
 * Convert a register context from the server format.
 */
static NTSTATUS context_from_server( void *dst, const struct context_data *from, USHORT machine )
{
    DWORD i, to_flags;

    switch (MAKELONG( from->machine, machine ))
    {
    case MAKELONG( IMAGE_FILE_MACHINE_I386, IMAGE_FILE_MACHINE_I386 ):
    {
        I386_CONTEXT *to = dst;

        to_flags = to->ContextFlags & ~CONTEXT_i386;
        if ((from->flags & SERVER_CTX_CONTROL) && (to_flags & CONTEXT_I386_CONTROL))
        {
            to->ContextFlags |= CONTEXT_I386_CONTROL;
            to->Ebp    = from->ctl.i386_regs.ebp;
            to->Esp    = from->ctl.i386_regs.esp;
            to->Eip    = from->ctl.i386_regs.eip;
            to->SegCs  = from->ctl.i386_regs.cs;
            to->SegSs  = from->ctl.i386_regs.ss;
            to->EFlags = from->ctl.i386_regs.eflags;
        }
        if ((from->flags & SERVER_CTX_INTEGER) && (to_flags & CONTEXT_I386_INTEGER))
        {
            to->ContextFlags |= CONTEXT_I386_INTEGER;
            to->Eax = from->integer.i386_regs.eax;
            to->Ebx = from->integer.i386_regs.ebx;
            to->Ecx = from->integer.i386_regs.ecx;
            to->Edx = from->integer.i386_regs.edx;
            to->Esi = from->integer.i386_regs.esi;
            to->Edi = from->integer.i386_regs.edi;
        }
        if ((from->flags & SERVER_CTX_SEGMENTS) && (to_flags & CONTEXT_I386_SEGMENTS))
        {
            to->ContextFlags |= CONTEXT_I386_SEGMENTS;
            to->SegDs = from->seg.i386_regs.ds;
            to->SegEs = from->seg.i386_regs.es;
            to->SegFs = from->seg.i386_regs.fs;
            to->SegGs = from->seg.i386_regs.gs;
        }
        if ((from->flags & SERVER_CTX_FLOATING_POINT) && (to_flags & CONTEXT_I386_FLOATING_POINT))
        {
            to->ContextFlags |= CONTEXT_I386_FLOATING_POINT;
            to->FloatSave.ControlWord   = from->fp.i386_regs.ctrl;
            to->FloatSave.StatusWord    = from->fp.i386_regs.status;
            to->FloatSave.TagWord       = from->fp.i386_regs.tag;
            to->FloatSave.ErrorOffset   = from->fp.i386_regs.err_off;
            to->FloatSave.ErrorSelector = from->fp.i386_regs.err_sel;
            to->FloatSave.DataOffset    = from->fp.i386_regs.data_off;
            to->FloatSave.DataSelector  = from->fp.i386_regs.data_sel;
            to->FloatSave.Cr0NpxState   = from->fp.i386_regs.cr0npx;
            memcpy( to->FloatSave.RegisterArea, from->fp.i386_regs.regs, sizeof(to->FloatSave.RegisterArea) );
        }
        if ((from->flags & SERVER_CTX_DEBUG_REGISTERS) && (to_flags & CONTEXT_I386_DEBUG_REGISTERS))
        {
            to->ContextFlags |= CONTEXT_I386_DEBUG_REGISTERS;
            to->Dr0 = from->debug.i386_regs.dr0;
            to->Dr1 = from->debug.i386_regs.dr1;
            to->Dr2 = from->debug.i386_regs.dr2;
            to->Dr3 = from->debug.i386_regs.dr3;
            to->Dr6 = from->debug.i386_regs.dr6;
            to->Dr7 = from->debug.i386_regs.dr7;
        }
        if ((from->flags & SERVER_CTX_EXTENDED_REGISTERS) && (to_flags & CONTEXT_I386_EXTENDED_REGISTERS))
        {
            to->ContextFlags |= CONTEXT_I386_EXTENDED_REGISTERS;
            memcpy( to->ExtendedRegisters, from->ext.i386_regs, sizeof(to->ExtendedRegisters) );
        }
        if ((from->flags & SERVER_CTX_VECTOR_REGISTERS) && (to_flags & CONTEXT_I386_XSTATE))
            xstate_from_server( (CONTEXT_EX *)(to + 1), from );
        exception_request_flags_from_server( &to->ContextFlags, from );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_AMD64, IMAGE_FILE_MACHINE_I386 ):
    {
        I386_CONTEXT *to = dst;

        to_flags = to->ContextFlags & ~CONTEXT_i386;
        if ((from->flags & SERVER_CTX_CONTROL) && (to_flags & CONTEXT_I386_CONTROL))
        {
            to->ContextFlags |= CONTEXT_I386_CONTROL;
            to->Esp    = from->ctl.x86_64_regs.rsp;
            to->Eip    = from->ctl.x86_64_regs.rip;
            to->SegCs  = from->ctl.x86_64_regs.cs;
            to->SegSs  = from->ctl.x86_64_regs.ss;
            to->EFlags = from->ctl.x86_64_regs.flags;
        }
        if ((from->flags & SERVER_CTX_INTEGER) && (to_flags & CONTEXT_I386_INTEGER))
        {
            to->ContextFlags |= CONTEXT_I386_INTEGER;
            to->Eax = from->integer.x86_64_regs.rax;
            to->Ebx = from->integer.x86_64_regs.rbx;
            to->Ecx = from->integer.x86_64_regs.rcx;
            to->Edx = from->integer.x86_64_regs.rdx;
            to->Esi = from->integer.x86_64_regs.rsi;
            to->Edi = from->integer.x86_64_regs.rdi;
        }
        if ((from->flags & SERVER_CTX_INTEGER) && (to_flags & CONTEXT_I386_CONTROL))
        {
            to->Ebp = from->integer.x86_64_regs.rbp;
        }
        if ((from->flags & SERVER_CTX_SEGMENTS) && (to_flags & CONTEXT_I386_SEGMENTS))
        {
            to->ContextFlags |= CONTEXT_I386_SEGMENTS;
            to->SegDs = from->seg.x86_64_regs.ds;
            to->SegEs = from->seg.x86_64_regs.es;
            to->SegFs = from->seg.x86_64_regs.fs;
            to->SegGs = from->seg.x86_64_regs.gs;
        }
        if (from->flags & SERVER_CTX_FLOATING_POINT)
        {
            if (to_flags & CONTEXT_I386_EXTENDED_REGISTERS)
            {
                to->ContextFlags |= CONTEXT_I386_EXTENDED_REGISTERS;
                memcpy( to->ExtendedRegisters, from->fp.x86_64_regs.fpregs, sizeof(to->ExtendedRegisters) );
            }
            if (to_flags & CONTEXT_I386_FLOATING_POINT)
            {
                to->ContextFlags |= CONTEXT_I386_FLOATING_POINT;
                fpux_to_fpu( &to->FloatSave, (XMM_SAVE_AREA32 *)from->fp.x86_64_regs.fpregs );
            }
        }
        if ((from->flags & SERVER_CTX_DEBUG_REGISTERS) && (to_flags & CONTEXT_I386_DEBUG_REGISTERS))
        {
            to->ContextFlags |= CONTEXT_I386_DEBUG_REGISTERS;
            to->Dr0 = from->debug.x86_64_regs.dr0;
            to->Dr1 = from->debug.x86_64_regs.dr1;
            to->Dr2 = from->debug.x86_64_regs.dr2;
            to->Dr3 = from->debug.x86_64_regs.dr3;
            to->Dr6 = from->debug.x86_64_regs.dr6;
            to->Dr7 = from->debug.x86_64_regs.dr7;
        }
        if ((from->flags & SERVER_CTX_VECTOR_REGISTERS) && (to_flags & CONTEXT_I386_XSTATE))
            xstate_from_server( (CONTEXT_EX *)(to + 1), from );
        exception_request_flags_from_server( &to->ContextFlags, from );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_AMD64, IMAGE_FILE_MACHINE_AMD64 ):
    {
        AMD64_CONTEXT *to = dst;

        to_flags = to->ContextFlags & ~CONTEXT_AMD64;
        if ((from->flags & SERVER_CTX_CONTROL) && (to_flags & CONTEXT_AMD64_CONTROL))
        {
            to->ContextFlags |= CONTEXT_AMD64_CONTROL;
            to->Rip    = from->ctl.x86_64_regs.rip;
            to->Rsp    = from->ctl.x86_64_regs.rsp;
            to->SegCs  = from->ctl.x86_64_regs.cs;
            to->SegSs  = from->ctl.x86_64_regs.ss;
            to->EFlags = from->ctl.x86_64_regs.flags;
        }
        if ((from->flags & SERVER_CTX_INTEGER) && (to_flags & CONTEXT_AMD64_INTEGER))
        {
            to->ContextFlags |= CONTEXT_AMD64_INTEGER;
            to->Rax = from->integer.x86_64_regs.rax;
            to->Rcx = from->integer.x86_64_regs.rcx;
            to->Rdx = from->integer.x86_64_regs.rdx;
            to->Rbx = from->integer.x86_64_regs.rbx;
            to->Rbp = from->integer.x86_64_regs.rbp;
            to->Rsi = from->integer.x86_64_regs.rsi;
            to->Rdi = from->integer.x86_64_regs.rdi;
            to->R8  = from->integer.x86_64_regs.r8;
            to->R9  = from->integer.x86_64_regs.r9;
            to->R10 = from->integer.x86_64_regs.r10;
            to->R11 = from->integer.x86_64_regs.r11;
            to->R12 = from->integer.x86_64_regs.r12;
            to->R13 = from->integer.x86_64_regs.r13;
            to->R14 = from->integer.x86_64_regs.r14;
            to->R15 = from->integer.x86_64_regs.r15;
        }
        if ((from->flags & SERVER_CTX_SEGMENTS) && (to_flags & CONTEXT_AMD64_SEGMENTS))
        {
            to->ContextFlags |= CONTEXT_AMD64_SEGMENTS;
            to->SegDs = from->seg.x86_64_regs.ds;
            to->SegEs = from->seg.x86_64_regs.es;
            to->SegFs = from->seg.x86_64_regs.fs;
            to->SegGs = from->seg.x86_64_regs.gs;
        }
        if ((from->flags & SERVER_CTX_FLOATING_POINT) && (to_flags & CONTEXT_AMD64_FLOATING_POINT))
        {
            to->ContextFlags |= CONTEXT_AMD64_FLOATING_POINT;
            memcpy( &to->FltSave, from->fp.x86_64_regs.fpregs, sizeof(from->fp.x86_64_regs.fpregs) );
            to->MxCsr = to->FltSave.MxCsr;
        }
        if ((from->flags & SERVER_CTX_DEBUG_REGISTERS) && (to_flags & CONTEXT_AMD64_DEBUG_REGISTERS))
        {
            to->ContextFlags |= CONTEXT_AMD64_DEBUG_REGISTERS;
            to->Dr0 = from->debug.x86_64_regs.dr0;
            to->Dr1 = from->debug.x86_64_regs.dr1;
            to->Dr2 = from->debug.x86_64_regs.dr2;
            to->Dr3 = from->debug.x86_64_regs.dr3;
            to->Dr6 = from->debug.x86_64_regs.dr6;
            to->Dr7 = from->debug.x86_64_regs.dr7;
        }
        if ((from->flags & SERVER_CTX_VECTOR_REGISTERS) && (to_flags & CONTEXT_AMD64_XSTATE))
            xstate_from_server( (CONTEXT_EX *)(to + 1), from );
        exception_request_flags_from_server( &to->ContextFlags, from );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_I386, IMAGE_FILE_MACHINE_AMD64 ):
    {
        AMD64_CONTEXT *to = dst;

        to_flags = to->ContextFlags & ~CONTEXT_AMD64;
        if ((from->flags & SERVER_CTX_CONTROL) && (to_flags & CONTEXT_AMD64_CONTROL))
        {
            to->ContextFlags |= CONTEXT_AMD64_CONTROL;
            to->Rip    = from->ctl.i386_regs.eip;
            to->Rsp    = from->ctl.i386_regs.esp;
            to->SegCs  = from->ctl.i386_regs.cs;
            to->SegSs  = from->ctl.i386_regs.ss;
            to->EFlags = from->ctl.i386_regs.eflags;
        }
        if ((from->flags & SERVER_CTX_INTEGER) && (to_flags & CONTEXT_AMD64_INTEGER))
        {
            to->ContextFlags |= CONTEXT_AMD64_INTEGER;
            to->Rax = from->integer.i386_regs.eax;
            to->Rcx = from->integer.i386_regs.ecx;
            to->Rdx = from->integer.i386_regs.edx;
            to->Rbx = from->integer.i386_regs.ebx;
            to->Rsi = from->integer.i386_regs.esi;
            to->Rdi = from->integer.i386_regs.edi;
        }
        if ((from->flags & SERVER_CTX_CONTROL) && (to_flags & CONTEXT_AMD64_INTEGER))
        {
            to->Rbp = from->ctl.i386_regs.ebp;
        }
        if ((from->flags & SERVER_CTX_SEGMENTS) && (to_flags & CONTEXT_AMD64_SEGMENTS))
        {
            to->ContextFlags |= CONTEXT_AMD64_SEGMENTS;
            to->SegDs = from->seg.i386_regs.ds;
            to->SegEs = from->seg.i386_regs.es;
            to->SegFs = from->seg.i386_regs.fs;
            to->SegGs = from->seg.i386_regs.gs;
        }
        if ((from->flags & SERVER_CTX_EXTENDED_REGISTERS) && (to_flags & CONTEXT_AMD64_FLOATING_POINT))
        {
            to->ContextFlags |= CONTEXT_AMD64_FLOATING_POINT;
            memcpy( &to->FltSave, from->ext.i386_regs, sizeof(to->FltSave) );
        }
        else if ((from->flags & SERVER_CTX_FLOATING_POINT) && (to_flags & CONTEXT_AMD64_FLOATING_POINT))
        {
            I386_FLOATING_SAVE_AREA fpu;

            to->ContextFlags |= CONTEXT_AMD64_FLOATING_POINT;
            fpu.ControlWord   = from->fp.i386_regs.ctrl;
            fpu.StatusWord    = from->fp.i386_regs.status;
            fpu.TagWord       = from->fp.i386_regs.tag;
            fpu.ErrorOffset   = from->fp.i386_regs.err_off;
            fpu.ErrorSelector = from->fp.i386_regs.err_sel;
            fpu.DataOffset    = from->fp.i386_regs.data_off;
            fpu.DataSelector  = from->fp.i386_regs.data_sel;
            fpu.Cr0NpxState   = from->fp.i386_regs.cr0npx;
            memcpy( fpu.RegisterArea, from->fp.i386_regs.regs, sizeof(fpu.RegisterArea) );
            fpu_to_fpux( &to->FltSave, &fpu );
        }
        if ((from->flags & SERVER_CTX_DEBUG_REGISTERS) && (to_flags & CONTEXT_AMD64_DEBUG_REGISTERS))
        {
            to->ContextFlags |= CONTEXT_AMD64_DEBUG_REGISTERS;
            to->Dr0 = from->debug.i386_regs.dr0;
            to->Dr1 = from->debug.i386_regs.dr1;
            to->Dr2 = from->debug.i386_regs.dr2;
            to->Dr3 = from->debug.i386_regs.dr3;
            to->Dr6 = from->debug.i386_regs.dr6;
            to->Dr7 = from->debug.i386_regs.dr7;
        }
        if ((from->flags & SERVER_CTX_VECTOR_REGISTERS) && (to_flags & CONTEXT_AMD64_XSTATE))
            xstate_from_server( (CONTEXT_EX *)(to + 1), from );
        exception_request_flags_from_server( &to->ContextFlags, from );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_ARMNT, IMAGE_FILE_MACHINE_ARMNT ):
    {
        ARM_CONTEXT *to = dst;

        to_flags = to->ContextFlags & ~CONTEXT_ARM;
        if ((from->flags & SERVER_CTX_CONTROL) && (to_flags & CONTEXT_ARM_CONTROL))
        {
            to->ContextFlags |= CONTEXT_ARM_CONTROL;
            to->Sp   = from->ctl.arm_regs.sp;
            to->Lr   = from->ctl.arm_regs.lr;
            to->Pc   = from->ctl.arm_regs.pc;
            to->Cpsr = from->ctl.arm_regs.cpsr;
        }
        if ((from->flags & SERVER_CTX_INTEGER) && (to_flags & CONTEXT_ARM_INTEGER))
        {
            to->ContextFlags |= CONTEXT_ARM_INTEGER;
            to->R0  = from->integer.arm_regs.r[0];
            to->R1  = from->integer.arm_regs.r[1];
            to->R2  = from->integer.arm_regs.r[2];
            to->R3  = from->integer.arm_regs.r[3];
            to->R4  = from->integer.arm_regs.r[4];
            to->R5  = from->integer.arm_regs.r[5];
            to->R6  = from->integer.arm_regs.r[6];
            to->R7  = from->integer.arm_regs.r[7];
            to->R8  = from->integer.arm_regs.r[8];
            to->R9  = from->integer.arm_regs.r[9];
            to->R10 = from->integer.arm_regs.r[10];
            to->R11 = from->integer.arm_regs.r[11];
            to->R12 = from->integer.arm_regs.r[12];
        }
        if ((from->flags & SERVER_CTX_FLOATING_POINT) && (to_flags & CONTEXT_ARM_FLOATING_POINT))
        {
            to->ContextFlags |= CONTEXT_ARM_FLOATING_POINT;
            for (i = 0; i < 32; i++) to->D[i] = from->fp.arm_regs.d[i];
            to->Fpscr = from->fp.arm_regs.fpscr;
        }
        if ((from->flags & SERVER_CTX_DEBUG_REGISTERS) && (to_flags & CONTEXT_ARM_DEBUG_REGISTERS))
        {
            to->ContextFlags |= CONTEXT_ARM_DEBUG_REGISTERS;
            for (i = 0; i < ARM_MAX_BREAKPOINTS; i++) to->Bvr[i] = from->debug.arm_regs.bvr[i];
            for (i = 0; i < ARM_MAX_BREAKPOINTS; i++) to->Bcr[i] = from->debug.arm_regs.bcr[i];
            for (i = 0; i < ARM_MAX_WATCHPOINTS; i++) to->Wvr[i] = from->debug.arm_regs.wvr[i];
            for (i = 0; i < ARM_MAX_WATCHPOINTS; i++) to->Wcr[i] = from->debug.arm_regs.wcr[i];
        }
        exception_request_flags_from_server( &to->ContextFlags, from );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_ARM64, IMAGE_FILE_MACHINE_ARM64 ):
    {
        ARM64_NT_CONTEXT *to = dst;

        to_flags = to->ContextFlags & ~CONTEXT_ARM64;
        if ((from->flags & SERVER_CTX_CONTROL) && (to_flags & CONTEXT_ARM64_CONTROL))
        {
            to->ContextFlags |= CONTEXT_ARM64_CONTROL;
            to->Fp   = from->integer.arm64_regs.x19[10];
            to->Lr   = from->integer.arm64_regs.x19[11];
            to->Sp   = from->ctl.arm64_regs.sp;
            to->Pc   = from->ctl.arm64_regs.pc;
            to->Cpsr = from->ctl.arm64_regs.pstate;
        }
        if ((from->flags & SERVER_CTX_INTEGER) && (to_flags & CONTEXT_ARM64_INTEGER))
        {
            to->ContextFlags |= CONTEXT_ARM64_INTEGER;
            for (i = 0; i < 18; i++) to->X[i] = from->integer.arm64_regs.x0[i];
            for (i = 19; i <= 28; i++) to->X[i] = from->integer.arm64_regs.x19[i - 19];
        }
        if ((from->flags & SERVER_CTX_FLOATING_POINT) &&
            (to_flags & (CONTEXT_ARM64_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_LOW)))
        {
            to->ContextFlags |= CONTEXT_ARM64 | (to_flags & (CONTEXT_ARM64_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_LOW));
            for (i = 0; i < 16; i++)
            {
                to->V[i].Low = from->fp.arm64_regs.q[i].low;
                to->V[i].High = from->fp.arm64_regs.q[i].high;
            }
            to->Fpcr = from->fp.arm64_regs.fpcr;
            to->Fpsr = from->fp.arm64_regs.fpsr;
        }
        if ((from->flags & SERVER_CTX_VECTOR_REGISTERS) &&
            (to_flags & (CONTEXT_ARM64_FLOATING_POINT | CONTEXT_ARM64_FLOATING_POINT_HIGH)))
        {
            to->ContextFlags |= CONTEXT_ARM64 | (to_flags & CONTEXT_ARM64_FLOATING_POINT_HIGH);
            for (i = 0; i < 16; i++)
            {
                to->V[i + 16].Low = from->vector.arm64_regs.q16[i].low;
                to->V[i + 16].High = from->vector.arm64_regs.q16[i].high;
            }
        }
        if (from->flags & SERVER_CTX_TLS)
        {
            to->ContextFlags |= CONTEXT_ARM64_X18;
            to->X[18] = from->tls.arm64_x18;
        }
        if ((from->flags & SERVER_CTX_DEBUG_REGISTERS) && (to_flags & CONTEXT_ARM64_DEBUG_REGISTERS))
        {
            to->ContextFlags |= CONTEXT_ARM64_DEBUG_REGISTERS;
            for (i = 0; i < ARM64_MAX_BREAKPOINTS; i++) to->Bcr[i] = from->debug.arm64_regs.bcr[i];
            for (i = 0; i < ARM64_MAX_BREAKPOINTS; i++) to->Bvr[i] = from->debug.arm64_regs.bvr[i];
            for (i = 0; i < ARM64_MAX_WATCHPOINTS; i++) to->Wcr[i] = from->debug.arm64_regs.wcr[i];
            for (i = 0; i < ARM64_MAX_WATCHPOINTS; i++) to->Wvr[i] = from->debug.arm64_regs.wvr[i];
        }
        exception_request_flags_from_server( &to->ContextFlags, from );
        return STATUS_SUCCESS;
    }

    case MAKELONG( IMAGE_FILE_MACHINE_ARM64, IMAGE_FILE_MACHINE_I386 ):
    case MAKELONG( IMAGE_FILE_MACHINE_I386, IMAGE_FILE_MACHINE_ARM64 ):
        return STATUS_SUCCESS;

    default:
        return STATUS_INVALID_PARAMETER;
    }
}


/***********************************************************************
 *           contexts_to_server
 */
static void contexts_to_server( struct context_data server_contexts[2], CONTEXT *context )
{
    unsigned int count = 0;
    void *native_context = get_native_context( context );
    void *wow_context = get_wow_context( context );

    if (native_context)
    {
        context_to_server( &server_contexts[count++], native_machine, native_context, native_machine );
        if (wow_context) context_to_server( &server_contexts[count++], main_image_info.Machine,
                                            wow_context, main_image_info.Machine );
        else if (native_machine != main_image_info.Machine)
            context_to_server( &server_contexts[count++], main_image_info.Machine,
                               native_context, native_machine );
    }
    else
        context_to_server( &server_contexts[count++], native_machine,
                           wow_context, main_image_info.Machine );

    if (count < 2) memset( &server_contexts[1], 0, sizeof(server_contexts[1]) );
}


/***********************************************************************
 *           contexts_from_server
 */
static int igx_ctx_trace_tc(void);
static void contexts_from_server( CONTEXT *context, struct context_data server_contexts[2] )
{
    void *native_context = get_native_context( context );
    void *wow_context = get_wow_context( context );
    NTSTATUS igx_r0 = 0, igx_r1 = 0;

    if (native_context)
    {
        igx_r0 = context_from_server( native_context, &server_contexts[0], native_machine );
        if (wow_context)
            igx_r1 = context_from_server( wow_context, &server_contexts[1], main_image_info.Machine );
        else
            igx_r1 = context_from_server( native_context, &server_contexts[1], native_machine );
    }
    else igx_r0 = context_from_server( wow_context, &server_contexts[0], main_image_info.Machine );

    if ((igx_r0 || igx_r1) && igx_ctx_trace_tc())
    {
        char b[160];
        int n = snprintf( b, sizeof(b), "[iGameCX CTX-FROMSRV] tid=%04x r0=%x r1=%x m0=%04x f0=0x%x m1=%04x f1=0x%x\n",
                          (unsigned)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread, (unsigned)igx_r0, (unsigned)igx_r1,
                          server_contexts[0].machine, server_contexts[0].flags,
                          server_contexts[1].machine, server_contexts[1].flags );
        if (n > 0) { if (n > (int)sizeof(b)) n = sizeof(b); write( 2, b, n ); }
    }
}


/***********************************************************************
 *           pthread_exit_wrapper
 */
static DECLSPEC_NORETURN void pthread_exit_wrapper( int status )
{
    struct thread_data *data = get_thread_data();
    igx_quit_unregister();
    igx_fex_thread_exiting( data->igx_fex_th );
    close( data->alert_fd );
    close( data->wait_fd[0] );
    close( data->wait_fd[1] );
    close( data->reply_fd );
    close( data->request_fd );
    pthread_exit( UIntToPtr(status) );
}


extern SECTION_IMAGE_INFORMATION main_image_info;
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
extern int igamecx_fex_spawn_pe_thread( uint64_t entry_rip, uint64_t guest_rsp,
                                        uint64_t rcx_arg, uint64_t rdx_arg,
                                        void *teb_for_gs, unsigned int *exit_code );
#endif

void igamecx_start_thread( struct thread_data *data )
{
    TEB *teb = data->teb;

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    extern void igamecx_register_host_stack( void );
    igamecx_register_host_stack();
    if (getenv( "IGAMECX_STACK_PROBE" ))
    {
        void *actual_top = pthread_get_stackaddr_np( pthread_self() );
        size_t actual_size = pthread_get_stacksize_np( pthread_self() );
        char *actual_base = (char *)actual_top - actual_size;
        char *req_base = (char *)get_kernel_stack( data );
        char onstack;
        void *cursp = &onstack;
        int sp_in_actual = (cursp >= (void *)actual_base && cursp < actual_top);
        int match = (req_base == actual_base);
        fprintf( stderr,
                 "[iGameCX STACK-PROBE] tid=%p requested_kernel_stack=%p actual_pthread=[%p..%p) size=%zu sp=%p sp_in_actual=%d MATCH=%d%s\n",
                 (void *)pthread_self(), (void *)req_base, (void *)actual_base, actual_top,
                 actual_size, cursp, sp_in_actual, match, match ? "" : "  <<< MISMATCH" );
    }
#endif

    get_teb_data( data )->syscall_table = KeServiceDescriptorTable;
    data->pthread_id = pthread_self();
#if defined(__aarch64__) && defined(__APPLE__)
    igx_quit_warm_tls();
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64)
    {
        __asm__ volatile (
            "mrs x9, TPIDRRO_EL0\n\t"
            "and x9, x9, #~7\n\t"
            "str %0, [x9, #48]\n\t"
            : : "r"(teb) : "x9", "memory");

        {
            static const size_t sigalt_size   = 0x100000;
            static const size_t frame_reg_size = 0x20000;
            const size_t syscall_frame_size = 0x330;
            void *alt_region   = mmap( NULL, sigalt_size,   PROT_READ | PROT_WRITE,
                                       MAP_PRIVATE | MAP_ANON, -1, 0 );
            void *frame_region = mmap( NULL, frame_reg_size, PROT_READ | PROT_WRITE,
                                       MAP_PRIVATE | MAP_ANON, -1, 0 );
            if (alt_region != MAP_FAILED && frame_region != MAP_FAILED)
            {
                void *frame_top  = (char *)frame_region + frame_reg_size;
                void *frame_slot = (char *)frame_top - syscall_frame_size;
                memset( frame_slot, 0, syscall_frame_size );
                *(void **)((char *)frame_slot + 0x110) = NULL;
                *(void **)((char *)frame_slot + 0x118) = frame_top;
                get_teb_data( data )->syscall_frame = frame_slot;
                stack_t ss = { .ss_sp = alt_region, .ss_flags = 0, .ss_size = sigalt_size };
                sigaltstack( &ss, NULL );
                data->igx_alt_region = alt_region;
                data->igx_frame_region = frame_region;
            }
            else
            {
                if (alt_region   != MAP_FAILED) munmap( alt_region,   sigalt_size );
                if (frame_region != MAP_FAILED) munmap( frame_region, frame_reg_size );
                ERR( "iGameCX: thread %04x could not reserve its signal stack / syscall frame (errno %d): STATUS_NO_MEMORY\n",
                     (unsigned int)data->tid, errno );
                NtTerminateThread( GetCurrentThread(), STATUS_NO_MEMORY );
                return;
            }
        }
        uintptr_t guest_rsp = (uintptr_t)teb->Tib.StackBase - 0x28;
        guest_rsp &= ~(uintptr_t)0xf;

        uintptr_t bypass_entry = (uintptr_t)data->start;
        void *bypass_arg = data->param;
        if (bypass_entry >= 0x6fffff000000ULL
            && bypass_entry < 0x700000000000ULL
            && bypass_arg)
        {
            uint64_t *tt = (uint64_t *)bypass_arg;
            uintptr_t maybe_user_fn = (uintptr_t)tt[1];
            void *maybe_user_arg = (void *)tt[2];
            fprintf( stderr,
                     "[iGameCX P5-2b L1-probe] entry=0x%llx arg=%p tt[0]=0x%llx tt[1]=0x%llx tt[2]=0x%llx tt[3]=0x%llx\n",
                     (unsigned long long)bypass_entry, bypass_arg,
                     (unsigned long long)tt[0], (unsigned long long)tt[1],
                     (unsigned long long)tt[2], (unsigned long long)tt[3] );
            uintptr_t l1_hmodule = (uintptr_t)tt[3];
            int l1_is_msvcrt_trampoline = (l1_hmodule >= 0x6fffff000000ULL
                                           && l1_hmodule < 0x700000000000ULL);
            if (!l1_is_msvcrt_trampoline) {
                fprintf( stderr,
                         "[iGameCX P5-2b L1-skip] tt[3]=0x%llx not in sysx64 PE range — not mingw _beginthreadex_trampoline, use default BaseThreadInitThunk path\n",
                         (unsigned long long)l1_hmodule );
            }
            if (l1_is_msvcrt_trampoline
                && maybe_user_fn >= 0x140000000ULL
                && maybe_user_fn < 0x180000000ULL)
            {
                fprintf( stderr,
                         "[iGameCX P5-2b] trampoline bypass L1: orig entry=0x%llx arg=%p -> user fn=0x%llx arg=%p\n",
                         (unsigned long long)bypass_entry, bypass_arg,
                         (unsigned long long)maybe_user_fn, maybe_user_arg );
                bypass_entry = maybe_user_fn;
                bypass_arg = maybe_user_arg;

                if (maybe_user_arg)
                {
                    uint64_t *threadex = (uint64_t *)maybe_user_arg;
                    fprintf( stderr,
                             "[iGameCX P5-2b L2-probe] threadex=%p w0=0x%llx w1=0x%llx w2=0x%llx w3=0x%llx\n",
                             maybe_user_arg,
                             (unsigned long long)threadex[0],
                             (unsigned long long)threadex[1],
                             (unsigned long long)threadex[2],
                             (unsigned long long)threadex[3] );
                    for (int wi = 1; wi <= 3; ++wi) {
                        uintptr_t cand = (uintptr_t)threadex[wi];
                        if (cand < 0x100000000ULL || cand >= 0x200000000ULL) continue;
                        uint64_t *state = (uint64_t *)cand;
                        uintptr_t vptr = (uintptr_t)state[0];
                        if (vptr < 0x140000000ULL || vptr >= 0x180000000ULL) continue;
                        uint64_t *vtable_funcs = (uint64_t *)vptr;
                        uintptr_t f0 = (uintptr_t)vtable_funcs[0];
                        uintptr_t f1 = (uintptr_t)vtable_funcs[1];
                        uintptr_t f2 = (uintptr_t)vtable_funcs[2];
                        fprintf( stderr,
                                 "[iGameCX P5-2b L2-probe] word%d=0x%lx state[0]=vtable=0x%lx vt[0..2]=0x%lx,0x%lx,0x%lx\n",
                                 wi, (unsigned long)cand, (unsigned long)vptr,
                                 (unsigned long)f0, (unsigned long)f1, (unsigned long)f2 );
                        if (f2 >= 0x140000000ULL && f2 < 0x180000000ULL) {
                            fprintf( stderr,
                                     "[iGameCX P5-2b] trampoline bypass L2: state_ptr=0x%lx _M_run=0x%lx\n",
                                     (unsigned long)cand, (unsigned long)f2 );
                            bypass_entry = f2;
                            data->igx_l2_bypass = 1;
                            bypass_arg = (void *)cand;
                            break;
                        }
                    }
                }
            }
        }

        fprintf( stderr,
                 "[iGameCX FEX] start_thread: AMD64 PE worker entry=0x%llx arg=%p rsp=0x%llx teb=%p (direct, HLT-exit route)\n",
                 (unsigned long long)bypass_entry, bypass_arg,
                 (unsigned long long)guest_rsp, teb );
        {
            unsigned int igx_exit_code = 0;
            int igx_spawn_ret = igamecx_fex_spawn_pe_thread( (uint64_t)bypass_entry,
                                         (uint64_t)guest_rsp,
                                         (uint64_t)(uintptr_t)bypass_arg,
                                         0,
                                         teb, data->igx_l2_bypass ? NULL : &igx_exit_code );
            if (igx_spawn_ret)
            {
                ERR( "iGameCX: guest thread could not run (r=%d)\n", igx_spawn_ret );
                igx_exit_code = (igx_spawn_ret == -ENOMEM) ? STATUS_NO_MEMORY : STATUS_UNSUCCESSFUL;
            }
            fprintf( stderr, "[iGameCX FEX] start_thread: worker returned via HLT, host NtTerminateThread\n" );
            NtTerminateThread( GetCurrentThread(), igx_exit_code );
        }
        return;
    }
#endif

#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    __asm__ volatile (
        "mrs x9, TPIDRRO_EL0\n\t"
        "and x9, x9, #~7\n\t"
        "str %0, [x9, #48]\n\t"
        : : "r"(teb) : "x9", "memory");
#endif
    signal_start_thread( data->start, data->param, teb );
}


/***********************************************************************
 *           get_machine_context_size
 */
static SIZE_T get_machine_context_size( USHORT machine )
{
    switch (machine)
    {
    case IMAGE_FILE_MACHINE_I386:
        if (!user_shared_data->XState.EnabledFeatures) return sizeof(I386_CONTEXT);
        return sizeof(I386_CONTEXT) + 32 /* sizeof(CONTEXT_EX) */ + 63 +
            user_shared_data->XState.Size - sizeof(XSAVE_FORMAT);
    case IMAGE_FILE_MACHINE_ARMNT: return sizeof(ARM_CONTEXT);
    case IMAGE_FILE_MACHINE_AMD64: return sizeof(AMD64_CONTEXT);
    case IMAGE_FILE_MACHINE_ARM64: return sizeof(ARM64_NT_CONTEXT);
    default: return 0;
    }
}


/***********************************************************************
 *           get_cpu_area
 *
 * cf. RtlWow64GetCurrentCpuArea
 */
void *get_cpu_area( struct thread_data *data, USHORT machine )
{
    WOW64_CPURESERVED *cpu;
    ULONG align;

    if (!is_wow64()) return NULL;
#ifdef _WIN64
    cpu = data->teb->TlsSlots[WOW64_TLS_CPURESERVED];
#else
    cpu = ULongToPtr( get_teb64(data->teb)->TlsSlots[WOW64_TLS_CPURESERVED] );
#endif
    if (cpu->Machine != machine) return NULL;
    switch (cpu->Machine)
    {
    case IMAGE_FILE_MACHINE_I386: align = TYPE_ALIGNMENT(I386_CONTEXT); break;
    case IMAGE_FILE_MACHINE_AMD64: align = TYPE_ALIGNMENT(AMD64_CONTEXT); break;
    case IMAGE_FILE_MACHINE_ARMNT: align = TYPE_ALIGNMENT(ARM_CONTEXT); break;
    case IMAGE_FILE_MACHINE_ARM64: align = TYPE_ALIGNMENT(ARM64_NT_CONTEXT); break;
    default: return NULL;
    }
    return (void *)(((ULONG_PTR)(cpu + 1) + align - 1) & ~((ULONG_PTR)align - 1));
}


/***********************************************************************
 *           init_thread_stack
 */
NTSTATUS init_thread_stack( TEB *teb, ULONG_PTR limit, SIZE_T reserve_size, SIZE_T commit_size )
{
    WOW_TEB *wow_teb = get_wow_teb( teb );
    INITIAL_TEB stack;
    NTSTATUS status;

    if (wow_teb)
    {
        WOW64_CPURESERVED *cpu;
        SIZE_T cpusize = sizeof(WOW64_CPURESERVED) +
            ((get_machine_context_size( main_image_info.Machine ) + 7) & ~7) + sizeof(ULONG64);

        /* 64-bit stack */
        if ((status = virtual_alloc_thread_stack( &stack, limit_4g, 0, 0x40000, 0x40000, TRUE ))) return status;
        cpu = (WOW64_CPURESERVED *)(((ULONG_PTR)stack.StackBase - cpusize) & ~15);
        cpu->Machine = main_image_info.Machine;

#ifdef _WIN64
        teb->Tib.StackBase = teb->TlsSlots[WOW64_TLS_CPURESERVED] = cpu;
        teb->Tib.StackLimit = stack.StackLimit;
        teb->DeallocationStack = stack.DeallocationStack;

        /* 32-bit stack */
        if (!limit || limit > user_space_wow_limit) limit = user_space_wow_limit;
        if (igx_virtual_alloc_wow_stack_hole( &stack, limit, reserve_size, commit_size ) &&
            (status = virtual_alloc_thread_stack( &stack, 0, limit, reserve_size, commit_size, TRUE )))
            return status;
        wow_teb->Tib.StackBase = PtrToUlong( stack.StackBase );
        wow_teb->Tib.StackLimit = PtrToUlong( stack.StackLimit );
        wow_teb->DeallocationStack = PtrToUlong( stack.DeallocationStack );
#else
        wow_teb->Tib.StackBase = wow_teb->TlsSlots[WOW64_TLS_CPURESERVED] = PtrToUlong( cpu );
        wow_teb->Tib.StackLimit = PtrToUlong( stack.StackLimit );
        wow_teb->DeallocationStack = PtrToUlong( stack.DeallocationStack );
#endif

        if (main_image_info.Machine == IMAGE_FILE_MACHINE_I386 && user_shared_data->XState.EnabledFeatures)
        {
            I386_CONTEXT *ctx = (I386_CONTEXT *)(cpu + 1);
            CONTEXT_EX *xctx = (CONTEXT_EX *)(ctx + 1);
            XSAVE_AREA_HEADER *xs = (XSAVE_AREA_HEADER *)(((ULONG_PTR)xctx + 32 + 63) & ~(ULONG_PTR)63);

            xctx->Legacy.Length = sizeof(I386_CONTEXT);
            xctx->Legacy.Offset = -(LONG)sizeof(I386_CONTEXT);
            xctx->XState.Length = user_shared_data->XState.Size - sizeof(XSAVE_FORMAT);
            xctx->XState.Offset = (char *)xs - (char *)xctx;
            xctx->All.Offset = xctx->Legacy.Offset;
            xctx->All.Length = sizeof(I386_CONTEXT) + xctx->XState.Offset + xctx->XState.Length;
        }
#ifdef _WIN64
        return STATUS_SUCCESS;
#endif
    }

#ifdef __aarch64__
    if (is_arm64ec())
    {
        CHPE_V2_CPU_AREA_INFO *cpu_area;
        const SIZE_T chpev2_stack_size = 0x40000;

        /* emulator stack */
        if ((status = virtual_alloc_thread_stack( &stack, limit_4g, 0, chpev2_stack_size, chpev2_stack_size, FALSE )))
            return status;

        cpu_area = stack.DeallocationStack;
        cpu_area->ContextAmd64 = (ARM64EC_NT_CONTEXT *)&cpu_area->EmulatorDataInline;
        cpu_area->EmulatorStackBase  = (ULONG_PTR)stack.StackBase;
        cpu_area->EmulatorStackLimit = (ULONG_PTR)stack.StackLimit + page_size;
        teb->ChpeV2CpuAreaInfo = cpu_area;
    }
#endif

    /* native stack */
    if ((status = virtual_alloc_thread_stack( &stack, 0, limit, reserve_size, commit_size, TRUE )))
        return status;
    teb->Tib.StackBase = stack.StackBase;
    teb->Tib.StackLimit = stack.StackLimit;
    teb->DeallocationStack = stack.DeallocationStack;
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           create_server_thread
 */
static NTSTATUS create_server_thread( HANDLE *handle, struct thread_data **data_ret,
                                      ACCESS_MASK access, OBJECT_ATTRIBUTES *attr,
                                      void *start, void *param, ULONG flags, BOOL is_system )
{
    data_size_t len;
    struct object_attributes *objattr;
    struct thread_data *data;
    int request_pipe[2];
    DWORD tid = 0;
    NTSTATUS status;

    if ((status = wine_server_alloc_object_attributes( attr, &objattr, &len ))) return status;

    if (server_pipe( request_pipe ) == -1)
    {
        free( objattr );
        return STATUS_TOO_MANY_OPENED_FILES;
    }
    wine_server_send_fd( request_pipe[0] );

    SERVER_START_REQ( new_thread )
    {
        req->process    = wine_server_obj_handle( NtCurrentProcess() );
        req->access     = access;
        req->flags      = flags;
        req->is_system  = !!is_system;
        req->request_fd = request_pipe[0];
        wine_server_add_data( req, objattr, len );
        if (!(status = wine_server_call( req )))
        {
            *handle = wine_server_ptr_handle( reply->handle );
            tid = reply->tid;
        }
        close( request_pipe[0] );
    }
    SERVER_END_REQ;

    free( objattr );
    if (status)
    {
        close( request_pipe[1] );
        return status;
    }

    if (!(data = virtual_alloc_thread_data()))
    {
        NtClose( *handle );
        close( request_pipe[1] );
        return STATUS_NO_MEMORY;
    }

    data->request_fd = request_pipe[1];
    data->tid        = tid;
    data->start      = start;
    data->param      = param;

    *data_ret = data;
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           spawn_thread
 */
static NTSTATUS spawn_thread( struct thread_data *data )
{
    sigset_t sigset;
    pthread_t pthread_id;
    pthread_attr_t attr;
    NTSTATUS status = STATUS_SUCCESS;

    pthread_sigmask( SIG_BLOCK, &server_block_set, &sigset );
    pthread_attr_init( &attr );
    pthread_attr_setstack( &attr, get_kernel_stack( data ), kernel_stack_size );
    pthread_attr_setguardsize( &attr, 0 );
    pthread_attr_setscope( &attr, PTHREAD_SCOPE_SYSTEM ); /* force creating a kernel thread */
    InterlockedIncrement( &nb_threads );
#ifdef __APPLE__
    if (igx_slot_pthread_create( &pthread_id, &attr, (void * (*)(void *))server_init_thread, data ))
#else
    if (pthread_create( &pthread_id, &attr, (void * (*)(void *))server_init_thread, data ))
#endif
    {
        InterlockedDecrement( &nb_threads );
        status = STATUS_NO_MEMORY;
    }
    pthread_attr_destroy( &attr );
    pthread_sigmask( SIG_SETMASK, &sigset, NULL );
    return status;
}


/***********************************************************************
 *           update_attr_list
 *
 * Update the output attributes.
 */
static NTSTATUS update_attr_list( PS_ATTRIBUTE_LIST *attr, HANDLE thread, const CLIENT_ID *id, TEB *teb )
{
    SIZE_T i, count = (attr->TotalLength - sizeof(attr->TotalLength)) / sizeof(PS_ATTRIBUTE);
    NTSTATUS status = STATUS_SUCCESS;

    for (i = 0; i < count; i++)
    {
        if (attr->Attributes[i].Attribute == PS_ATTRIBUTE_CLIENT_ID)
        {
            SIZE_T size = min( attr->Attributes[i].Size, sizeof(*id) );
            memcpy( attr->Attributes[i].ValuePtr, id, size );
            if (attr->Attributes[i].ReturnLength) *attr->Attributes[i].ReturnLength = size;
        }
        else if (attr->Attributes[i].Attribute == PS_ATTRIBUTE_TEB_ADDRESS)
        {
            SIZE_T size = min( attr->Attributes[i].Size, sizeof(teb) );
            memcpy( attr->Attributes[i].ValuePtr, &teb, size );
            if (attr->Attributes[i].ReturnLength) *attr->Attributes[i].ReturnLength = size;
        }
        else if (attr->Attributes[i].Attribute == PS_ATTRIBUTE_GROUP_AFFINITY)
        {
            GROUP_AFFINITY *aff = attr->Attributes[i].ValuePtr;
            status = NtSetInformationThread( thread, ThreadGroupInformation, aff, sizeof(*aff) );
            if (status) break;
        }
    }

    if (status)
    {
        NtTerminateThread( thread, status );
        NtClose( thread );
    }
    return status;
}

/***********************************************************************
 *              NtCreateThread   (NTDLL.@)
 */
NTSTATUS WINAPI NtCreateThread( HANDLE *handle, ACCESS_MASK access, OBJECT_ATTRIBUTES *attr,
                                HANDLE process, CLIENT_ID *id, CONTEXT *ctx, INITIAL_TEB *teb,
                                BOOLEAN suspended )
{
    FIXME( "%p %d %p %p %p %p %p %d, stub!\n",
           handle, access, attr, process, id, ctx, teb, suspended );
    return STATUS_NOT_IMPLEMENTED;
}

/***********************************************************************
 *              NtCreateThreadEx   (NTDLL.@)
 */
NTSTATUS WINAPI NtCreateThreadEx( HANDLE *handle, ACCESS_MASK access, OBJECT_ATTRIBUTES *attr,
                                  HANDLE process, PRTL_THREAD_START_ROUTINE start, void *param,
                                  ULONG flags, ULONG_PTR zero_bits, SIZE_T stack_commit,
                                  SIZE_T stack_reserve, PS_ATTRIBUTE_LIST *attr_list )
{
    static const ULONG supported_flags = THREAD_CREATE_FLAGS_CREATE_SUSPENDED | THREAD_CREATE_FLAGS_SKIP_THREAD_ATTACH |
                                         THREAD_CREATE_FLAGS_HIDE_FROM_DEBUGGER | THREAD_CREATE_FLAGS_SKIP_LOADER_INIT |
                                         THREAD_CREATE_FLAGS_BYPASS_PROCESS_FREEZE;
    struct thread_data *data;
    TEB *teb;
    WOW_TEB *wow_teb;
    unsigned int status;

    if (flags & ~supported_flags)
        FIXME( "Unsupported flags %#x.\n", flags );

    if (zero_bits > 21 && zero_bits < 32) return STATUS_INVALID_PARAMETER_3;
#ifndef _WIN64
    if (!is_old_wow64() && zero_bits >= 32) return STATUS_INVALID_PARAMETER_3;
#endif

    if (process != NtCurrentProcess())
    {
        union apc_call call;
        union apc_result result;

        memset( &call, 0, sizeof(call) );

        call.create_thread.type      = APC_CREATE_THREAD;
        call.create_thread.flags     = flags;
        call.create_thread.func      = wine_server_client_ptr( start );
        call.create_thread.arg       = wine_server_client_ptr( param );
        call.create_thread.zero_bits = zero_bits;
        call.create_thread.reserve   = stack_reserve;
        call.create_thread.commit    = stack_commit;
        status = server_queue_process_apc( process, &call, &result );
        if (status != STATUS_SUCCESS) return status;

        if (!(status = result.create_thread.status))
        {
            CLIENT_ID client_id = make_client_id( result.create_thread.pid, result.create_thread.tid );
            TEB *teb = wine_server_get_ptr( result.create_thread.teb );
            *handle = wine_server_ptr_handle( result.create_thread.handle );
            if (attr_list) status = update_attr_list( attr_list, *handle, &client_id, teb );
        }
        return status;
    }

    if (!access) access = THREAD_ALL_ACCESS;

    if ((status = create_server_thread( handle, &data, access, attr, start, param, flags, FALSE )))
        return status;

    if ((status = virtual_alloc_teb( data ))) goto done;
    teb = data->teb;

    if ((status = init_thread_stack( teb, get_zero_bits_limit( zero_bits ), stack_reserve, stack_commit )))
        goto done;
    data->igx_stack_low = teb->DeallocationStack;
    data->igx_stack_high = teb->Tib.StackBase;

    teb->SkipThreadAttach = !!(flags & THREAD_CREATE_FLAGS_SKIP_THREAD_ATTACH);
    teb->SkipLoaderInit = !!(flags & THREAD_CREATE_FLAGS_SKIP_LOADER_INIT);
    if ((wow_teb = get_wow_teb( teb )))
    {
        wow_teb->SkipThreadAttach = teb->SkipThreadAttach;
        wow_teb->SkipLoaderInit = teb->SkipLoaderInit;
        data->igx_wow_stack_low = wow_teb->DeallocationStack;
        data->igx_wow_stack_high = wow_teb->Tib.StackBase;
    }

    status = spawn_thread( data );

done:
    if (status)
    {
        NtClose( *handle );
        close( data->request_fd );
        virtual_free_thread_data( data );
        return status;
    }
    if (attr_list) status = update_attr_list( attr_list, *handle, &teb->ClientId, teb );
    return status;
}


/***********************************************************************
 *              PsCreateSystemThread   (ntdll.so)
 */
NTSTATUS WINAPI PsCreateSystemThread( HANDLE *handle, ACCESS_MASK access, OBJECT_ATTRIBUTES *attr,
                                      HANDLE process, CLIENT_ID *id, PKSTART_ROUTINE start, void *param )
{
    struct thread_data *data;
    NTSTATUS status;
    ULONG flags = THREAD_CREATE_FLAGS_BYPASS_PROCESS_FREEZE;

    if ((status = create_server_thread( handle, &data, access, attr, start, param, flags, TRUE )))
        return status;

    if ((status = spawn_thread( data )))
    {
        NtClose( *handle );
        virtual_free_thread_data( data );
        return status;
    }

    if (id) *id = make_client_id( pid, data->tid );
    return status;
}


/***********************************************************************
 *           abort_thread
 */
static void *igx_prev_thread_data;

static int igx_thread_reclaim(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv( "IGAMECX_THREAD_RECLAIM" ); on = !(e && e[0] == '0'); }
    return on;
}

static void igx_retire_thread_data(void)
{
    struct thread_data *data;

    if ((data = InterlockedExchangePointer( &igx_prev_thread_data, get_thread_data() )))
    {
        if (data->pthread_id)
        {
            pthread_join( data->pthread_id, NULL );
            if (data->igx_killed) igx_virtual_free_killed_thread_data( data );
            else virtual_free_thread_data( data );
        }
    }
}

void DECLSPEC_NORETURN igx_slot_exit_thread( int status )
{
    pthread_sigmask( SIG_BLOCK, &server_block_set, NULL );
    get_thread_data()->igx_ending = 1;
    get_thread_data()->igx_hook_zone = NULL;
    igx_release_held_sections();
    igx_retire_thread_data();
    pthread_exit_wrapper( status );
}

void abort_thread( int status )
{
    IGX_EXITDBG( "abort_thread", status, 0 );
#if defined(__aarch64__) && defined(__APPLE__)
    igx_park_leave();
#endif
    pthread_sigmask( SIG_BLOCK, &server_block_set, NULL );
    get_thread_data()->igx_ending = 1;
    get_thread_data()->igx_hook_zone = NULL;
    igx_release_held_sections();
    if (InterlockedDecrement( &nb_threads ) <= 0) abort_process( status );
    if (igx_thread_reclaim()) { get_thread_data()->igx_killed = 1; igx_retire_thread_data(); }
    pthread_exit_wrapper( status );
}


/***********************************************************************
 *           abort_process
 */
void abort_process( int status )
{
    { struct thread_data *zd = get_thread_data(); if (zd) zd->igx_hook_zone = NULL; }
    { extern void igx_host_guest_exit( int status ); igx_host_guest_exit( get_unix_exit_code( status )); }
    _exit( get_unix_exit_code( status ));
}


/***********************************************************************
 *           exit_thread
 */
static DECLSPEC_NORETURN void exit_thread( int status )
{
    IGX_EXITDBG( "exit_thread", status, 0 );
    pthread_sigmask( SIG_BLOCK, &server_block_set, NULL );
    get_thread_data()->igx_ending = 1;
    get_thread_data()->igx_hook_zone = NULL;

    if (InterlockedDecrement( &nb_threads ) <= 0) exit_process( status );

    igx_retire_thread_data();
    pthread_exit_wrapper( status );
}


/***********************************************************************
 *           exit_process
 */
void exit_process( int status )
{
    { struct thread_data *zd = get_thread_data(); if (zd) zd->igx_hook_zone = NULL; }
    pthread_sigmask( SIG_BLOCK, &server_block_set, NULL );
    process_exit_wrapper( get_unix_exit_code( status ));
}


/**********************************************************************
 *           wait_suspend
 *
 * Wait until the thread is no longer suspended.
 */
static int igx_ctx_trace_tc(void)
{
    static int t = -1;
    if (t < 0) { const char *e = getenv( "IGAMECX_CTX_TRACE" ); t = (e && *e == '1'); }
    return t;
}
static void igx_srvslot_log( const char *tag, const struct context_data *slot )
{
    char b[224];
    int n;
    if (slot->machine == IMAGE_FILE_MACHINE_ARM64)
    {
        unsigned int m = 0;
        int i;
        for (i = 0; i < 10; i++) if (!slot->integer.arm64_regs.x19[i]) m |= 1u << i;
        if (!slot->integer.arm64_regs.x19[10]) m |= 1u << 10;
        if (!slot->integer.arm64_regs.x19[11]) m |= 1u << 11;
        n = snprintf( b, sizeof(b), "[iGameCX CTX-SRV] %s tid=%04x m=arm64 f=0x%x zmask=0x%03x pc=%llx sp=%llx\n",
                      tag, (unsigned)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread, slot->flags, m,
                      (unsigned long long)slot->ctl.arm64_regs.pc,
                      (unsigned long long)slot->ctl.arm64_regs.sp );
    }
    else
        n = snprintf( b, sizeof(b), "[iGameCX CTX-SRV] %s tid=%04x m=%04x f=0x%x rip=%llx rsp=%llx\n",
                      tag, (unsigned)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread, slot->machine, slot->flags,
                      (unsigned long long)slot->ctl.x86_64_regs.rip,
                      (unsigned long long)slot->ctl.x86_64_regs.rsp );
    if (n > 0) { if (n > (int)sizeof(b)) n = sizeof(b); write( 2, b, n ); }
}

static BOOL igx_susp_slot_changed( const struct context_data *a, const struct context_data *b )
{
    switch (a->machine)
    {
    case IMAGE_FILE_MACHINE_AMD64:
        return a->ctl.x86_64_regs.rip != b->ctl.x86_64_regs.rip || a->ctl.x86_64_regs.rsp != b->ctl.x86_64_regs.rsp ||
               a->ctl.x86_64_regs.flags != b->ctl.x86_64_regs.flags ||
               memcmp( &a->integer.x86_64_regs, &b->integer.x86_64_regs, sizeof(a->integer.x86_64_regs) ) ||
               memcmp( &a->fp.x86_64_regs, &b->fp.x86_64_regs, sizeof(a->fp.x86_64_regs) ) ||
               memcmp( &a->vector.ymm_regs, &b->vector.ymm_regs, sizeof(a->vector.ymm_regs) );
    case IMAGE_FILE_MACHINE_I386:
        return a->ctl.i386_regs.eip != b->ctl.i386_regs.eip || a->ctl.i386_regs.esp != b->ctl.i386_regs.esp ||
               a->ctl.i386_regs.ebp != b->ctl.i386_regs.ebp || a->ctl.i386_regs.eflags != b->ctl.i386_regs.eflags ||
               memcmp( &a->integer.i386_regs, &b->integer.i386_regs, sizeof(a->integer.i386_regs) ) ||
               memcmp( &a->fp.i386_regs, &b->fp.i386_regs, sizeof(a->fp.i386_regs) ) ||
               memcmp( &a->ext.i386_regs, &b->ext.i386_regs, sizeof(a->ext.i386_regs) ) ||
               memcmp( &a->vector.ymm_regs, &b->vector.ymm_regs, sizeof(a->vector.ymm_regs) );
    }
    return FALSE;
}

static void igx_susp_apply_slot( const struct context_data *slot, const struct context_data *deposited )
{
    extern int igx_susp_apply_amd64( const void *context, const UINT64 *ymm );
    extern int igx_susp_apply_state32( const void *st, const UINT64 *ymm );
    extern BOOL igx_amd64_xstate_offered(void);
    UINT64 ymm[32];

    memcpy( ymm, &slot->vector.ymm_regs, sizeof(ymm) );
    if (slot->machine == IMAGE_FILE_MACHINE_AMD64)
    {
        AMD64_CONTEXT c;

        memset( &c, 0, sizeof(c) );
        c.ContextFlags = CONTEXT_AMD64_CONTROL | CONTEXT_AMD64_INTEGER | CONTEXT_AMD64_FLOATING_POINT;
        if (context_from_server( &c, slot, IMAGE_FILE_MACHINE_AMD64 )) return;
        igx_susp_apply_amd64( &c, igx_amd64_xstate_offered() ? ymm : NULL );
    }
    else if (slot->machine == IMAGE_FILE_MACHINE_I386)
    {
        struct { UINT32 eax, ecx, edx, ebx, esp, ebp, esi, edi, eip, eflags, cs, ss, ds, es, fs, gs;
                 UINT64 mm[16], xmm[16]; UINT16 fcw, fsw; } st;
        extern int igx_wow64_capture_state32( void *st, UINT64 *ymm, BOOL *have_ymm );
        UINT64 cur_ymm[32];
        BOOL have_ymm;
        I386_CONTEXT c;
        unsigned int i;

        if (!igx_wow64_capture_state32( &st, cur_ymm, &have_ymm )) return;
        memset( &c, 0, sizeof(c) );
        c.ContextFlags = CONTEXT_I386_CONTROL | CONTEXT_I386_INTEGER | CONTEXT_I386_FLOATING_POINT | CONTEXT_I386_EXTENDED_REGISTERS;
        if (context_from_server( &c, slot, IMAGE_FILE_MACHINE_I386 )) return;
        st.eax = c.Eax; st.ecx = c.Ecx; st.edx = c.Edx; st.ebx = c.Ebx; st.esi = c.Esi; st.edi = c.Edi;
        st.esp = c.Esp; st.ebp = c.Ebp; st.eip = c.Eip; st.eflags = c.EFlags;
        if (memcmp( &slot->fp.i386_regs, &deposited->fp.i386_regs, sizeof(slot->fp.i386_regs) ))
        {
            st.fcw = c.FloatSave.ControlWord; st.fsw = c.FloatSave.StatusWord;
            for (i = 0; i < 8; i++) memcpy( &st.mm[2 * i], c.FloatSave.RegisterArea + 10 * i, 10 );
        }
        else
        {
            const XSAVE_FORMAT *fx = (const XSAVE_FORMAT *)c.ExtendedRegisters;

            st.fcw = fx->ControlWord; st.fsw = fx->StatusWord;
            for (i = 0; i < 8; i++) memcpy( &st.mm[2 * i], &fx->FloatRegisters[i], 10 );
        }
        memcpy( st.xmm, ((const XSAVE_FORMAT *)c.ExtendedRegisters)->XmmRegisters, sizeof(st.xmm) );
        igx_susp_apply_state32( &st, have_ymm ? ymm : NULL );
    }
}

struct igx_pend_ctx { volatile int valid; struct context_data ctx; UINT64 dep_rip; };
C_ASSERT( sizeof(struct igx_pend_ctx) <= IGX_PEND_CTX_SIZE );

void igx_susp_apply_pending( void *pend )
{
    extern int igx_susp_apply_amd64_sysexit( const void *context, const UINT64 *ymm, int rip_changed );
    extern BOOL igx_amd64_xstate_offered(void);
    struct igx_pend_ctx *p = pend;
    AMD64_CONTEXT c;
    UINT64 ymm[32];

    p->valid = 0;
    memcpy( ymm, &p->ctx.vector.ymm_regs, sizeof(ymm) );
    memset( &c, 0, sizeof(c) );
    c.ContextFlags = CONTEXT_AMD64_CONTROL | CONTEXT_AMD64_INTEGER | CONTEXT_AMD64_FLOATING_POINT;
    if (context_from_server( &c, &p->ctx, IMAGE_FILE_MACHINE_AMD64 )) return;
    igx_susp_apply_amd64_sysexit( &c, igx_amd64_xstate_offered() ? ymm : NULL, p->ctx.ctl.x86_64_regs.rip != p->dep_rip );
}

void wait_suspend( CONTEXT *context )
{
    int saved_errno = errno;
    struct context_data server_contexts[2];
    struct context_data deposited;
    const int exact = get_thread_data()->igx_susp_exact;
    BOOL have_deposit = FALSE;
    extern int igx_susp_sysexit_available(void);
    struct igx_pend_ctx *pend = exact != 1 && igx_susp_sysexit_available() ? get_thread_data()->igx_pend : NULL;
    BOOL have_cap64 = FALSE;

    contexts_to_server( server_contexts, context );
    if (igx_ctx_trace_tc())
    {
        igx_srvslot_log( "pre0", &server_contexts[0] );
        igx_srvslot_log( "pre1", &server_contexts[1] );
    }

    if (g_igx_fex_capture_ctx_fn && server_contexts[1].machine == IMAGE_FILE_MACHINE_AMD64)
    {
        AMD64_CONTEXT fex_ctx;
        int cap;
        memset( &fex_ctx, 0, sizeof(fex_ctx) );
#ifdef __aarch64__
        if (g_igx_fex_capture_host_ctx_fn && !exact)
        {
            uint64_t host_gprs[31];
            memcpy( host_gprs, context->X, sizeof(host_gprs) );
            cap = g_igx_fex_capture_host_ctx_fn( &fex_ctx, context->Pc, context->Cpsr,
                                               host_gprs, context->V );
        }
        else
#endif
            cap = g_igx_fex_capture_ctx_fn( &fex_ctx );
        if (cap)
        {
            fex_ctx.FltSave.MxCsr = fex_ctx.MxCsr;
            fex_ctx.FltSave.MxCsr_Mask = 0xffff;
            have_deposit = exact == 1;
            have_cap64 = TRUE;
            struct { AMD64_CONTEXT c; CONTEXT_EX ex; XSAVE_AREA_HEADER hdr; UINT64 ymm[32]; } x;
            extern int igx_amd64_get_ymm_high_current( UINT64 *ymm );
            const void *src = &fex_ctx;

            memset( &x, 0, sizeof(x) );
            if (igx_amd64_get_ymm_high_current( x.ymm ))
            {
                x.c = fex_ctx;
                x.c.ContextFlags |= CONTEXT_AMD64_XSTATE;
                x.ex.All.Offset = x.ex.Legacy.Offset = -(LONG)sizeof(x.c);
                x.ex.Legacy.Length = sizeof(x.c);
                x.ex.All.Length = sizeof(x);
                x.ex.XState.Offset = (BYTE *)&x.hdr - (BYTE *)&x.ex;
                x.ex.XState.Length = sizeof(x.hdr) + sizeof(x.ymm);
                x.hdr.Mask = 4;
                src = &x.c;
            }
            memset( &server_contexts[1], 0, sizeof(server_contexts[1]) );
            context_to_server( &server_contexts[1], IMAGE_FILE_MACHINE_AMD64,
                               src, IMAGE_FILE_MACHINE_AMD64 );
        }
        { static int t = -1; if (t < 0) { const char *e = getenv("IGAMECX_P6_119_REQ_TRACE"); t = (e && *e=='1'); }
          if (t) fprintf( stderr, "[iGameCX P6-119 cap] wait_suspend cap=%d fex_rip=0x%llx fex_rsp=0x%llx ctxflags=0x%x\n",
                          cap, (unsigned long long)fex_ctx.Rip, (unsigned long long)fex_ctx.Rsp,
                          (unsigned)fex_ctx.ContextFlags ); }
    }
    else if (server_contexts[1].machine == IMAGE_FILE_MACHINE_I386 && get_wow_context( context ))
    {
        struct { UINT32 eax, ecx, edx, ebx, esp, ebp, esi, edi, eip, eflags, cs, ss, ds, es, fs, gs;
                 UINT64 mm[16], xmm[16]; UINT16 fcw, fsw; } st;
#pragma pack(push,4)
        struct { I386_CONTEXT c; struct { LONG off, len; } all, legacy, xstate; XSAVE_AREA_HEADER hdr; UINT64 ymm[32]; } x;
#pragma pack(pop)
        extern int igx_wow64_capture_state32( void *st, UINT64 *ymm, BOOL *have_ymm );
        BOOL have_ymm;
        unsigned int i;

        memset( &x, 0, sizeof(x) );
        if (igx_wow64_capture_state32( &st, x.ymm, &have_ymm ))
        {
            XSAVE_FORMAT *fx = (XSAVE_FORMAT *)x.c.ExtendedRegisters;

            x.c = *(const I386_CONTEXT *)get_wow_context( context );
            fx = (XSAVE_FORMAT *)x.c.ExtendedRegisters;
            x.c.ContextFlags = CONTEXT_I386_ALL;
            x.c.Eax = st.eax; x.c.Ecx = st.ecx; x.c.Edx = st.edx; x.c.Ebx = st.ebx; x.c.Esi = st.esi; x.c.Edi = st.edi;
            x.c.Esp = st.esp; x.c.Ebp = st.ebp; x.c.Eip = st.eip; x.c.EFlags = st.eflags;
            x.c.FloatSave.ControlWord = fx->ControlWord = st.fcw;
            x.c.FloatSave.StatusWord = fx->StatusWord = st.fsw;
            for (i = 0; i < 8; i++)
            {
                memcpy( x.c.FloatSave.RegisterArea + 10 * i, &st.mm[2 * i], 10 );
                memset( &fx->FloatRegisters[i], 0, sizeof(fx->FloatRegisters[i]) );
                memcpy( &fx->FloatRegisters[i], &st.mm[2 * i], 10 );
            }
            memcpy( fx->XmmRegisters, st.xmm, sizeof(st.xmm) );
            if (have_ymm)
            {
                C_ASSERT( offsetof( typeof(x), all ) == sizeof(I386_CONTEXT) );
                x.c.ContextFlags |= CONTEXT_I386_XSTATE;
                x.all.off = x.legacy.off = -(LONG)sizeof(x.c);
                x.legacy.len = sizeof(x.c);
                x.all.len = sizeof(x);
                x.xstate.off = (BYTE *)&x.hdr - (BYTE *)&x.all;
                x.xstate.len = sizeof(x.hdr) + sizeof(x.ymm);
                x.hdr.Mask = 4;
            }
            memset( &server_contexts[1], 0, sizeof(server_contexts[1]) );
            context_to_server( &server_contexts[1], IMAGE_FILE_MACHINE_I386, &x.c, IMAGE_FILE_MACHINE_I386 );
            {
                extern int igx_wow64_thread_outside_run(void);
                have_deposit = exact == 1 || igx_wow64_thread_outside_run();
            }
        }
    }
    if (have_cap64 && pend && pend->valid)
    {
        server_contexts[1].ctl = pend->ctx.ctl;
        server_contexts[1].integer = pend->ctx.integer;
        server_contexts[1].fp = pend->ctx.fp;
        if (server_contexts[1].flags & SERVER_CTX_VECTOR_REGISTERS) server_contexts[1].vector = pend->ctx.vector;
    }
    if (have_deposit || (have_cap64 && pend)) deposited = server_contexts[1];
    /* wait with 0 timeout, will only return once the thread is no longer suspended */
    server_select( NULL, 0, SELECT_INTERRUPTIBLE, 0, server_contexts, NULL );
    if ((have_deposit || (have_cap64 && pend)) && server_contexts[1].machine == deposited.machine)
    {
        struct context_data merged = deposited;
        const struct context_data *got = &server_contexts[1];

        if (got->flags & SERVER_CTX_CONTROL) merged.ctl = got->ctl;
        if (got->flags & SERVER_CTX_INTEGER) merged.integer = got->integer;
        if (got->flags & SERVER_CTX_FLOATING_POINT) merged.fp = got->fp;
        if (got->flags & SERVER_CTX_EXTENDED_REGISTERS) merged.ext = got->ext;
        if (got->flags & SERVER_CTX_VECTOR_REGISTERS) merged.vector = got->vector;
        if (!igx_susp_slot_changed( &deposited, &merged )) ;
        else if (have_deposit) igx_susp_apply_slot( &merged, &deposited );
        else
        {
            if (!pend->valid) pend->dep_rip = deposited.ctl.x86_64_regs.rip;
            pend->ctx = merged;
            pend->valid = 1;
        }
    }
    if (igx_ctx_trace_tc())
    {
        igx_srvslot_log( "post0", &server_contexts[0] );
        igx_srvslot_log( "post1", &server_contexts[1] );
    }
    contexts_from_server( context, server_contexts );
    errno = saved_errno;
}


#ifdef __APPLE__
/**********************************************************************
 *           apple_spawn_main_thread
 */
NTSTATUS apple_spawn_main_thread( void )
{
    struct thread_data *data;
    HANDLE handle;
    NTSTATUS status;
    ULONG flags = THREAD_CREATE_FLAGS_BYPASS_PROCESS_FREEZE;
    CFRunLoopSourceContext context = { .perform = (void (*)(void *))server_init_thread };
    CFRunLoopSourceRef source;

    if ((status = create_server_thread( &handle, &data, THREAD_ALL_ACCESS, NULL, NULL, NULL, flags, TRUE )))
        return status;
    NtClose( handle );

    context.info = data;
    source = CFRunLoopSourceCreate( NULL, 0, &context );
    CFRunLoopAddSource( CFRunLoopGetMain(), source, kCFRunLoopCommonModes );
    CFRunLoopSourceSignal( source );
    CFRunLoopWakeUp( CFRunLoopGetMain() );
    CFRelease( source );
    return STATUS_SUCCESS;
}
#endif


/**********************************************************************
 *           send_debug_event
 *
 * Send an EXCEPTION_DEBUG_EVENT event to the debugger.
 */
static NTSTATUS send_debug_event_context( struct thread_data *data, EXCEPTION_RECORD *rec,
                                         CONTEXT *context, AMD64_CONTEXT *guest_context,
                                         BOOL first_chance, BOOL exception, UINT64 *guest_ymm )
{
    unsigned int ret;
    DWORD i;
    obj_handle_t handle = 0;
    client_ptr_t params[EXCEPTION_MAXIMUM_PARAMETERS];
    union select_op select_op;
    sigset_t old_set;

    if (!data->teb)
    {
        ERR_(seh)( "Exception %x in system thread at %p\n", rec->ExceptionCode, rec->ExceptionAddress );
        NtTerminateProcess( NtCurrentProcess(), rec->ExceptionCode );
    }

    if (!peb->BeingDebugged) return 0;  /* no debugger present */

    pthread_sigmask( SIG_BLOCK, &server_block_set, &old_set );

    for (i = 0; i < min( rec->NumberParameters, EXCEPTION_MAXIMUM_PARAMETERS ); i++)
        params[i] = rec->ExceptionInformation[i];

    SERVER_START_REQ( queue_exception_event )
    {
        req->first   = first_chance;
        req->code    = rec->ExceptionCode;
        req->flags   = rec->ExceptionFlags;
        req->record  = wine_server_client_ptr( rec->ExceptionRecord );
        req->address = wine_server_client_ptr( rec->ExceptionAddress );
        req->len     = i * sizeof(params[0]);
        wine_server_add_data( req, params, req->len );
        if (!(ret = wine_server_call( req ))) handle = reply->handle;
    }
    SERVER_END_REQ;

    if (handle)
    {
        struct context_data server_contexts[2];
        unsigned int select_status, required_flags = 0;

        select_op.wait.op = SELECT_WAIT;
        select_op.wait.handles[0] = handle;

        if (guest_context)
        {
            memset( server_contexts, 0, sizeof(server_contexts) );
            context_to_server( &server_contexts[0], IMAGE_FILE_MACHINE_AMD64,
                               guest_context, IMAGE_FILE_MACHINE_AMD64 );
            if (guest_ymm)
            {
                server_contexts[0].flags |= SERVER_CTX_VECTOR_REGISTERS;
                memcpy( &server_contexts[0].vector.ymm_regs, guest_ymm, sizeof(server_contexts[0].vector.ymm_regs) );
            }
            required_flags = server_contexts[0].flags & ~SERVER_CTX_EXEC_SPACE;
        }
        else contexts_to_server( server_contexts, context );
        server_contexts[0].flags |= SERVER_CTX_EXEC_SPACE;
        server_contexts[0].exec_space.space.space = exception ? EXEC_SPACE_EXCEPTION : EXEC_SPACE_SYSCALL;
        select_status = server_select( &select_op, offsetof( union select_op, wait.handles[1] ),
                                       SELECT_INTERRUPTIBLE, TIMEOUT_INFINITE, server_contexts, NULL );

        SERVER_START_REQ( get_exception_status )
        {
            req->handle = handle;
            ret = wine_server_call( req );
        }
        SERVER_END_REQ;
        if (guest_context && select_status != STATUS_WAIT_0) ret = select_status;
        if ((!guest_context && NT_SUCCESS(ret)) ||
            (guest_context && select_status == STATUS_WAIT_0 &&
             (ret == DBG_CONTINUE || ret == DBG_EXCEPTION_HANDLED || ret == DBG_EXCEPTION_NOT_HANDLED)))
        {
            if (guest_context)
            {
                const struct context_data *guest = NULL;
                for (i = 0; i < 2; ++i)
                    if (server_contexts[i].machine == IMAGE_FILE_MACHINE_AMD64)
                        guest = &server_contexts[i];
                struct context_data reply_ctx;
                unsigned int extra = guest ? guest->flags & ~(required_flags | SERVER_CTX_EXEC_SPACE) : 0;

                if (guest && extra && !(extra & ~(SERVER_CTX_DEBUG_REGISTERS | SERVER_CTX_SEGMENTS)))
                {
                    static const char zero[sizeof(guest->debug) > sizeof(guest->seg) ? sizeof(guest->debug) : sizeof(guest->seg)];
                    if ((!(extra & SERVER_CTX_DEBUG_REGISTERS) || !memcmp( &guest->debug, zero, sizeof(guest->debug) )) &&
                        (!(extra & SERVER_CTX_SEGMENTS) || !memcmp( &guest->seg, zero, sizeof(guest->seg) )))
                    {
                        reply_ctx = *guest;
                        reply_ctx.flags &= ~extra;
                        guest = &reply_ctx;
                    }
                }
                if (!guest || (guest->flags & ~(required_flags | SERVER_CTX_EXEC_SPACE)))
                {
                    ERR_(seh)( "iGameCX: context returned by the debugger refused: groups %#x, sent %#x\n",
                               guest ? guest->flags : ~0u, required_flags );
                    ret = STATUS_INVALID_PARAMETER;
                }
                else
                {
                    NTSTATUS converted = context_from_server( guest_context, guest,
                                                              IMAGE_FILE_MACHINE_AMD64 );
                    if (converted) ret = converted;
                    else if (guest_ymm && (guest->flags & SERVER_CTX_VECTOR_REGISTERS))
                        memcpy( guest_ymm, &guest->vector.ymm_regs, sizeof(guest->vector.ymm_regs) );
                }
            }
            else contexts_from_server( context, server_contexts );
        }
    }

    pthread_sigmask( SIG_SETMASK, &old_set, NULL );
    return ret;
}

NTSTATUS send_debug_event( struct thread_data *data, EXCEPTION_RECORD *rec,
                           CONTEXT *context, BOOL first_chance )
{
    return send_debug_event_context( data, rec, context, NULL, first_chance, TRUE, NULL );
}

NTSTATUS igx_send_debug_event_amd64( EXCEPTION_RECORD *rec, AMD64_CONTEXT *context,
                                   BOOL first_chance, UINT64 *ymm )
{
    return send_debug_event_context( get_thread_data(), rec, NULL, context, first_chance, TRUE, ymm );
}


/*******************************************************************
 *		NtRaiseException (NTDLL.@)
 */
NTSTATUS WINAPI NtRaiseException( EXCEPTION_RECORD *rec, CONTEXT *context, BOOL first_chance )
{
    struct thread_data *data = get_thread_data();
    if (!first_chance)
    {
        FILE *stream = igx_role_census_private_stream();
        if (stream)
        {
            AMD64_CONTEXT guest = {0};
            MEMORY_IMAGE_INFORMATION guest_image = {0};
            if (g_igx_fex_capture_ctx_fn) g_igx_fex_capture_ctx_fn( &guest );
            if (guest.Rip && NtQueryVirtualMemory( GetCurrentProcess(), (void *)(ULONG_PTR)guest.Rip,
                    MemoryImageInformation, &guest_image, sizeof(guest_image), NULL ))
                memset( &guest_image, 0, sizeof(guest_image) );
            fprintf( stream, "[igx-role-v1] phase=exception-unhandled host-pid=%u wine-pid=%u code=%08x flags=%08x pc=%016llx address=%016llx guest-state-pc=%016llx image-base=%016llx image-size=%016llx\n",
                     (unsigned int)getpid(),
                     (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                     (unsigned int)rec->ExceptionCode, (unsigned int)rec->ExceptionFlags,
                     (unsigned long long)context->Pc,
                     (unsigned long long)(ULONG_PTR)rec->ExceptionAddress,
                     (unsigned long long)guest.Rip,
                     (unsigned long long)(ULONG_PTR)guest_image.ImageBase,
                     (unsigned long long)guest_image.SizeOfImage );
#ifdef __APPLE__
            if (rec->ExceptionCode == STATUS_ILLEGAL_INSTRUCTION && guest.Rip &&
                guest_image.ImageBase && guest_image.SizeOfImage >= 8 &&
                guest.Rip >= (ULONG_PTR)guest_image.ImageBase &&
                guest.Rip - (ULONG_PTR)guest_image.ImageBase <= guest_image.SizeOfImage - 8)
            {
                unsigned char bytes[8] = {0};
                vm_size_t copied = 0;
                if (vm_read_overwrite( mach_task_self(), (vm_address_t)guest.Rip, sizeof(bytes),
                                        (vm_address_t)bytes, &copied ) == KERN_SUCCESS &&
                    copied == sizeof(bytes) && (stream = igx_role_census_private_stream()))
                    fprintf( stream, "[igx-role-v1] phase=exception-guest-bytes host-pid=%u wine-pid=%u bytes=%02x%02x%02x%02x%02x%02x%02x%02x\n",
                             (unsigned int)getpid(),
                             (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                             bytes[0], bytes[1], bytes[2], bytes[3],
                             bytes[4], bytes[5], bytes[6], bytes[7] );
            }
            if ((stream = igx_role_census_private_stream()))
            {
                const char *access = "unknown", *capture = "unavailable";
                AMD64_CONTEXT interrupted = {0};
                int captured = 0;
                if (rec->ExceptionCode == STATUS_ACCESS_VIOLATION && rec->NumberParameters >= 2)
                {
                    if (rec->ExceptionInformation[0] == EXCEPTION_READ_FAULT) access = "read";
                    else if (rec->ExceptionInformation[0] == EXCEPTION_WRITE_FAULT) access = "write";
                    else if (rec->ExceptionInformation[0] == EXCEPTION_EXECUTE_FAULT) access = "execute";
                }
#ifdef __aarch64__
                if (g_igx_fex_capture_host_ctx_fn)
                {
                    uint64_t host_gprs[31];
                    memcpy( host_gprs, context->X, sizeof(host_gprs) );
                    captured = g_igx_fex_capture_host_ctx_fn( &interrupted, context->Pc,
                                                           context->Cpsr, host_gprs, context->V );
                }
#endif
                if (captured == 2) capture = "jit";
                else if (captured == 1) capture = "saved";
                fprintf( stream, "[igx-role-v1] phase=exception-access host-pid=%u wine-pid=%u access=%s capture=%s\n",
                         (unsigned int)getpid(), (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                         access, capture );
            }
            if ((stream = igx_role_census_private_stream()))
            {
                Dl_info native = {0};
                const char *module = "unknown";
                unsigned long long offset = 0;
                if (dladdr( (void *)(ULONG_PTR)context->Pc, &native ) && native.dli_fbase &&
                    context->Pc >= (ULONG_PTR)native.dli_fbase &&
                    context->Pc - (ULONG_PTR)native.dli_fbase < UINT32_MAX)
                {
                    module = igx_role_native_module( native.dli_fname );
                    if (strcmp( module, "unknown" )) offset = context->Pc - (ULONG_PTR)native.dli_fbase;
                }
                fprintf( stream, "[igx-role-v1] phase=exception-native host-pid=%u wine-pid=%u module=%s offset=%016llx\n",
                         (unsigned int)getpid(), (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                         module, offset );
            }
#ifdef __aarch64__
            if (rec->ExceptionCode == STATUS_ACCESS_VIOLATION && !context->Pc &&
                (stream = igx_role_census_private_stream()))
            {
                Dl_info caller = {0};
                const char *module = "unknown";
                unsigned long long offset = 0;
                ULONG_PTR lr = context->X[30];
                AMD64_CONTEXT callsite = {0};
                MEMORY_IMAGE_INFORMATION callsite_image = {0};
                const char *capture = "unavailable";
                int captured = 0;
                if (lr >= 4 && g_igx_fex_capture_host_ctx_fn)
                {
                    uint64_t host_gprs[31];
                    memcpy( host_gprs, context->X, sizeof(host_gprs) );
                    captured = g_igx_fex_capture_host_ctx_fn( &callsite, lr - 4,
                                                             context->Cpsr, host_gprs, context->V );
                    if (captured == 2) capture = "jit";
                    else if (captured == 1) capture = "saved";
                }
                if (callsite.Rip && NtQueryVirtualMemory( GetCurrentProcess(),
                        (void *)(ULONG_PTR)callsite.Rip, MemoryImageInformation,
                        &callsite_image, sizeof(callsite_image), NULL ))
                    memset( &callsite_image, 0, sizeof(callsite_image) );
                if (dladdr( (void *)lr, &caller ) && caller.dli_fbase &&
                    lr >= (ULONG_PTR)caller.dli_fbase &&
                    lr - (ULONG_PTR)caller.dli_fbase < UINT32_MAX)
                {
                    module = igx_role_native_module( caller.dli_fname );
                    if (strcmp( module, "unknown" )) offset = lr - (ULONG_PTR)caller.dli_fbase;
                }
                fprintf( stream, "[igx-role-v1] phase=exception-host-lr host-pid=%u wine-pid=%u lr=%016llx module=%s offset=%016llx capture=%s guest-pc=%016llx image-base=%016llx image-size=%016llx\n",
                         (unsigned int)getpid(), (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                         (unsigned long long)lr, module, offset, capture,
                         (unsigned long long)callsite.Rip,
                         (unsigned long long)(ULONG_PTR)callsite_image.ImageBase,
                         (unsigned long long)callsite_image.SizeOfImage );
                if (captured == 2 && callsite_image.ImageBase &&
                    callsite_image.SizeOfImage >= 16 &&
                    callsite.Rip >= (ULONG_PTR)callsite_image.ImageBase &&
                    callsite.Rip - (ULONG_PTR)callsite_image.ImageBase <= callsite_image.SizeOfImage - 16)
                {
                    unsigned char bytes[16] = {0};
                    vm_size_t copied = 0;
                    if (vm_read_overwrite( mach_task_self(), (vm_address_t)callsite.Rip,
                                            sizeof(bytes), (vm_address_t)bytes, &copied ) == KERN_SUCCESS &&
                        copied == sizeof(bytes) && (stream = igx_role_census_private_stream()))
                    {
                        unsigned int i;
                        fprintf( stream, "[igx-role-v1] phase=exception-callsite-bytes host-pid=%u wine-pid=%u bytes=",
                                 (unsigned int)getpid(),
                                 (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess );
                        for (i = 0; i < sizeof(bytes); ++i) fprintf( stream, "%02x", bytes[i] );
                        fputc( '\n', stream );
                    }
                    if (callsite_image.SizeOfImage >= 128 &&
                        callsite.Rip - (ULONG_PTR)callsite_image.ImageBase >= 48 &&
                        callsite.Rip - (ULONG_PTR)callsite_image.ImageBase <= callsite_image.SizeOfImage - 80 &&
                        bytes[0] == 0xff && bytes[1] == 0x15)
                    {
                        unsigned char code[128] = {0}, slots[64] = {0};
                        int32_t displacement;
                        ULONG_PTR target;
                        vm_size_t code_copied = 0, slots_copied = 0;
                        memcpy( &displacement, bytes + 2, sizeof(displacement) );
                        target = callsite.Rip + 6 + displacement;
                        if (target >= (ULONG_PTR)callsite_image.ImageBase + 32 &&
                            target - (ULONG_PTR)callsite_image.ImageBase <= callsite_image.SizeOfImage - 32 &&
                            vm_read_overwrite( mach_task_self(), (vm_address_t)(callsite.Rip - 48),
                                               sizeof(code), (vm_address_t)code, &code_copied ) == KERN_SUCCESS &&
                            code_copied == sizeof(code) &&
                            vm_read_overwrite( mach_task_self(), (vm_address_t)(target - 32),
                                               sizeof(slots), (vm_address_t)slots, &slots_copied ) == KERN_SUCCESS &&
                            slots_copied == sizeof(slots))
                        {
                            unsigned int i;
                            if ((stream = igx_role_census_private_stream()))
                            {
                                fprintf( stream, "[igx-role-v1] phase=exception-indirect-code host-pid=%u wine-pid=%u bytes=",
                                         (unsigned int)getpid(),
                                         (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess );
                                for (i = 0; i < sizeof(code); ++i) fprintf( stream, "%02x", code[i] );
                                fputc( '\n', stream );
                            }
                            if ((stream = igx_role_census_private_stream()))
                            {
                                fprintf( stream, "[igx-role-v1] phase=exception-indirect-slots host-pid=%u wine-pid=%u target-rva=%08llx bytes=",
                                         (unsigned int)getpid(),
                                         (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                                         (unsigned long long)(target - (ULONG_PTR)callsite_image.ImageBase) );
                                for (i = 0; i < sizeof(slots); ++i) fprintf( stream, "%02x", slots[i] );
                                fputc( '\n', stream );
                            }
                            {
                                ULONG_PTR neighbor = 0;
                                MEMORY_IMAGE_INFORMATION neighbor_image = {0};
                                const char *kind = "other";
                                unsigned long long image_size = 0, image_rva = 0;
                                memcpy( &neighbor, slots + 24, sizeof(neighbor) );
                                if (neighbor && !NtQueryVirtualMemory( GetCurrentProcess(), (void *)neighbor,
                                        MemoryImageInformation, &neighbor_image,
                                        sizeof(neighbor_image), NULL ) &&
                                    neighbor_image.ImageBase &&
                                    neighbor >= (ULONG_PTR)neighbor_image.ImageBase &&
                                    neighbor - (ULONG_PTR)neighbor_image.ImageBase < neighbor_image.SizeOfImage)
                                {
                                    kind = "image";
                                    image_size = neighbor_image.SizeOfImage;
                                    image_rva = neighbor - (ULONG_PTR)neighbor_image.ImageBase;
                                }
                                if ((stream = igx_role_census_private_stream()))
                                    fprintf( stream, "[igx-role-v1] phase=exception-indirect-neighbor host-pid=%u wine-pid=%u slot-offset=-8 kind=%s image-size=%016llx image-rva=%016llx\n",
                                             (unsigned int)getpid(),
                                             (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess,
                                             kind, image_size, image_rva );
                            }
                        }
                    }
                }
            }
#endif
#endif
        }
    }
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
    if (!first_chance &&
        main_image_info.Machine == IMAGE_FILE_MACHINE_AMD64 &&
        (rec->ExceptionFlags & EXCEPTION_STACK_INVALID))
    {
        unsigned ec = (unsigned)rec->ExceptionCode;
        int rpc_recoverable =
            ec == 0x6BAu || ec == 0x6BEu || ec == 0x6BFu || ec == 0x6C0u ||
            ec == 0x6C5u || ec == 0x6E2u ||
            ec == 0xC002001Au || ec == 0xC002001Bu ||
            ec == 0xC0020017u ;
        if (rpc_recoverable && getenv( "IGAMECX_RPC_LET_PROPAGATE" ))
        {
            fprintf( stderr,
                     "[iGameCX P6-7 H1] AMD64 main image RPC-recoverable exception "
                     "code=0x%x — NOT safe-terminating; letting NtRaiseException "
                     "default path run so the exception can propagate normally.\n",
                     ec );

            if (getenv( "IGAMECX_RPC_RING_DUMP" ))
            {
                extern void igamecx_dump_syscall_ring( const char * );
                char tag[64];
                snprintf( tag, sizeof(tag), "rpc-recoverable code=0x%x", ec );
                igamecx_dump_syscall_ring( tag );
            }

        }
        else
        {
        fprintf( stderr,
                 "[iGameCX P4-6.3] AMD64 main image second-chance with STACK_INVALID "
                 "— safe terminate (host SEH cannot unwind FEX JIT frames; underlying "
                 "heap-corruption race documented in P4-6.3 report). "
                 "code=0x%x addr=%p\n",
                 (unsigned)rec->ExceptionCode, rec->ExceptionAddress );
#if defined(__APPLE__) && (TARGET_OS_IPHONE || defined(IGAMECX_MACOS_NATIVE))
        {
            uintptr_t host_pc = (uintptr_t)rec->ExceptionAddress;
            const char *bucket = "unknown";
            if (host_pc >= 0x180000000ULL && host_pc < 0x1e5934000ULL)
                bucket = "dyld-shared-cache-TEXT (libsystem_malloc)";
            else if (host_pc >= 0x100000000ULL && host_pc < 0x130000000ULL)
                bucket = "FEX/Wine reserved (0x100M-0x130M)";
            else if (host_pc >= 0x6ffff0000000ULL && host_pc < 0x700000000000ULL)
                bucket = "guest PE mapping (top of VA)";
            fprintf( stderr,
                     "[iGameCX P4-6.3 PROBE] host_pc=0x%llx -> %s\n",
                     (unsigned long long)host_pc, bucket );
            if (host_pc >= 16)
            {
                unsigned char buf[32];
                uintptr_t start = (host_pc & ~3ULL) - 16;
                memcpy( buf, (const void *)start, sizeof(buf) );
                fprintf( stderr, "[iGameCX P4-6.3 PROBE] host_pc_bytes @0x%llx (pc=0x%llx):",
                         (unsigned long long)start, (unsigned long long)host_pc );
                for (size_t i = 0; i < sizeof(buf); i++)
                {
                    if ((unsigned long long)(start + i) == host_pc) fprintf( stderr, " >>" );
                    fprintf( stderr, " %02x", buf[i] );
                }
                fprintf( stderr, "\n" );
                fprintf( stderr, "[iGameCX P4-6.3 PROBE] host_pc_words:" );
                for (size_t i = 0; i + 4 <= sizeof(buf); i += 4)
                {
                    uint32_t w = buf[i] | (buf[i+1]<<8) | (buf[i+2]<<16) | (buf[i+3]<<24);
                    if ((unsigned long long)(start + i) == host_pc) fprintf( stderr, " >>" );
                    fprintf( stderr, " 0x%08x", w );
                }
                fprintf( stderr, "\n" );
            }
            extern void (*g_fex_dump_guest_state_fn)(const char *);
            if (g_fex_dump_guest_state_fn)
                g_fex_dump_guest_state_fn( "p4-6-3-safe-term" );
            extern void igamecx_dump_syscall_ring( const char * );
            igamecx_dump_syscall_ring( "nt-raise-safe-term" );
            extern void igamecx_dump_malloc_ring( const char * );
            igamecx_dump_malloc_ring( "nt-raise-safe-term" );
            extern void igamecx_dump_vm_map_ext( const char * );
            igamecx_dump_vm_map_ext( "nt-raise-safe-term" );
        }
#endif
        _exit( (int)rec->ExceptionCode );
        }
    }
#endif

    NTSTATUS status = send_debug_event( data, rec, context, first_chance );

    if (status == DBG_CONTINUE || status == DBG_EXCEPTION_HANDLED)
        return NtContinue( context, FALSE );

    if (first_chance) return call_user_exception_dispatcher( data, rec, context );

    if (rec->ExceptionFlags & EXCEPTION_STACK_INVALID)
    {
        void (*dump)( const char * ) = dlsym( RTLD_DEFAULT, "igamecx_fex_dump_current_guest_state" );
        {
            static int once = -1;
            if (once < 0) once = getenv( "IGAMECX_HOST_FAULT_TRACE" ) ? 0 : 1;
            if (!once++)
            {
                void *bt[24];
                int n = backtrace( bt, 24 );
                fprintf( stderr, "[iGameCX P6-155] undispatchable exception: raiser Pc=%p Sp=%p Lr=%p x0=%p x1=%p flags=%#x\n",
                         (void *)context->Pc, (void *)context->Sp, (void *)context->X[30],
                         (void *)context->X[0], (void *)context->X[1],
                         (unsigned)rec->ExceptionFlags );
                fprintf( stderr, "[iGameCX P6-155] undispatchable exception raised from:\n" );
                backtrace_symbols_fd( bt, n, 2 );
            }
        }
        ERR_(seh)("Exception frame is not in stack limits => unable to dispatch exception. "
                  "code=%x addr=%p info0=%p info1=%p\n",
                  (unsigned)rec->ExceptionCode, rec->ExceptionAddress,
                  (void *)(rec->NumberParameters >= 1 ? rec->ExceptionInformation[0] : 0),
                  (void *)(rec->NumberParameters >= 2 ? rec->ExceptionInformation[1] : 0) );
        if (dump) dump( "P6-155 undispatchable exception" );
    }
    else if (rec->ExceptionCode == STATUS_NONCONTINUABLE_EXCEPTION)
        ERR_(seh)("Process attempted to continue execution after noncontinuable exception.\n");
    else
        ERR_(seh)("Unhandled exception code %x flags %x addr %p\n",
                  rec->ExceptionCode, rec->ExceptionFlags, rec->ExceptionAddress );

    NtTerminateProcess( NtCurrentProcess(), rec->ExceptionCode );
    return STATUS_SUCCESS;
}


/**********************************************************************
 *           NtCurrentTeb   (NTDLL.@)
 */
TEB * WINAPI NtCurrentTeb(void)
{
    struct thread_data *data = get_thread_data();
    return data ? data->teb : NULL;
}


/***********************************************************************
 *              NtOpenThread   (NTDLL.@)
 */
NTSTATUS WINAPI NtOpenThread( HANDLE *handle, ACCESS_MASK access,
                              const OBJECT_ATTRIBUTES *attr, const CLIENT_ID *id )
{
    unsigned int ret;

    *handle = 0;

    SERVER_START_REQ( open_thread )
    {
        req->tid        = HandleToULong(id->UniqueThread);
        req->access     = access;
        req->attributes = attr ? attr->Attributes : 0;
        ret = wine_server_call( req );
        *handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtSuspendThread   (NTDLL.@)
 */
NTSTATUS WINAPI NtSuspendThread( HANDLE handle, ULONG *count )
{
    unsigned int ret;

    {
        static int dis = -1;
        if (dis < 0) { const char *e = getenv( "IGAMECX_DISABLE_THREAD_SUSPEND" ); dis = (e && e[0] == '1') ? 1 : 0; }
        if (dis) { if (count) *count = 0; return STATUS_ACCESS_DENIED; }
    }

    SERVER_START_REQ( suspend_thread )
    {
        req->handle = wine_server_obj_handle( handle );
        if (!(ret = wine_server_call( req )))
        {
            if (count) *count = reply->count;
        }
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtResumeThread   (NTDLL.@)
 */
NTSTATUS WINAPI NtResumeThread( HANDLE handle, ULONG *count )
{
    unsigned int ret;

    SERVER_START_REQ( resume_thread )
    {
        req->handle = wine_server_obj_handle( handle );
        if (!(ret = wine_server_call( req )))
        {
            if (count) *count = reply->count;
        }
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtAlertResumeThread   (NTDLL.@)
 */
NTSTATUS WINAPI NtAlertResumeThread( HANDLE handle, ULONG *count )
{
    FIXME( "stub: should alert thread %p\n", handle );
    return NtResumeThread( handle, count );
}


/******************************************************************************
 *              NtAlertThread   (NTDLL.@)
 */
NTSTATUS WINAPI NtAlertThread( HANDLE handle )
{
    FIXME( "stub: %p\n", handle );
    return STATUS_NOT_IMPLEMENTED;
}


/******************************************************************************
 *              NtTerminateThread  (NTDLL.@)
 */
NTSTATUS WINAPI NtTerminateThread( HANDLE handle, LONG exit_code )
{
    unsigned int ret;
    BOOL self;

    SERVER_START_REQ( terminate_thread )
    {
        req->handle    = wine_server_obj_handle( handle );
        req->exit_code = exit_code;
        ret = wine_server_call( req );
        self = !ret && reply->self;
    }
    SERVER_END_REQ;

    if (self)
    {
        server_select( NULL, 0, SELECT_INTERRUPTIBLE, 0, NULL, NULL );
        exit_thread( exit_code );
    }
    return ret;
}


/******************************************************************************
 *              PsTerminateSystemThread  (ntdll.so)
 */
NTSTATUS WINAPI PsTerminateSystemThread( NTSTATUS exit_code )
{
    for (;;) exit_thread( exit_code );
}


/******************************************************************************
 *              NtQueueApcThreadEx2  (NTDLL.@)
 */
NTSTATUS WINAPI NtQueueApcThreadEx2( HANDLE handle, HANDLE reserve_handle, ULONG flags,
                                     PNTAPCFUNC func, ULONG_PTR arg1, ULONG_PTR arg2, ULONG_PTR arg3 )
{
    unsigned int ret;
    union apc_call call;

    TRACE( "%p %p %#x %p %p %p %p.\n", handle, reserve_handle, flags, func, (void *)arg1, (void *)arg2, (void *)arg3 );

    SERVER_START_REQ( queue_apc )
    {
        req->handle = wine_server_obj_handle( handle );
        req->reserve_handle = wine_server_obj_handle( reserve_handle );
        if (func)
        {
            call.type         = APC_USER;
            call.user.func    = wine_server_client_ptr( func );
            call.user.flags = 0;
            if (flags & QUEUE_USER_APC_FLAGS_SPECIAL_USER_APC) call.user.flags |= SERVER_USER_APC_SPECIAL;
            if (flags & QUEUE_USER_APC_CALLBACK_DATA_CONTEXT) call.user.flags |= SERVER_USER_APC_CALLBACK_DATA_CONTEXT;
            call.user.args[0] = arg1;
            call.user.args[1] = arg2;
            call.user.args[2] = arg3;
            wine_server_add_data( req, &call, sizeof(call) );
        }
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtQueueApcThreadEx  (NTDLL.@)
 */
NTSTATUS WINAPI NtQueueApcThreadEx( HANDLE handle, HANDLE reserve_handle, PNTAPCFUNC func,
                                    ULONG_PTR arg1, ULONG_PTR arg2, ULONG_PTR arg3 )
{
    ULONG flags = 0;

    flags = (ULONG_PTR)reserve_handle & (ULONG_PTR)3;
    reserve_handle = (HANDLE)((ULONG_PTR)reserve_handle & ~(ULONG_PTR)3);
    return NtQueueApcThreadEx2( handle, reserve_handle, flags, func, arg1, arg2, arg3 );
}


/******************************************************************************
 *              NtQueueApcThread  (NTDLL.@)
 */
NTSTATUS WINAPI NtQueueApcThread( HANDLE handle, PNTAPCFUNC func, ULONG_PTR arg1,
                                  ULONG_PTR arg2, ULONG_PTR arg3 )
{
    return NtQueueApcThreadEx2( handle, NULL, QUEUE_USER_APC_FLAGS_NONE, func, arg1, arg2, arg3 );
}


/***********************************************************************
 *              set_thread_context
 */
NTSTATUS set_thread_context( HANDLE handle, const void *context, BOOL *self, USHORT machine )
{
    struct context_data server_contexts[2];
    unsigned int count = 0;
    unsigned int ret;

    context_to_server( &server_contexts[count++], native_machine, context, machine );
    if (machine != native_machine)
        context_to_server( &server_contexts[count++], machine, context, machine );

    SERVER_START_REQ( set_thread_context )
    {
        req->handle  = wine_server_obj_handle( handle );
        req->native_flags = server_contexts[0].flags & get_native_context_flags( native_machine, machine );
        wine_server_add_data( req, server_contexts, count * sizeof(server_contexts[0]) );
        ret = wine_server_call( req );
        *self = reply->self;
    }
    SERVER_END_REQ;

    return ret;
}


/***********************************************************************
 *              get_thread_context
 */
NTSTATUS get_thread_context( HANDLE handle, void *context, BOOL *self, USHORT machine )
{
    unsigned int ret;
    HANDLE context_handle;
    struct context_data server_contexts[2];
    unsigned int count;
    unsigned int flags = get_server_context_flags( context, machine );

    SERVER_START_REQ( get_thread_context )
    {
        req->handle  = wine_server_obj_handle( handle );
        req->flags   = flags;
        req->machine = machine;
        req->native_flags = flags & get_native_context_flags( native_machine, machine );
        wine_server_set_reply( req, server_contexts, sizeof(server_contexts) );
        ret = wine_server_call( req );
        *self = reply->self;
        context_handle = wine_server_ptr_handle( reply->handle );
        count = wine_server_reply_size( reply ) / sizeof(server_contexts[0]);
    }
    SERVER_END_REQ;

    if (ret == STATUS_PENDING)
    {
        sigset_t sigset;

        NtWaitForSingleObject( context_handle, FALSE, NULL );

        server_enter_uninterrupted_section( &fd_cache_mutex, &sigset );

        /* remove the handle from the cache, get_thread_context will close it for us */
        close_inproc_sync( context_handle );

        SERVER_START_REQ( get_thread_context )
        {
            req->context = wine_server_obj_handle( context_handle );
            req->flags   = flags;
            req->machine = machine;
            req->native_flags = flags & get_native_context_flags( native_machine, machine );
            wine_server_set_reply( req, server_contexts, sizeof(server_contexts) );
            ret = server_call_unlocked( req );
            count = wine_server_reply_size( reply ) / sizeof(server_contexts[0]);
        }
        SERVER_END_REQ;

        server_leave_uninterrupted_section( &fd_cache_mutex, &sigset );
    }
    if (!ret && count)
    {
        ret = context_from_server( context, &server_contexts[0], machine );
        if (!ret && count > 1) ret = context_from_server( context, &server_contexts[1], machine );
    }
    return ret;
}


/***********************************************************************
 *              ntdll_set_exception_jmp_buf
 */
void ntdll_set_exception_jmp_buf( jmp_buf jmp )
{
    struct thread_data *data = get_thread_data();
    assert( !jmp || !data->jmp_buf );
    data->jmp_buf = jmp;
}


BOOL get_thread_times(int unix_pid, int unix_tid, LARGE_INTEGER *kernel_time, LARGE_INTEGER *user_time)
{
#ifdef linux
    unsigned long clocks_per_sec = sysconf( _SC_CLK_TCK );
    unsigned long usr, sys;
    const char *pos;
    char buf[512];
    FILE *f;
    int i;

    if (unix_tid == -1)
        snprintf( buf, sizeof(buf), "/proc/%u/stat", unix_pid );
    else
        snprintf( buf, sizeof(buf), "/proc/%u/task/%u/stat", unix_pid, unix_tid );
    if (!(f = fopen( buf, "r" )))
    {
        WARN("Failed to open %s: %s\n", buf, strerror(errno));
        return FALSE;
    }

    pos = fgets( buf, sizeof(buf), f );
    fclose( f );

    /* the process name is printed unescaped, so we have to skip to the last ')'
     * to avoid misinterpreting the string */
    if (pos) pos = strrchr( pos, ')' );
    if (pos) pos = strchr( pos + 1, ' ' );
    if (pos) pos++;

    /* skip over the following fields: state, ppid, pgid, sid, tty_nr, tty_pgrp,
     * task->flags, min_flt, cmin_flt, maj_flt, cmaj_flt */
    for (i = 0; i < 11 && pos; i++)
    {
        pos = strchr( pos + 1, ' ' );
        if (pos) pos++;
    }

    /* the next two values are user and system time */
    if (pos && (sscanf( pos, "%lu %lu", &usr, &sys ) == 2))
    {
        kernel_time->QuadPart = (ULONGLONG)sys * 10000000 / clocks_per_sec;
        user_time->QuadPart = (ULONGLONG)usr * 10000000 / clocks_per_sec;
        return TRUE;
    }

    ERR("Failed to parse %s\n", debugstr_a(buf));
    return FALSE;
#elif defined(HAVE_LIBPROCSTAT)
    struct procstat *pstat;
    struct kinfo_proc *kip;
    unsigned int proc_count;
    BOOL ret = FALSE;

    pstat = procstat_open_sysctl();
    if (!pstat)
        return FALSE;
    if (unix_tid == -1)
        kip = procstat_getprocs(pstat, KERN_PROC_PID, unix_pid, &proc_count);
    else
        kip = procstat_getprocs(pstat, KERN_PROC_PID | KERN_PROC_INC_THREAD, unix_pid, &proc_count);
    if (kip)
    {
        unsigned int i;
        for (i = 0; i < proc_count; i++)
        {
            if (unix_tid == -1 || kip[i].ki_tid == unix_tid)
            {
                kernel_time->QuadPart = 10000000 * (ULONGLONG)kip[i].ki_rusage.ru_stime.tv_sec +
                    10 * (ULONGLONG)kip[i].ki_rusage.ru_stime.tv_usec;
                user_time->QuadPart = 10000000 * (ULONGLONG)kip[i].ki_rusage.ru_utime.tv_sec +
                    10 * (ULONGLONG)kip[i].ki_rusage.ru_utime.tv_usec;
                ret = TRUE;
                break;
            }
        }
        procstat_freeprocs(pstat, kip);
    }
    procstat_close(pstat);
    return ret;
#else
    static int once;
    if (!once++) FIXME("not implemented on this platform\n");
    return FALSE;
#endif
}

static void set_native_thread_name( HANDLE handle, const UNICODE_STRING *name )
{
#ifdef linux
    unsigned int status;
    char path[64], nameA[64];
    int unix_pid, unix_tid, len, fd;

    SERVER_START_REQ( get_thread_times )
    {
        req->handle = wine_server_obj_handle( handle );
        status = wine_server_call( req );
        if (status == STATUS_SUCCESS)
        {
            unix_pid = reply->unix_pid;
            unix_tid = reply->unix_tid;
        }
    }
    SERVER_END_REQ;

    if (status != STATUS_SUCCESS || unix_pid == -1 || unix_tid == -1)
        return;

    if (unix_pid != getpid())
    {
        static int once;
        if (!once++) FIXME("cross-process native thread naming not supported\n");
        return;
    }

    len = ntdll_wcstoumbs( name->Buffer, name->Length / sizeof(WCHAR), nameA, sizeof(nameA), FALSE );
    snprintf(path, sizeof(path), "/proc/%u/task/%u/comm", unix_pid, unix_tid);
    if ((fd = open( path, O_WRONLY )) != -1)
    {
        write( fd, nameA, len );
        close( fd );
    }
#elif defined(__APPLE__)
    char nameA[MAXTHREADNAMESIZE];
    int len;
    THREAD_BASIC_INFORMATION info;

    if (NtQueryInformationThread( handle, ThreadBasicInformation, &info, sizeof(info), NULL ))
        return;

    if (HandleToULong( info.ClientId.UniqueProcess ) != pid )
    {
        static int once;
        if (!once++) FIXME("cross-process native thread naming not supported\n");
        return;
    }

    if (HandleToULong( info.ClientId.UniqueThread ) != GetCurrentThreadId())
    {
        static int once;
        if (!once++) FIXME("setting other thread name not supported\n");
        return;
    }

    len = ntdll_wcstoumbs( name->Buffer, name->Length / sizeof(WCHAR), nameA, sizeof(nameA) - 1, FALSE );
    nameA[len] = '\0';
    pthread_setname_np( nameA );
#elif defined(__FreeBSD__)
    unsigned int status;
    char nameA[64];
    int unix_pid, unix_tid, len;

    SERVER_START_REQ( get_thread_times )
    {
        req->handle = wine_server_obj_handle( handle );
        status = wine_server_call( req );
        if (status == STATUS_SUCCESS)
        {
            unix_pid = reply->unix_pid;
            unix_tid = reply->unix_tid;
        }
    }
    SERVER_END_REQ;

    if (status != STATUS_SUCCESS || unix_pid == -1 || unix_tid == -1)
        return;

    if (unix_pid != getpid())
    {
        static int once;
        if (!once++) FIXME("cross-process native thread naming not supported\n");
        return;
    }

    len = ntdll_wcstoumbs( name->Buffer, name->Length / sizeof(WCHAR), nameA, sizeof(nameA) - 1, FALSE );
    nameA[len] = '\0';
    thr_set_name( unix_tid, nameA );
#else
    static int once;
    if (!once++) FIXME("not implemented on this platform\n");
#endif
}

static BOOL is_process_wow64( const CLIENT_ID *id )
{
    HANDLE handle;
    ULONG_PTR info;
    BOOL ret = FALSE;

    if (id->UniqueProcess == ULongToHandle(pid)) return is_old_wow64();
    if (!NtOpenProcess( &handle, PROCESS_QUERY_LIMITED_INFORMATION, NULL, id ))
    {
        if (!NtQueryInformationProcess( handle, ProcessWow64Information, &info, sizeof(info), NULL ))
            ret = !!info;
        NtClose( handle );
    }
    return ret;
}

/******************************************************************************
 *              NtQueryInformationThread  (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryInformationThread( HANDLE handle, THREADINFOCLASS class,
                                          void *data, ULONG length, ULONG *ret_len )
{
    unsigned int status;

    TRACE("(%p,%d,%p,%x,%p)\n", handle, class, data, length, ret_len);

    switch (class)
    {
    case ThreadBasicInformation:
    {
        THREAD_BASIC_INFORMATION info;
        const ULONG_PTR affinity_mask = get_system_affinity_mask();

        SERVER_START_REQ( get_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            if (!(status = wine_server_call( req )))
            {
                info.ExitStatus             = reply->exit_code;
                info.TebBaseAddress         = wine_server_get_ptr( reply->teb );
                info.ClientId               = make_client_id( reply->pid, reply->tid );
                info.AffinityMask           = reply->affinity & affinity_mask;
                info.Priority               = reply->priority;
                info.BasePriority           = reply->base_priority;
            }
        }
        SERVER_END_REQ;
        if (status == STATUS_SUCCESS)
        {
            if (is_old_wow64())
            {
                if (info.TebBaseAddress && is_process_wow64( &info.ClientId ))
                    info.TebBaseAddress = (char *)info.TebBaseAddress + teb_offset;
                else
                    info.TebBaseAddress = NULL;
            }
            if (data) memcpy( data, &info, min( length, sizeof(info) ));
            if (ret_len) *ret_len = min( length, sizeof(info) );
        }
        return status;
    }

    case ThreadAffinityMask:
    {
        const ULONG_PTR affinity_mask = get_system_affinity_mask();
        ULONG_PTR affinity = 0;

        SERVER_START_REQ( get_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            req->access = THREAD_QUERY_INFORMATION;
            if (!(status = wine_server_call( req ))) affinity = reply->affinity & affinity_mask;
        }
        SERVER_END_REQ;
        if (status == STATUS_SUCCESS)
        {
            if (data) memcpy( data, &affinity, min( length, sizeof(affinity) ));
            if (ret_len) *ret_len = min( length, sizeof(affinity) );
        }
        return status;
    }

    case ThreadTimes:
    {
        KERNEL_USER_TIMES kusrt;
        int unix_pid, unix_tid;

        SERVER_START_REQ( get_thread_times )
        {
            req->handle = wine_server_obj_handle( handle );
            status = wine_server_call( req );
            if (status == STATUS_SUCCESS)
            {
                kusrt.CreateTime.QuadPart = reply->creation_time;
                kusrt.ExitTime.QuadPart = reply->exit_time;
                unix_pid = reply->unix_pid;
                unix_tid = reply->unix_tid;
            }
        }
        SERVER_END_REQ;
        if (status == STATUS_SUCCESS)
        {
            BOOL ret = FALSE;

            kusrt.KernelTime.QuadPart = kusrt.UserTime.QuadPart = 0;
            if (unix_pid != -1 && unix_tid != -1)
                ret = get_thread_times( unix_pid, unix_tid, &kusrt.KernelTime, &kusrt.UserTime );
            if (!ret && handle == GetCurrentThread())
            {
                /* fall back to process times */
                struct tms time_buf;
                long clocks_per_sec = sysconf(_SC_CLK_TCK);

                times(&time_buf);
                kusrt.KernelTime.QuadPart = (ULONGLONG)time_buf.tms_stime * 10000000 / clocks_per_sec;
                kusrt.UserTime.QuadPart = (ULONGLONG)time_buf.tms_utime * 10000000 / clocks_per_sec;
            }
            if (data) memcpy( data, &kusrt, min( length, sizeof(kusrt) ));
            if (ret_len) *ret_len = min( length, sizeof(kusrt) );
        }
        return status;
    }

    case ThreadDescriptorTableEntry:
        status = get_thread_ldt_entry( handle, data, length );
        if (status == STATUS_SUCCESS && ret_len) *ret_len = sizeof(LDT_ENTRY);
        return status;

    case ThreadAmILastThread:
    {
        if (length != sizeof(ULONG)) return STATUS_INFO_LENGTH_MISMATCH;
        SERVER_START_REQ( get_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            status = wine_server_call( req );
            if (status == STATUS_SUCCESS)
            {
                ULONG last = !!(reply->flags & GET_THREAD_INFO_FLAG_LAST);
                if (data) memcpy( data, &last, sizeof(last) );
                if (ret_len) *ret_len = sizeof(last);
            }
        }
        SERVER_END_REQ;
        return status;
    }

    case ThreadQuerySetWin32StartAddress:
    {
        SERVER_START_REQ( get_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            req->access = THREAD_QUERY_INFORMATION;
            status = wine_server_call( req );
            if (status == STATUS_SUCCESS)
            {
                PRTL_THREAD_START_ROUTINE entry = wine_server_get_ptr( reply->entry_point );
                if (data) memcpy( data, &entry, min( length, sizeof(entry) ) );
                if (ret_len) *ret_len = min( length, sizeof(entry) );
            }
        }
        SERVER_END_REQ;
        return status;
    }

    case ThreadGroupInformation:
    {
        const ULONG_PTR affinity_mask = get_system_affinity_mask();
        GROUP_AFFINITY affinity;

        memset( &affinity, 0, sizeof(affinity) );
        affinity.Group = 0; /* Wine only supports max 64 processors */

        SERVER_START_REQ( get_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            if (!(status = wine_server_call( req ))) affinity.Mask = reply->affinity & affinity_mask;
        }
        SERVER_END_REQ;
        if (status == STATUS_SUCCESS)
        {
            if (data) memcpy( data, &affinity, min( length, sizeof(affinity) ));
            if (ret_len) *ret_len = min( length, sizeof(affinity) );
        }
        return status;
    }

    case ThreadIsIoPending:
        FIXME( "ThreadIsIoPending info class not supported yet\n" );
        if (length != sizeof(BOOL)) return STATUS_INFO_LENGTH_MISMATCH;
        if (!data) return STATUS_ACCESS_DENIED;
        *(BOOL*)data = FALSE;
        if (ret_len) *ret_len = sizeof(BOOL);
        return STATUS_SUCCESS;

    case ThreadIsTerminated:
    {
        ULONG terminated;

        if (length != sizeof(ULONG)) return STATUS_INFO_LENGTH_MISMATCH;
        SERVER_START_REQ( get_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            if (!(status = wine_server_call( req ))) terminated = !!(reply->flags & GET_THREAD_INFO_FLAG_TERMINATED);
        }
        SERVER_END_REQ;
        if (!status)
        {
            *(ULONG *)data = terminated;
            if (ret_len) *ret_len = sizeof(ULONG);
        }
        return status;
    }

    case ThreadSuspendCount:
        if (length != sizeof(ULONG)) return STATUS_INFO_LENGTH_MISMATCH;
        if (!data) return STATUS_ACCESS_VIOLATION;

        SERVER_START_REQ( get_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            if (!(status = wine_server_call( req ))) *(ULONG *)data = reply->suspend_count;
        }
        SERVER_END_REQ;
        return status;

    case ThreadNameInformation:
    {
        THREAD_NAME_INFORMATION *info = data;
        data_size_t len, desc_len = 0;
        WCHAR *ptr;

        len = length >= sizeof(*info) ? length - sizeof(*info) : 0;
        ptr = info ? (WCHAR *)(info + 1) : NULL;

        SERVER_START_REQ( get_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            if (ptr) wine_server_set_reply( req, ptr, len );
            status = wine_server_call( req );
            desc_len = reply->desc_len;
        }
        SERVER_END_REQ;

        if (!info) status = STATUS_BUFFER_TOO_SMALL;
        else if (status == STATUS_SUCCESS)
        {
            info->ThreadName.Length = info->ThreadName.MaximumLength = desc_len;
            info->ThreadName.Buffer = ptr;
        }

        if (ret_len && (status == STATUS_SUCCESS || status == STATUS_BUFFER_TOO_SMALL))
            *ret_len = sizeof(*info) + desc_len;
        return status;
    }

    case ThreadWow64Context:
        return get_thread_wow64_context( handle, data, length );

    case ThreadHideFromDebugger:
        /* TP Shell Service depends on ThreadHideFromDebugger returning
         * STATUS_ACCESS_VIOLATION if *ret_len is not writable, before
         * any other checks. Despite the status, the variable does not
         * actually seem to be written at that time. */
        if (ret_len) *(volatile ULONG *)ret_len |= 0;

        if (length != sizeof(BOOLEAN)) return STATUS_INFO_LENGTH_MISMATCH;
        if (!data) return STATUS_ACCESS_VIOLATION;
        SERVER_START_REQ( get_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            req->access = THREAD_QUERY_INFORMATION;
            if ((status = wine_server_call( req ))) return status;
            *(BOOLEAN*)data = !!(reply->flags & GET_THREAD_INFO_FLAG_DBG_HIDDEN);
        }
        SERVER_END_REQ;
        if (ret_len) *ret_len = sizeof(BOOLEAN);
        return STATUS_SUCCESS;

    case ThreadPriorityBoost:
    {
        if (length != sizeof(ULONG)) return STATUS_INFO_LENGTH_MISMATCH;
        SERVER_START_REQ( get_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            status = wine_server_call( req );
            if (status == STATUS_SUCCESS)
            {
                ULONG disable_boost = !!(reply->flags & GET_THREAD_INFO_FLAG_DISABLE_BOOST);
                if (data) memcpy( data, &disable_boost, sizeof(disable_boost) );
                if (ret_len) *ret_len = sizeof(disable_boost);
            }
        }
        SERVER_END_REQ;
        return status;
    }

    case ThreadIdealProcessorEx:
    {
        PROCESSOR_NUMBER *number = data;

        FIXME( "ThreadIdealProcessorEx info class - stub\n" );
        if (length != sizeof(*number)) return STATUS_INFO_LENGTH_MISMATCH;
        memset( number, 0, sizeof(*number) );
        if (ret_len) *ret_len = sizeof(*number);
        return STATUS_SUCCESS;
    }

    case ThreadIdealProcessor:
    case ThreadEnableAlignmentFaultFixup:
        return STATUS_INVALID_INFO_CLASS;

    case ThreadPriority:
    case ThreadBasePriority:
    case ThreadImpersonationToken:
    case ThreadEventPair_Reusable:
    case ThreadZeroTlsCell:
    case ThreadPerformanceCount:
    case ThreadSetTlsArrayAddress:
    default:
        FIXME( "info class %d not supported yet\n", class );
        return STATUS_NOT_IMPLEMENTED;
    }
}


/******************************************************************************
 *              NtSetInformationThread  (NTDLL.@)
 */
NTSTATUS WINAPI NtSetInformationThread( HANDLE handle, THREADINFOCLASS class,
                                        const void *data, ULONG length )
{
    unsigned int status;

    TRACE("(%p,%d,%p,%x)\n", handle, class, data, length);

    switch (class)
    {
    case ThreadZeroTlsCell:
        if (handle == GetCurrentThread())
        {
            if (length != sizeof(DWORD)) return STATUS_INVALID_PARAMETER;
            return virtual_clear_tls_index( *(const ULONG *)data );
        }
        FIXME( "ZeroTlsCell not supported on other threads\n" );
        return STATUS_NOT_IMPLEMENTED;

    case ThreadImpersonationToken:
    {
        const HANDLE *token = data;

        if (length != sizeof(HANDLE)) return STATUS_INVALID_PARAMETER;
        TRACE("Setting ThreadImpersonationToken handle to %p\n", *token );
        SERVER_START_REQ( set_thread_info )
        {
            req->handle   = wine_server_obj_handle( handle );
            req->token    = wine_server_obj_handle( *token );
            req->mask     = SET_THREAD_INFO_TOKEN;
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        return status;
    }

    case ThreadPriority:
    {
        const DWORD *priority = data;
        if (length != sizeof(DWORD)) return STATUS_INVALID_PARAMETER;
        SERVER_START_REQ( set_thread_info )
        {
            req->handle    = wine_server_obj_handle( handle );
            req->priority  = *priority;
            req->mask      = SET_THREAD_INFO_PRIORITY;
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        return status;
    }

    case ThreadBasePriority:
    {
        const DWORD *base_priority = data;
        if (length != sizeof(DWORD)) return STATUS_INVALID_PARAMETER;
        SERVER_START_REQ( set_thread_info )
        {
            req->handle         = wine_server_obj_handle( handle );
            req->base_priority  = *base_priority;
            req->mask           = SET_THREAD_INFO_BASE_PRIORITY;
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        return status;
    }

    case ThreadAffinityMask:
    {
        ULONG_PTR req_aff;

        if (length != sizeof(ULONG_PTR)) return STATUS_INVALID_PARAMETER;
        req_aff = *(const ULONG_PTR *)data;

        SERVER_START_REQ( set_thread_info )
        {
            req->handle   = wine_server_obj_handle( handle );
            req->affinity = req_aff;
            req->system_affinity = get_system_affinity_mask();
            req->mask     = SET_THREAD_INFO_AFFINITY;
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        return status;
    }

    case ThreadHideFromDebugger:
        if (length) return STATUS_INFO_LENGTH_MISMATCH;
        SERVER_START_REQ( set_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            req->mask   = SET_THREAD_INFO_DBG_HIDDEN;
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        return status;

    case ThreadQuerySetWin32StartAddress:
    {
        const PRTL_THREAD_START_ROUTINE *entry = data;
        if (length != sizeof(PRTL_THREAD_START_ROUTINE)) return STATUS_INVALID_PARAMETER;
        SERVER_START_REQ( set_thread_info )
        {
            req->handle   = wine_server_obj_handle( handle );
            req->mask     = SET_THREAD_INFO_ENTRYPOINT;
            req->entry_point = wine_server_client_ptr( *entry );
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        return status;
    }

    case ThreadGroupInformation:
    {
        const GROUP_AFFINITY *req_aff;
        ULONG_PTR affinity_mask;

        if (length != sizeof(*req_aff)) return STATUS_INVALID_PARAMETER;
        if (!data) return STATUS_ACCESS_VIOLATION;
        req_aff = data;

        /* On Windows the request fails if the reserved fields are set */
        if (req_aff->Reserved[0] || req_aff->Reserved[1] || req_aff->Reserved[2])
            return STATUS_INVALID_PARAMETER;

        /* Wine only supports max 64 processors */
        if (req_aff->Group) return STATUS_INVALID_PARAMETER;
        affinity_mask = req_aff->Mask;
        SERVER_START_REQ( set_thread_info )
        {
            req->handle   = wine_server_obj_handle( handle );
            req->affinity = affinity_mask;
            req->system_affinity = get_system_affinity_mask();
            req->mask     = SET_THREAD_INFO_GROUP_AFFINITY;
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        return status;
    }

    case ThreadNameInformation:
    {
        const THREAD_NAME_INFORMATION *info = data;
        THREAD_BASIC_INFORMATION tbi;

        if (length != sizeof(*info)) return STATUS_INFO_LENGTH_MISMATCH;
        if (!info) return STATUS_ACCESS_VIOLATION;
        if (info->ThreadName.Length && !info->ThreadName.Buffer) return STATUS_ACCESS_VIOLATION;

        status = NtQueryInformationThread( handle, ThreadBasicInformation, &tbi, sizeof(tbi), NULL );
        if (handle == GetCurrentThread() || (!status && (HandleToULong(tbi.ClientId.UniqueThread) == GetCurrentThreadId())))
            WARN_(threadname)( "Thread renamed to %s\n", debugstr_us(&info->ThreadName) );
        else if (!status)
            WARN_(threadname)( "Thread ID %04x renamed to %s\n", HandleToULong( tbi.ClientId.UniqueThread ), debugstr_us(&info->ThreadName) );
        else
            WARN_(threadname)( "Thread handle %p renamed to %s\n", handle, debugstr_us(&info->ThreadName) );

        SERVER_START_REQ( set_thread_info )
        {
            req->handle = wine_server_obj_handle( handle );
            req->mask   = SET_THREAD_INFO_DESCRIPTION;
            wine_server_add_data( req, info->ThreadName.Buffer, info->ThreadName.Length );
            status = wine_server_call( req );
        }
        SERVER_END_REQ;

        set_native_thread_name( handle, &info->ThreadName );

        return status;
    }

    case ThreadWineNativeThreadName:
    {
        const THREAD_NAME_INFORMATION *info = data;

        if (length != sizeof(*info)) return STATUS_INFO_LENGTH_MISMATCH;

        set_native_thread_name( handle, &info->ThreadName );
        return STATUS_SUCCESS;
    }

    case ThreadWow64Context:
        return set_thread_wow64_context( handle, data, length );

    case ThreadEnableAlignmentFaultFixup:
        if (length != sizeof(BOOLEAN)) return STATUS_INFO_LENGTH_MISMATCH;
        if (!data) return STATUS_ACCESS_VIOLATION;
        FIXME( "ThreadEnableAlignmentFaultFixup stub!\n" );
        return STATUS_SUCCESS;

    case ThreadPowerThrottlingState:
        if (length != sizeof(THREAD_POWER_THROTTLING_STATE)) return STATUS_INFO_LENGTH_MISMATCH;
        if (!data) return STATUS_ACCESS_VIOLATION;
        FIXME( "ThreadPowerThrottling stub!\n" );
        return STATUS_SUCCESS;

    case ThreadIdealProcessor:
    {
        const ULONG *number = data;

        if (length != sizeof(*number)) return STATUS_INFO_LENGTH_MISMATCH;
        if (*number > MAXIMUM_PROCESSORS) return STATUS_INVALID_PARAMETER;
        FIXME( "ThreadIdealProcessor stub!\n" );
        return STATUS_SUCCESS;
    }

    case ThreadPriorityBoost:
    {
        const DWORD *disable_boost = data;
        if (length != sizeof(DWORD)) return STATUS_INVALID_PARAMETER;
        SERVER_START_REQ( set_thread_info )
        {
            req->handle         = wine_server_obj_handle( handle );
            req->disable_boost  = *disable_boost;
            req->mask           = SET_THREAD_INFO_DISABLE_BOOST;
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        return status;
    }

    case ThreadManageWritesToExecutableMemory:
    {
#ifdef __aarch64__
        const MANAGE_WRITES_TO_EXECUTABLE_MEMORY *mem = data;

        if (length != sizeof(*mem)) return STATUS_INFO_LENGTH_MISMATCH;
        if (handle != GetCurrentThread()) return STATUS_NOT_SUPPORTED;
        if (mem->Version != 2) return STATUS_REVISION_MISMATCH;
        if (mem->ProcessEnableWriteExceptions) return STATUS_INVALID_PARAMETER;
        get_thread_data()->allow_writes = mem->ThreadAllowWrites;
        return STATUS_SUCCESS;
#else
        return STATUS_NOT_SUPPORTED;
#endif
    }

    case ThreadBasicInformation:
    case ThreadTimes:
    case ThreadDescriptorTableEntry:
    case ThreadEventPair_Reusable:
    case ThreadPerformanceCount:
    case ThreadAmILastThread:
    case ThreadSetTlsArrayAddress:
    case ThreadIsIoPending:
    default:
        FIXME( "info class %d not supported yet\n", class );
        return STATUS_NOT_IMPLEMENTED;
    }
}


/******************************************************************************
 *              NtGetCurrentProcessorNumber  (NTDLL.@)
 */
ULONG WINAPI NtGetCurrentProcessorNumber(void)
{
    ULONG processor;

#if defined(HAVE_SCHED_GETCPU)
    int res = sched_getcpu();
    if (res >= 0) return res;
#elif defined(__APPLE__) && defined(MAC_OS_VERSION_11_0)
    if (__builtin_available( macOS 11.0, * ))
    {
        size_t cpu_id;
        pthread_cpu_number_np( &cpu_id );
        return cpu_id;
    }
#endif
#if defined(__APPLE__) && (defined(__x86_64__) || defined(__i386__))
    {
        struct {
            unsigned long p1, p2;
        } p;
        __asm__ __volatile__("sidt %[p]" : [p] "=&m"(p));
        processor = (ULONG)(p.p1 & 0xfff);
        return processor;
    }
#endif

    if (cpu_count > 1)
    {
        ULONG_PTR thread_mask, processor_mask;

        if (!NtQueryInformationThread( GetCurrentThread(), ThreadAffinityMask,
                                       &thread_mask, sizeof(thread_mask), NULL ))
        {
            for (processor = 0; processor < cpu_count; processor++)
            {
                processor_mask = (1 << processor);
                if (thread_mask & processor_mask)
                {
                    if (thread_mask != processor_mask)
                        FIXME( "need multicore support (%d processors)\n", cpu_count );
                    return processor;
                }
            }
        }
    }
    /* fallback to the first processor */
    return 0;
}


/******************************************************************************
 *              NtGetNextThread  (NTDLL.@)
 */
NTSTATUS WINAPI NtGetNextThread( HANDLE process, HANDLE thread, ACCESS_MASK access, ULONG attributes,
                                 ULONG flags, HANDLE *handle )
{
    HANDLE ret_handle = 0;
    unsigned int ret;

    TRACE( "process %p, thread %p, access %#x, attributes %#x, flags %#x, handle %p.\n",
            process, thread, access, attributes, flags, handle );

    SERVER_START_REQ( get_next_thread )
    {
        req->process = wine_server_obj_handle( process );
        req->last = wine_server_obj_handle( thread );
        req->access = access;
        req->attributes = attributes;
        req->flags = flags;
        if (!(ret = wine_server_call( req ))) ret_handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;

    *handle = ret_handle;
    return ret;
}


/******************************************************************************
 *              NtWorkerFactoryWorkerReady  (NTDLL.@)
 */
NTSTATUS WINAPI NtWorkerFactoryWorkerReady( HANDLE handle )
{
    FIXME( "handle %p stub.\n", handle );

    return STATUS_NOT_IMPLEMENTED;
}
