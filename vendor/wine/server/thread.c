/*
 * Server-side thread management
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

#include "config.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
#include <time.h>
#include <poll.h>
#ifdef HAVE_SCHED_H
/* FreeBSD needs this for cpu_set_t instead of its cpuset_t */
#define _WITH_CPU_SET_T
#include <sched.h>
#endif
#ifdef HAVE_SYS_RESOURCE_H
#include <sys/resource.h>
#endif
#ifdef __APPLE__
#include <mach/mach_time.h>
#include <mach/thread_act.h>
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"
#include "ddk/wdm.h"

#include "file.h"
#include "igx_exitdbg.h"
#include "handle.h"
#include "process.h"
#include "thread.h"
#include "shared_surface.h"
#include "request.h"
#include "user.h"
#include "security.h"


/* thread queues */

struct thread_wait
{
    struct thread_wait     *next;       /* next wait structure for this thread */
    struct thread          *thread;     /* owner thread */
    int                     count;      /* count of objects */
    int                     flags;
    int                     abandoned;
    enum select_opcode      select;
    client_ptr_t            key;        /* wait key for keyed events */
    client_ptr_t            cookie;     /* magic cookie to return to client */
    abstime_t               when;
    struct timeout_user    *user;
    int                     status;     /* status to return (unless STATUS_PENDING) */
    unsigned int            igx_diag_seq;
    timeout_t               igx_diag_start;
    struct timeout_user    *igx_diag_timer;
    obj_handle_t            igx_diag_handle;
    process_id_t            igx_diag_target_pid;
    thread_id_t             igx_diag_target_tid;
    uintptr_t               igx_diag_object;
    unsigned char           igx_diag_named;
    unsigned char           igx_diag_enabled;
    unsigned char           igx_diag_opened;
    char                    igx_diag_type[32];
    struct wait_queue_entry queues[1];
};

#define IGX_WAIT_DIAG_THRESHOLD ((timeout_t)250 * 10000)
#define IGX_WAIT_DIAG_CAP 64

static unsigned int igx_diag_next;
static int igx_diag_cap_reported;
static int igx_diag_timer_fail_reported;
static unsigned long long igx_diag_short_count[5];
static timeout_t igx_diag_short_max[5];

struct igx_wait_diag
{
    obj_handle_t handle;
    process_id_t target_pid;
    thread_id_t target_tid;
    uintptr_t object;
    unsigned char named;
    char type[32];
};

/* asynchronous procedure calls */

struct thread_apc
{
    struct object       obj;      /* object header */
    struct object      *sync;     /* sync object for wait/signal */
    struct list         entry;    /* queue linked list */
    struct thread      *caller;   /* thread that queued this apc */
    struct object      *owner;    /* object that queued this apc */
    struct reserve     *reserve;  /* reserve object associated with apc object */
    int                 executed; /* has it been executed by the client? */
    obj_handle_t        run_handle;
    union apc_call      call;     /* call arguments */
    union apc_result    result;   /* call results once executed */
};

static void thread_apc_dump( struct object *obj, int verbose );
static struct object *thread_apc_get_sync( struct object *obj );
static void thread_apc_destroy( struct object *obj );
static void clear_apc_queue( struct list *queue );
static void cancel_run_apcs( struct thread *thread );

static const struct object_ops thread_apc_ops =
{
    .size     = sizeof(struct thread_apc),
    .type     = &no_type,
    .dump     = thread_apc_dump,
    .get_sync = thread_apc_get_sync,
    .destroy  = thread_apc_destroy,
};


/* thread CPU context */

struct context
{
    struct object           obj;        /* object header */
    struct object          *sync;       /* sync object for wait/signal */
    unsigned int            status;     /* status of the context */
    int                     cooperative;/* waiting for the cooperative suspend */
    struct context_data     regs[2];    /* context data */
};
#define CTX_NATIVE  0  /* context for native machine */
#define CTX_WOW     1  /* context if thread is inside WoW */

/* flags for registers that always need to be set from the server side */
static const unsigned int system_flags = SERVER_CTX_DEBUG_REGISTERS;

static void context_dump( struct object *obj, int verbose );
static struct object *context_get_sync( struct object *obj );
static void context_destroy( struct object *obj );

static const struct object_ops context_ops =
{
    .size     = sizeof(struct context),
    .type     = &no_type,
    .dump     = context_dump,
    .get_sync = context_get_sync,
    .destroy  = context_destroy,
};


/* thread operations */

static const WCHAR thread_name[] = {'T','h','r','e','a','d'};

struct type_descr thread_type =
{
    { thread_name, sizeof(thread_name) },   /* name */
    THREAD_ALL_ACCESS,                      /* valid_access */
    {                                       /* mapping */
        STANDARD_RIGHTS_READ | THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT,
        STANDARD_RIGHTS_WRITE | THREAD_SET_LIMITED_INFORMATION | THREAD_SET_INFORMATION
        | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_TERMINATE | 0x04,
        STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE | THREAD_RESUME | THREAD_QUERY_LIMITED_INFORMATION,
        THREAD_ALL_ACCESS
    },
};

static void thread_dump( struct object *obj, int verbose );
static struct object *thread_get_sync( struct object *obj );
static unsigned int thread_map_access( struct object *obj, unsigned int access );
static void thread_poll_event( struct fd *fd, int event );
static struct list *thread_get_kernel_obj_list( struct object *obj );
static void thread_destroy( struct object *obj );

static const struct object_ops thread_ops =
{
    .size                = sizeof(struct thread),
    .type                = &thread_type,
    .dump                = thread_dump,
    .get_sync            = thread_get_sync,
    .map_access          = thread_map_access,
    .get_kernel_obj_list = thread_get_kernel_obj_list,
    .destroy             = thread_destroy,
};

static const struct fd_ops thread_fd_ops =
{
    .poll_event = thread_poll_event,
};

static struct list thread_list = LIST_INIT(thread_list);

#if defined(__linux__) && defined(RLIMIT_NICE)
static int nice_limit;

void init_threading(void)
{
    struct rlimit rlimit;

    /* if wineserver has cap_sys_nice we are unlimited, but leave -20 to the user */
    if (!setpriority( PRIO_PROCESS, getpid(), -20 )) nice_limit = -19;
    setpriority( PRIO_PROCESS, getpid(), 0 );

    if (!nice_limit && !getrlimit( RLIMIT_NICE, &rlimit ))
    {
        rlimit.rlim_cur = rlimit.rlim_max;
        setrlimit( RLIMIT_NICE, &rlimit );
        if (rlimit.rlim_max <= 40) nice_limit = 20 - rlimit.rlim_max;
        else if (rlimit.rlim_max == -1) nice_limit = -20;
        if (nice_limit >= 0 && debug_level) fprintf(stderr, "wine: RLIMIT_NICE is <= 20, unable to use setpriority safely\n");
    }
    if (nice_limit < 0 && debug_level) fprintf(stderr, "wine: Using setpriority to control niceness in the [%d,%d] range\n", nice_limit, -nice_limit );
}

static void apply_thread_priority( struct thread *thread )
{
    int min = -nice_limit, max = nice_limit, range = max - min, niceness;
    int effective_priority = get_effective_thread_priority( thread );

    if (nice_limit >= 0) return;

    /* FIXME: handle realtime priorities using SCHED_RR if possible */
    if (effective_priority >= LOW_REALTIME_PRIORITY) effective_priority = LOW_REALTIME_PRIORITY - 1;
    /* map an NT application band [1,15] priority to [-nice_limit, nice_limit] */
    niceness = (min + (effective_priority - 1) * range / 14);
    setpriority( PRIO_PROCESS, thread->unix_tid, niceness );
}

#elif defined(__APPLE__)
static unsigned int mach_ticks_per_second;

void init_threading(void)
{
    struct mach_timebase_info tb_info;
    if (mach_timebase_info( &tb_info ) == KERN_SUCCESS)
    {
        mach_ticks_per_second = (tb_info.denom * 1000000000U) / tb_info.numer;
    }
    else
    {
        const unsigned int best_guess = 24000000U;
        mach_ticks_per_second = best_guess;
    }
}

static int get_mach_importance( int effective_priority )
{
    int min = -31, max = 32, range = max - min;
    return min + (effective_priority - 1) * range / 14;
}

static void apply_thread_priority( struct thread *thread )
{
    kern_return_t kr;
    mach_msg_type_name_t type;
    int throughput_qos, latency_qos;
    struct thread_extended_policy thread_extended_policy;
    struct thread_precedence_policy thread_precedence_policy;
    mach_port_t thread_port, process_port = thread->process->process_port;
    int effective_priority = get_effective_thread_priority( thread );

    if (!process_port) return;
    kr = mach_port_extract_right( process_port, thread->unix_tid,
                                  MACH_MSG_TYPE_COPY_SEND, &thread_port, &type );
    if (kr != KERN_SUCCESS) return;
    /* effective priority 15 is for time-critical threads, so not compute-bound */
    thread_extended_policy.timeshare = effective_priority > 14 ? 0 : 1;
    thread_precedence_policy.importance = get_mach_importance( effective_priority );
    /* adapted from the QoS table at xnu/osfmk/kern/thread_policy.c */
    switch (thread->base_priority)
    {
    case THREAD_PRIORITY_IDLE: /* THREAD_QOS_MAINTENANCE */
    case THREAD_PRIORITY_LOWEST: /* THREAD_QOS_BACKGROUND */
        throughput_qos = THROUGHPUT_QOS_TIER_5;
        latency_qos = LATENCY_QOS_TIER_3;
        break;
    case THREAD_PRIORITY_BELOW_NORMAL: /* THREAD_QOS_UTILITY */
        throughput_qos = THROUGHPUT_QOS_TIER_2;
        latency_qos = LATENCY_QOS_TIER_3;
        break;
    case THREAD_PRIORITY_NORMAL: /* THREAD_QOS_LEGACY */
    case THREAD_PRIORITY_ABOVE_NORMAL: /* THREAD_QOS_USER_INITIATED */
        throughput_qos = THROUGHPUT_QOS_TIER_1;
        latency_qos = LATENCY_QOS_TIER_1;
        break;
    case THREAD_PRIORITY_HIGHEST: /* THREAD_QOS_USER_INTERACTIVE */
        throughput_qos = THROUGHPUT_QOS_TIER_0;
        latency_qos = LATENCY_QOS_TIER_0;
        break;
    case THREAD_PRIORITY_TIME_CRITICAL:
    default: /* THREAD_QOS_UNSPECIFIED */
        throughput_qos = THROUGHPUT_QOS_TIER_UNSPECIFIED;
        latency_qos = LATENCY_QOS_TIER_UNSPECIFIED;
        break;
    }
    /* QOS_UNSPECIFIED is assigned the highest tier available, so it does not provide a limit */
    if (effective_priority >= LOW_REALTIME_PRIORITY || effective_priority > thread->priority)
    {
        throughput_qos = THROUGHPUT_QOS_TIER_UNSPECIFIED;
        latency_qos = LATENCY_QOS_TIER_UNSPECIFIED;
    }

    thread_policy_set( thread_port, THREAD_LATENCY_QOS_POLICY, (thread_policy_t)&latency_qos,
                       THREAD_LATENCY_QOS_POLICY_COUNT );
    thread_policy_set( thread_port, THREAD_THROUGHPUT_QOS_POLICY, (thread_policy_t)&throughput_qos,
                       THREAD_THROUGHPUT_QOS_POLICY_COUNT );
    thread_policy_set( thread_port, THREAD_EXTENDED_POLICY, (thread_policy_t)&thread_extended_policy,
                       THREAD_EXTENDED_POLICY_COUNT );
    thread_policy_set( thread_port, THREAD_PRECEDENCE_POLICY, (thread_policy_t)&thread_precedence_policy,
                       THREAD_PRECEDENCE_POLICY_COUNT );
    if (effective_priority >= LOW_REALTIME_PRIORITY)
    {
        /* For realtime threads we are requesting from the scheduler to be moved
         * into the Mach realtime band (96-127) above the kernel.
         * The scheduler will bump us back into the application band though if we
         * lie too much about our computation constraints...
         * The maximum available amount of resources granted in that band is using
         * half of the available bus cycles, and computation (nominally 1/10 of
         * the time constraint) is a hint to the scheduler where to place our
         * realtime threads relative to each other.
         * If someone is violating the time contraint policy, they will be moved
         * back where they were (non-timeshare application band with very high
         * importance), which is on XNU equivalent to setting SCHED_RR with the
         * pthread API. */
        struct thread_time_constraint_policy thread_time_constraint_policy;
        int realtime_priority = effective_priority - LOW_REALTIME_PRIORITY + 1;
        unsigned int max_constraint = mach_ticks_per_second / 2;
        unsigned int max_computation = max_constraint / 10;
        /* unfortunately we can't give a hint for the periodicity of calculations */
        thread_time_constraint_policy.period = 0;
        thread_time_constraint_policy.constraint = max_constraint;
        thread_time_constraint_policy.computation = realtime_priority * max_computation / 16;
        thread_time_constraint_policy.preemptible = effective_priority == HIGH_PRIORITY ? 0 : 1;
        thread_policy_set( thread_port, THREAD_TIME_CONSTRAINT_POLICY,
                           (thread_policy_t)&thread_time_constraint_policy,
                           THREAD_TIME_CONSTRAINT_POLICY_COUNT );
    }
    mach_port_deallocate( mach_task_self(), thread_port );
}

