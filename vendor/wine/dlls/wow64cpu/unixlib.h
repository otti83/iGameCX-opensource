#ifndef __WINE_WOW64CPU_UNIXLIB_H
#define __WINE_WOW64CPU_UNIXLIB_H

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wine/unixlib.h"
#include "wine/igamecx_exception_copy.h"

enum igx_wow64_event
{
    IGX_EVENT_NONE = 0,
    IGX_EVENT_SYSCALL,
    IGX_EVENT_UNIXCALL,
    IGX_EVENT_FAULT,
    IGX_EVENT_EXIT,
};

#define IGX_DIRECT_RUNNING 1
#define IGX_DIRECT_DONE    2

struct igx_wow64_process_init
{
    ULONG   bop_syscall;
    ULONG   bop_unixcall;
    ULONG64 guest_base;
};

struct igx_wow64_thread_init
{
    ULONG   eip;
    ULONG   esp;
    ULONG   teb;
};

struct igx_wow64_run
{
    ULONG   event;
    ULONG64 result;
    ULONG64 event_id;

    ULONG   stop_eip, stop_esp;
    ULONG   resume_eip, resume_esp;

    ULONG   direct;

    ULONG   syscall_nr;
    ULONG64 args;

    ULONG64 unix_handle;
    ULONG   unix_id;
    ULONG64 unix_args;

    ULONG   eip, esp;
    ULONG64 fault_addr;
    ULONG   fault_access;
    ULONG   fault_code;
    ULONG   fault_nparams;
    ULONG   fault_eax, fault_ecx, fault_edx, fault_ebx;
    ULONG   fault_esi, fault_edi, fault_ebp;
};

struct igx_wow64_context
{
    ULONG64 ctx;
    ULONG64 ymm_high[32];
    ULONG   xstate;
};

struct igx_wow64_invalidate
{
    ULONG   addr;
    ULONG   size;
};

enum igx_wow64_funcs
{
    unix_process_init,
    unix_thread_init,
    unix_run,
    unix_get_context,
    unix_set_context,
    unix_invalidate,
    unix_thread_term,
    unix_exception_copy_v2,
    unix_funcs_count
};

#endif
