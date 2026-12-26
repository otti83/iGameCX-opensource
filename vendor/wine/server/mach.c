/*
 * Server-side debugger support using Mach primitives
 *
 * Copyright (C) 1999, 2006 Alexandre Julliard
 * Copyright (C) 2006 Ken Thomases for CodeWeavers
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

#include "config.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef HAVE_SYS_SYSCTL_H
#include <sys/sysctl.h>
#endif

#include "ntstatus.h"
#include "winternl.h"

#include "file.h"
#include "process.h"
#include "thread.h"
#include "request.h"

#ifdef USE_MACH

#include <mach/mach.h>
#include <mach/mach_error.h>
#include <mach/thread_act.h>
#ifdef __APPLE__
# include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
typedef char name_t[128];
extern kern_return_t mach_vm_read_overwrite( vm_map_t target_task, mach_vm_address_t address,
                                             mach_vm_size_t size, mach_vm_address_t data,
                                             mach_vm_size_t *outsize );
extern kern_return_t mach_vm_write( vm_map_t target_task, mach_vm_address_t address,
                                    vm_offset_t data, mach_msg_type_number_t dataCnt );
extern kern_return_t mach_vm_region( vm_map_t target_task, mach_vm_address_t *address,
                                     mach_vm_size_t *size, vm_region_flavor_t flavor,
                                     vm_region_info_t info, mach_msg_type_number_t *infoCnt,
                                     mach_port_t *object_name );
extern kern_return_t mach_vm_protect( vm_map_t target_task, mach_vm_address_t address,
                                      mach_vm_size_t size, boolean_t set_maximum,
                                      vm_prot_t new_protection );
#else
#include <mach/mach_vm.h>
#include <servers/bootstrap.h>
#endif

static mach_port_t server_mach_port;

void sigchld_callback(void)
{
#if defined(__APPLE__) && (TARGET_OS_SIMULATOR || defined(IGAMECX_MACOS_NATIVE))
#else
    assert(0);  /* should never be called on MacOS */
#endif
}

static void mach_set_error(kern_return_t mach_error)
{
    switch (mach_error)
    {
        case KERN_SUCCESS:              break;
        case KERN_INVALID_ARGUMENT:     set_error(STATUS_INVALID_PARAMETER); break;
        case KERN_NO_SPACE:             set_error(STATUS_NO_MEMORY); break;
        case KERN_PROTECTION_FAILURE:   set_error(STATUS_ACCESS_DENIED); break;
        case KERN_INVALID_ADDRESS:      set_error(STATUS_ACCESS_VIOLATION); break;
        default:                        set_error(STATUS_UNSUCCESSFUL); break;
    }
}

static int is_rosetta( void )
{
    static int rosetta_status, did_check = 0;
    if (!did_check)
    {
        /* returns 0 for native process or on error, 1 for translated */
        int ret = 0;
        size_t size = sizeof(ret);
        if (sysctlbyname( "sysctl.proc_translated", &ret, &size, NULL, 0 ) == -1)
            rosetta_status = 0;
        else
            rosetta_status = ret;

        did_check = 1;
    }

    return rosetta_status;
}

extern kern_return_t bootstrap_register2( mach_port_t bp, name_t service_name, mach_port_t sp, uint64_t flags );

static int igamecx_p6119_mach_trace(void)
{
    static int v = -1;
    if (v < 0) { const char *e = getenv( "IGAMECX_P6_119_REQ_TRACE" ); v = (e && *e == '1'); }
    return v;
}

/* initialize the process control mechanism */
void init_tracing_mechanism(void)
{
    mach_port_t bp;

    if (task_get_bootstrap_port( mach_task_self(), &bp ) != KERN_SUCCESS)
        fatal_error( "Can't find bootstrap port\n" );
    if (mach_port_allocate( mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &server_mach_port ) != KERN_SUCCESS)
        fatal_error( "Can't allocate port\n" );
    if  (mach_port_insert_right( mach_task_self(),
                                 server_mach_port,
                                 server_mach_port,
                                 MACH_MSG_TYPE_MAKE_SEND ) != KERN_SUCCESS)
            fatal_error( "Error inserting rights\n" );
    if (bootstrap_register2( bp, server_dir, server_mach_port, 0 ) != KERN_SUCCESS)
        fatal_error( "Can't check in server_mach_port\n" );
    mach_port_deallocate( mach_task_self(), bp );
    if (igamecx_p6119_mach_trace())
        fprintf( stderr, "[iGameCX P6-119 mach] init_tracing_mechanism: registered \"%s\" port=0x%x\n",
                 server_dir, server_mach_port );
}