#else

void init_threading(void)
{
}

static void apply_thread_priority( struct thread *thread )
{
}

#endif

/* initialize the structure for a newly allocated thread */
static inline void init_thread_structure( struct thread *thread )
{
    int i;

    thread->sync            = NULL;
    thread->alert_sync      = NULL;
    thread->igx_dying       = 0;
    thread->igx_dying_start = 0;
    thread->igx_dying_polls = 0;
    thread->igx_dying_timer = NULL;
    thread->unix_pid        = -1;  /* not known yet */
    thread->unix_tid        = -1;  /* not known yet */
    thread->context         = NULL;
    thread->teb             = 0;
    thread->entry_point     = 0;
    thread->system_regs     = 0;
    thread->queue           = NULL;
    thread->wait            = NULL;
    thread->error           = 0;
    thread->req_data        = NULL;
    thread->req_toread      = 0;
    thread->reply_data      = NULL;
    thread->reply_towrite   = 0;
    thread->request_fd      = NULL;
    thread->reply_fd        = NULL;
    thread->wait_fd         = NULL;
    thread->state           = RUNNING;
    thread->exit_code       = 0;
    thread->priority        = 0;
    thread->base_priority   = 0;
    thread->disable_boost   = 0;
    thread->suspend         = 0;
    thread->dbg_hidden      = 0;
    thread->bypass_proc_suspend = 0;
    thread->is_system       = 0;
    thread->desktop_users   = 0;
    thread->token           = NULL;
    thread->desc            = NULL;
    thread->desc_len        = 0;

    thread->creation_time = current_time;
    thread->exit_time     = 0;
    thread->completion_wait = NULL;

    list_init( &thread->mutex_list );
    list_init( &thread->d3dkmt_mutexes );
    list_init( &thread->system_apc );
    list_init( &thread->run_apc );
    list_init( &thread->user_apc );
    list_init( &thread->kernel_object );

    for (i = 0; i < MAX_INFLIGHT_FDS; i++)
        thread->inflight[i].server = thread->inflight[i].client = -1;
    memset( thread->inflight_ports, 0, sizeof(thread->inflight_ports) );
}

static inline int is_thread_suspended( struct thread *thread )
{
    if (thread->context && thread->context->cooperative) return 0;
    if (thread->suspend) return 1;
    return !thread->bypass_proc_suspend && thread->process->suspend;
}

static inline int is_suspend_select_wait( struct thread *thread )
{
    struct thread_wait *wait = thread->wait;

    return wait && !wait->count && wait->select == SELECT_NONE &&
           (wait->flags & SELECT_INTERRUPTIBLE) && wait->cookie &&
           thread->context && thread->context->status == STATUS_SUCCESS &&
           thread->suspend_cookie == wait->cookie;
}

/* check if address looks valid for a client-side data structure (TEB etc.) */
static inline int is_valid_address( client_ptr_t addr )
{
    return addr && !(addr % sizeof(int));
}


/* dump a context on stdout for debugging purposes */
static void context_dump( struct object *obj, int verbose )
{
    struct context *context = (struct context *)obj;
    assert( obj->ops == &context_ops );

    fprintf( stderr, "context flags=%x/%x\n",
             context->regs[CTX_NATIVE].flags, context->regs[CTX_WOW].flags );
}


static struct object *context_get_sync( struct object *obj )
{
    struct context *context = (struct context *)obj;
    assert( obj->ops == &context_ops );
    return grab_object( context->sync );
}

static void context_destroy( struct object *obj )
{
    struct context *context = (struct context *)obj;
    assert( obj->ops == &context_ops );
    if (context->sync) release_object( context->sync );
}

static struct context *create_thread_context( struct thread *thread )
{
    struct context *context;
    if (!(context = alloc_object( &context_ops ))) return NULL;
    context->sync        = NULL;
    context->status      = STATUS_PENDING;
    context->cooperative = 0;
    memset( &context->regs, 0, sizeof(context->regs) );
    context->regs[CTX_NATIVE].machine = native_machine;

    if (!(context->sync = create_internal_sync( 1, 0 )))
    {
        release_object( context );
        return NULL;
    }

    return context;
}


/* create a new thread */
struct thread *create_thread( int fd, struct process *process, const struct security_descriptor *sd )
{
    struct desktop *desktop;
    struct thread *thread;
    int request_pipe[2];

    if (fd == -1)
    {
        if (pipe( request_pipe ) == -1)
        {
            file_set_error();
            return NULL;
        }
        if (send_client_fd( process, request_pipe[1], SERVER_PROTOCOL_VERSION ) == -1)
        {
            close( request_pipe[0] );
            close( request_pipe[1] );
            return NULL;
        }
        close( request_pipe[1] );
        fd = request_pipe[0];
    }

    if (process->is_terminating)
    {
        close( fd );
        set_error( STATUS_PROCESS_IS_TERMINATING );
        return NULL;
    }

    if (!(thread = alloc_object( &thread_ops )))
    {
        close( fd );
        return NULL;
    }

    init_thread_structure( thread );

    thread->process = (struct process *)grab_object( process );
    thread->desktop = 0;
    thread->affinity = process->affinity;
    thread->disable_boost = process->disable_boost;
    if (!current) current = thread;

    list_add_tail( &thread_list, &thread->entry );

    if (sd && !set_sd_defaults_from_token( &thread->obj, sd,
                                           OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                           DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION,
                                           process->token ))
    {
        close( fd );
        release_object( thread );
        return NULL;
    }
    if (!(thread->id = alloc_ptid( thread )))
    {
        close( fd );
        release_object( thread );
        return NULL;
    }
    if (!(thread->request_fd = create_anonymous_fd( &thread_fd_ops, fd, &thread->obj, 0 ))) goto error;
    if (!(thread->sync = create_internal_sync( 1, 0 ))) goto error;
    if (get_inproc_device_fd() >= 0 && !(thread->alert_sync = create_inproc_internal_sync( 1, 0 ))) goto error;

    if (process->desktop)
    {
        if (!(desktop = get_desktop_obj( process, process->desktop, 0 ))) clear_error();  /* ignore errors */
        else
        {
            set_thread_default_desktop( thread, desktop, process->desktop );
            release_object( desktop );
        }
    }

    set_fd_events( thread->request_fd, POLLIN );  /* start listening to events */
    return thread;

error:
    release_object( thread );
    return NULL;
}

/* handle a client event */
static void thread_poll_event( struct fd *fd, int event )
{
    struct thread *thread = get_fd_user( fd );
    assert( thread->obj.ops == &thread_ops );

    grab_object( thread );
    if (event & (POLLERR | POLLHUP)) kill_thread( thread, 0 );
    else if (event & POLLIN) read_request( thread );
    else if (event & POLLOUT) write_reply( thread );
    release_object( thread );
}

static struct list *thread_get_kernel_obj_list( struct object *obj )
{
    struct thread *thread = (struct thread *)obj;
    return &thread->kernel_object;
}

/* cleanup everything that is no longer needed by a dead thread */
/* used by destroy_thread and kill_thread */
static void cleanup_thread( struct thread *thread )
{
    int i;

    cleanup_thread_completion( thread );
    if (thread->context)
    {
        thread->context->status = STATUS_ACCESS_DENIED;
        signal_sync( thread->context->sync );
        release_object( thread->context );
        thread->context = NULL;
    }
    clear_apc_queue( &thread->system_apc );
    cancel_run_apcs( thread );
    clear_apc_queue( &thread->user_apc );
    free( thread->req_data );
    free( thread->reply_data );
    if (thread->request_fd) release_object( thread->request_fd );
    if (thread->reply_fd) release_object( thread->reply_fd );
    if (thread->wait_fd) release_object( thread->wait_fd );
    cleanup_clipboard_thread(thread);
    destroy_thread_windows( thread );
    free_msg_queue( thread );
    release_thread_desktop( thread, 1 );
    for (i = 0; i < MAX_INFLIGHT_FDS; i++)
    {
        if (thread->inflight[i].client != -1)
        {
            close( thread->inflight[i].server );
            thread->inflight[i].client = thread->inflight[i].server = -1;
        }
    }
    thread_clear_mach_ports( thread );
    free( thread->desc );
    thread->req_data = NULL;
    thread->reply_data = NULL;
    thread->request_fd = NULL;
    thread->reply_fd = NULL;
    thread->wait_fd = NULL;
    thread->desktop = 0;
    thread->desc = NULL;
    thread->desc_len = 0;
}

/* destroy a thread when its refcount is 0 */
static void thread_destroy( struct object *obj )
{
    struct thread *thread = (struct thread *)obj;
    assert( obj->ops == &thread_ops );

    list_remove( &thread->entry );
    cleanup_thread( thread );
    release_object( thread->process );
    if (thread->id) free_ptid( thread->id );
    if (thread->token) release_object( thread->token );
    if (thread->alert_sync) release_object( thread->alert_sync );
    if (thread->sync) release_object( thread->sync );
}

/* dump a thread on stdout for debugging purposes */
static void thread_dump( struct object *obj, int verbose )
{
    struct thread *thread = (struct thread *)obj;
    assert( obj->ops == &thread_ops );

    fprintf( stderr, "Thread id=%04x unix pid=%d unix tid=%d state=%d\n",
             thread->id, thread->unix_pid, thread->unix_tid, thread->state );
}

static struct object *thread_get_sync( struct object *obj )
{
    struct thread *thread = (struct thread *)obj;
    assert( obj->ops == &thread_ops );
    return grab_object( thread->sync );
}

static unsigned int thread_map_access( struct object *obj, unsigned int access )
{
    access = default_map_access( obj, access );
    if (access & THREAD_QUERY_INFORMATION) access |= THREAD_QUERY_LIMITED_INFORMATION;
    if (access & THREAD_SET_INFORMATION) access |= THREAD_SET_LIMITED_INFORMATION;
    return access;
}

static void thread_apc_dump( struct object *obj, int verbose )
{
    struct thread_apc *apc = (struct thread_apc *)obj;
    assert( obj->ops == &thread_apc_ops );

    fprintf( stderr, "APC owner=%p type=%u\n", apc->owner, apc->call.type );
}

static struct object *thread_apc_get_sync( struct object *obj )
{
    struct thread_apc *apc = (struct thread_apc *)obj;
    assert( obj->ops == &thread_apc_ops );
    return grab_object( apc->sync );
}

static void thread_apc_destroy( struct object *obj )
{
    struct thread_apc *apc = (struct thread_apc *)obj;

    if (apc->caller) release_object( apc->caller );
    if (apc->owner)
    {
        if (apc->result.type == APC_ASYNC_IO)
            async_set_result( apc->owner, apc->result.async_io.status, apc->result.async_io.total );
        else if (apc->call.type == APC_ASYNC_IO)
            async_set_result( apc->owner, apc->call.async_io.status, 0 );
        release_object( apc->owner );
    }
    if (apc->sync) release_object( apc->sync );
    reserve_obj_unbind( apc->reserve );
}

/* queue an async procedure call */
static struct thread_apc *create_apc( struct object *owner, const union apc_call *call_data )
{
    struct thread_apc *apc;

    if ((apc = alloc_object( &thread_apc_ops )))
    {
        apc->sync        = NULL;
        if (call_data) apc->call = *call_data;
        else apc->call.type = APC_NONE;
        apc->caller      = NULL;
        apc->owner       = owner;
        apc->reserve     = NULL;
        apc->executed    = 0;
        apc->run_handle  = 0;
        apc->result.type = APC_NONE;
        if (owner) grab_object( owner );

        if (!(apc->sync = create_internal_sync( 1, 0 )))
        {
            release_object( apc );
            return NULL;
        }
    }
    return apc;
}

/* get a thread pointer from a thread id (and increment the refcount) */
struct thread *get_thread_from_id( thread_id_t id )
{
    struct object *obj = get_ptid_entry( id );

    if (obj && obj->ops == &thread_ops) return (struct thread *)grab_object( obj );
    set_error( STATUS_INVALID_CID );
    return NULL;
}

/* get a thread from a handle (and increment the refcount) */
struct thread *get_thread_from_handle( obj_handle_t handle, unsigned int access )
{
    return (struct thread *)get_handle_obj( current->process, handle,
                                            access, &thread_ops );
}

