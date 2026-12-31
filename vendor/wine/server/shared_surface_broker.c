/*
 * Copyright (C) 2026 iGameCX contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

#include "ntstatus.h"
#include "object.h"
#include "file.h"
#include "request.h"
#include "shared_surface.h"

#ifdef __APPLE__

#if TARGET_OS_OSX
#include <bsm/libbsm.h>
#include <servers/bootstrap.h>
#endif
#include <fcntl.h>
#include <mach/mach.h>
#include <igamecx_shared_surface_mach.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

#define BROKER_WAIT_MS 5000

struct broker_job
{
    uint64_t serial, lease;
    uint32_t operation, right;
    int32_t pid, delivered;
};

struct broker_answer
{
    uint64_t serial;
    uint32_t status, right;
};

struct broker_source
{
    struct object obj;
    struct fd *fd;
};

static mach_port_t service_port;
static int worker_socket;

#if TARGET_OS_OSX
uint64_t shared_surface_broker_id(void)
{
    const unsigned char *p = (const unsigned char *)server_dir;
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    while (*p) { hash = (hash ^ *p++) * UINT64_C(0x100000001b3); }
    return hash;
}

static void make_service_name( name_t name )
{
    snprintf( name, sizeof(name_t), IGX_SHARED_BROKER_NAME_FORMAT,
              (unsigned long long)shared_surface_broker_id() );
}

#else
uint64_t shared_surface_broker_id(void)
{
    return service_port;
}
#endif

static void source_destroy( struct object *obj )
{
    struct broker_source *source = (struct broker_source *)obj;
    if (source->fd) release_object( source->fd );
}

static const struct object_ops source_ops =
{
    .size = sizeof(struct broker_source),
    .type = &no_type,
    .destroy = source_destroy,
};

static void source_poll_event( struct fd *fd, int event )
{
    struct broker_job job;
    struct broker_answer answer;
    ssize_t received;

    if (!(event & POLLIN)) return;
    received = recv( get_unix_fd( fd ), &job, sizeof(job), 0 );
    if (received != sizeof(job)) return;
    answer.serial = job.serial;
    answer.right = 0;
    switch (job.operation)
    {
    case IGX_SHARED_BROKER_CREATE:
        answer.status = shared_surface_receive_create_right( job.lease, job.pid, job.right );
        mach_port_deallocate( mach_task_self(), job.right );
        break;
    case IGX_SHARED_BROKER_OPEN:
        answer.status = shared_surface_checkout_open_right( job.lease, job.pid, &answer.right );
        break;
    case IGX_SHARED_BROKER_RESULT:
        answer.status = shared_surface_report_open_delivery( job.lease, job.pid, job.delivered );
        break;
    default:
        answer.status = STATUS_INVALID_PARAMETER;
        break;
    }
    if (send( get_unix_fd( fd ), &answer, sizeof(answer), MSG_DONTWAIT ) != sizeof(answer))
    {
        if (answer.right)
        {
            mach_port_deallocate( mach_task_self(), answer.right );
            shared_surface_report_open_delivery( job.lease, job.pid, 0 );
        }
    }
}

static const struct fd_ops source_fd_ops =
{
    .poll_event = source_poll_event,
};

static int wait_for_answer( uint64_t serial, struct broker_answer *answer )
{
    struct pollfd pollfd = { worker_socket, POLLIN, 0 };
    int remaining = BROKER_WAIT_MS;
    while (remaining > 0)
    {
        int step = remaining < 100 ? remaining : 100;
        int result = poll( &pollfd, 1, step );
        remaining -= step;
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) continue;
        if (recv( worker_socket, answer, sizeof(*answer), 0 ) != sizeof(*answer)) return 0;
        if (answer->serial == serial) return 1;
        if (answer->right) mach_port_deallocate( mach_task_self(), answer->right );
    }
    return 0;
}

static void drain_stale_answers(void)
{
    struct pollfd pollfd = { worker_socket, POLLIN, 0 };
    struct broker_answer answer;
    while (poll( &pollfd, 1, 0 ) > 0 && (pollfd.revents & POLLIN))
    {
        if (recv( worker_socket, &answer, sizeof(answer), 0 ) != sizeof(answer)) break;
        if (answer.right) mach_port_deallocate( mach_task_self(), answer.right );
        pollfd.revents = 0;
    }
}

static int call_owner( const struct broker_job *job, struct broker_answer *answer, int *queued )
{
    if (queued) *queued = 0;
    if (send( worker_socket, job, sizeof(*job), MSG_DONTWAIT ) != sizeof(*job)) return 0;
    if (queued) *queued = 1;
    return wait_for_answer( job->serial, answer );
}

static kern_return_t send_simple_reply( mach_port_t reply_port, mach_msg_id_t id, uint32_t status )
{
    struct igx_shared_simple_reply reply = {0};
    reply.header.msgh_bits = MACH_MSGH_BITS( MACH_MSG_TYPE_MOVE_SEND, 0 );
    reply.header.msgh_size = sizeof(reply);
    reply.header.msgh_remote_port = reply_port;
    reply.header.msgh_id = id;
    reply.status = status;
    return mach_msg( &reply.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT,
                     sizeof(reply), 0, MACH_PORT_NULL, 1000, MACH_PORT_NULL );
}

static kern_return_t send_open_reply( mach_port_t reply_port, mach_msg_id_t id,
                                      uint32_t status, mach_port_t right )
{
    struct igx_shared_open_reply reply = {0};
    reply.header.msgh_bits = MACH_MSGH_BITS( MACH_MSG_TYPE_MOVE_SEND, 0 )
                             | (right ? MACH_MSGH_BITS_COMPLEX : 0);
    reply.header.msgh_size = right ? sizeof(reply) : sizeof(struct igx_shared_simple_reply);
    reply.header.msgh_remote_port = reply_port;
    reply.header.msgh_id = id;
    if (right)
    {
        reply.body.msgh_descriptor_count = 1;
        reply.port.name = right;
        reply.port.disposition = MACH_MSG_TYPE_MOVE_SEND;
        reply.port.type = MACH_MSG_PORT_DESCRIPTOR;
        reply.status = status;
    }
    else ((struct igx_shared_simple_reply *)&reply)->status = status;
    return mach_msg( &reply.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT,
                     reply.header.msgh_size, 0, MACH_PORT_NULL, 1000, MACH_PORT_NULL );
}

static void *broker_worker( void *arg )
{
    uint64_t serial = 1;
    for (;;)
    {
        union
        {
            uint64_t align;
            char bytes[256];
        } input = {0};
        mach_msg_header_t *header = (mach_msg_header_t *)input.bytes;
        mach_msg_audit_trailer_t *trailer;
        struct broker_job job = {0};
        struct broker_answer answer = {0};
        mach_port_t reply_port;
        mach_msg_id_t response_id;
        kern_return_t result;
        int valid = 0, queued = 0, queued_right = 0;

        result = mach_msg( header, MACH_RCV_MSG | MACH_RCV_TIMEOUT
                          | MACH_RCV_TRAILER_TYPE( MACH_MSG_TRAILER_FORMAT_0 )
                          | MACH_RCV_TRAILER_ELEMENTS( MACH_RCV_TRAILER_AUDIT ),
                          0, sizeof(input.bytes), service_port, 1000, MACH_PORT_NULL );
        if (result == MACH_RCV_TIMED_OUT) { drain_stale_answers(); continue; }
        if (result != KERN_SUCCESS) continue;
        reply_port = header->msgh_remote_port;
        if (round_msg( header->msgh_size ) <= sizeof(input.bytes) - sizeof(*trailer)
            && (trailer = (mach_msg_audit_trailer_t *)(input.bytes + round_msg( header->msgh_size )))
            && trailer->msgh_trailer_type == MACH_MSG_TRAILER_FORMAT_0
            && trailer->msgh_trailer_size >= sizeof(*trailer)
            && MACH_MSGH_BITS_REMOTE( header->msgh_bits ) == MACH_MSG_TYPE_PORT_SEND
            && reply_port != MACH_PORT_NULL && reply_port != MACH_PORT_DEAD)
        {
            #if TARGET_OS_OSX
            job.pid = audit_token_to_pid( trailer->msgh_audit );
#else
            job.pid = trailer->msgh_audit.val[5];
#endif
            job.serial = serial++;
            if (header->msgh_id == IGX_SHARED_BROKER_CREATE
                && header->msgh_size == sizeof(struct igx_shared_create_message)
                && (header->msgh_bits & MACH_MSGH_BITS_COMPLEX))
            {
                const struct igx_shared_create_message *msg = (const struct igx_shared_create_message *)header;
                if (msg->body.msgh_descriptor_count == 1
                    && msg->port.type == MACH_MSG_PORT_DESCRIPTOR
                    && msg->port.disposition == MACH_MSG_TYPE_PORT_SEND
                    && msg->port.name != MACH_PORT_NULL && msg->port.name != MACH_PORT_DEAD)
                {
                    job.operation = IGX_SHARED_BROKER_CREATE;
                    job.lease = msg->lease;
                    job.right = msg->port.name;
                    valid = 1;
                }
            }
            else if (header->msgh_id == IGX_SHARED_BROKER_OPEN
                     && header->msgh_size == sizeof(struct igx_shared_open_message)
                     && !(header->msgh_bits & MACH_MSGH_BITS_COMPLEX))
            {
                job.operation = IGX_SHARED_BROKER_OPEN;
                job.lease = ((const struct igx_shared_open_message *)header)->lease;
                valid = 1;
            }
        }
        if (valid && job.operation == IGX_SHARED_BROKER_CREATE)
        {
            if (mach_port_mod_refs( mach_task_self(), job.right, MACH_PORT_RIGHT_SEND, 1 ) == KERN_SUCCESS)
                queued_right = 1;
            else valid = 0;
        }
        if (reply_port != MACH_PORT_NULL && reply_port != MACH_PORT_DEAD
            && MACH_MSGH_BITS_REMOTE( header->msgh_bits ) == MACH_MSG_TYPE_PORT_SEND)
            header->msgh_remote_port = MACH_PORT_NULL;
        else reply_port = MACH_PORT_NULL;
        response_id = (header->msgh_id == IGX_SHARED_BROKER_CREATE || header->msgh_id == IGX_SHARED_BROKER_OPEN)
                      ? header->msgh_id + 1 : 0;
        if (valid && call_owner( &job, &answer, &queued ))
        {
            if (job.operation == IGX_SHARED_BROKER_CREATE)
                result = send_simple_reply( reply_port, response_id, answer.status );
            else
                result = send_open_reply( reply_port, response_id,
                                          answer.status, answer.right );
            if (result != KERN_SUCCESS)
            {
                mach_port_deallocate( mach_task_self(), reply_port );
                if (answer.right) mach_port_deallocate( mach_task_self(), answer.right );
            }
            if (job.operation == IGX_SHARED_BROKER_OPEN && answer.right)
            {
                struct broker_job report = {0};
                struct broker_answer ignored;
                report.serial = serial++;
                report.lease = job.lease;
                report.pid = job.pid;
                report.operation = IGX_SHARED_BROKER_RESULT;
                report.delivered = result == KERN_SUCCESS;
                call_owner( &report, &ignored, NULL );
            }
        }
        else if (reply_port != MACH_PORT_NULL && reply_port != MACH_PORT_DEAD)
        {
            result = send_simple_reply( reply_port, response_id,
                                        valid ? STATUS_UNSUCCESSFUL : STATUS_INVALID_PARAMETER );
            if (result != KERN_SUCCESS) mach_port_deallocate( mach_task_self(), reply_port );
        }
        if (queued_right && !queued) mach_port_deallocate( mach_task_self(), job.right );
        mach_msg_destroy( header );
    }
    return NULL;
}

#if TARGET_OS_OSX
extern kern_return_t bootstrap_register2( mach_port_t bp, name_t service_name,
                                           mach_port_t sp, uint64_t flags );
#endif

void init_shared_surface_broker(void)
{
    struct broker_source *source;
    pthread_t thread;
#if TARGET_OS_OSX
    mach_port_t bootstrap_port;
    name_t service_name;
#endif
    int sockets[2];
#if TARGET_OS_OSX
    make_service_name( service_name );
#endif
    if (socketpair( AF_UNIX, SOCK_DGRAM, 0, sockets ) < 0)
        fatal_error( "shared surface broker socketpair: %s\n", strerror(errno) );
    fcntl( sockets[0], F_SETFL, O_NONBLOCK );
    worker_socket = sockets[1];
    if (!(source = alloc_object( &source_ops ))
        || !(source->fd = create_anonymous_fd( &source_fd_ops, sockets[0], &source->obj, 0 )))
        fatal_error( "shared surface broker fd allocation failed\n" );
    set_fd_events( source->fd, POLLIN );
    make_object_permanent( &source->obj );
    if (mach_port_allocate( mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &service_port ) != KERN_SUCCESS
        || mach_port_insert_right( mach_task_self(), service_port, service_port,
                                   MACH_MSG_TYPE_MAKE_SEND ) != KERN_SUCCESS
#if TARGET_OS_OSX
        || task_get_bootstrap_port( mach_task_self(), &bootstrap_port ) != KERN_SUCCESS
        || bootstrap_register2( bootstrap_port, service_name, service_port, 0 ) != KERN_SUCCESS
#endif
        )
        fatal_error( "shared surface Mach registration failed\n" );
#if TARGET_OS_OSX
    mach_port_deallocate( mach_task_self(), bootstrap_port );
#endif
    if (pthread_create( &thread, NULL, broker_worker, NULL ))
        fatal_error( "shared surface worker creation failed\n" );
    pthread_detach( thread );
#if TARGET_OS_OSX
    if (getenv( "IGAMECX_SHARED_SURFACE_TRACE" ))
        fprintf( stderr, "[SHARE-BROKER] service=%s\n", service_name );
#endif
}

#else

void init_shared_surface_broker(void) { }
uint64_t shared_surface_broker_id(void) { return 0; }

#endif