static struct inflight_port *find_inflight_port( struct thread *thread, mach_port_t client )
{
    struct inflight_port *it, *ports = thread->inflight_ports;
    for (it = ports; it < ports + MAX_INFLIGHT_PORTS; it++) if (it->client == client) return it;
    return NULL;
}

/* add a mach port to the inflight list */
static void thread_add_inflight_mach_port( struct thread *thread, mach_port_t client, mach_port_t server )
{
    struct inflight_port *port, new = { .client = client, .server = server };

    if (!MACH_PORT_VALID(server)) return;
    if (!MACH_PORT_VALID(client))
    {
        mach_port_deallocate( mach_task_self(), server );
        return;
    }

    /* first check if we already have an entry for this port */
    if ((port = find_inflight_port( thread, client )))
    {
        mach_port_deallocate( mach_task_self(), port->server );
        *port = new;
        return;
    }

    /* now find a free spot to store it */
    if ((port = find_inflight_port( thread, MACH_PORT_NULL )))
    {
        *port = new;
        return;
    }

    fatal_error( "%04x: inflight port array is full\n", thread->id );
}

/* send a mach port to a client process */
int send_client_mach_port( struct process *process, mach_port_t port, obj_handle_t handle )
{
    struct
    {
        mach_msg_header_t header;
        obj_handle_t      handle;
    } msg;
    mach_msg_return_t ret;

    msg.header.msgh_bits        = MACH_MSGH_BITS_SET_PORTS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_COPY_SEND, 0);
    msg.header.msgh_size        = sizeof(msg);
    msg.header.msgh_remote_port = process->message_port;
    msg.header.msgh_local_port  = port;
    msg.handle = handle;

    if ((ret = mach_msg_send( &msg.header )) != MACH_MSG_SUCCESS)
    {
        fprintf( stderr, "Protocol error: process %04x: ret 0x%08x", process->id, ret );
        kill_process( process, 1 );
        return -1;
    }

    return 0;
}

static bool check_mach_sender( struct process *process, mach_port_t port, const audit_token_t *sender )
{
    mach_msg_type_number_t count = TASK_AUDIT_TOKEN_COUNT;
    audit_token_t token;
    int pid;

    if (process->audit_token)
        return !memcmp( sender, process->audit_token, sizeof(*sender) );

    if (pid_for_task( port, &pid ) || pid != process->unix_pid)
        return false;

    if (task_info( port, TASK_AUDIT_TOKEN, (task_info_t)&token, &count ) || count != TASK_AUDIT_TOKEN_COUNT)
        return false;

    if (memcmp( sender, &token, sizeof(token) )) return false;

    process->audit_token = memdup( &token, sizeof(token) );
    return true;
}

/* receive a mach port from any client process */
static int receive_mach_port_timeout( int timeout_ms )
{
    struct
    {
        mach_msg_header_t           header;
        obj_handle_t                handle;
        unsigned int                tid;
        mach_msg_audit_trailer_t    trailer; /* only present on receive */
    } msg;
    struct thread *thread;
    mach_msg_return_t ret;
    mach_port_t port;

    ret = mach_msg( &msg.header, MACH_RCV_MSG | MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT) |
                    (timeout_ms >= 0 ? MACH_RCV_TIMEOUT : 0),
                    0, sizeof(msg), server_mach_port, timeout_ms >= 0 ? timeout_ms : 0, 0 );

    if (ret != MACH_MSG_SUCCESS)
    {
        mach_set_error( ret );
        return -1;
    }

    /* if anything in the message is invalid, ignore it */
    if (msg.header.msgh_size != offsetof(typeof(msg), trailer) ||
        msg.trailer.msgh_trailer_size < sizeof(msg.trailer) ||
        !MACH_PORT_VALID(port = msg.header.msgh_remote_port))
    {
        mach_msg_destroy( &msg.header );
        return 0;
    }

    if (!(thread = get_thread_from_id( msg.tid )) || thread->state == TERMINATED ||
        !check_mach_sender( thread->process, port, &msg.trailer.msgh_audit ))
    {
        if (debug_level) fprintf( stderr, "%04x: *port* %d <- %d invalid sender\n", msg.tid, msg.handle, port );
        mach_msg_destroy( &msg.header );
    }
    else
    {
        if (debug_level) fprintf( stderr, "%04x: *port* %d <- %d\n", thread->id, msg.handle, port );
        thread_add_inflight_mach_port( thread, msg.handle, port );
    }
    if (thread) release_object( thread );
    return 0;
}