/* find a thread from a Unix tid */
struct thread *get_thread_from_tid( int tid )
{
    struct thread *thread;

    LIST_FOR_EACH_ENTRY( thread, &thread_list, struct thread, entry )
    {
        if (thread->unix_tid == tid) return thread;
    }
    return NULL;
}

/* find a thread from a Unix pid */
struct thread *get_thread_from_pid( int pid )
{
    struct thread *thread;

    LIST_FOR_EACH_ENTRY( thread, &thread_list, struct thread, entry )
    {
        if (thread->unix_pid == pid) return thread;
    }
    return NULL;
}

int set_thread_affinity( struct thread *thread, affinity_t affinity )
{
    int ret = 0;
#ifdef HAVE_SCHED_SETAFFINITY
    if (thread->unix_tid != -1)
    {
        cpu_set_t set;
        int i;
        affinity_t mask;

        CPU_ZERO( &set );
        for (i = 0, mask = 1; mask; i++, mask <<= 1)
            if (affinity & mask) CPU_SET( i, &set );

        ret = sched_setaffinity( thread->unix_tid, sizeof(set), &set );
    }
#endif
    if (!ret) thread->affinity = affinity;
    return ret;
}

affinity_t get_thread_affinity( struct thread *thread )
{
    affinity_t mask = 0;
#ifdef HAVE_SCHED_SETAFFINITY
    if (thread->unix_tid != -1)
    {
        cpu_set_t set;
        unsigned int i;

        if (!sched_getaffinity( thread->unix_tid, sizeof(set), &set ))
            for (i = 0; i < 8 * sizeof(mask); i++)
                if (CPU_ISSET( i, &set )) mask |= (affinity_t)1 << i;
    }
#endif
    if (!mask) mask = ~(affinity_t)0;
    return mask;
}

int get_effective_thread_priority( struct thread *thread )
{
    int priority = thread->priority;

    if (thread->disable_boost || priority >= LOW_REALTIME_PRIORITY)
        return priority;

    if (get_process_first_thread( thread->process ) == thread)
        priority++;

    return min( priority, LOW_REALTIME_PRIORITY - 1 );
}

unsigned int set_thread_priority( struct thread *thread, int priority )
{
    int priority_class = thread->process->priority;

    if (priority < LOW_PRIORITY + 1 || priority > HIGH_PRIORITY) return STATUS_INVALID_PARAMETER;
    if (priority_class != PROCESS_PRIOCLASS_REALTIME && priority >= LOW_REALTIME_PRIORITY) return STATUS_PRIVILEGE_NOT_HELD;

    thread->priority = priority;

    /* if thread is gone or hasn't started yet, this will be called again from init_thread with a unix_tid */
    if (thread->state == RUNNING && thread->unix_tid != -1) apply_thread_priority( thread );

    return STATUS_SUCCESS;
}

#define THREAD_PRIORITY_REALTIME_HIGHEST 6
#define THREAD_PRIORITY_REALTIME_LOWEST -7

/* sets the thread base priority level, relative to its process base priority */
unsigned int set_thread_base_priority( struct thread *thread, int base_priority )
{
    int priority;
    int is_realtime = thread->process->priority == PROCESS_PRIOCLASS_REALTIME;

    if (base_priority != THREAD_PRIORITY_IDLE && base_priority != THREAD_PRIORITY_TIME_CRITICAL)
    {
        int min = is_realtime ? THREAD_PRIORITY_REALTIME_LOWEST : THREAD_PRIORITY_LOWEST;
        int max = is_realtime ? THREAD_PRIORITY_REALTIME_HIGHEST : THREAD_PRIORITY_HIGHEST;

        if (base_priority < min || base_priority > max)
            return STATUS_INVALID_PARAMETER;
    }

    thread->base_priority = base_priority;

    switch (base_priority)
    {
    case THREAD_PRIORITY_IDLE:
        priority = is_realtime ? LOW_REALTIME_PRIORITY : LOW_PRIORITY + 1;
        break;
    case THREAD_PRIORITY_TIME_CRITICAL:
        priority = is_realtime ? HIGH_PRIORITY : LOW_REALTIME_PRIORITY - 1;
        break;
    default:
        priority = thread->process->base_priority + base_priority;
        break;
    }

    return set_thread_priority( thread, priority );
}

void set_thread_disable_boost( struct thread *thread, int disable_boost )
{
    thread->disable_boost = disable_boost;
    apply_thread_priority( thread );
}

/* set all information about a thread */
static void set_thread_info( struct thread *thread,
                             const struct set_thread_info_request *req )
{
    if (req->mask & SET_THREAD_INFO_PRIORITY)
    {
        unsigned int status = set_thread_priority( thread, req->priority );
        if (status) set_error( status );
    }
    if (req->mask & SET_THREAD_INFO_BASE_PRIORITY)
    {
        unsigned int status = set_thread_base_priority( thread, req->base_priority );
        if (status) set_error( status );
    }
    if (req->mask & SET_THREAD_INFO_AFFINITY)
    {
        affinity_t affinity = req->affinity & req->system_affinity;
        if (!affinity || (affinity & thread->process->affinity) != affinity)
            set_error( STATUS_INVALID_PARAMETER );
        else if (thread->state == TERMINATED)
            set_error( STATUS_THREAD_IS_TERMINATING );
        else if (set_thread_affinity( thread, affinity ))
            file_set_error();
    }
    else if (req->mask & SET_THREAD_INFO_GROUP_AFFINITY)
    {
        affinity_t affinity = req->affinity;
        if (!affinity) affinity = thread->process->affinity & req->system_affinity;
        if (affinity & ~req->system_affinity)
            set_error( STATUS_INVALID_PARAMETER );
        else if (thread->state == TERMINATED)
            set_error( STATUS_THREAD_IS_TERMINATING );
        else
        {
            if (affinity & ~thread->process->affinity) thread->process->affinity = ~0;
            if (set_thread_affinity( thread, affinity )) file_set_error();
        }
    }
    if (req->mask & SET_THREAD_INFO_TOKEN)
        security_set_thread_token( thread, req->token );
    if (req->mask & SET_THREAD_INFO_ENTRYPOINT)
        thread->entry_point = req->entry_point;
    if (req->mask & SET_THREAD_INFO_DBG_HIDDEN)
        thread->dbg_hidden = 1;
    if (req->mask & SET_THREAD_INFO_DISABLE_BOOST)
        set_thread_disable_boost( thread, req->disable_boost );
    if (req->mask & SET_THREAD_INFO_DESCRIPTION)
    {
        WCHAR *desc;
        data_size_t desc_len = get_req_data_size();

        if (desc_len)
        {
            if ((desc = mem_alloc( desc_len )))
            {
                memcpy( desc, get_req_data(), desc_len );
                free( thread->desc );
                thread->desc = desc;
                thread->desc_len = desc_len;
            }
        }
        else
        {
            free( thread->desc );
            thread->desc = NULL;
            thread->desc_len = 0;
        }
    }
}

/* stop a thread (at the Unix level) */
void stop_thread( struct thread *thread )
{
    if (thread->context) return;  /* already suspended, no need for a signal */
    if (!(thread->context = create_thread_context( thread ))) return;
    /* can't stop a thread while initialisation is in progress */
    if (is_process_init_done(thread->process)) send_thread_signal( thread, SIGUSR1 );
}

static int igamecx_p6119_susp_trace(void)
{
    static int v = -1;
    if (v < 0) { const char *e = getenv( "IGAMECX_P6_119_REQ_TRACE" ); v = (e && *e == '1'); }
    return v;
}

/* suspend a thread */
int suspend_thread( struct thread *thread )
{
    int old_count = thread->suspend;
    if (thread->suspend < MAXIMUM_SUSPEND_COUNT)
    {
        if (!is_thread_suspended( thread )) stop_thread( thread );
        thread->suspend++;
    }
    else set_error( STATUS_SUSPEND_COUNT_EXCEEDED );
    if (igamecx_p6119_susp_trace())
        fprintf( stderr, "[iGameCX P6-119 susp] SUSPEND t%04x p%04x by=t%04x p%04x count %d->%d\n",
                 thread->id, get_process_id( thread->process ),
                 current ? current->id : 0, (current && current->process) ? get_process_id( current->process ) : 0,
                 old_count, thread->suspend );
    return old_count;
}

/* resume a thread */
int resume_thread( struct thread *thread )
{
    int old_count = thread->suspend;
    if (thread->suspend > 0)
    {
        if (!(--thread->suspend)) resume_delayed_debug_events( thread );
        if (!is_thread_suspended( thread ))
        {
            if (igamecx_p6206_is_javaw( thread->process ))
                igamecx_p6206_suspend_log( "WAKE_REQUESTED path=generic actor=unknown target_p=%04x target_t=%04x thread=%d process=%d bypass=%d",
                                           get_process_id( thread->process ), thread->id, thread->suspend,
                                           thread->process->suspend, thread->bypass_proc_suspend );
            wake_thread( thread );
        }
    }
    if (igamecx_p6119_susp_trace())
        fprintf( stderr, "[iGameCX P6-119 susp] RESUME t%04x p%04x by=t%04x p%04x count %d->%d\n",
                 thread->id, get_process_id( thread->process ),
                 current ? current->id : 0, (current && current->process) ? get_process_id( current->process ) : 0,
                 old_count, thread->suspend );
    return old_count;
}

/* add a thread to an object wait queue; return 1 if OK, 0 on error */
int add_queue( struct object *obj, struct wait_queue_entry *entry )
{
    list_add_tail( &obj->wait_queue, &entry->entry );
    return 1;
}

/* remove a thread from an object wait queue */
void remove_queue( struct object *obj, struct wait_queue_entry *entry )
{
    list_remove( &entry->entry );
}

struct thread *get_wait_queue_thread( struct wait_queue_entry *entry )
{
    return entry->wait->thread;
}

enum select_opcode get_wait_queue_select_op( struct wait_queue_entry *entry )
{
    return entry->wait->select;
}

client_ptr_t get_wait_queue_key( struct wait_queue_entry *entry )
{
    return entry->wait->key;
}

void make_wait_abandoned( struct wait_queue_entry *entry )
{
    entry->wait->abandoned = 1;
}

void set_wait_status( struct wait_queue_entry *entry, int status )
{
    entry->wait->status = status;
}

static void object_sync_satisfied( struct object *obj, struct wait_queue_entry *entry )
{
    struct object *sync = get_obj_sync( obj );
    if (sync->ops->satisfied) sync->ops->satisfied( sync, entry );
    release_object( sync );
}

static void object_sync_remove_queue( struct object *obj, struct wait_queue_entry *entry )
{
    struct object *sync = get_obj_sync( obj );
    sync->ops->remove_queue( sync, entry );
    release_object( sync );
}

static int object_sync_add_queue( struct object *obj, struct wait_queue_entry *entry )
{
    struct object *sync = get_obj_sync( obj );
    int ret = 0;

    if (sync->ops->add_queue) ret = sync->ops->add_queue( sync, entry );
    else set_error( STATUS_OBJECT_TYPE_MISMATCH );
    release_object( sync );
    return ret;
}

static int object_sync_signaled( struct object *obj, struct wait_queue_entry *entry )
{
    struct object *sync = get_obj_sync( obj );
    int ret = sync->ops->signaled( sync, entry );
    release_object( sync );
    return ret;
}

void signal_sync( struct object *obj )
{
    obj->ops->signal( obj, 0, 1 );
}

void reset_sync( struct object *obj )
{
    obj->ops->signal( obj, 0, 0 );
}

static unsigned int igx_diag_type_bucket( const char *type )
{
    if (!strcmp( type, "Mutant" )) return 0;
    if (!strcmp( type, "Event" )) return 1;
    if (!strcmp( type, "Process" )) return 2;
    if (!strcmp( type, "Thread" )) return 3;
    return 4;
}

static void igx_diag_print_identity( const char *tag, struct thread_wait *wait, timeout_t duration )
{
    fprintf( stderr, "[iGameCX P6-206 WAIT] %s seq=%u p%04x t%04x h=%04x type=%s named=%u obj=%llx target_p=%04x target_t=%04x dur100ns=%lld short_count=%llu/%llu/%llu/%llu/%llu short_max=%lld/%lld/%lld/%lld/%lld\n",
             tag, wait->igx_diag_seq, get_process_id( wait->thread->process ), wait->thread->id,
             wait->igx_diag_handle, wait->igx_diag_type, wait->igx_diag_named,
             (unsigned long long)wait->igx_diag_object, wait->igx_diag_target_pid,
             wait->igx_diag_target_tid, (long long)duration,
             igx_diag_short_count[0], igx_diag_short_count[1], igx_diag_short_count[2],
             igx_diag_short_count[3], igx_diag_short_count[4],
             (long long)igx_diag_short_max[0], (long long)igx_diag_short_max[1],
             (long long)igx_diag_short_max[2], (long long)igx_diag_short_max[3],
             (long long)igx_diag_short_max[4] );
}

