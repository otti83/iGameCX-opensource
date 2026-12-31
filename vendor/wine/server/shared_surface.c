/*
 * Copyright (C) 2026 iGameCX contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <stdint.h>
#include <stdlib.h>
#ifdef __APPLE__
#include <TargetConditionals.h>
#include <mach/mach.h>
#if TARGET_OS_OSX
#include <IOSurface/IOSurface.h>
#include <libproc.h>
#include <sys/proc_info.h>
#else
#include <IOSurface/IOSurfaceRef.h>
#endif
#endif

#include "ntstatus.h"
#include "windef.h"
#include "object.h"
#include "handle.h"
#include "file.h"
#include "process.h"
#include "request.h"
#include "thread.h"
#include "shared_surface.h"

#ifdef __APPLE__

#define MAX_TEXTURE2D_DIMENSION 16384u
#define LEASE_LIFETIME (30 * TICKS_PER_SEC)
#define SHARED_MISC_LEGACY 0x2u
#define SHARED_MISC_KEYED 0x100u

enum lease_state
{
    LEASE_CREATE_WAIT_RIGHT,
    LEASE_CREATE_READY,
    LEASE_OPEN_WAIT_RIGHT,
    LEASE_OPEN_SENDING_RIGHT,
    LEASE_OPEN_READY,
};

struct shared_device;
struct shared_waiter;

struct shared_surface
{
    struct object obj;
    struct shared_surface *next;
    uint32_t token;
    uint32_t width, height, format;
    uint32_t misc_flags;
    unsigned int session_id;
    uint32_t right;
    int published;
    uint64_t key, release_nonce, pending_key, wake_epoch;
    struct shared_device *key_owner;
    struct thread *release_thread;
    struct shared_waiter *waiters;
    int abandoned;
};

struct shared_device
{
    struct shared_device *next;
    struct process *process;
    uint64_t id;
    unsigned int refs;
    int alive;
};

struct shared_surface_view
{
    struct object obj;
    struct shared_surface *surface;
    struct shared_device *device;
};

enum shared_waiter_state { WAITER_PENDING, WAITER_ACQUIRED, WAITER_ABANDONED, WAITER_CANCELLED };
struct shared_waiter
{
    struct object obj;
    struct shared_waiter *next;
    struct shared_waiter *next_hidden;
    struct shared_surface *surface;
    struct shared_device *device;
    struct thread *creator;
    obj_handle_t handle;
    uint64_t key, wake_epoch;
    enum shared_waiter_state state;
    int linked;
    int hidden_linked;
};

struct process_registration
{
    struct process_registration *next;
    struct process *process;
    uint64_t generation;
    int unix_pid;
#if defined(__APPLE__) && TARGET_OS_OSX
    uint64_t pid_start_sec, pid_start_usec;
#endif
};

struct shared_lease
{
    struct shared_lease *next;
    struct shared_surface *surface;
    struct process_registration *owner;
    struct shared_device *device;
    struct timeout_user *timeout;
    uint64_t id, generation;
    enum lease_state state;
};

static struct shared_surface *surfaces;
static struct shared_device *devices;
static struct shared_waiter *hidden_waiters;
static struct process_registration *registrations;
static struct shared_lease *leases;
static uint32_t next_token = 0x70000001u;
static uint64_t next_lease = 1, next_generation = 1, next_device_id = 1, next_release_nonce = 1;

static void abandon_surface( struct shared_surface *surface );
static void cancel_waiter( struct shared_waiter *waiter );

static struct shared_device *find_device( uint64_t id )
{
    struct shared_device *device;
    for (device = devices; device; device = device->next)
        if (device->id == id) return device;
    return NULL;
}

static struct shared_device *grab_device( struct shared_device *device )
{
    if (device) ++device->refs;
    return device;
}

static void release_device( struct shared_device *device )
{
    if (device && !--device->refs)
    {
        release_object( device->process );
        free( device );
    }
}

static void unregister_device( struct shared_device *device )
{
    struct shared_device **link = &devices;
    struct shared_surface *surface;
    struct shared_waiter *waiter;
    while (*link && *link != device) link = &(*link)->next;
    if (*link) *link = device->next;
    device->alive = 0;
    while (1)
    {
        for (surface = surfaces; surface; surface = surface->next)
            if (surface->key_owner == device) break;
        if (!surface) break;
        grab_object( surface );
        abandon_surface( surface );
        release_object( surface );
    }
    while (1)
    {
        for (surface = surfaces; surface; surface = surface->next)
        {
            for (waiter = surface->waiters; waiter; waiter = waiter->next)
                if (waiter->device == device) break;
            if (waiter) break;
        }
        if (!surface) break;
        grab_object( waiter );
        cancel_waiter( waiter );
        release_object( waiter );
    }
    release_device( device );
}

static void unlink_waiter( struct shared_waiter *waiter )
{
    struct shared_waiter **link;
    if (!waiter->linked) return;
    link = &waiter->surface->waiters;
    while (*link && *link != waiter) link = &(*link)->next;
    if (*link) *link = waiter->next;
    waiter->linked = 0;
    waiter->next = NULL;
}

static void unlink_hidden_waiter( struct shared_waiter *waiter )
{
    struct shared_waiter **link;
    if (!waiter->hidden_linked) return;
    link = &hidden_waiters;
    while (*link && *link != waiter) link = &(*link)->next_hidden;
    if (*link) *link = waiter->next_hidden;
    waiter->hidden_linked = 0;
    waiter->next_hidden = NULL;
}

static void cancel_waiter( struct shared_waiter *waiter )
{
    if (waiter->state == WAITER_PENDING) waiter->state = WAITER_CANCELLED;
    unlink_waiter( waiter );
    wake_up( &waiter->obj, 0 );
}

static int waiter_close_handle( struct object *obj, struct process *process, obj_handle_t handle )
{
    struct shared_waiter *waiter = (struct shared_waiter *)obj;
    if (process == waiter->creator->process && handle == waiter->handle)
    {
        unlink_hidden_waiter( waiter );
        cancel_waiter( waiter );
    }
    return 1;
}

static int waiter_signaled( struct object *obj, struct wait_queue_entry *entry )
{
    struct shared_waiter *waiter = (struct shared_waiter *)obj;
    struct shared_surface *surface = waiter->surface;
    if (waiter->state != WAITER_PENDING || waiter->creator != get_wait_queue_thread( entry )
        || !waiter->device->alive) return 1;
    return surface->abandoned || surface->key_owner == waiter->device
           || (!surface->key_owner && surface->key == waiter->key);
}

static void waiter_satisfied( struct object *obj, struct wait_queue_entry *entry )
{
    struct shared_waiter *waiter = (struct shared_waiter *)obj;
    struct shared_surface *surface = waiter->surface;
    if (waiter->state != WAITER_PENDING || waiter->creator != get_wait_queue_thread( entry )
        || !waiter->device->alive)
    {
        set_wait_status( entry, STATUS_INVALID_DEVICE_STATE );
        waiter->state = WAITER_CANCELLED;
        unlink_waiter( waiter );
    }
    else if (surface->abandoned)
    {
        waiter->state = WAITER_ABANDONED;
        unlink_waiter( waiter );
        make_wait_abandoned( entry );
    }
    else if (surface->key_owner == waiter->device)
    {
        waiter->state = WAITER_CANCELLED;
        unlink_waiter( waiter );
        set_wait_status( entry, STATUS_INVALID_DEVICE_STATE );
    }
    else if (!surface->key_owner && surface->key == waiter->key)
    {
        surface->key_owner = grab_device( waiter->device );
        waiter->state = WAITER_ACQUIRED;
        unlink_waiter( waiter );
    }
    else set_wait_status( entry, STATUS_INVALID_DEVICE_STATE );
}

static void waiter_destroy( struct object *obj )
{
    struct shared_waiter *waiter = (struct shared_waiter *)obj;
    unlink_waiter( waiter );
    unlink_hidden_waiter( waiter );
    release_object( waiter->creator );
    release_device( waiter->device );
    release_object( waiter->surface );
}

static const struct object_ops waiter_ops =
{
    .size = sizeof(struct shared_waiter),
    .type = &no_type,
    .add_queue = add_queue,
    .remove_queue = remove_queue,
    .signaled = waiter_signaled,
    .satisfied = waiter_satisfied,
    .close_handle = waiter_close_handle,
    .destroy = waiter_destroy,
};

static void wake_surface_waiters( struct shared_surface *surface )
{
    struct shared_waiter *waiter;
    uint64_t epoch = ++surface->wake_epoch;
    if (!epoch)
    {
        epoch = ++surface->wake_epoch;
        for (waiter = surface->waiters; waiter; waiter = waiter->next) waiter->wake_epoch = 0;
    }
    while (1)
    {
        for (waiter = surface->waiters; waiter; waiter = waiter->next)
            if (waiter->wake_epoch != epoch && (surface->abandoned || waiter->key == surface->key))
                break;
        if (!waiter) break;
        waiter->wake_epoch = epoch;
        grab_object( waiter );
        wake_up( &waiter->obj, 0 );
        release_object( waiter );
    }
}

static void abandon_surface( struct shared_surface *surface )
{
    int had_release = surface->release_nonce != 0;
    surface->abandoned = 1;
    if (surface->release_thread)
    {
        release_object( surface->release_thread );
        surface->release_thread = NULL;
    }
    if (surface->key_owner)
    {
        release_device( surface->key_owner );
        surface->key_owner = NULL;
    }
    surface->release_nonce = 0;
    wake_surface_waiters( surface );
    if (had_release) release_object( surface );
}

static void surface_view_destroy( struct object *obj )
{
    struct shared_surface_view *view = (struct shared_surface_view *)obj;
    release_object( view->surface );
    release_device( view->device );
}

static const struct object_ops surface_view_ops =
{
    .size = sizeof(struct shared_surface_view),
    .type = &no_type,
    .destroy = surface_view_destroy,
};

static void surface_destroy( struct object *obj )
{
    struct shared_surface *surface = (struct shared_surface *)obj;
    struct shared_surface **link = &surfaces;
    while (*link && *link != surface) link = &(*link)->next;
    if (*link) *link = surface->next;
    if (surface->release_thread) release_object( surface->release_thread );
    if (surface->key_owner) release_device( surface->key_owner );
#ifdef __APPLE__
    if (surface->right) mach_port_deallocate( mach_task_self(), surface->right );
#endif
}

static const struct object_ops surface_ops =
{
    .size = sizeof(struct shared_surface),
    .type = &no_type,
    .destroy = surface_destroy,
};

static struct shared_surface *find_surface( uint32_t token )
{
    struct shared_surface *surface;
    for (surface = surfaces; surface; surface = surface->next)
        if (surface->token == token) return surface;
    return NULL;
}

static struct shared_lease *find_lease( uint64_t id )
{
    struct shared_lease *lease;
    for (lease = leases; lease; lease = lease->next)
        if (lease->id == id) return lease;
    return NULL;
}

static struct process_registration *find_registration( struct process *process )
{
    struct process_registration *reg;
    for (reg = registrations; reg; reg = reg->next)
        if (reg->process == process) return reg;
    return NULL;
}

#if defined(__APPLE__) && TARGET_OS_OSX
static int get_pid_birth( int pid, uint64_t *sec, uint64_t *usec )
{
    struct proc_bsdinfo info;
    if (proc_pidinfo( pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info) ) != sizeof(info)) return 0;
    *sec = info.pbi_start_tvsec;
    *usec = info.pbi_start_tvusec;
    return 1;
}
#endif

static struct process_registration *register_process( struct process *process )
{
    struct process_registration *reg = find_registration( process );
    if (reg) return reg;
    if (process->unix_pid < 0 || process->is_terminating || !process->running_threads)
    {
        set_error( STATUS_PROCESS_IS_TERMINATING );
        return NULL;
    }
    if (!next_generation || !(reg = mem_alloc( sizeof(*reg) )))
    {
        set_error( STATUS_NO_MEMORY );
        return NULL;
    }
    reg->process = (struct process *)grab_object( process );
    reg->generation = next_generation++;
    reg->unix_pid = process->unix_pid;
#if defined(__APPLE__) && TARGET_OS_OSX
    if (!get_pid_birth( reg->unix_pid, &reg->pid_start_sec, &reg->pid_start_usec ))
    {
        release_object( reg->process );
        free( reg );
        set_error( STATUS_ACCESS_DENIED );
        return NULL;
    }
#endif
    reg->next = registrations;
    registrations = reg;
    return reg;
}

static void remove_lease( struct shared_lease *lease )
{
    struct shared_lease **link = &leases;
    while (*link && *link != lease) link = &(*link)->next;
    if (*link) *link = lease->next;
    if (lease->timeout) remove_timeout_user( lease->timeout );
    release_object( lease->surface );
    release_device( lease->device );
    free( lease );
}

static void lease_expired( void *arg )
{
    struct shared_lease *lease = arg;
    lease->timeout = NULL;
    remove_lease( lease );
}

static struct shared_lease *make_lease( struct shared_surface *surface,
                                       struct process_registration *owner,
                                       struct shared_device *device,
                                       enum lease_state state )
{
    struct shared_lease *lease;
    if (!next_lease || !(lease = mem_alloc( sizeof(*lease) )))
    {
        set_error( STATUS_NO_MEMORY );
        return NULL;
    }
    lease->surface = (struct shared_surface *)grab_object( surface );
    lease->owner = owner;
    lease->device = grab_device( device );
    lease->generation = owner->generation;
    lease->id = next_lease++;
    lease->state = state;
    lease->timeout = add_timeout_user( -LEASE_LIFETIME, lease_expired, lease );
    if (!lease->timeout)
    {
        set_error( STATUS_NO_MEMORY );
        release_object( lease->surface );
        release_device( lease->device );
        free( lease );
        return NULL;
    }
    lease->next = leases;
    leases = lease;
    return lease;
}

static int valid_owner( const struct shared_lease *lease, struct process *process )
{
    return lease->owner->process == process
           && lease->owner->generation == lease->generation
           && lease->owner->unix_pid == process->unix_pid
           && process->running_threads && !process->is_terminating;
}

static int valid_audit_pid( const struct shared_lease *lease, int audit_pid )
{
    if (!valid_owner( lease, lease->owner->process )
        || audit_pid <= 0 || audit_pid != lease->owner->unix_pid) return 0;
#if defined(__APPLE__) && TARGET_OS_OSX
    {
        uint64_t sec, usec;
        return get_pid_birth( audit_pid, &sec, &usec )
               && sec == lease->owner->pid_start_sec
               && usec == lease->owner->pid_start_usec;
    }
#elif defined(__APPLE__)
    return 1;
#else
    return 0;
#endif
}

static int shared_format_info( unsigned int format, uint32_t *fourcc, unsigned int *bytes )
{
#define CV_FOURCC(a,b,c,d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (d))
    uint32_t cv_format = 0;
    unsigned int pixel_bytes = 4;
    switch (format)
    {
    case 28u: case 29u:
        cv_format = CV_FOURCC('R','G','B','A'); break;
    case 87u: case 88u: case 91u: case 93u:
        cv_format = CV_FOURCC('B','G','R','A'); break;
    case 24u:
        cv_format = CV_FOURCC('l','1','0','r'); break;
    case 10u:
        cv_format = CV_FOURCC('R','G','h','A'); pixel_bytes = 8; break;
    case 2u:
        cv_format = CV_FOURCC('R','G','f','A'); pixel_bytes = 16; break;
    case 16u:
        cv_format = CV_FOURCC('2','C','0','f'); pixel_bytes = 8; break;
    case 41u:
        cv_format = CV_FOURCC('L','0','0','f'); break;
    case 34u:
        cv_format = CV_FOURCC('2','C','0','h'); break;
    case 54u:
        cv_format = CV_FOURCC('L','0','0','h'); pixel_bytes = 2; break;
    case 49u:
        cv_format = CV_FOURCC('2','C','0','8'); pixel_bytes = 2; break;
    case 61u:
        cv_format = CV_FOURCC('L','0','0','8'); pixel_bytes = 1; break;
    default: return 0;
    }
    if (fourcc) *fourcc = cv_format;
    if (bytes) *bytes = pixel_bytes;
#undef CV_FOURCC
    return 1;
}

static int valid_descriptor( unsigned int width, unsigned int height, unsigned int format )
{
    return width && width <= MAX_TEXTURE2D_DIMENSION
           && height && height <= MAX_TEXTURE2D_DIMENSION
           && shared_format_info( format, NULL, NULL );
}

static int valid_surface_right( const struct shared_surface *surface, uint32_t right )
{
    IOSurfaceRef iosurface = IOSurfaceLookupFromMachPort( right );
    uint32_t fourcc = 0;
    unsigned int bytes = 0;
    int valid;
    if (!iosurface) return 0;
    if (!shared_format_info( surface->format, &fourcc, &bytes ))
    {
        CFRelease( iosurface );
        return 0;
    }
    valid = IOSurfaceGetWidth( iosurface ) == surface->width
            && IOSurfaceGetHeight( iosurface ) == surface->height
            && IOSurfaceGetPixelFormat( iosurface ) == fourcc
            && IOSurfaceGetBytesPerElement( iosurface ) == bytes
            && IOSurfaceGetBytesPerRow( iosurface ) >= (size_t)surface->width * bytes
            && IOSurfaceGetPlaneCount( iosurface ) == 0;
    CFRelease( iosurface );
    return valid;
}

DECL_HANDLER(igamecx_shared_device_register)
{
    struct shared_device *device;
    if (!next_device_id || current->process->is_terminating || !current->process->running_threads)
    {
        set_error( STATUS_PROCESS_IS_TERMINATING );
        return;
    }
    if (!(device = mem_alloc( sizeof(*device) )))
    {
        set_error( STATUS_NO_MEMORY );
        return;
    }
    device->process = (struct process *)grab_object( current->process );
    device->id = next_device_id++;
    device->refs = 1;
    device->alive = 1;
    device->next = devices;
    devices = device;
    reply->device_id = device->id;
}

DECL_HANDLER(igamecx_shared_device_unregister)
{
    struct shared_device *device = find_device( req->device_id );
    if (!device || !device->alive || device->process != current->process)
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }
    unregister_device( device );
}

DECL_HANDLER(igamecx_shared_surface_prepare)
{
    struct shared_surface *surface;
    struct shared_device *device = NULL;
    struct process_registration *owner;
    struct shared_lease *lease;

    if (!req->token && !valid_descriptor( req->width, req->height, req->format ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (req->device_id)
    {
        device = find_device( req->device_id );
        if (!device || !device->alive || device->process != current->process)
        {
            set_error( STATUS_INVALID_HANDLE );
            return;
        }
    }
    if (req->token && req->misc_flags)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!req->token && req->misc_flags != 0 && req->misc_flags != SHARED_MISC_LEGACY
        && req->misc_flags != SHARED_MISC_KEYED)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!req->token && req->misc_flags == SHARED_MISC_KEYED && !device)
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }
    if (!(owner = register_process( current->process ))) return;
    if (req->token)
    {
        if (!(surface = find_surface( req->token )) || !surface->published)
        {
            set_error( STATUS_INVALID_HANDLE );
            return;
        }
        if (surface->session_id != current->process->session_id)
        {
            set_error( STATUS_ACCESS_DENIED );
            return;
        }
        if (surface->misc_flags == SHARED_MISC_KEYED && !device)
        {
            set_error( STATUS_INVALID_HANDLE );
            return;
        }
        if (!(lease = make_lease( surface, owner, device, LEASE_OPEN_WAIT_RIGHT ))) return;
    }
    else
    {
        if (next_token > 0x7fffffffu)
        {
            set_error( STATUS_NO_MEMORY );
            return;
        }
        if (!(surface = alloc_object( &surface_ops ))) return;
        surface->token = next_token++;
        surface->width = req->width;
        surface->height = req->height;
        surface->format = req->format;
        surface->misc_flags = req->misc_flags;
        surface->session_id = current->process->session_id;
        surface->right = 0;
        surface->published = 0;
        surface->key = 0;
        surface->release_nonce = 0;
        surface->pending_key = 0;
        surface->wake_epoch = 0;
        surface->key_owner = NULL;
        surface->release_thread = NULL;
        surface->waiters = NULL;
        surface->abandoned = 0;
        surface->next = surfaces;
        surfaces = surface;
        lease = make_lease( surface, owner, device, LEASE_CREATE_WAIT_RIGHT );
        release_object( surface );
        if (!lease) return;
    }
    reply->token = lease->surface->token;
    reply->lease = lease->id;
    reply->width = lease->surface->width;
    reply->height = lease->surface->height;
    reply->format = lease->surface->format;
    reply->misc_flags = lease->surface->misc_flags;
    reply->broker_id = shared_surface_broker_id();
    reply->generation = owner->generation;
}

DECL_HANDLER(igamecx_shared_surface_commit)
{
    struct shared_lease *lease = find_lease( req->lease );
    struct shared_surface_view *view = NULL;
    obj_handle_t handle;
    if (!lease || !valid_owner( lease, current->process ))
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }
    if (lease->state == LEASE_OPEN_SENDING_RIGHT)
    {
        set_error( STATUS_RETRY );
        return;
    }
    if (lease->state != LEASE_CREATE_READY && lease->state != LEASE_OPEN_READY)
    {
        set_error( STATUS_INVALID_DEVICE_STATE );
        return;
    }
    if (lease->device)
    {
        if (!lease->device->alive)
        {
            set_error( STATUS_INVALID_HANDLE );
            return;
        }
        if (!(view = alloc_object( &surface_view_ops ))) return;
        view->surface = (struct shared_surface *)grab_object( lease->surface );
        view->device = grab_device( lease->device );
        handle = alloc_handle_no_access_check( current->process, view, 0, 0 );
        release_object( view );
    }
    else handle = alloc_handle_no_access_check( current->process, lease->surface, 0, 0 );
    if (!handle) return;
    reply->handle = handle;
    reply->token = lease->surface->token;
    if (lease->state == LEASE_CREATE_READY) lease->surface->published = 1;
    remove_lease( lease );
}

DECL_HANDLER(igamecx_shared_surface_abort)
{
    struct shared_lease *lease = find_lease( req->lease );
    if (!lease || !valid_owner( lease, current->process ))
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }
    remove_lease( lease );
}

static struct shared_surface_view *get_keyed_view( obj_handle_t handle )
{
    struct shared_surface_view *view = (struct shared_surface_view *)
        get_handle_obj( current->process, handle, 0, &surface_view_ops );
    if (!view) return NULL;
    if (!view->device->alive || view->device->process != current->process
        || view->surface->misc_flags != SHARED_MISC_KEYED)
    {
        release_object( view );
        set_error( STATUS_INVALID_HANDLE );
        return NULL;
    }
    return view;
}

DECL_HANDLER(igamecx_shared_keyed_wait)
{
    struct shared_surface_view *view = get_keyed_view( req->view );
    struct shared_waiter *waiter;
    obj_handle_t handle;
    if (!view) return;
    if (view->surface->key_owner == view->device)
    {
        set_error( STATUS_INVALID_DEVICE_STATE );
        release_object( view );
        return;
    }
    if (!(waiter = alloc_object( &waiter_ops )))
    {
        release_object( view );
        return;
    }
    waiter->surface = (struct shared_surface *)grab_object( view->surface );
    waiter->device = grab_device( view->device );
    waiter->creator = (struct thread *)grab_object( current );
    waiter->key = req->key;
    waiter->wake_epoch = 0;
    waiter->state = WAITER_PENDING;
    waiter->linked = 0;
    waiter->hidden_linked = 0;
    waiter->next = NULL;
    waiter->next_hidden = NULL;
    waiter->handle = 0;
    handle = alloc_handle_no_access_check( current->process, waiter, SYNCHRONIZE, 0 );
    if (handle)
    {
        waiter->handle = handle;
        waiter->next = view->surface->waiters;
        view->surface->waiters = waiter;
        waiter->linked = 1;
        waiter->next_hidden = hidden_waiters;
        hidden_waiters = waiter;
        waiter->hidden_linked = 1;
        reply->wait_handle = handle;
    }
    release_object( waiter );
    release_object( view );
}

DECL_HANDLER(igamecx_shared_keyed_release_begin)
{
    struct shared_surface_view *view = get_keyed_view( req->view );
    struct shared_surface *surface;
    if (!view) return;
    surface = view->surface;
    if (surface->abandoned || surface->key_owner != view->device || surface->release_nonce)
    {
        set_error( STATUS_INVALID_DEVICE_STATE );
        release_object( view );
        return;
    }
    if (!next_release_nonce)
    {
        set_error( STATUS_NO_MEMORY );
        release_object( view );
        return;
    }
    grab_object( surface );
    surface->release_thread = (struct thread *)grab_object( current );
    surface->release_nonce = next_release_nonce++;
    surface->pending_key = req->key;
    reply->nonce = surface->release_nonce;
    release_object( view );
}

static struct shared_surface *get_inflight_release( obj_handle_t handle, uint64_t nonce )
{
    struct shared_surface_view *view = get_keyed_view( handle );
    struct shared_surface *surface;
    if (!view) return NULL;
    surface = view->surface;
    if (!nonce || surface->abandoned || surface->release_nonce != nonce
        || surface->release_thread != current || surface->key_owner != view->device)
    {
        set_error( STATUS_INVALID_DEVICE_STATE );
        release_object( view );
        return NULL;
    }
    grab_object( surface );
    release_object( view );
    return surface;
}

DECL_HANDLER(igamecx_shared_keyed_release_commit)
{
    struct shared_surface *surface = get_inflight_release( req->view, req->nonce );
    if (!surface) return;
    release_object( surface->release_thread );
    surface->release_thread = NULL;
    release_device( surface->key_owner );
    surface->key_owner = NULL;
    surface->key = surface->pending_key;
    surface->release_nonce = 0;
    wake_surface_waiters( surface );
    release_object( surface );
    release_object( surface );
}

DECL_HANDLER(igamecx_shared_keyed_release_abort)
{
    struct shared_surface *surface = get_inflight_release( req->view, req->nonce );
    if (!surface) return;
    abandon_surface( surface );
    release_object( surface );
}

unsigned int shared_surface_receive_create_right( uint64_t id, int audit_pid, uint32_t right )
{
    struct shared_lease *lease = find_lease( id );
    if (!right || !lease || !valid_audit_pid( lease, audit_pid )
        || lease->state != LEASE_CREATE_WAIT_RIGHT) return STATUS_INVALID_HANDLE;
    if (!valid_surface_right( lease->surface, right )) return STATUS_INVALID_PARAMETER;
    if (mach_port_mod_refs( mach_task_self(), right, MACH_PORT_RIGHT_SEND, 1 ) != KERN_SUCCESS)
        return STATUS_UNSUCCESSFUL;
    lease->surface->right = right;
    lease->state = LEASE_CREATE_READY;
    return STATUS_SUCCESS;
}

unsigned int shared_surface_checkout_open_right( uint64_t id, int audit_pid, uint32_t *right )
{
    struct shared_lease *lease = find_lease( id );
    if (right) *right = 0;
    if (!right || !lease || !valid_audit_pid( lease, audit_pid )
        || lease->state != LEASE_OPEN_WAIT_RIGHT || !lease->surface->right)
        return STATUS_INVALID_HANDLE;
#ifdef __APPLE__
    if (mach_port_mod_refs( mach_task_self(), lease->surface->right,
                            MACH_PORT_RIGHT_SEND, 1 ) != KERN_SUCCESS)
        return STATUS_UNSUCCESSFUL;
    *right = lease->surface->right;
    lease->state = LEASE_OPEN_SENDING_RIGHT;
    return STATUS_SUCCESS;
#else
    return STATUS_NOT_SUPPORTED;
#endif
}

unsigned int shared_surface_report_open_delivery( uint64_t id, int audit_pid, int delivered )
{
    struct shared_lease *lease = find_lease( id );
    if (!lease || !valid_audit_pid( lease, audit_pid )
        || lease->state != LEASE_OPEN_SENDING_RIGHT) return STATUS_INVALID_HANDLE;
    if (delivered) lease->state = LEASE_OPEN_READY;
    else remove_lease( lease );
    return STATUS_SUCCESS;
}

void shared_surface_thread_exit( struct thread *thread )
{
    struct shared_surface *surface;
    struct shared_waiter *waiter;
    while (1)
    {
        for (waiter = hidden_waiters; waiter; waiter = waiter->next_hidden)
            if (waiter->creator == thread) break;
        if (!waiter) break;
        grab_object( waiter );
        if (close_handle( thread->process, waiter->handle ) != STATUS_SUCCESS)
        {
            cancel_waiter( waiter );
            unlink_hidden_waiter( waiter );
        }
        release_object( waiter );
    }
    while (1)
    {
        for (surface = surfaces; surface; surface = surface->next)
            if (surface->release_thread == thread) break;
        if (!surface) break;
        grab_object( surface );
        abandon_surface( surface );
        release_object( surface );
    }
}

void shared_surface_process_exit( struct process *process )
{
    struct process_registration **link = &registrations;
    struct shared_lease *lease, *next;
    struct shared_device *device, *device_next;
    for (device = devices; device; device = device_next)
    {
        device_next = device->next;
        if (device->process == process) unregister_device( device );
    }
    while (*link && (*link)->process != process) link = &(*link)->next;
    if (!*link) return;
    for (lease = leases; lease; lease = next)
    {
        next = lease->next;
        if (lease->owner->process == process) remove_lease( lease );
    }
    {
        struct process_registration *reg = *link;
        *link = reg->next;
        release_object( reg->process );
        free( reg );
    }
}

#else

DECL_HANDLER(igamecx_shared_device_register)   { set_error( STATUS_NOT_SUPPORTED ); }
DECL_HANDLER(igamecx_shared_device_unregister) { set_error( STATUS_NOT_SUPPORTED ); }
DECL_HANDLER(igamecx_shared_surface_prepare) { set_error( STATUS_NOT_SUPPORTED ); }
DECL_HANDLER(igamecx_shared_surface_commit)  { set_error( STATUS_NOT_SUPPORTED ); }
DECL_HANDLER(igamecx_shared_surface_abort)   { set_error( STATUS_NOT_SUPPORTED ); }
DECL_HANDLER(igamecx_shared_keyed_wait) { set_error( STATUS_NOT_SUPPORTED ); }
DECL_HANDLER(igamecx_shared_keyed_release_begin) { set_error( STATUS_NOT_SUPPORTED ); }
DECL_HANDLER(igamecx_shared_keyed_release_commit) { set_error( STATUS_NOT_SUPPORTED ); }
DECL_HANDLER(igamecx_shared_keyed_release_abort) { set_error( STATUS_NOT_SUPPORTED ); }

unsigned int shared_surface_receive_create_right( uint64_t lease, int audit_pid, uint32_t right )
{
    return STATUS_NOT_SUPPORTED;
}

unsigned int shared_surface_checkout_open_right( uint64_t lease, int audit_pid, uint32_t *right )
{
    if (right) *right = 0;
    return STATUS_NOT_SUPPORTED;
}

unsigned int shared_surface_report_open_delivery( uint64_t lease, int audit_pid, int delivered )
{
    return STATUS_NOT_SUPPORTED;
}

void shared_surface_thread_exit( struct thread *thread ) { }
void shared_surface_process_exit( struct process *process ) { }

#endif