static int receive_mach_port(void) { return receive_mach_port_timeout( -1 ); }

static void clear_inflight_port( struct inflight_port *port )
{
    port->client = port->server = MACH_PORT_NULL;
}

/* get an inflight mach port and purge it from the list */
/* the mach port must be closed when no longer used */
mach_port_t thread_get_inflight_mach_port( struct thread *thread, mach_port_t client )
{
    struct inflight_port *port;

    if (!MACH_PORT_VALID(client)) return MACH_PORT_NULL;

    do
    {
        if ((port = find_inflight_port( thread, client )))
        {
            mach_port_t ret = port->server;
            clear_inflight_port( port );
            clear_error();
            return ret;
        }
    } while (!receive_mach_port());  /* in case it is still in the socket buffer */
    return MACH_PORT_NULL;
}

/* close and reset any pending inflight mach port */
void thread_clear_mach_ports( struct thread *thread )
{
    for (int i = 0; i < MAX_INFLIGHT_PORTS; i++)
    {
        mach_port_t port = thread->inflight_ports[i].server;
        if (MACH_PORT_VALID(port)) mach_port_deallocate( mach_task_self(), port );
        clear_inflight_port( thread->inflight_ports + i );
    }
}

/* initialize the per-process tracing mechanism */
void init_process_tracing( struct process *process )
{
    if (process->igx_inproc_child)
    {
        struct inflight_port *port;
        int tries;

        if (!mach_port_mod_refs( mach_task_self(), mach_task_self(), MACH_PORT_RIGHT_SEND, 1 ))
            process->process_port = mach_task_self();
        for (tries = 0; tries < 16 && !(port = find_inflight_port( current, 2 )); tries++)
            if (receive_mach_port_timeout( 50 )) break;
        if (port) process->message_port = thread_get_inflight_mach_port( current, 2 );
        if (igamecx_p6119_mach_trace())
            fprintf( stderr, "[iGameCX P6-119 mach] in-process child p%04x: process_port=0x%x message_port=0x%x\n",
                     get_process_id( process ), process->process_port, process->message_port );
    }
    else
    {
        process->process_port = thread_get_inflight_mach_port( current, 1 );
        process->message_port = thread_get_inflight_mach_port( current, 2 );
        if (igamecx_p6119_mach_trace())
            fprintf( stderr, "[iGameCX P6-119 mach] p%04x: process_port=0x%x message_port=0x%x\n",
                     get_process_id( process ), process->process_port, process->message_port );
    }

    /* On Mach thread priorities depend on having the process port available, so
     * reapply all thread priorities here after process tracing is initialized */
    set_process_base_priority( process, process->base_priority );
}

/* terminate the per-process tracing mechanism */
void finish_process_tracing( struct process *process )
{
    free( process->audit_token );
    process->audit_token = NULL;
    if (process->process_port)
    {
        mach_port_deallocate( mach_task_self(), process->process_port );
        process->process_port = 0;
    }
    if (process->message_port)
    {
        mach_port_deallocate( mach_task_self(), process->message_port );
        process->message_port = 0;
    }
}

/* initialize registers in new thread if necessary */
void init_thread_context( struct thread *thread )
{
}