static int igx_diag_admit_long( struct thread_wait *wait, const char *tag, timeout_t duration )
{
    if (igx_diag_next >= IGX_WAIT_DIAG_CAP)
    {
        if (!igx_diag_cap_reported)
        {
            igx_diag_cap_reported = 1;
            fprintf( stderr, "[iGameCX P6-206 WAIT] CAP long_limit=%u further_long_waits_unobserved=1\n",
                     IGX_WAIT_DIAG_CAP );
        }
        return 0;
    }
    wait->igx_diag_seq = ++igx_diag_next;
    igx_diag_print_identity( tag, wait, duration );
    return 1;
}

static void igx_diag_open_timeout( void *private )
{
    struct thread_wait *wait = private;
    timeout_t duration;

    wait->igx_diag_timer = NULL;
    duration = monotonic_counter() - wait->igx_diag_start;
    if (igx_diag_admit_long( wait, "OPEN", duration )) wait->igx_diag_opened = 1;
}

static void igx_diag_arm_pending_wait( struct thread_wait *wait )
{
    timeout_t elapsed, remaining;
    unsigned int saved_error;

    if (!wait->igx_diag_enabled) return;
    elapsed = monotonic_counter() - wait->igx_diag_start;
    if (elapsed >= IGX_WAIT_DIAG_THRESHOLD)
    {
        igx_diag_open_timeout( wait );
        return;
    }
    remaining = IGX_WAIT_DIAG_THRESHOLD - elapsed;
    saved_error = get_error();
    wait->igx_diag_timer = add_timeout_user( -remaining, igx_diag_open_timeout, wait );
    if (!wait->igx_diag_timer && !igx_diag_timer_fail_reported)
    {
        igx_diag_timer_fail_reported = 1;
        fprintf( stderr, "[iGameCX P6-206 WAIT] TIMER_FAIL error_preserved=%08x\n", saved_error );
    }
    set_error( saved_error );
}

/* finish waiting */
static unsigned int end_wait( struct thread *thread, unsigned int status )
{
    struct thread_wait *wait = thread->wait;
    struct wait_queue_entry *entry;
    int i;

    assert( wait );
    thread->wait = wait->next;

    if (wait->igx_diag_timer)
    {
        remove_timeout_user( wait->igx_diag_timer );
        wait->igx_diag_timer = NULL;
    }

    if (status < wait->count)  /* wait satisfied, tell it to the objects */
    {
        wait->status = status;
        if (wait->select == SELECT_WAIT_ALL)
        {
            for (i = 0, entry = wait->queues; i < wait->count; i++, entry++)
                object_sync_satisfied( entry->obj, entry );
        }
        else
        {
            entry = wait->queues + status;
            object_sync_satisfied( entry->obj, entry );
        }
        status = wait->status;
        if (wait->abandoned) status += STATUS_ABANDONED_WAIT_0;
    }
    if (wait->igx_diag_enabled)
    {
        timeout_t duration = monotonic_counter() - wait->igx_diag_start;
        if (wait->igx_diag_opened)
            fprintf( stderr, "[iGameCX P6-206 WAIT] RETURN seq=%u p%04x t%04x status=%08x dur100ns=%lld\n",
                     wait->igx_diag_seq, get_process_id( thread->process ), thread->id, status,
                     (long long)duration );
        else if (duration >= IGX_WAIT_DIAG_THRESHOLD)
        {
            if (igx_diag_admit_long( wait, "COMPLETE_LONG", duration ))
                fprintf( stderr, "[iGameCX P6-206 WAIT] RETURN seq=%u p%04x t%04x status=%08x dur100ns=%lld\n",
                         wait->igx_diag_seq, get_process_id( thread->process ), thread->id, status,
                         (long long)duration );
        }
        else
        {
            unsigned int bucket = igx_diag_type_bucket( wait->igx_diag_type );
            igx_diag_short_count[bucket]++;
            if (duration > igx_diag_short_max[bucket]) igx_diag_short_max[bucket] = duration;
        }
    }
    for (i = 0, entry = wait->queues; i < wait->count; i++, entry++)
    {
        object_sync_remove_queue( entry->obj, entry );
        release_object( entry->obj );
        entry->obj = NULL;
    }
    if (wait->user) remove_timeout_user( wait->user );
    free( wait );
    return status;
}

/* build the thread wait structure */
static int wait_on( const union select_op *select_op, unsigned int count, struct object *objects[],
                    int flags, abstime_t when, const struct igx_wait_diag *diag )
{
    struct thread_wait *wait;
    struct wait_queue_entry *entry;
    unsigned int i;

    if (!(wait = mem_alloc( FIELD_OFFSET(struct thread_wait, queues[count]) ))) return 0;
    wait->next    = current->wait;
    wait->thread  = current;
    wait->count   = count;
    wait->flags   = flags;
    wait->select  = select_op->op;
    wait->cookie  = 0;
    wait->user    = NULL;
    wait->when = when;
    wait->abandoned = 0;
    wait->igx_diag_seq = 0;
    wait->igx_diag_start = 0;
    wait->igx_diag_timer = NULL;
    wait->igx_diag_handle = 0;
    wait->igx_diag_target_pid = 0;
    wait->igx_diag_target_tid = 0;
    wait->igx_diag_object = 0;
    wait->igx_diag_named = 0;
    wait->igx_diag_enabled = 0;
    wait->igx_diag_opened = 0;
    wait->igx_diag_type[0] = 0;
    if (diag)
    {
        static int armed_reported;
        wait->igx_diag_start = monotonic_counter();
        wait->igx_diag_handle = diag->handle;
        wait->igx_diag_target_pid = diag->target_pid;
        wait->igx_diag_target_tid = diag->target_tid;
        wait->igx_diag_object = diag->object;
        wait->igx_diag_named = diag->named;
        memcpy( wait->igx_diag_type, diag->type, sizeof(wait->igx_diag_type) );
        if (!wait->igx_diag_type[0]) strcpy( wait->igx_diag_type, "unknown" );
        wait->igx_diag_enabled = 1;
        if (!armed_reported)
        {
            armed_reported = 1;
            fprintf( stderr, "[iGameCX P6-206 WAIT] ARMED threshold_ms=250 duration_unit=100ns long_cap=%u\n",
                     IGX_WAIT_DIAG_CAP );
        }
    }
    current->wait = wait;

    for (i = 0, entry = wait->queues; i < count; i++, entry++)
    {
        struct object *obj = objects[i];
        entry->wait = wait;
        if (!object_sync_add_queue( obj, entry ))
        {
            wait->count = i;
            end_wait( current, get_error() );
            return 0;
        }

        entry->obj = grab_object( obj );
    }

    return current->wait ? 1 : 0;
}

static int igx_wait_trace(void)
{
    static int v = -1;
    if (v < 0) { const char *e = getenv( "IGAMECX_WAIT_TRACE" ); v = (e && *e == '1'); }
    return v;
}
static int igx_p6206_wait_trace(void)
{
    static int v = -1;
    if (v < 0) { const char *e = getenv( "IGAMECX_P6206_WAIT_TRACE" ); v = (e && *e == '1'); }
    return v;
}
static void igx_ascii_from_wchar( char *dst, size_t dn, const WCHAR *s, data_size_t blen )
{
    size_t n = blen / sizeof(WCHAR), j = 0;
    if (!s || !dn) { if (dn) dst[0] = 0; return; }
    for (size_t k = 0; k < n && j < dn - 1; k++) { WCHAR c = s[k]; dst[j++] = (c >= 0x20 && c < 0x7f) ? (char)c : '.'; }
    dst[j] = 0;
}

static int igx_exact_3dmark_image( const struct process *process )
{
    static const WCHAR target[] = {'3','D','M','a','r','k','.','e','x','e'};
    const WCHAR *image = process->image, *base;
    data_size_t count = process->imagelen / sizeof(WCHAR), i;
    if (!image) return 0;
    base = image;
    for (i = 0; i < count; i++) if (image[i] == '\\' || image[i] == '/') base = image + i + 1;
    if ((size_t)(image + count - base) != sizeof(target) / sizeof(target[0])) return 0;
    for (i = 0; i < sizeof(target) / sizeof(target[0]); i++)
        if (base[i] != target[i]) return 0;
    return 1;
}

static int wait_on_handles( const union select_op *select_op, unsigned int count, const obj_handle_t *handles,
                            int flags, abstime_t when )
{
    struct object *objects[MAXIMUM_WAIT_OBJECTS];
    unsigned int i;
    int ret = 0;

    assert( count <= MAXIMUM_WAIT_OBJECTS );

    for (i = 0; i < count; i++)
        if (!(objects[i] = get_handle_obj( current->process, handles[i], SYNCHRONIZE, NULL )))
            break;

    if (i == count && count == 1 && igx_wait_trace())
    {
        struct object *o = objects[0];
        char img[80], tn[32], on[112]; const char *bn; data_size_t nl = 0;
        const WCHAR *nm;
        igx_ascii_from_wchar( img, sizeof img,
                              current->process->image, current->process->imagelen );
        bn = strrchr( img, '\\' ); bn = bn ? bn + 1 : (img[0] ? img : "?");
        nm = get_object_name( o, &nl );
        igx_ascii_from_wchar( tn, sizeof tn, o->ops->type ? o->ops->type->name.str : NULL,
                              o->ops->type ? o->ops->type->name.len : 0 );
        igx_ascii_from_wchar( on, sizeof on, nm, nl );
        fprintf( stderr, "[iGameCX WAIT] t%04x p%04x %s h=%04x obj=%p type=%s name=%s flags=%x when=%lld\n",
                 current->id, get_process_id( current->process ), bn, handles[0],
                 (void *)o, tn, on, flags, (long long)when );
    }

    if (i == count)
    {
        struct igx_wait_diag diag, *diag_ptr = NULL;
        memset( &diag, 0, sizeof(diag) );
        if (count == 1 && igx_p6206_wait_trace() && igx_exact_3dmark_image( current->process ))
        {
            struct object *o = objects[0];
            const WCHAR *type = o->ops->type ? o->ops->type->name.str : NULL;
            data_size_t type_len = o->ops->type ? o->ops->type->name.len / sizeof(WCHAR) : 0;
            data_size_t name_len = 0;
            unsigned int j;
            diag.handle = handles[0];
            diag.object = (uintptr_t)o;
            diag.named = get_object_name( o, &name_len ) && name_len;
            for (j = 0; type && j < type_len && j < sizeof(diag.type) - 1; j++)
                diag.type[j] = (type[j] >= 0x20 && type[j] < 0x7f) ? type[j] : '?';
            diag.type[j] = 0;
            diag.target_pid = get_process_object_id( o );
            if (o->ops == &thread_ops)
            {
                struct thread *target = (struct thread *)o;
                diag.target_pid = get_process_id( target->process );
                diag.target_tid = target->id;
            }
            diag_ptr = &diag;
        }
        ret = wait_on( select_op, count, objects, flags, when, diag_ptr );
    }

    while (i > 0) release_object( objects[--i] );
    return ret;
}

/* check if the thread waiting condition is satisfied */
static int check_wait( struct thread *thread )
{
    int i;
    struct thread_wait *wait = thread->wait;
    struct wait_queue_entry *entry;

    assert( wait );

    if ((wait->flags & SELECT_INTERRUPTIBLE) && !list_empty( &thread->system_apc ))
        return STATUS_KERNEL_APC;

    if ((wait->flags & SELECT_COOPERATIVE_SUSPEND) && thread->context)
    {
        thread->context->cooperative = 1;
        return STATUS_THREAD_WAS_SUSPENDED;
    }

    /* Suspended threads may not acquire locks, but they can run system APCs */
    if (is_thread_suspended( thread ))
    {
        static process_id_t last_pid;
        static thread_id_t last_tid;
        static client_ptr_t last_cookie;
        static int last_thread_count = -1, last_process_count = -1;
        if (igamecx_p6206_is_javaw( thread->process ) &&
            (last_pid != get_process_id( thread->process ) || last_tid != thread->id ||
             last_cookie != wait->cookie || last_thread_count != thread->suspend ||
             last_process_count != thread->process->suspend))
        {
            last_pid = get_process_id( thread->process );
            last_tid = thread->id;
            last_cookie = wait->cookie;
            last_thread_count = thread->suspend;
            last_process_count = thread->process->suspend;
            igamecx_p6206_suspend_log( "BLOCKED target_p=%04x target_t=%04x cookie=%llx thread=%d process=%d bypass=%d",
                                       last_pid, last_tid, (unsigned long long)last_cookie,
                                       last_thread_count, last_process_count, thread->bypass_proc_suspend );
        }
        static int trc = -1;
        if (trc < 0) { const char *e = getenv( "IGAMECX_P6_119_REQ_TRACE" ); trc = (e && *e == '1'); }
        if (trc)
            fprintf( stderr, "[iGameCX P6-119 wait] t%04x p%04x BLOCKED-BY-SUSPEND thread->suspend=%d process->suspend=%d bypass=%d\n",
                     thread->id, get_process_id( thread->process ), thread->suspend,
                     thread->process->suspend, thread->bypass_proc_suspend );
        return -1;
    }

    if (is_suspend_select_wait( thread )) return STATUS_WAIT_0;

    if (wait->select == SELECT_WAIT_ALL)
    {
        int not_ok = 0;
        /* Note: we must check them all anyway, as some objects may
         * want to do something when signaled, even if others are not */
        for (i = 0, entry = wait->queues; i < wait->count; i++, entry++)
            not_ok |= !object_sync_signaled( entry->obj, entry );
        if (!not_ok) return STATUS_WAIT_0;
    }
    else
    {
        for (i = 0, entry = wait->queues; i < wait->count; i++, entry++)
            if (object_sync_signaled( entry->obj, entry )) return i;
    }

    if ((wait->flags & SELECT_ALERTABLE) && !list_empty(&thread->user_apc)) return STATUS_USER_APC;
    if (wait->when >= 0 && wait->when <= current_time) return STATUS_TIMEOUT;
    if (wait->when < 0 && -wait->when <= monotonic_time) return STATUS_TIMEOUT;
    return -1;
}

/* send the wakeup signal to a thread */
static int send_thread_wakeup( struct thread *thread, client_ptr_t cookie, int signaled )
{
    struct wake_up_reply reply;
    int ret;

    /* check if we're waking current suspend wait */
    if (thread->context && thread->suspend_cookie == cookie
        && signaled != STATUS_KERNEL_APC && signaled != STATUS_USER_APC)
    {
        if (!thread->context->regs[CTX_NATIVE].flags && !thread->context->regs[CTX_WOW].flags)
        {
            release_object( thread->context );
            thread->context = NULL;
        }
        else signaled = STATUS_KERNEL_APC; /* signal a fake APC so that client calls select to get a new context */
    }

    memset( &reply, 0, sizeof(reply) );
    reply.cookie   = cookie;
    reply.signaled = signaled;
    if ((ret = write( get_unix_fd( thread->wait_fd ), &reply, sizeof(reply) )) == sizeof(reply))
        return 0;
    if (ret >= 0)
        fatal_protocol_error( thread, "partial wakeup write %d\n", ret );
    else if (errno == EPIPE)
        kill_thread( thread, 0 );  /* normal death */
    else
        fatal_protocol_error( thread, "write: %s\n", strerror( errno ));
    return -1;
}

/* attempt to wake up a thread */
/* return >0 if OK, 0 if the wait condition is still not satisfied and -1 on error */
int wake_thread( struct thread *thread )
{
    int signaled, count;
    client_ptr_t cookie;

    for (count = 0; thread->wait; count++)
    {
        if ((signaled = check_wait( thread )) == -1) break;

        cookie = thread->wait->cookie;
        signaled = end_wait( thread, signaled );
        if (debug_level) fprintf( stderr, "%04x: *wakeup* signaled=%d\n", thread->id, signaled );
        if (cookie && send_thread_wakeup( thread, cookie, signaled ) == -1) /* error */
        {
            if (!count) count = -1;
            break;
        }
    }
    return count;
}

/* attempt to wake up a thread from a wait queue entry, assuming that it is signaled */
int wake_thread_queue_entry( struct wait_queue_entry *entry )
{
    struct thread_wait *wait = entry->wait;
    struct thread *thread = wait->thread;
    int signaled;
    client_ptr_t cookie;

    if (thread->wait != wait) return 0;  /* not the current wait */
    if (is_thread_suspended( thread )) return 0;  /* cannot acquire locks */

    assert( wait->select != SELECT_WAIT_ALL );

    cookie = wait->cookie;
    signaled = end_wait( thread, entry - wait->queues );
    if (debug_level) fprintf( stderr, "%04x: *wakeup* signaled=%d\n", thread->id, signaled );

    if (!cookie || send_thread_wakeup( thread, cookie, signaled ) != -1)
        wake_thread( thread );  /* check other waits too */

    return 1;
}

/* thread wait timeout */
static void thread_timeout( void *ptr )
{
    struct thread_wait *wait = ptr;
    struct thread *thread = wait->thread;
    client_ptr_t cookie = wait->cookie;

    wait->user = NULL;
    if (thread->wait != wait) return; /* not the top-level wait, ignore it */
    if (is_thread_suspended( thread )) return;  /* suspended, ignore it */

    if (debug_level) fprintf( stderr, "%04x: *wakeup* signaled=TIMEOUT\n", thread->id );
    end_wait( thread, STATUS_TIMEOUT );

    assert( cookie );
    if (send_thread_wakeup( thread, cookie, STATUS_TIMEOUT ) == -1) return;
    /* check if other objects have become signaled in the meantime */
    wake_thread( thread );
}

/* try signaling an event flag, a semaphore or a mutex */
static int signal_object( obj_handle_t handle )
{
    struct object *obj;
    int ret = 0;

    obj = get_handle_obj( current->process, handle, 0, NULL );
    if (obj)
    {
        if (obj->ops->signal) ret = obj->ops->signal( obj, get_handle_access( current->process, handle ), -1 );
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        release_object( obj );
    }
    return ret;
}

/* select on a list of handles */
static int select_on( const union select_op *select_op, data_size_t op_size, client_ptr_t cookie,
                      int flags, abstime_t when )
{
    int ret;
    unsigned int count;
    struct object *object;

    switch (select_op->op)
    {
    case SELECT_NONE:
        if (!wait_on( select_op, 0, NULL, flags, when, NULL )) return 1;
        break;

    case SELECT_WAIT:
    case SELECT_WAIT_ALL:
        count = (op_size - offsetof( union select_op, wait.handles )) / sizeof(select_op->wait.handles[0]);
        if (op_size < offsetof( union select_op, wait.handles ) || count > MAXIMUM_WAIT_OBJECTS)
        {
            set_error( STATUS_INVALID_PARAMETER );
            return 1;
        }
        if (!wait_on_handles( select_op, count, select_op->wait.handles, flags, when ))
            return 1;
        break;

    case SELECT_SIGNAL_AND_WAIT:
        if (!wait_on_handles( select_op, 1, &select_op->signal_and_wait.wait, flags, when ))
            return 1;
        if (select_op->signal_and_wait.signal)
        {
            if (!signal_object( select_op->signal_and_wait.signal ))
            {
                end_wait( current, get_error() );
                return 1;
            }
            /* check if we woke ourselves up */
            if (!current->wait) return 1;
        }
        break;

    case SELECT_KEYED_EVENT_WAIT:
    case SELECT_KEYED_EVENT_RELEASE:
        object = (struct object *)get_keyed_event_obj( current->process, select_op->keyed_event.handle,
                         select_op->op == SELECT_KEYED_EVENT_WAIT ? KEYEDEVENT_WAIT : KEYEDEVENT_WAKE );
        if (!object) return 1;
        ret = wait_on( select_op, 1, &object, flags, when, NULL );
        release_object( object );
        if (!ret) return 1;
        current->wait->key = select_op->keyed_event.key;
        break;

    default:
        set_error( STATUS_INVALID_PARAMETER );
        return 1;
    }

    if ((ret = check_wait( current )) != -1)
    {
        /* condition is already satisfied */
        set_error( end_wait( current, ret ));
        return 1;
    }

    /* now we need to wait */
    if (current->wait->when != TIMEOUT_INFINITE)
    {
        if (!(current->wait->user = add_timeout_user( abstime_to_timeout(current->wait->when),
                                                      thread_timeout, current->wait )))
        {
            end_wait( current, get_error() );
            return 1;
        }
    }
    igx_diag_arm_pending_wait( current->wait );
    current->wait->cookie = cookie;
    set_error( STATUS_PENDING );
    return 0;
}

/* attempt to wake threads sleeping on the object wait queue */
void wake_up( struct object *obj, int max )
{
    struct list *ptr;
    int ret;

    LIST_FOR_EACH( ptr, &obj->wait_queue )
    {
        struct wait_queue_entry *entry = LIST_ENTRY( ptr, struct wait_queue_entry, entry );
        if (!(ret = wake_thread( get_wait_queue_thread( entry )))) continue;
        if (ret > 0 && max && !--max) break;
        /* restart at the head of the list since a wake up can change the object wait queue */
        ptr = &obj->wait_queue;
    }
}

/* return the apc queue to use for a given apc type */
static inline struct list *get_apc_queue( struct thread *thread, enum apc_type type )
{
    switch(type)
    {
    case APC_NONE:
        return NULL;
    case APC_USER:
        return &thread->user_apc;
    default:
        return &thread->system_apc;
    }
}

/* check if thread is currently waiting for a (system) apc */
static inline int is_in_apc_wait( struct thread *thread )
{
    return (is_thread_suspended( thread ) || (thread->wait && (thread->wait->flags & SELECT_INTERRUPTIBLE)));
}

/* queue an existing APC to a given thread */
static int queue_apc( struct process *process, struct thread *thread, struct thread_apc *apc )
{
    struct list *queue;

    if (thread && thread->state == TERMINATED && process)
        thread = NULL;

    if (!thread)  /* find a suitable thread inside the process */
    {
        struct thread *candidate;

        /* first try to find a waiting thread */
        LIST_FOR_EACH_ENTRY( candidate, &process->thread_list, struct thread, proc_entry )
        {
            if (candidate->state == TERMINATED) continue;
            if (is_in_apc_wait( candidate ))
            {
                thread = candidate;
                break;
            }
        }
        if (!thread)
        {
            /* then use the first one that accepts a signal */
            LIST_FOR_EACH_ENTRY( candidate, &process->thread_list, struct thread, proc_entry )
            {
                if (send_thread_signal( candidate, SIGUSR1 ))
                {
                    thread = candidate;
                    break;
                }
            }
        }
        if (!thread) return 0;  /* nothing found */
        if (!(queue = get_apc_queue( thread, apc->call.type ))) return 1;
    }
    else
    {
        if (thread->state == TERMINATED) return 0;
        if (!(queue = get_apc_queue( thread, apc->call.type ))) return 1;
        /* send signal for system APCs if needed */
        if (queue == &thread->system_apc && list_empty( queue ) && !is_in_apc_wait( thread ))
        {
            if (!send_thread_signal( thread, SIGUSR1 )) return 0;
        }
        /* cancel a possible previous APC with the same owner */
        if (apc->owner) thread_cancel_apc( thread, apc->owner, apc->call.type );
    }

    grab_object( apc );
    list_add_tail( queue, &apc->entry );
    if (!list_prev( queue, &apc->entry ))  /* first one */
    {
        if (apc->call.type == APC_USER && thread->alert_sync)
            signal_inproc_sync( thread->alert_sync );
        wake_thread( thread );
    }

    return 1;
}

/* queue an async procedure call */
int thread_queue_apc( struct process *process, struct thread *thread, struct object *owner, const union apc_call *call_data )
{
    struct thread_apc *apc;
    int ret = 0;

    if ((apc = create_apc( owner, call_data )))
    {
        ret = queue_apc( process, thread, apc );
        release_object( apc );
    }
    return ret;
}

/* cancel the async procedure call owned by a specific object */
void thread_cancel_apc( struct thread *thread, struct object *owner, enum apc_type type )
{
    struct thread_apc *apc;
    struct list *queue = get_apc_queue( thread, type );

    LIST_FOR_EACH_ENTRY( apc, queue, struct thread_apc, entry )
    {
        if (apc->owner != owner) continue;
        list_remove( &apc->entry );
        apc->executed = 1;
        signal_sync( apc->sync );
        release_object( apc );
        if (list_empty( &thread->user_apc ) && thread->alert_sync)
            reset_inproc_sync( thread->alert_sync );
        return;
    }
}

/* remove the head apc from the queue; the returned object must be released by the caller */
static struct thread_apc *thread_dequeue_apc( struct thread *thread, int system )
{
    struct thread_apc *apc = NULL;
    struct list *ptr = list_head( system ? &thread->system_apc : &thread->user_apc );

    if (ptr)
    {
        apc = LIST_ENTRY( ptr, struct thread_apc, entry );
        list_remove( ptr );
        if (list_empty( &thread->user_apc ) && thread->alert_sync)
            reset_inproc_sync( thread->alert_sync );
    }
    return apc;
}