/* retrieve the thread x86 registers */
void get_thread_context( struct thread *thread, struct context_data *context, unsigned int flags )
{
#if defined(__i386__) || defined(__x86_64__)
    x86_debug_state_t state;
    mach_msg_type_number_t count = sizeof(state) / sizeof(int);
    mach_msg_type_name_t type;
    mach_port_t port, process_port = thread->process->process_port;
    kern_return_t ret;
    unsigned long dr[8];

    /* all other regs are handled on the client side */
    assert( flags == SERVER_CTX_DEBUG_REGISTERS );

    if (is_rosetta())
    {
        /* getting debug registers of a translated process is not supported cross-process, return all zeroes */
        memset( &context->debug, 0, sizeof(context->debug) );
        context->flags |= SERVER_CTX_DEBUG_REGISTERS;
        return;
    }

    if (thread->unix_pid == -1 || !process_port ||
        mach_port_extract_right( process_port, thread->unix_tid,
                                 MACH_MSG_TYPE_COPY_SEND, &port, &type ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }

    ret = thread_get_state( port, x86_DEBUG_STATE, (thread_state_t)&state, &count );
    if (!ret)
    {
        assert( state.dsh.flavor == x86_DEBUG_STATE32 ||
                state.dsh.flavor == x86_DEBUG_STATE64 );

        if (state.dsh.flavor == x86_DEBUG_STATE64)
        {
            dr[0] = state.uds.ds64.__dr0;
            dr[1] = state.uds.ds64.__dr1;
            dr[2] = state.uds.ds64.__dr2;
            dr[3] = state.uds.ds64.__dr3;
            dr[6] = state.uds.ds64.__dr6;
            dr[7] = state.uds.ds64.__dr7;
        }
        else
        {
            dr[0] = state.uds.ds32.__dr0;
            dr[1] = state.uds.ds32.__dr1;
            dr[2] = state.uds.ds32.__dr2;
            dr[3] = state.uds.ds32.__dr3;
            dr[6] = state.uds.ds32.__dr6;
            dr[7] = state.uds.ds32.__dr7;
        }

        switch (context->machine)
        {
        case IMAGE_FILE_MACHINE_I386:
            context->debug.i386_regs.dr0 = dr[0];
            context->debug.i386_regs.dr1 = dr[1];
            context->debug.i386_regs.dr2 = dr[2];
            context->debug.i386_regs.dr3 = dr[3];
            context->debug.i386_regs.dr6 = dr[6];
            context->debug.i386_regs.dr7 = dr[7];
            break;
        case IMAGE_FILE_MACHINE_AMD64:
            context->debug.x86_64_regs.dr0 = dr[0];
            context->debug.x86_64_regs.dr1 = dr[1];
            context->debug.x86_64_regs.dr2 = dr[2];
            context->debug.x86_64_regs.dr3 = dr[3];
            context->debug.x86_64_regs.dr6 = dr[6];
            context->debug.x86_64_regs.dr7 = dr[7];
            break;
        default:
            set_error( STATUS_INVALID_PARAMETER );
            goto done;
        }
        context->flags |= SERVER_CTX_DEBUG_REGISTERS;
    }
    else
        mach_set_error( ret );
done:
    mach_port_deallocate( mach_task_self(), port );
#endif
}

/* set the thread x86 registers */
void set_thread_context( struct thread *thread, const struct context_data *context, unsigned int flags )
{
#if defined(__i386__) || defined(__x86_64__)
    x86_debug_state_t state;
    mach_msg_type_number_t count = sizeof(state) / sizeof(int);
    mach_msg_type_name_t type;
    mach_port_t port, process_port = thread->process->process_port;
    unsigned long dr[8];
    kern_return_t ret;

    /* all other regs are handled on the client side */
    assert( flags == SERVER_CTX_DEBUG_REGISTERS );

    if (is_rosetta())
    {
        /* Setting debug registers of a translated process is not supported cross-process
         * (and even in-process, setting debug registers never has the desired effect).
         */
        set_error( STATUS_UNSUCCESSFUL );
        return;
    }

    if (thread->unix_pid == -1 || !process_port ||
        mach_port_extract_right( process_port, thread->unix_tid,
                                 MACH_MSG_TYPE_COPY_SEND, &port, &type ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }

    /* get the debug state to determine which flavor to use */
    ret = thread_get_state(port, x86_DEBUG_STATE, (thread_state_t)&state, &count);
    if (ret)
    {
        mach_set_error( ret );
        goto done;
    }
    assert( state.dsh.flavor == x86_DEBUG_STATE32 ||
            state.dsh.flavor == x86_DEBUG_STATE64 );

    switch (context->machine)
    {
        case IMAGE_FILE_MACHINE_I386:
            dr[0] = context->debug.i386_regs.dr0;
            dr[1] = context->debug.i386_regs.dr1;
            dr[2] = context->debug.i386_regs.dr2;
            dr[3] = context->debug.i386_regs.dr3;
            dr[6] = context->debug.i386_regs.dr6;
            dr[7] = context->debug.i386_regs.dr7;
            break;
        case IMAGE_FILE_MACHINE_AMD64:
            dr[0] = context->debug.x86_64_regs.dr0;
            dr[1] = context->debug.x86_64_regs.dr1;
            dr[2] = context->debug.x86_64_regs.dr2;
            dr[3] = context->debug.x86_64_regs.dr3;
            dr[6] = context->debug.x86_64_regs.dr6;
            dr[7] = context->debug.x86_64_regs.dr7;
            break;
        default:
            set_error( STATUS_INVALID_PARAMETER );
            goto done;
    }

    /* Mac OS doesn't allow setting the global breakpoint flags */
    dr[7] = (dr[7] & ~0xaa) | ((dr[7] & 0xaa) >> 1);

    if (state.dsh.flavor == x86_DEBUG_STATE64)
    {
        state.dsh.count = sizeof(state.uds.ds64) / sizeof(int);
        state.uds.ds64.__dr0 = dr[0];
        state.uds.ds64.__dr1 = dr[1];
        state.uds.ds64.__dr2 = dr[2];
        state.uds.ds64.__dr3 = dr[3];
        state.uds.ds64.__dr4 = 0;
        state.uds.ds64.__dr5 = 0;
        state.uds.ds64.__dr6 = dr[6];
        state.uds.ds64.__dr7 = dr[7];
    }
    else
    {
        state.dsh.count = sizeof(state.uds.ds32) / sizeof(int);
        state.uds.ds32.__dr0 = dr[0];
        state.uds.ds32.__dr1 = dr[1];
        state.uds.ds32.__dr2 = dr[2];
        state.uds.ds32.__dr3 = dr[3];
        state.uds.ds32.__dr4 = 0;
        state.uds.ds32.__dr5 = 0;
        state.uds.ds32.__dr6 = dr[6];
        state.uds.ds32.__dr7 = dr[7];
    }
    ret = thread_set_state( port, x86_DEBUG_STATE, (thread_state_t)&state, count );
    if (ret)
        mach_set_error( ret );
done:
    mach_port_deallocate( mach_task_self(), port );
#endif
}

extern int __pthread_kill( mach_port_t, int );

int send_thread_signal( struct thread *thread, int sig )
{
    int ret = -1;
    kern_return_t extract_kret = -1;
    mach_port_t process_port = thread->process->process_port;

    if (thread->unix_pid != -1 && process_port)
    {
        mach_msg_type_name_t type;
        mach_port_t port;

        if (!(extract_kret = mach_port_extract_right( process_port, thread->unix_tid,
                                                      MACH_MSG_TYPE_COPY_SEND, &port, &type )))
        {
            ret = __pthread_kill( port, sig );
            mach_port_deallocate( mach_task_self(), port );
        }
        else errno = ESRCH;

        if (ret == -1 && errno == ESRCH) /* thread got killed */
        {
            thread->unix_pid = -1;
            thread->unix_tid = -1;
        }
    }
    if (igamecx_p6119_mach_trace())
        fprintf( stderr, "[iGameCX P6-119 mach] send_thread_signal t%04x sig=%d unix_pid=%d unix_tid=0x%x "
                 "process_port=0x%x extract_kret=0x%x ret=%d errno=%d\n",
                 thread->id, sig, thread->unix_pid, thread->unix_tid,
                 process_port, extract_kret, ret, (ret == -1) ? errno : 0 );
    if (debug_level && ret != -1)
        fprintf( stderr, "%04x: *sent signal* signal=%d\n", thread->id, sig );
    return (ret != -1);
}

/* read data from a process memory space */
int read_process_memory( struct process *process, client_ptr_t ptr, data_size_t size, char *dest )
{
    kern_return_t ret;
    mach_vm_size_t bytes_read;
    mach_port_t process_port = process->process_port;

    if (!process_port)
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    if ((mach_vm_address_t)ptr != ptr)
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }

    ret = mach_vm_read_overwrite( process_port, (mach_vm_address_t)ptr, (mach_vm_size_t)size, (mach_vm_address_t)dest, &bytes_read );
    mach_set_error( ret );
    return (ret == KERN_SUCCESS);
}

/* write data to a process memory space */
int write_process_memory( struct process *process, client_ptr_t ptr, data_size_t size, const char *src,
                          data_size_t *written )
{
    kern_return_t ret;
    mach_port_t process_port = process->process_port;
    mach_vm_offset_t data;

    if (written) *written = 0;

    if (!process_port)
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    if ((mach_vm_address_t)ptr != ptr)
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    if (posix_memalign( (void **)&data, get_page_size(), size ))
    {
        set_error( STATUS_NO_MEMORY );
        return 0;
    }

    memcpy( (void *)data, src, size );

    ret = mach_vm_write( process_port, (mach_vm_address_t)ptr, data, (mach_msg_type_number_t)size );

    /*
     * On arm64 macOS, enabling execute permission for a memory region automatically disables write
     * permission for that region. This can also happen under Rosetta sometimes.
     * In that case mach_vm_write returns KERN_INVALID_ADDRESS.
     */

    if (ret == KERN_INVALID_ADDRESS)
    {
        mach_vm_address_t current_address = (mach_vm_address_t)ptr;
        mach_vm_address_t region_address = current_address;
        mach_vm_size_t region_size, write_size;
        vm_region_basic_info_data_64_t info;
        mach_msg_type_number_t info_count = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t object_name;
        data_size_t remaining_size = size;

        ret = mach_vm_region( process_port, &region_address, &region_size, VM_REGION_BASIC_INFO_64,
                     (vm_region_info_t)&info, &info_count, &object_name );
        if (ret != KERN_SUCCESS)
            goto out;

        /*
         * Actually check that everything is sane before suspending.
         * KERN_INVALID_ADDRESS can also be returned when address is illegal or
         * specifies a non-allocated region.
         */
        if (region_address > current_address ||
            region_address + region_size <= current_address)
        {
            ret = KERN_INVALID_ADDRESS;
            goto out;
        }

        /*
         * FIXME: Rosetta can turn RWX pages into R-X pages during execution.
         * For now we will just have to ignore failures due to the wrong
         * protection here.
         */
        if (!is_rosetta() && !(info.protection & VM_PROT_WRITE))
        {
            ret = KERN_PROTECTION_FAILURE;
            goto out;
        }

        /* The following operations should seem atomic from the perspective of the
         * target process. */
        if ((ret = task_suspend( process_port )) != KERN_SUCCESS)
            goto out;

        /* Iterate over all applicable memory regions until the write is completed. */
        while (remaining_size)
        {
            region_address = current_address;
            info_count = VM_REGION_BASIC_INFO_COUNT_64;
            ret = mach_vm_region( process_port, &region_address, &region_size, VM_REGION_BASIC_INFO_64,
                     (vm_region_info_t)&info, &info_count, &object_name );
            if (ret != KERN_SUCCESS) break;

            if (region_address > current_address ||
                region_address + region_size <= current_address)
            {
                ret = KERN_INVALID_ADDRESS;
                break;
            }

            /* FIXME: See the above Rosetta remark. */
            if (!is_rosetta() && !(info.protection & VM_PROT_WRITE))
            {
                ret = KERN_PROTECTION_FAILURE;
                break;
            }

            write_size = region_size - (current_address - region_address);
            if (write_size > remaining_size) write_size = remaining_size;

            ret = mach_vm_protect( process_port, current_address, write_size, 0,
                    VM_PROT_READ | VM_PROT_WRITE );
            if (ret != KERN_SUCCESS) break;

            ret = mach_vm_write( process_port, current_address,
                    data + (current_address - (mach_vm_address_t)ptr), write_size );
            if (ret != KERN_SUCCESS) break;

            ret = mach_vm_protect( process_port, current_address, write_size, 0,
                    info.protection );
            if (ret != KERN_SUCCESS) break;

            if (written) *written += write_size;
            current_address       += write_size;
            remaining_size        -= write_size;
        }

        task_resume( process_port );
    }

out:
    free( (void *)data );
    mach_set_error( ret );
    if (ret == KERN_SUCCESS && written) *written = size;
    return (ret == KERN_SUCCESS);
}

#endif  /* USE_MACH */

#ifdef __APPLE__
# include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_IPHONE && !TARGET_OS_SIMULATOR

#include <mach/mach.h>
#include <errno.h>
#include <string.h>

void sigchld_callback(void) { }
void init_tracing_mechanism(void) { }
void init_process_tracing( struct process *process ) { (void)process; }
void finish_process_tracing( struct process *process ) { (void)process; }
void init_thread_context( struct thread *thread ) { (void)thread; }
void get_thread_context( struct thread *thread, struct context_data *context, unsigned int flags )
{ (void)thread; (void)context; (void)flags; }
void set_thread_context( struct thread *thread, const struct context_data *context, unsigned int flags )
{ (void)thread; (void)context; (void)flags; }

extern int __pthread_kill( mach_port_t, int );
int send_thread_signal( struct thread *thread, int sig )
{
    static int s_disabled = -1;
    int ret = -1;
    kern_return_t extract_kret = -1;

    if (s_disabled < 0)
    {
        const char *e = getenv( "IGAMECX_NO_DEVICE_SUSPEND_SIGNAL" );
        s_disabled = (e && e[0] == '1') ? 1 : 0;
    }
    if (s_disabled) return 0;

    if (thread->unix_tid != -1)
    {
        mach_msg_type_name_t type;
        mach_port_t port;

        if (!(extract_kret = mach_port_extract_right( mach_task_self(), thread->unix_tid,
                                                      MACH_MSG_TYPE_COPY_SEND, &port, &type )))
        {
            ret = __pthread_kill( port, sig );
            mach_port_deallocate( mach_task_self(), port );
        }
        else errno = ESRCH;

        if (ret == -1 && errno == ESRCH) /* thread got killed */
        {
            thread->unix_pid = -1;
            thread->unix_tid = -1;
        }
    }
    {
        static int s_trace = -1;
        if (s_trace < 0) { const char *e = getenv( "IGAMECX_DEVICE_SIGNAL_TRACE" ); s_trace = (e && e[0] == '1') ? 1 : 0; }
        if (s_trace)
            fprintf( stderr, "[iGameCX P6-148 devsig] send_thread_signal t%04x sig=%d unix_tid=0x%x "
                     "extract_kret=0x%x ret=%d errno=%d\n",
                     thread->id, sig, thread->unix_tid, extract_kret, ret, (ret == -1) ? errno : 0 );
    }
    return (ret != -1);
}
static void device_mach_error( kern_return_t ret )
{
    switch (ret)
    {
    case KERN_SUCCESS:              break;
    case KERN_INVALID_ADDRESS:      set_error( STATUS_ACCESS_VIOLATION ); break;
    case KERN_PROTECTION_FAILURE:   set_error( STATUS_ACCESS_DENIED ); break;
    default:                        set_error( STATUS_UNSUCCESSFUL ); break;
    }
}

int read_process_memory( struct process *process, client_ptr_t ptr, data_size_t size, char *dest )
{
    vm_size_t got = 0;
    kern_return_t ret;

    (void)process;
    if ((vm_address_t)ptr != ptr) { set_error( STATUS_ACCESS_DENIED ); return 0; }
    ret = vm_read_overwrite( mach_task_self(), (vm_address_t)ptr, size, (vm_address_t)dest, &got );
    device_mach_error( ret );
    return ret == KERN_SUCCESS && got == size;
}

int write_process_memory( struct process *process, client_ptr_t ptr, data_size_t size, const char *src,
                          data_size_t *written )
{
    void *data;
    kern_return_t ret;

    (void)process;
    if (written) *written = 0;
    if ((vm_address_t)ptr != ptr) { set_error( STATUS_ACCESS_DENIED ); return 0; }
    if (!size) return 1;
    if (posix_memalign( &data, getpagesize(), size )) { set_error( STATUS_NO_MEMORY ); return 0; }
    memcpy( data, src, size );
    ret = vm_write( mach_task_self(), (vm_address_t)ptr, (vm_offset_t)data, (mach_msg_type_number_t)size );
    free( data );
    device_mach_error( ret );
    if (ret != KERN_SUCCESS) return 0;
    if (written) *written = size;
    return 1;
}


int send_client_mach_port( struct process *process, mach_port_t port, obj_handle_t handle )
{
    set_error( STATUS_NOT_IMPLEMENTED );
    return -1;
}

mach_port_t thread_get_inflight_mach_port( struct thread *thread, mach_port_t client )
{
    return 0;
}

void thread_clear_mach_ports( struct thread *thread )
{
}

#endif