/* clear an APC queue, cancelling all the APCs on it */
static void clear_apc_queue( struct list *queue )
{
    struct list *ptr;

    while ((ptr = list_head( queue )))
    {
        struct thread_apc *apc = LIST_ENTRY( ptr, struct thread_apc, entry );
        list_remove( &apc->entry );
        apc->executed = 1;
        signal_sync( apc->sync );
        release_object( apc );
    }
}

static void cancel_run_apcs( struct thread *thread )
{
    unsigned int err = get_error();
    struct list *ptr;

    while ((ptr = list_head( &thread->run_apc )))
    {
        struct thread_apc *apc = LIST_ENTRY( ptr, struct thread_apc, entry ), *found;

        list_remove( &apc->entry );
        if (!apc->owner)
        {
            memset( &apc->result, 0, sizeof(apc->result) );
            apc->result.type = apc->call.type;
            apc->result.unmap_view.status = thread->process->is_terminating ? STATUS_PROCESS_IS_TERMINATING
                                                                            : STATUS_THREAD_IS_TERMINATING;
        }
        apc->executed = 1;
        signal_sync( apc->sync );
        if ((found = (struct thread_apc *)get_handle_obj( thread->process, apc->run_handle, 0, &thread_apc_ops )))
        {
            if (found == apc) close_handle( thread->process, apc->run_handle );
            release_object( found );
        }
        release_object( apc );
    }
    set_error( err );
}

/* add an fd to the inflight list */
/* return list index, or -1 on error */
int thread_add_inflight_fd( struct thread *thread, int client, int server )
{
    int i;

    if (server == -1) return -1;
    if (client == -1)
    {
        close( server );
        return -1;
    }

    /* first check if we already have an entry for this fd */
    for (i = 0; i < MAX_INFLIGHT_FDS; i++)
        if (thread->inflight[i].client == client)
        {
            close( thread->inflight[i].server );
            thread->inflight[i].server = server;
            return i;
        }

    /* now find a free spot to store it */
    for (i = 0; i < MAX_INFLIGHT_FDS; i++)
        if (thread->inflight[i].client == -1)
        {
            thread->inflight[i].client = client;
            thread->inflight[i].server = server;
            return i;
        }

    close( server );
    return -1;
}

/* get an inflight fd and purge it from the list */
/* the fd must be closed when no longer used */
int thread_get_inflight_fd( struct thread *thread, int client )
{
    int i, ret;

    if (client == -1) return -1;

    do
    {
        for (i = 0; i < MAX_INFLIGHT_FDS; i++)
        {
            if (thread->inflight[i].client == client)
            {
                ret = thread->inflight[i].server;
                thread->inflight[i].server = thread->inflight[i].client = -1;
                clear_error();
                return ret;
            }
        }
    } while (!receive_fd( thread->process ));  /* in case it is still in the socket buffer */
    return -1;
}

#define IGX_DYING_POLL  ((timeout_t)10000)
#define IGX_DYING_LIMIT ((timeout_t)10000000)

static int igx_defer_death;

static int igx_exitfix_death_wait(void)
{
    static int mode = -1;
    if (mode < 0)
    {
        const char *e = getenv( "IGAMECX_EXITFIX" );
        mode = (e ? atoi( e ) : 3) & 1;
    }
    return mode;
}

static void igx_dying_finish( struct thread *thread )
{
    if (!thread->igx_dying) return;
    thread->igx_dying = 0;
    if (thread->igx_dying_timer)
    {
        remove_timeout_user( thread->igx_dying_timer );
        thread->igx_dying_timer = NULL;
    }
    abandon_mutexes( thread );
    signal_sync( thread->sync );
    release_object( thread );
}

static void igx_dying_poll( void *private )
{
    struct thread *thread = private;

    thread->igx_dying_timer = NULL;
    if (!send_thread_signal( thread, ++thread->igx_dying_polls % 10 == 0 ? SIGQUIT : 0 ) || thread->process->is_terminating ||
        monotonic_counter() - thread->igx_dying_start >= IGX_DYING_LIMIT ||
        !(thread->igx_dying_timer = add_timeout_user( -IGX_DYING_POLL, igx_dying_poll, thread )))
    {
        igx_srv_dbg( "dying thread %04lx: waiters released", thread->id, 0 );
        igx_dying_finish( thread );
    }
}

/* kill a thread on the spot */
void kill_thread( struct thread *thread, int violent_death )
{
    int defer_death = 0;

    if (thread->state == TERMINATED) return;  /* already killed */
    thread->state = TERMINATED;
    thread->exit_time = current_time;
    if (current == thread) current = NULL;
    if (debug_level)
        fprintf( stderr,"%04x: *killed* exit_code=%d\n",
                 thread->id, thread->exit_code );
    if (thread->wait)
    {
        while (thread->wait) end_wait( thread, STATUS_THREAD_IS_TERMINATING );
        send_thread_wakeup( thread, 0, thread->exit_code );
        if (!igx_defer_death) violent_death = 0;
    }
    kill_console_processes( thread, 0 );
    shared_surface_thread_exit( thread );
    if (violent_death && igx_defer_death && !thread->process->is_terminating && igx_exitfix_death_wait())
    {
        igx_srv_dbg( "kill_thread: SIGQUIT -> thread %04lx (unix_tid %lx), waiters held", thread->id, (long)thread->unix_tid );
        if (send_thread_signal( thread, SIGQUIT ))
        {
            grab_object( thread );
            thread->igx_dying = 1;
            thread->igx_dying_start = monotonic_counter();
            thread->igx_dying_polls = 0;
            if ((thread->igx_dying_timer = add_timeout_user( -IGX_DYING_POLL, igx_dying_poll, thread ))) defer_death = 1;
            else { thread->igx_dying = 0; release_object( thread ); }
        }
        violent_death = 0;
    }
    if (!defer_death)
    {
        abandon_mutexes( thread );
        signal_sync( thread->sync );
    }
    if (violent_death) { igx_srv_dbg( "kill_thread: SIGQUIT -> thread %04lx (unix_tid %lx)", thread->id, (long)thread->unix_tid ); send_thread_signal( thread, SIGQUIT ); }
    cleanup_thread( thread );
    remove_process_thread( thread->process, thread );
    release_object( thread );
}

/* copy parts of a context structure */
static void copy_context( struct context_data *to, const struct context_data *from, unsigned int flags )
{
    assert( to->machine == from->machine );
    if (flags & SERVER_CTX_CONTROL) to->ctl = from->ctl;
    if (flags & SERVER_CTX_INTEGER) to->integer = from->integer;
    if (flags & SERVER_CTX_SEGMENTS) to->seg = from->seg;
    if (flags & SERVER_CTX_FLOATING_POINT) to->fp = from->fp;
    if (flags & SERVER_CTX_DEBUG_REGISTERS) to->debug = from->debug;
    if (flags & SERVER_CTX_EXTENDED_REGISTERS) to->ext = from->ext;
    if (flags & SERVER_CTX_VECTOR_REGISTERS) to->vector = from->vector;
    if (flags & SERVER_CTX_EXEC_SPACE) to->exec_space = from->exec_space;
    if (flags & SERVER_CTX_TLS) to->tls = from->tls;
}

/* gets the current impersonation token */
struct token *thread_get_impersonation_token( struct thread *thread )
{
    if (thread->token)
        return thread->token;
    else
        return thread->process->token;
}

/* create a new thread */
DECL_HANDLER(new_thread)
{
    struct thread *thread;
    struct process *process;
    struct object_params params;
    int initial;
    int request_fd = thread_get_inflight_fd( current, req->request_fd );

    if (!(process = get_process_from_handle( req->process, 0 )))
    {
        if (request_fd != -1) close( request_fd );
        return;
    }

    if (process != current->process)
    {
        if (request_fd != -1)  /* can't create a request fd in a different process */
        {
            close( request_fd );
            set_error( STATUS_INVALID_PARAMETER );
            goto done;
        }
        if (process->running_threads)  /* only the initial thread can be created in another process */
        {
            set_error( STATUS_ACCESS_DENIED );
            goto done;
        }
    }
    else if (request_fd == -1 || fcntl( request_fd, F_SETFL, O_NONBLOCK ) == -1)
    {
        if (request_fd != -1) close( request_fd );
        set_error( STATUS_INVALID_HANDLE );
        goto done;
    }
    else if (!(get_handle_access( current->process, req->process ) & PROCESS_CREATE_THREAD))
    {
        close( request_fd );
        set_error( STATUS_ACCESS_DENIED );
        goto done;
    }

    if (!get_req_object_attributes( &params ))
    {
        close( request_fd );
        goto done;
    }
    if (params.root) release_object( params.root );  /* unused */
    initial = !process->running_threads;

    if ((thread = create_thread( request_fd, process, params.sd )))
    {
        int suspend_before = thread->suspend;

        thread->system_regs = current->system_regs;
        if (req->flags & THREAD_CREATE_FLAGS_CREATE_SUSPENDED) thread->suspend++;
        thread->is_system = req->is_system;
        thread->dbg_hidden = !!(req->flags & THREAD_CREATE_FLAGS_HIDE_FROM_DEBUGGER);
        thread->bypass_proc_suspend = !!(req->flags & THREAD_CREATE_FLAGS_BYPASS_PROCESS_FREEZE);
        add_process_thread( process, thread );
        reply->tid = get_thread_id( thread );
        if ((reply->handle = alloc_handle_no_access_check( current->process, thread,
                                                           req->access, params.attr )))
        {
            if (igamecx_p6206_is_javaw( process ))
                igamecx_p6206_suspend_log( "CREATE path=public-request requester_p=%04x requester_t=%04x target_p=%04x target_t=%04x initial=%d flags=%08x thread=%d->%d process=%d bypass=%d handle=%04x status=%08x",
                                           get_process_id( current->process ), current->id, get_process_id( process ),
                                           thread->id, initial, req->flags, suspend_before,
                                           thread->suspend, process->suspend, thread->bypass_proc_suspend,
                                           reply->handle, get_error() );
            /* thread object will be released when the thread gets killed */
            goto done;
        }
        if (igamecx_p6206_is_javaw( process ))
            igamecx_p6206_suspend_log( "CREATE path=public-request requester_p=%04x requester_t=%04x target_p=%04x target_t=%04x initial=%d flags=%08x thread=%d->%d process=%d bypass=%d handle=0000 status=%08x terminated=1",
                                       get_process_id( current->process ), current->id, get_process_id( process ),
                                       thread->id, initial, req->flags, suspend_before,
                                       thread->suspend, process->suspend, thread->bypass_proc_suspend, get_error() );
        kill_thread( thread, 1 );
    }
done:
    release_object( process );
}

static int init_thread( struct thread *thread, int reply_fd, int wait_fd )
{
    if ((reply_fd = thread_get_inflight_fd( thread, reply_fd )) == -1)
    {
        set_error( STATUS_TOO_MANY_OPENED_FILES );
        return 0;
    }
    if ((wait_fd = thread_get_inflight_fd( thread, wait_fd )) == -1)
    {
        set_error( STATUS_TOO_MANY_OPENED_FILES );
        goto error;
    }

    if (thread->reply_fd)  /* already initialised */
    {
        set_error( STATUS_INVALID_PARAMETER );
        goto error;
    }

    if (fcntl( reply_fd, F_SETFL, O_NONBLOCK ) == -1) goto error;

    thread->reply_fd = create_anonymous_fd( &thread_fd_ops, reply_fd, &thread->obj, 0 );
    thread->wait_fd  = create_anonymous_fd( &thread_fd_ops, wait_fd, &thread->obj, 0 );
    return thread->reply_fd && thread->wait_fd;

 error:
    if (reply_fd != -1) close( reply_fd );
    if (wait_fd != -1) close( wait_fd );
    return 0;
}

/* initialize the first thread of a new process */
DECL_HANDLER(init_first_thread)
{
    struct process *process = current->process;
    int fd;

    process->page_size = req->page_size;
    if (!init_thread( current, req->reply_fd, req->wait_fd )) return;

    current->unix_pid = process->unix_pid = req->unix_pid;
    current->unix_tid = req->unix_tid;
    if (igamecx_in_process_server && req->unix_pid == getpid())
    {
        static int root_seen;
        if (root_seen) process->igx_inproc_child = 1;
        root_seen = 1;
        process->igx_shares_host = 1;
    }

    if (!process->parent_id)
        process->affinity = current->affinity = get_thread_affinity( current );
    else
        set_thread_affinity( current, current->affinity );

    set_thread_base_priority( current, current->base_priority );

    debug_level = max( debug_level, req->debug_level );

    reply->pid          = get_process_id( process );
    reply->tid          = get_thread_id( current );
    reply->session_id   = process->session_id;
    reply->info_size    = get_process_startup_info_size( process );
    reply->server_start = server_start_time;
    set_reply_data( supported_machines,
                    min( supported_machines_count * sizeof(unsigned short), get_reply_max_size() ));

    if ((fd = get_inproc_device_fd()) >= 0)
    {
        reply->inproc_device = get_process_id( process ) | 1;
        send_client_fd( process, fd, reply->inproc_device );
    }
}

/* initialize a new thread */
DECL_HANDLER(init_thread)
{
    if (!init_thread( current, req->reply_fd, req->wait_fd )) return;

    if (!is_valid_address(req->teb))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    current->unix_pid = current->process->unix_pid;
    current->unix_tid = req->unix_tid;
    current->teb      = req->teb;
    current->entry_point = req->entry;

    init_thread_context( current );
    if (!current->is_system) generate_debug_event( current, DbgCreateThreadStateChange, &req->entry );
    set_thread_base_priority( current, current->base_priority );
    set_thread_affinity( current, current->affinity );

    reply->suspend = (is_thread_suspended( current ) || current->context != NULL);
}

/* terminate a thread */
DECL_HANDLER(terminate_thread)
{
    struct thread *thread;

    if ((thread = get_thread_from_handle( req->handle, THREAD_TERMINATE )))
    {
        thread->exit_code = req->exit_code;
        if (thread != current)
        {
            igx_defer_death = 1;
            kill_thread( thread, 1 );
            igx_defer_death = 0;
        }
        else reply->self = 1;
        cancel_terminating_thread_asyncs( thread );
        release_object( thread );
    }
}

/* open a handle to a thread */
DECL_HANDLER(open_thread)
{
    struct thread *thread = get_thread_from_id( req->tid );

    reply->handle = 0;
    if (thread)
    {
        reply->handle = alloc_handle( current->process, thread, req->access, req->attributes );
        release_object( thread );
    }
}

/* fetch information about a thread */
DECL_HANDLER(get_thread_info)
{
    struct thread *thread;
    unsigned int access = req->access & (THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION);

    if (!access) access = THREAD_QUERY_LIMITED_INFORMATION;
    thread = get_thread_from_handle( req->handle, access );
    if (thread)
    {
        reply->pid            = get_process_id( thread->process );
        reply->tid            = get_thread_id( thread );
        reply->teb            = thread->teb;
        reply->entry_point    = thread->entry_point;
        reply->exit_code      = (thread->state == TERMINATED && !thread->igx_dying) ? thread->exit_code : STATUS_PENDING;
        reply->priority       = get_effective_thread_priority( thread );
        reply->base_priority  = thread->base_priority;
        reply->affinity       = thread->affinity;
        reply->suspend_count  = thread->suspend;
        reply->desc_len       = thread->desc_len;
        reply->flags          = 0;
        if (thread->dbg_hidden)
            reply->flags |= GET_THREAD_INFO_FLAG_DBG_HIDDEN;
        if (thread->state == TERMINATED && !thread->igx_dying)
            reply->flags |= GET_THREAD_INFO_FLAG_TERMINATED;
        if (thread->process->user_threads == 1)
            reply->flags |= GET_THREAD_INFO_FLAG_LAST;
        if (thread->disable_boost)
            reply->flags |= GET_THREAD_INFO_FLAG_DISABLE_BOOST;

        if (thread->desc && get_reply_max_size())
        {
            if (thread->desc_len <= get_reply_max_size())
                set_reply_data( thread->desc, thread->desc_len );
            else
                set_error( STATUS_BUFFER_TOO_SMALL );
        }

        release_object( thread );
    }
}

/* fetch information about thread times */
DECL_HANDLER(get_thread_times)
{
    struct thread *thread;

    if ((thread = get_thread_from_handle( req->handle, THREAD_QUERY_LIMITED_INFORMATION )))
    {
        reply->creation_time  = thread->creation_time;
        reply->exit_time      = thread->exit_time;
        reply->unix_pid       = thread->unix_pid;
        reply->unix_tid       = thread->unix_tid;

        release_object( thread );
    }
}

/* set information about a thread */
DECL_HANDLER(set_thread_info)
{
    struct thread *thread;
    unsigned int access = (req->mask == SET_THREAD_INFO_DESCRIPTION) ? THREAD_SET_LIMITED_INFORMATION
                                                                     : THREAD_SET_INFORMATION;

    if ((thread = get_thread_from_handle( req->handle, access )))
    {
        set_thread_info( thread, req );
        release_object( thread );
    }
}

/* suspend a thread */
DECL_HANDLER(suspend_thread)
{
    struct thread *thread;

    if ((thread = get_thread_from_handle( req->handle, THREAD_SUSPEND_RESUME )))
    {
        int exact = igamecx_p6206_is_javaw( thread->process );
        int before = thread->suspend, effective_before = is_thread_suspended( thread );
        process_id_t pid = get_process_id( thread->process );
        thread_id_t tid = thread->id;

        if (thread->state == TERMINATED) set_error( STATUS_ACCESS_DENIED );
        else reply->count = suspend_thread( thread );
        if (exact)
            igamecx_p6206_suspend_log( "THREAD path=public-request op=suspend requester_p=%04x requester_t=%04x target_p=%04x target_t=%04x thread=%d->%d process=%d effective=%d->%d state=%d status=%08x",
                                       get_process_id( current->process ), current->id, pid, tid, before,
                                       thread->suspend, thread->process->suspend, effective_before,
                                       is_thread_suspended( thread ), thread->state, get_error() );
        release_object( thread );
    }
    else if (igamecx_p6206_suspend_trace_enabled())
        igamecx_p6206_suspend_log( "THREAD path=public-request op=suspend target=unattributed handle=%04x status=%08x",
                                   req->handle, get_error() );
}

/* resume a thread */
DECL_HANDLER(resume_thread)
{
    struct thread *thread;

    if ((thread = get_thread_from_handle( req->handle, THREAD_SUSPEND_RESUME )))
    {
        int exact = igamecx_p6206_is_javaw( thread->process );
        int before = thread->suspend, effective_before = is_thread_suspended( thread );
        process_id_t pid = get_process_id( thread->process );
        thread_id_t tid = thread->id;

        reply->count = resume_thread( thread );
        if (exact)
            igamecx_p6206_suspend_log( "THREAD path=public-request op=resume requester_p=%04x requester_t=%04x target_p=%04x target_t=%04x thread=%d->%d process=%d effective=%d->%d state=%d status=%08x",
                                       get_process_id( current->process ), current->id, pid, tid, before,
                                       thread->suspend, thread->process->suspend, effective_before,
                                       is_thread_suspended( thread ), thread->state, get_error() );
        release_object( thread );
    }
    else if (igamecx_p6206_suspend_trace_enabled())
        igamecx_p6206_suspend_log( "THREAD path=public-request op=resume target=unattributed handle=%04x status=%08x",
                                   req->handle, get_error() );
}

/* select on a handle list */
DECL_HANDLER(select)
{
    union select_op select_op;
    data_size_t op_size, ctx_size;
    struct context *ctx;
    struct thread_apc *apc, *running;
    const union apc_result *result = get_req_data();
    unsigned int ctx_count;

    if (get_req_data_size() < sizeof(*result)) goto invalid_param;
    if (get_req_data_size() - sizeof(*result) < req->size) goto invalid_param;
    if (req->size & 3) goto invalid_param;
    ctx_size = get_req_data_size() - sizeof(*result) - req->size;
    ctx_count = ctx_size / sizeof(struct context_data);
    if (ctx_count * sizeof(struct context_data) != ctx_size) goto invalid_param;
    if (ctx_count > 1 + (current->process->machine != native_machine)) goto invalid_param;

    if (ctx_count)
    {
        const struct context_data *native_context = (const struct context_data *)((const char *)(result + 1) + req->size);
        const struct context_data *wow_context = (ctx_count > 1) ? native_context + 1 : NULL;

        if (native_context->machine == native_machine)
        {
            if (wow_context && wow_context->machine != current->process->machine) goto invalid_param;
        }
        else if (native_context->machine == current->process->machine)
        {
            if (wow_context) goto invalid_param;
            wow_context = native_context;
            native_context = NULL;
        }
        else goto invalid_param;

        if ((ctx = current->context))
        {
            if (ctx->status != STATUS_PENDING) goto invalid_param;
            if (igamecx_p6119_susp_trace())
                fprintf( stderr, "[iGameCX CTX-SRVDEP] t%04x pending pre-surgery natf=0x%x wowf=0x%x wowm=%04x has_wow_dep=%d\n",
                         current->id, ctx->regs[CTX_NATIVE].flags, ctx->regs[CTX_WOW].flags,
                         ctx->regs[CTX_WOW].machine, !!wow_context );
            /* if context was modified in pending state, discard irrelevant changes */
            if (wow_context) ctx->regs[CTX_NATIVE].flags &= ~ctx->regs[CTX_WOW].flags;
            else ctx->regs[CTX_WOW].flags = ctx->regs[CTX_WOW].machine = 0;
        }
        else if (!(current->context = create_thread_context( current ))) return;

        ctx = current->context;
        if (native_context)
        {
            copy_context( &ctx->regs[CTX_NATIVE], native_context,
                          native_context->flags & ~(ctx->regs[CTX_NATIVE].flags | system_flags) );
        }
        if (wow_context)
        {
            ctx->regs[CTX_WOW].machine = current->process->machine;
            copy_context( &ctx->regs[CTX_WOW], wow_context, wow_context->flags & ~ctx->regs[CTX_WOW].flags );
        }
        ctx->status = STATUS_SUCCESS;
        ctx->cooperative = 0;
        current->suspend_cookie = req->cookie;
        signal_sync( ctx->sync );
    }

    if (!req->cookie) goto invalid_param;

    op_size = min( req->size, sizeof(select_op) );
    memset( &select_op, 0, sizeof(select_op) );
    memcpy( &select_op, result + 1, op_size );

    /* first store results of previous apc */
    if (req->prev_apc)
    {
        if (!(apc = (struct thread_apc *)get_handle_obj( current->process, req->prev_apc,
                                                         0, &thread_apc_ops ))) return;
        LIST_FOR_EACH_ENTRY( running, &current->run_apc, struct thread_apc, entry )
        {
            if (running != apc) continue;
            list_remove( &apc->entry );
            release_object( apc );
            break;
        }
        apc->result = *result;
        apc->executed = 1;
        if (apc->result.type == APC_CREATE_THREAD)  /* transfer the handle to the caller process */
        {
            obj_handle_t handle = duplicate_handle( current->process, apc->result.create_thread.handle,
                                                    apc->caller->process, 0, 0, DUPLICATE_SAME_ACCESS );
            close_handle( current->process, apc->result.create_thread.handle );
            apc->result.create_thread.handle = handle;
            clear_error();  /* ignore errors from the above calls */
        }
        signal_sync( apc->sync );
        close_handle( current->process, req->prev_apc );
        release_object( apc );
    }

    if (!req->size && !is_thread_suspended( current ) &&
        current->context && current->context->status == STATUS_SUCCESS &&
        current->suspend_cookie == req->cookie && list_empty( &current->system_apc ))
    {
        reply->signaled = 1;
    }
    else reply->signaled = select_on( &select_op, op_size, req->cookie, req->flags, req->timeout );

    if (get_error() == STATUS_USER_APC && get_reply_max_size() >= sizeof(union apc_call))
    {
        apc = thread_dequeue_apc( current, 0 );
        set_reply_data( &apc->call, sizeof(apc->call) );
        release_object( apc );
    }
    else if (get_error() == STATUS_KERNEL_APC && get_reply_max_size() >= sizeof(union apc_call))
    {
        apc = thread_dequeue_apc( current, 1 );
        if ((reply->apc_handle = alloc_handle( current->process, apc, SYNCHRONIZE, 0 )))
        {
            set_reply_data( &apc->call, sizeof(apc->call) );
            apc->run_handle = reply->apc_handle;
            list_add_tail( &current->run_apc, &apc->entry );
            grab_object( apc );
        }
        else
        {
            apc->executed = 1;
            signal_sync( apc->sync );
        }
        release_object( apc );
    }
    else if (reply->signaled && get_reply_max_size() >= sizeof(union apc_call) + sizeof(struct context_data) &&
             current->context && current->suspend_cookie == req->cookie)
    {
        ctx = current->context;
        if (ctx->regs[CTX_NATIVE].flags || ctx->regs[CTX_WOW].flags)
        {
            union apc_call *data;
            data_size_t size = sizeof(*data) + (ctx->regs[CTX_WOW].flags ? 2 : 1) * sizeof(struct context_data);
            unsigned int flags = system_flags & ctx->regs[CTX_NATIVE].flags;

            if (igamecx_p6119_susp_trace())
                fprintf( stderr, "[iGameCX CTX-SRVREPLY] t%04x natf=0x%x wowf=0x%x wowm=%04x natpc=%llx\n",
                         current->id, ctx->regs[CTX_NATIVE].flags, ctx->regs[CTX_WOW].flags,
                         ctx->regs[CTX_WOW].machine,
                         (unsigned long long)ctx->regs[CTX_NATIVE].ctl.arm64_regs.pc );

            if (flags) set_thread_context( current, &ctx->regs[CTX_NATIVE], flags );
            size = min( size, get_reply_max_size() );
            if ((data = set_reply_data_size( size )))
            {
                memset( data, 0, sizeof(*data) );
                memcpy( data + 1, ctx->regs, size - sizeof(*data) );
            }
        }
        release_object( ctx );
        current->context = NULL;
    }
    return;

invalid_param:
    set_error( STATUS_INVALID_PARAMETER );
}

/* queue an APC for a thread or process */
DECL_HANDLER(queue_apc)
{
    struct thread *thread = NULL;
    struct process *process = NULL;
    struct thread_apc *apc;
    const union apc_call *call = get_req_data();

    if (get_req_data_size() < sizeof(*call)) call = NULL;

    if (!(apc = create_apc( NULL, call ))) return;

    switch (apc->call.type)
    {
    case APC_NONE:
    case APC_USER:
        if (req->reserve_handle &&
            !(apc->reserve = reserve_obj_associate_apc( current->process, req->reserve_handle, &apc->obj )))
        {
            release_object( apc );
            return;
        }
        if (!(thread = get_thread_from_handle( req->handle, THREAD_SET_CONTEXT ))) break;
        if (thread->is_system)
        {
            release_object( apc );
            release_object( thread );
            set_error( STATUS_ACCESS_DENIED );
            return;
        }
        if (call && call->user.flags & SERVER_USER_APC_SPECIAL && is_wow64_process( thread->process ))
        {
            release_object( apc );
            release_object( thread );
            set_error( STATUS_NOT_SUPPORTED );
            return;
        }
        break;
    case APC_VIRTUAL_ALLOC:
    case APC_VIRTUAL_ALLOC_EX:
    case APC_VIRTUAL_FREE:
    case APC_VIRTUAL_PROTECT:
    case APC_VIRTUAL_FLUSH:
    case APC_VIRTUAL_LOCK:
    case APC_VIRTUAL_UNLOCK:
    case APC_UNMAP_VIEW:
        process = get_process_from_handle( req->handle, PROCESS_VM_OPERATION );
        break;
    case APC_VIRTUAL_QUERY:
        process = get_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION );
        break;
    case APC_MAP_VIEW:
    case APC_MAP_VIEW_EX:
        process = get_process_from_handle( req->handle, PROCESS_VM_OPERATION );
        if (process && process != current->process)
        {
            /* duplicate the handle into the target process */
            obj_handle_t handle = duplicate_handle( current->process, apc->call.map_view.handle,
                                                    process, 0, 0, DUPLICATE_SAME_ACCESS );
            if (handle) apc->call.map_view.handle = handle;
            else
            {
                release_object( process );
                process = NULL;
            }
        }
        break;
    case APC_CREATE_THREAD:
        process = get_process_from_handle( req->handle, PROCESS_CREATE_THREAD );
        break;
    case APC_DUP_HANDLE:
        process = get_process_from_handle( req->handle, PROCESS_DUP_HANDLE );
        if (process && process != current->process)
        {
            /* duplicate the destination process handle into the target process */
            obj_handle_t handle = duplicate_handle( current->process, apc->call.dup_handle.dst_process,
                                                    process, 0, 0, DUPLICATE_SAME_ACCESS );
            if (handle) apc->call.dup_handle.dst_process = handle;
            else
            {
                release_object( process );
                process = NULL;
            }
        }
        break;
    default:
        set_error( STATUS_INVALID_PARAMETER );
        break;
    }

    if (thread)
    {
        if (!queue_apc( NULL, thread, apc )) set_error( STATUS_UNSUCCESSFUL );
        release_object( thread );
    }
    else if (process)
    {
        reply->self = (process == current->process);
        if (!reply->self)
        {
            obj_handle_t handle = alloc_handle( current->process, apc, SYNCHRONIZE, 0 );
            if (handle)
            {
                if (queue_apc( process, NULL, apc ))
                {
                    apc->caller = (struct thread *)grab_object( current );
                    reply->handle = handle;
                }
                else
                {
                    close_handle( current->process, handle );
                    set_error( STATUS_PROCESS_IS_TERMINATING );
                }
            }
        }
        release_object( process );
    }

    release_object( apc );
}

/* Get the result of an APC call */
DECL_HANDLER(get_apc_result)
{
    struct thread_apc *apc;

    if (!(apc = (struct thread_apc *)get_handle_obj( current->process, req->handle,
                                                     0, &thread_apc_ops ))) return;

    if (apc->executed) reply->result = apc->result;
    else set_error( STATUS_PENDING );

    /* close the handle directly to avoid an extra round-trip */
    close_handle( current->process, req->handle );
    release_object( apc );
}

/* retrieve the current context of a thread */
DECL_HANDLER(get_thread_context)
{
    struct context *thread_context = NULL;
    struct thread *thread;
    struct context_data *context;

    if (get_reply_max_size() < 2 * sizeof(struct context_data))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (req->context)
    {
        if (!(thread_context = (struct context *)get_handle_obj( current->process, req->context,
                                                                 0, &context_ops )))
            return;
        close_handle( current->process, req->context ); /* avoid extra server call */
    }
    else
    {
        if (!(thread = get_thread_from_handle( req->handle, THREAD_GET_CONTEXT ))) return;
        if (req->machine != native_machine && req->machine != thread->process->machine)
            set_error( STATUS_INVALID_PARAMETER );
        else if (thread->is_system)
            set_error( STATUS_ACCESS_DENIED );
        else if (thread->state != RUNNING)
            set_error( STATUS_UNSUCCESSFUL );
        else
        {
            reply->self = (thread == current);
            if (thread != current) stop_thread( thread );
            if (thread->context)
            {
                /* make sure that system regs are valid in thread context */
                if (thread->unix_tid != -1 && (system_flags & ~thread->context->regs[CTX_NATIVE].flags))
                    get_thread_context( thread, &thread->context->regs[CTX_NATIVE], system_flags );
                if (!get_error()) thread_context = (struct context *)grab_object( thread->context );
            }
            else if (!get_error() && (context = set_reply_data_size( sizeof(struct context_data) )))
            {
                assert( reply->self );
                memset( context, 0, sizeof(struct context_data) );
                context->machine = native_machine;
                if (system_flags) get_thread_context( thread, context, system_flags );
            }
        }
        release_object( thread );
        if (!thread_context) return;
    }

    if (!thread_context->status)
    {
        unsigned int native_flags = req->flags, wow_flags = 0;

        if (req->machine == thread_context->regs[CTX_WOW].machine)
        {
            native_flags = req->native_flags;
            wow_flags = req->flags & ~native_flags;
        }
        if (igamecx_p6119_susp_trace())
            fprintf( stderr, "[iGameCX CTX-SRVGET] by=t%04x reqm=%04x reqf=0x%x natf=0x%x wowf=0x%x storedm0=%04x storedm1=%04x\n",
                     current ? current->id : 0, req->machine, req->flags, native_flags, wow_flags,
                     thread_context->regs[CTX_NATIVE].machine, thread_context->regs[CTX_WOW].machine );
        if ((context = set_reply_data_size( (!!native_flags + !!wow_flags) * sizeof(struct context_data) )))
        {
            if (native_flags)
            {
                memset( context, 0, sizeof(*context) );
                context->machine = thread_context->regs[CTX_NATIVE].machine;
                copy_context( context, &thread_context->regs[CTX_NATIVE], native_flags );
                context->flags = native_flags;
                context++;
            }
            if (wow_flags)
            {
                memset( context, 0, sizeof(*context) );
                context->machine = thread_context->regs[CTX_WOW].machine;
                copy_context( context, &thread_context->regs[CTX_WOW], wow_flags );
                context->flags = wow_flags;
            }
        }
    }
    else
    {
        set_error( thread_context->status );
        if (thread_context->status == STATUS_PENDING)
            reply->handle = alloc_handle( current->process, thread_context, SYNCHRONIZE, 0 );
    }

    release_object( thread_context );
}

/* set the current context of a thread */
DECL_HANDLER(set_thread_context)
{
    struct thread *thread;
    const struct context_data *contexts = get_req_data();
    unsigned int ctx_count = get_req_data_size() / sizeof(struct context_data);

    if (!ctx_count || ctx_count > 2 || ctx_count * sizeof(struct context_data) != get_req_data_size())
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (!(thread = get_thread_from_handle( req->handle, THREAD_SET_CONTEXT ))) return;
    reply->self = (thread == current);

    if (igamecx_p6119_susp_trace())
        fprintf( stderr, "[iGameCX CTX-SRVSET] target=t%04x by=t%04x n=%u m0=%04x f0=0x%x m1=%04x f1=0x%x natf=0x%x pend=%d\n",
                 thread->id, current ? current->id : 0, ctx_count,
                 contexts[CTX_NATIVE].machine, contexts[CTX_NATIVE].flags,
                 ctx_count == 2 ? contexts[CTX_WOW].machine : 0,
                 ctx_count == 2 ? contexts[CTX_WOW].flags : 0,
                 req->native_flags,
                 thread->context ? (thread->context->status == STATUS_PENDING) : -1 );

    if (contexts[CTX_NATIVE].machine != native_machine ||
        (ctx_count == 2 && contexts[CTX_WOW].machine != thread->process->machine))
        set_error( STATUS_INVALID_PARAMETER );
    else if (thread->is_system)
        set_error( STATUS_ACCESS_DENIED );
    else if (thread->state == TERMINATED)
        set_error( STATUS_UNSUCCESSFUL );
    else
    {
        unsigned int flags = system_flags & contexts[CTX_NATIVE].flags;

        if (thread != current) stop_thread( thread );
        else if (flags) set_thread_context( thread, &contexts[CTX_NATIVE], flags );

        if (thread->context && !get_error())
        {
            /* If context is in a pending state, we don't know if we will use WoW or native
             * context, so store both and discard irrevelant one in select request. */
            const int is_pending = thread->context->status == STATUS_PENDING;
            unsigned int native_flags = contexts[CTX_NATIVE].flags & ~SERVER_CTX_EXEC_SPACE;

            if (ctx_count == 2 && (is_pending || thread->context->regs[CTX_WOW].machine))
            {
                struct context_data *ctx = &thread->context->regs[CTX_WOW];

                /* some regs are always set from the native context */
                flags = contexts[CTX_WOW].flags & ~(req->native_flags | SERVER_CTX_EXEC_SPACE);
                if (is_pending) ctx->machine = contexts[CTX_WOW].machine;
                else native_flags &= req->native_flags;

                copy_context( ctx, &contexts[CTX_WOW], flags );
                ctx->flags |= flags;
            }

            if (native_flags)
            {
                struct context_data *ctx = &thread->context->regs[CTX_NATIVE];
                copy_context( ctx, &contexts[CTX_NATIVE], native_flags );
                ctx->flags |= native_flags;
            }
        }
    }

    release_object( thread );
}

/* Iterate thread list for process. Use global thread list to also
 * return terminated but not yet destroyed threads. */
DECL_HANDLER(get_next_thread)
{
    struct thread *thread;
    struct process *process;
    struct list *ptr;

    if (req->flags > 1)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (!(process = get_process_from_handle( req->process, PROCESS_QUERY_INFORMATION )))
        return;

    if (!req->last)
    {
        ptr = req->flags ? list_tail( &thread_list ) : list_head( &thread_list );
    }
    else if ((thread = get_thread_from_handle( req->last, 0 )))
    {
        ptr = req->flags ? list_prev( &thread_list, &thread->entry )
                         : list_next( &thread_list, &thread->entry );
        release_object( thread );
    }
    else
    {
        release_object( process );
        return;
    }

    while (ptr)
    {
        thread = LIST_ENTRY( ptr, struct thread, entry );
        if (thread->process == process && !thread->is_system &&
            (reply->handle = alloc_handle( current->process, thread, req->access, req->attributes )))
        {
            release_object( process );
            return;
        }
        ptr = req->flags ? list_prev( &thread_list, &thread->entry )
                         : list_next( &thread_list, &thread->entry );
    }
    set_error( STATUS_NO_MORE_ENTRIES );
    release_object( process );
}


/* Get the in-process synchronization fd for the current thread user APC alerts */
DECL_HANDLER(get_inproc_alert_fd)
{
    int fd;

    if ((fd = get_inproc_sync_fd( current->alert_sync )) < 0) set_error( STATUS_INVALID_PARAMETER );
    else
    {
        reply->handle = get_thread_id( current ) | 1; /* arbitrary token */
        send_client_fd( current->process, fd, reply->handle );
    }
}
