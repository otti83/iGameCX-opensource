#if 0
#pragma makedep unix
#endif

#define COBJMACROS
#define WIDL_C_INLINE_WRAPPERS
#define INITGUID
#ifndef WIDL_EXPLICIT_AGGREGATE_RETURNS
#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#endif
#include <vkd3d/vkd3d_windows.h>
#include <vkd3d/vkd3d_d3dcommon.h>
#include <vkd3d/vkd3d_dxgiformat.h>
#include <vkd3d/vkd3d_dxgibase.h>
#include <vkd3d/vkd3d_d3d12.h>
#include <vkd3d/vkd3d_dxgi.h>
#include <vkd3d11/vkd3d_d3d11.h>
#include <vkd3d11/vkd3d_d3d11_1.h>
#include <vkd3d11/vkd3d_d3d11_2.h>
#include <vkd3d11/vkd3d_d3d11_3.h>
#include <vkd3d11/vkd3d_d3d11_4.h>
#include <d12mt_d3d11_interop.h>
#include <d12mt_shared_surface_internal.h>
#include <d12mt_d3d11_shared_internal.h>
#include <d12mt_host_memory_abi.h>
#include <d12mt_proxy_link_abi.h>

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#ifdef __APPLE__
#include <TargetConditionals.h>
#include <mach/mach.h>
#if TARGET_OS_OSX
#include <servers/bootstrap.h>
#endif
#include <igamecx_shared_surface_mach.h>
#endif

#define FE11_WIRE_ONLY
#include "fe11_unixlib.h"
#include "fe11_unix_private.h"
#include "wine/igx_slot_heap.h"
#include "igxmt_backend.h"

#define FE11_E_FAIL ((uint32_t)0x80004005)

static int igx_fe11_trace(void)
{
    static int t = -1;
    if (t < 0) t = getenv( "IGAMECX_D11THIN_TRACE" ) ? 1 : 0;
    return t;
}
#define FE11_TRACE(...) do { if (igx_fe11_trace()) fprintf( stderr, __VA_ARGS__ ); } while (0)

static void *fe11_lib;
static HRESULT (WINAPI *p_D3D11CreateDevice)( IDXGIAdapter *adapter,
        D3D_DRIVER_TYPE driver_type, HMODULE swrast, UINT flags,
        const D3D_FEATURE_LEVEL *feature_levels, UINT levels, UINT sdk_version,
        ID3D11Device **device, D3D_FEATURE_LEVEL *obtained_feature_level,
        ID3D11DeviceContext **immediate_context );
static HRESULT (WINAPI *p_D3D11On12CreateDevice)( IUnknown *device, UINT flags,
        const D3D_FEATURE_LEVEL *feature_levels, UINT levels, IUnknown *const *queues, UINT queue_count,
        UINT node_mask, ID3D11Device **d3d11, ID3D11DeviceContext **immediate_context,
        D3D_FEATURE_LEVEL *obtained_feature_level );

uint32_t igx_fe11_native_load( char *err, size_t errlen )
{
    if (fe11_lib && p_D3D11CreateDevice) return 0;

    if (igxmt_backend_open( IGXMT_CORE_LEAF, "libd12mt11.dylib", "IGAMECX_D12MT11_PATH",
                            &fe11_lib, err, errlen ))
        return FE11_E_FAIL;

    *(void **)&p_D3D11CreateDevice = dlsym( fe11_lib, "D3D11CreateDevice" );
    if (!p_D3D11CreateDevice)
    {
        snprintf( err, errlen, "dlsym D3D11CreateDevice failed" );
        dlclose( fe11_lib );
        fe11_lib = NULL;
        return FE11_E_FAIL;
    }
    *(void **)&p_D3D11On12CreateDevice = dlsym( fe11_lib, "D3D11On12CreateDevice" );
    FE11_TRACE( "[iGameCX d3d11.so] native FE loaded (D3D11CreateDevice=%p)\n",
             (void *)p_D3D11CreateDevice );
    return 0;
}

void igx_fe11_op_create_device( struct fe11_create_device_params *p )
{
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    D3D_FEATURE_LEVEL fl = (D3D_FEATURE_LEVEL)0;
    HRESULT hr;

    p->device = 0;
    p->immediate_context = 0;
    p->obtained_fl = 0;

    if (!p_D3D11CreateDevice) { p->hr = FE11_E_FAIL; return; }

    {
        D3D_FEATURE_LEVEL want[FE11_MAX_FEATURE_LEVELS];
        const BOOL have = !!(p->requested_flags & FE11_FL_HAVE_ARRAY);
        UINT n = p->requested_count, i;

        for (i = 0; i < n && i < FE11_MAX_FEATURE_LEVELS; i++)
            want[i] = (D3D_FEATURE_LEVEL)p->requested_fl[i];

        hr = p_D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, p->flags,
                                  have ? want : NULL, n, D3D11_SDK_VERSION,
                                  &device, &fl, &context );
    }
    FE11_TRACE( "[iGameCX d3d11.so] D3D11CreateDevice(flags=%#x) -> hr=%#x device=%p ctx=%p fl=%#x\n",
             p->flags, (unsigned int)hr, device, context, fl );

    p->device = igx_slot_own( device, IGX_SLOT_DEVICE, NULL );
    p->immediate_context = igx_slot_own( context, IGX_SLOT_CONTEXT, NULL );
    p->obtained_fl = (uint32_t)fl;
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_create_device_on12( struct fe11_create_device_on12_params *params )
{
    struct fe11_create_device_params *p = &params->create;
    IUnknown *queue = (IUnknown *)(uintptr_t)params->queue12;
    D3D_FEATURE_LEVEL want[FE11_MAX_FEATURE_LEVELS], fl = (D3D_FEATURE_LEVEL)0;
    const BOOL have = !!(p->requested_flags & FE11_FL_HAVE_ARRAY);
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    HRESULT hr;
    UINT i;

    p->device = 0;
    p->immediate_context = 0;
    p->obtained_fl = 0;

    if (!p_D3D11On12CreateDevice) { p->hr = FE11_E_FAIL; return; }

    for (i = 0; i < p->requested_count && i < FE11_MAX_FEATURE_LEVELS; i++)
        want[i] = (D3D_FEATURE_LEVEL)p->requested_fl[i];
    hr = p_D3D11On12CreateDevice( (IUnknown *)(uintptr_t)params->device12, p->flags, have ? want : NULL,
                                  p->requested_count, &queue, 1, 0, &device, &context, &fl );
    FE11_TRACE( "[iGameCX d3d11.so] D3D11On12CreateDevice(flags=%#x) -> hr=%#x device=%p fl=%#x\n",
             p->flags, (unsigned int)hr, device, fl );

    p->device = igx_slot_own( device, IGX_SLOT_DEVICE, NULL );
    p->immediate_context = igx_slot_own( context, IGX_SLOT_CONTEXT, NULL );
    p->obtained_fl = (uint32_t)fl;
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_release( struct fe11_release_params *p )
{
    if (!p->object) { p->refcount = 0; return; }
    igx_slot_disown( p->object );
    p->refcount = (uint32_t)IUnknown_Release( (IUnknown *)(uintptr_t)p->object );
}

#if defined(__APPLE__)
static int fe11_broker_transfer( uint64_t broker_id, uint64_t lease, uint32_t operation,
                                 mach_port_t *right, uint32_t *broker_status )
{
#if TARGET_OS_OSX
    mach_port_t bootstrap = MACH_PORT_NULL;
    char service_name[128];
#endif
    mach_port_t service = MACH_PORT_NULL, reply_port = MACH_PORT_NULL;
    union {
        struct igx_shared_simple_reply simple;
        struct igx_shared_open_reply open;
        char bytes[256];
    } answer = {0};
    kern_return_t kr;
    int success = 0;

    *broker_status = 0xc0000001u;
#if TARGET_OS_OSX
    snprintf( service_name, sizeof(service_name), IGX_SHARED_BROKER_NAME_FORMAT,
              (unsigned long long)broker_id );
    if (!broker_id || !lease || task_get_bootstrap_port( mach_task_self(), &bootstrap ) != KERN_SUCCESS)
        return 0;
    kr = bootstrap_look_up( bootstrap, service_name, &service );
    mach_port_deallocate( mach_task_self(), bootstrap );
    if (kr != KERN_SUCCESS) return 0;
#else
    service = (mach_port_t)broker_id;
    if (!broker_id || !lease || mach_port_mod_refs( mach_task_self(), service, MACH_PORT_RIGHT_SEND, 1 ) != KERN_SUCCESS)
        return 0;
#endif
    if (mach_port_allocate( mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &reply_port ) != KERN_SUCCESS)
        goto out;

    if (operation == FE11_SHARED_CREATE)
    {
        struct igx_shared_create_message request = {0};
        if (!*right) goto out;
        request.header.msgh_bits = MACH_MSGH_BITS( MACH_MSG_TYPE_COPY_SEND,
                                                   MACH_MSG_TYPE_MAKE_SEND ) | MACH_MSGH_BITS_COMPLEX;
        request.header.msgh_size = sizeof(request);
        request.header.msgh_remote_port = service;
        request.header.msgh_local_port = reply_port;
        request.header.msgh_id = IGX_SHARED_BROKER_CREATE;
        request.body.msgh_descriptor_count = 1;
        request.port.name = *right;
        request.port.disposition = MACH_MSG_TYPE_MOVE_SEND;
        request.port.type = MACH_MSG_PORT_DESCRIPTOR;
        request.lease = lease;
        kr = mach_msg( &request.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT,
                       sizeof(request), 0, MACH_PORT_NULL, 1000, MACH_PORT_NULL );
        if (kr == KERN_SUCCESS) *right = MACH_PORT_NULL;
    }
    else if (operation == FE11_SHARED_OPEN)
    {
        struct igx_shared_open_message request = {0};
        request.header.msgh_bits = MACH_MSGH_BITS( MACH_MSG_TYPE_COPY_SEND,
                                                   MACH_MSG_TYPE_MAKE_SEND );
        request.header.msgh_size = sizeof(request);
        request.header.msgh_remote_port = service;
        request.header.msgh_local_port = reply_port;
        request.header.msgh_id = IGX_SHARED_BROKER_OPEN;
        request.lease = lease;
        kr = mach_msg( &request.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT,
                       sizeof(request), 0, MACH_PORT_NULL, 1000, MACH_PORT_NULL );
    }
    else goto out;
    if (kr != KERN_SUCCESS) goto out;
    kr = mach_msg( &answer.simple.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT,
                   0, sizeof(answer), reply_port, 7000, MACH_PORT_NULL );
    if (kr != KERN_SUCCESS) goto out;
    if (answer.simple.header.msgh_id != (operation == FE11_SHARED_CREATE
                                         ? IGX_SHARED_BROKER_CREATE + 1 : IGX_SHARED_BROKER_OPEN + 1))
        goto destroy_answer;
    if (operation == FE11_SHARED_CREATE)
    {
        if (answer.simple.header.msgh_size != sizeof(answer.simple)
            || (answer.simple.header.msgh_bits & MACH_MSGH_BITS_COMPLEX)) goto destroy_answer;
        *broker_status = answer.simple.status;
        success = !answer.simple.status;
    }
    else if (answer.simple.header.msgh_size == sizeof(answer.simple)
             && !(answer.simple.header.msgh_bits & MACH_MSGH_BITS_COMPLEX))
    {
        *broker_status = answer.simple.status;
    }
    else if (answer.open.header.msgh_size == sizeof(answer.open)
             && (answer.open.header.msgh_bits & MACH_MSGH_BITS_COMPLEX)
             && answer.open.body.msgh_descriptor_count == 1
             && answer.open.port.type == MACH_MSG_PORT_DESCRIPTOR
             && answer.open.port.disposition == MACH_MSG_TYPE_PORT_SEND
             && answer.open.port.name != MACH_PORT_NULL
             && answer.open.port.name != MACH_PORT_DEAD)
    {
        *broker_status = answer.open.status;
        if (!answer.open.status)
        {
            *right = answer.open.port.name;
            answer.open.port.name = MACH_PORT_NULL;
            success = 1;
        }
    }
destroy_answer:
    if (answer.simple.header.msgh_bits & MACH_MSGH_BITS_COMPLEX)
        mach_msg_destroy( &answer.simple.header );
out:
    if (reply_port) mach_port_mod_refs( mach_task_self(), reply_port, MACH_PORT_RIGHT_RECEIVE, -1 );
    mach_port_deallocate( mach_task_self(), service );
    return success;
}
#endif

void igx_fe11_op_shared_surface_transfer( struct fe11_shared_surface_transfer_params *p )
{
#if defined(__APPLE__)
    ID3D12CommandQueue *queue = NULL;
    ID3D12Device *backend = NULL;
    ID12MTSharedSurfaceV2 *shared = NULL;
    ID3D12Resource *resource = NULL;
    D3D12_RESOURCE_DESC desc;
    HRESULT hr;
    uint32_t right = 0;
#endif

    p->resource = 0;
    p->broker_status = 0;
    p->port = 0;
    p->hr = (uint32_t)E_INVALIDARG;
    if (!p->device || !p->lease || !p->broker_id || !p->width || !p->height || !p->format
        || (p->operation != FE11_SHARED_CREATE && p->operation != FE11_SHARED_OPEN)) return;
#if defined(__APPLE__)
    hr = ID3D11Device_QueryInterface( (ID3D11Device *)(uintptr_t)p->device,
                                      &kD12MT_IID_FEQueueAccess, (void **)&queue );
    if (FAILED(hr)) goto done;
    hr = ID3D12CommandQueue_GetDevice( queue, &IID_ID3D12Device, (void **)&backend );
    if (FAILED(hr)) goto done;
    hr = ID3D12Device_QueryInterface( backend, &IID_ID12MTSharedSurfaceV2, (void **)&shared );
    if (FAILED(hr)) goto done;
    memset( &desc, 0, sizeof(desc) );
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = p->width;
    desc.Height = p->height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = p->format;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    if (p->operation == FE11_SHARED_CREATE)
    {
        hr = shared->lpVtbl->CreateSharedTexture2D( shared, &desc, &resource, &right );
        if (FAILED(hr)) goto done;
    }
    if (p->keep_port && p->operation == FE11_SHARED_CREATE
            && !mach_port_mod_refs( mach_task_self(), right, MACH_PORT_RIGHT_SEND, 1 ))
        p->port = right;
    if (!fe11_broker_transfer( p->broker_id, p->lease, p->operation,
                               (mach_port_t *)&right, &p->broker_status ))
    {
        hr = E_FAIL;
        goto done;
    }
    if (p->operation == FE11_SHARED_OPEN)
    {
        hr = shared->lpVtbl->OpenSharedTexture2D( shared, &desc, right, &resource );
        if (FAILED(hr)) goto done;
        if (p->keep_port && !mach_port_mod_refs( mach_task_self(), right, MACH_PORT_RIGHT_SEND, 1 ))
            p->port = right;
    }
    p->resource = igx_slot_own( resource, IGX_SLOT_OBJECT, NULL );
    resource = NULL;
    hr = S_OK;
done:
    if (right) mach_port_deallocate( mach_task_self(), right );
    if (resource) ID3D12Resource_Release( resource );
    if (shared) shared->lpVtbl->Release( shared );
    if (backend) ID3D12Device_Release( backend );
    if (queue) ID3D12CommandQueue_Release( queue );
    p->hr = (uint32_t)hr;
#else
    p->hr = (uint32_t)E_NOTIMPL;
#endif
}

struct fe11_shared_ticket
{
    struct fe11_shared_ticket *next;
    uint64_t owner_process;
    uint64_t server_cookie;
    uint64_t generation;
    uint32_t server_handle;
    int bound, queued;
};
static pthread_mutex_t fe11_shared_ticket_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct fe11_shared_ticket *fe11_shared_finished;
static int fe11_shared_pending;
static uint64_t fe11_shared_active_process;
static uint64_t fe11_shared_active_cookie;
static uint64_t fe11_shared_active_generation;

static void fe11_shared_texture_finalized( void *opaque )
{
    struct fe11_shared_ticket *ticket = opaque;
    pthread_mutex_lock( &fe11_shared_ticket_mutex );
    if (!ticket->queued)
    {
        ticket->queued = 1;
        ticket->next = fe11_shared_finished;
        fe11_shared_finished = ticket;
        __atomic_store_n( &fe11_shared_pending, 1, __ATOMIC_RELEASE );
    }
    pthread_mutex_unlock( &fe11_shared_ticket_mutex );
}

void igx_fe11_op_shared_surface_make_texture_flags( struct fe11_shared_surface_make_texture_flags_params *p )
{
    ID3D12Resource *backing = (ID3D12Resource *)(uintptr_t)p->resource;
    ID12MTD3D11SharedSurfaceV4 *shared = NULL;
    ID3D11Texture2D *texture = NULL;
    D3D11_SUBRESOURCE_DATA initial = {0};
    struct fe11_shared_ticket *ticket = NULL;
    HRESULT hr = E_INVALIDARG;

    igx_slot_disown( p->resource );
    p->resource = 0;
    p->texture = p->ticket = 0;
    if (!backing || !p->device
            || (p->misc_flags != D3D11_RESOURCE_MISC_SHARED
                && p->misc_flags != D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)) goto done;
    if (!(ticket = calloc( 1, sizeof(*ticket) ))) { hr = E_OUTOFMEMORY; goto done; }
    if (p->initial_data_ptr)
    {
        initial.pSysMem = (const void *)(uintptr_t)p->initial_data_ptr;
        initial.SysMemPitch = p->initial_row_pitch;
        initial.SysMemSlicePitch = p->initial_slice_pitch;
    }
    hr = ID3D11Device_QueryInterface( (ID3D11Device *)(uintptr_t)p->device,
                                      &IID_ID12MTD3D11SharedSurfaceV4, (void **)&shared );
    if (FAILED(hr)) goto done;
    hr = shared->lpVtbl->CreateSharedTexture2DFlags( shared, backing,
            p->initial_data_ptr ? &initial : NULL, p->misc_flags, p->shared_token,
            fe11_shared_texture_finalized, ticket, &texture );
    if (FAILED(hr)) goto done;
    p->texture = igx_slot_own( texture, IGX_SLOT_OBJECT, NULL );
    p->ticket = (uint64_t)(uintptr_t)ticket;
    texture = NULL;
    ticket = NULL;
done:
    if (texture) ID3D11Texture2D_Release( texture );
    if (ticket) free( ticket );
    if (shared) shared->lpVtbl->Release( shared );
    if (backing) ID3D12Resource_Release( backing );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_shared_surface_make_texture( struct fe11_shared_surface_make_texture_params *p )
{
    struct fe11_shared_surface_make_texture_flags_params flags = {0};
    flags.device = p->device;
    flags.resource = p->resource;
    flags.initial_data_ptr = p->initial_data_ptr;
    flags.initial_row_pitch = p->initial_row_pitch;
    flags.initial_slice_pitch = p->initial_slice_pitch;
    flags.misc_flags = D3D11_RESOURCE_MISC_SHARED;
    igx_fe11_op_shared_surface_make_texture_flags( &flags );
    p->resource = flags.resource;
    p->texture = flags.texture;
    p->ticket = flags.ticket;
    p->hr = flags.hr;
}

void igx_fe11_op_shared_surface_release_keyed( struct fe11_shared_surface_release_keyed_params *p )
{
    ID12MTD3D11SharedSurfaceV4 *shared = NULL;
    HRESULT hr = E_INVALIDARG;
    p->rtv_mask = 0;
    if (!p->device || !p->texture || !p->shared_token) goto done;
    hr = ID3D11Device_QueryInterface( (ID3D11Device *)(uintptr_t)p->device,
            &IID_ID12MTD3D11SharedSurfaceV4, (void **)&shared );
    if (FAILED(hr)) goto done;
    hr = shared->lpVtbl->ReleaseSharedTexture2D( shared,
            (ID3D11Texture2D *)(uintptr_t)p->texture, p->shared_token, &p->rtv_mask );
done:
    if (shared) shared->lpVtbl->Release( shared );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_shared_surface_bind_lifetime( struct fe11_shared_surface_bind_lifetime_params *p )
{
    struct fe11_shared_ticket *ticket = (struct fe11_shared_ticket *)(uintptr_t)p->ticket;
    p->hr = (uint32_t)E_INVALIDARG;
    if (!ticket || !p->owner_process || !p->server_cookie || !p->generation
            || !p->server_handle) return;
    pthread_mutex_lock( &fe11_shared_ticket_mutex );
    if ((!fe11_shared_active_process || fe11_shared_active_process == p->owner_process)
            && !ticket->bound && !ticket->queued)
    {
        fe11_shared_active_process = p->owner_process;
        fe11_shared_active_cookie = p->server_cookie;
        fe11_shared_active_generation = p->generation;
        ticket->owner_process = p->owner_process;
        ticket->server_cookie = p->server_cookie;
        ticket->generation = p->generation;
        ticket->server_handle = p->server_handle;
        ticket->bound = 1;
        p->hr = (uint32_t)S_OK;
    }
    pthread_mutex_unlock( &fe11_shared_ticket_mutex );
}

int igx_fe11_shared_releases_waiting(void)
{
    return __atomic_load_n( &fe11_shared_pending, __ATOMIC_ACQUIRE );
}

void igx_fe11_drain_shared_releases( uint64_t owner_process,
                                     void (*close_handle)( uint32_t handle ) )
{
    struct fe11_shared_ticket *ready = NULL, **link;
    if (!owner_process || !close_handle || !igx_fe11_shared_releases_waiting()) return;
    pthread_mutex_lock( &fe11_shared_ticket_mutex );
    link = &fe11_shared_finished;
    while (*link)
    {
        struct fe11_shared_ticket *ticket = *link;
        if (!ticket->bound || (ticket->owner_process == owner_process
                && ticket->owner_process == fe11_shared_active_process
                && ticket->server_cookie == fe11_shared_active_cookie
                && ticket->generation == fe11_shared_active_generation))
        {
            *link = ticket->next;
            ticket->next = ready;
            ready = ticket;
        }
        else link = &ticket->next;
    }
    __atomic_store_n( &fe11_shared_pending, fe11_shared_finished != NULL, __ATOMIC_RELEASE );
    pthread_mutex_unlock( &fe11_shared_ticket_mutex );
    while (ready)
    {
        struct fe11_shared_ticket *ticket = ready;
        ready = ticket->next;
        if (ticket->bound) close_handle( ticket->server_handle );
        free( ticket );
    }
}

static ID3D11Device *fe11_dev( uint64_t h ) { return (ID3D11Device *)(uintptr_t)h; }
static ID3D11DeviceContext *fe11_ctx( uint64_t h ) { return (ID3D11DeviceContext *)(uintptr_t)h; }
static ID3D11Resource *fe11_res( uint64_t h ) { return (ID3D11Resource *)(uintptr_t)h; }

void igx_fe11_op_device_create_texture2d( struct fe11_create_texture2d_params *p )
{
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D *tex = NULL;
    HRESULT hr;

    p->texture = 0;

    memset( &desc, 0, sizeof(desc) );
    desc.Width = p->width;
    desc.Height = p->height;
    desc.MipLevels = p->mip_levels;
    desc.ArraySize = p->array_size;
    desc.Format = (DXGI_FORMAT)p->format;
    desc.SampleDesc.Count = p->sample_count;
    desc.SampleDesc.Quality = p->sample_quality;
    desc.Usage = (D3D11_USAGE)p->usage;
    desc.BindFlags = p->bind_flags;
    desc.CPUAccessFlags = p->cpu_access_flags;
    desc.MiscFlags = p->misc_flags;

    hr = ID3D11Device_CreateTexture2D( fe11_dev(p->device), &desc,
            p->subresource_count ? (const D3D11_SUBRESOURCE_DATA *)(uintptr_t)p->initial_data_ptr : NULL,
            &tex );
    FE11_TRACE( "[iGameCX d3d11.so] CreateTexture2D(%ux%u fmt=%u usage=%u bind=%#x cpu=%#x sub=%u "
                "samples=%u/q%u mips=%u array=%u misc=%#x) -> hr=%#x tex=%p\n",
             p->width, p->height, p->format, p->usage, p->bind_flags, p->cpu_access_flags,
             p->subresource_count, p->sample_count, p->sample_quality, p->mip_levels,
             p->array_size, p->misc_flags, (unsigned int)hr, tex );
    p->texture = igx_slot_own( tex, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_rtv( struct fe11_create_rtv_params *p )
{
    ID3D11RenderTargetView *rtv = NULL;
    HRESULT hr;

    p->rtv = 0;
    hr = ID3D11Device_CreateRenderTargetView( fe11_dev(p->device), fe11_res(p->resource),
            p->has_desc ? (const D3D11_RENDER_TARGET_VIEW_DESC *)(uintptr_t)p->desc_ptr : NULL,
            &rtv );
    FE11_TRACE( "[iGameCX d3d11.so] CreateRenderTargetView(res=%p has_desc=%u) -> hr=%#x rtv=%p\n",
             (void *)(uintptr_t)p->resource, p->has_desc, (unsigned int)hr, rtv );
    p->rtv = igx_slot_own( rtv, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_context_clear_rtv( struct fe11_context_clear_rtv_params *p )
{
    ID3D11DeviceContext_ClearRenderTargetView( fe11_ctx(p->context),
            (ID3D11RenderTargetView *)(uintptr_t)p->rtv, p->color );
}

void igx_fe11_op_context_copy_resource( struct fe11_context_copy_resource_params *p )
{
    ID3D11DeviceContext_CopyResource( fe11_ctx(p->context), fe11_res(p->dst), fe11_res(p->src) );
}

void igx_fe11_op_context_flush( struct fe11_context_flush_params *p )
{
    ID3D11DeviceContext_Flush( fe11_ctx(p->context) );
}

void igx_fe11_op_context_map( struct fe11_context_map_params *p )
{
    D3D11_MAPPED_SUBRESOURCE mapped;
    HRESULT hr;

    p->data_ptr = 0;
    p->row_pitch = 0;
    p->depth_pitch = 0;
    memset( &mapped, 0, sizeof(mapped) );

    hr = ID3D11DeviceContext_Map( fe11_ctx(p->context), fe11_res(p->resource),
            p->subresource, (D3D11_MAP)p->map_type, p->map_flags, &mapped );
    p->data_ptr = (uint64_t)(uintptr_t)mapped.pData;
    p->row_pitch = mapped.RowPitch;
    p->depth_pitch = mapped.DepthPitch;
    p->hr = (uint32_t)hr;
    FE11_TRACE( "[iGameCX d3d11.so] Map(sub=%u type=%u) -> hr=%#x data=%p pitch=%u\n",
             p->subresource, p->map_type, (unsigned int)hr, mapped.pData, mapped.RowPitch );
}

uint32_t igx_fe11_set_host_memory( uint64_t device, void *context, void *(*allocate)( void *, size_t ),
                                   void (*release)( void *, void *, size_t ) )
{
    static const GUID guid = D12MT_HOST_MEMORY_GUID;
    const struct d12mt_host_memory memory = { sizeof(memory), D12MT_HOST_MEMORY_VERSION, context, allocate, release };

    return (uint32_t)ID3D11Device_SetPrivateData( fe11_dev(device), &guid, sizeof(memory), &memory );
}

int igx_fe11_context_is_immediate( uint64_t context )
{
    return ID3D11DeviceContext_GetType( fe11_ctx(context) ) == D3D11_DEVICE_CONTEXT_IMMEDIATE;
}

uint64_t igx_fe11_mapped_bytes( uint64_t resource, uint32_t subresource, uint32_t depth_pitch )
{
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    D3D11_TEXTURE3D_DESC desc;

    ID3D11Resource_GetType( fe11_res(resource), &dimension );
    if (dimension != D3D11_RESOURCE_DIMENSION_TEXTURE3D) return depth_pitch;
    memset( &desc, 0, sizeof(desc) );
    ID3D11Texture3D_GetDesc( (ID3D11Texture3D *)(uintptr_t)resource, &desc );
    if (subresource < 32) desc.Depth >>= subresource;
    return (uint64_t)depth_pitch * (desc.Depth ? desc.Depth : 1);
}

void igx_fe11_op_context_unmap( struct fe11_context_unmap_params *p )
{
    ID3D11DeviceContext_Unmap( fe11_ctx(p->context), fe11_res(p->resource), p->subresource );
}

static ID3D11Asynchronous *fe11_async( uint64_t h ) { return (ID3D11Asynchronous *)(uintptr_t)h; }

void igx_fe11_op_device_create_query( struct fe11_create_query_params *p )
{
    D3D11_QUERY_DESC desc;
    ID3D11Query *query = NULL;
    HRESULT hr;

    p->query = 0;
    desc.Query = (D3D11_QUERY)p->query_type;
    desc.MiscFlags = p->misc_flags;
    hr = ID3D11Device_CreateQuery( fe11_dev(p->device), &desc, &query );
    p->query = igx_slot_own( query, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
    FE11_TRACE( "[iGameCX d3d11.so] CreateQuery(type=%u misc=%#x) -> hr=%#x query=%p\n",
                p->query_type, p->misc_flags, (unsigned int)hr, query );
}

void igx_fe11_op_device_create_deferred_context( struct fe11_create_deferred_context_params *p )
{
    ID3D11DeviceContext *ctx = NULL;
    HRESULT hr;

    p->context = 0;
    hr = ID3D11Device_CreateDeferredContext( fe11_dev(p->device), p->flags, &ctx );
    p->context = igx_slot_own( ctx, IGX_SLOT_CONTEXT, NULL );
    p->hr = (uint32_t)hr;
    FE11_TRACE( "[iGameCX d3d11.so] CreateDeferredContext(flags=%#x) -> hr=%#x ctx=%p\n",
                p->flags, (unsigned int)hr, ctx );
}

void igx_fe11_op_context_finish_command_list( struct fe11_finish_command_list_params *p )
{
    ID3D11CommandList *list = NULL;
    HRESULT hr;

    p->list = 0;
    hr = ID3D11DeviceContext_FinishCommandList( fe11_ctx(p->context),
            p->restore ? TRUE : FALSE, &list );
    p->list = igx_slot_own( list, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
    FE11_TRACE( "[iGameCX d3d11.so] FinishCommandList(ctx=%p restore=%u) -> hr=%#x list=%p\n",
                (void *)(uintptr_t)p->context, p->restore, (unsigned int)hr, list );
}

void igx_fe11_op_context_execute_command_list( struct fe11_execute_command_list_params *p )
{
    ID3D11DeviceContext_ExecuteCommandList( fe11_ctx(p->context),
            (ID3D11CommandList *)(uintptr_t)p->list, p->restore ? TRUE : FALSE );
    FE11_TRACE( "[iGameCX d3d11.so] ExecuteCommandList(ctx=%p list=%p restore=%u)\n",
                (void *)(uintptr_t)p->context, (void *)(uintptr_t)p->list, p->restore );
}

void igx_fe11_op_context_begin( struct fe11_context_async_params *p )
{
    ID3D11DeviceContext_Begin( fe11_ctx(p->context), fe11_async(p->async) );
}

void igx_fe11_op_context_end( struct fe11_context_async_params *p )
{
    ID3D11DeviceContext_End( fe11_ctx(p->context), fe11_async(p->async) );
}

void igx_fe11_op_context_get_data( struct fe11_context_get_data_params *p )
{
    HRESULT hr = ID3D11DeviceContext_GetData( fe11_ctx(p->context), fe11_async(p->async),
            p->data_ptr ? (void *)(uintptr_t)p->data_ptr : NULL, p->data_size, p->flags );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_context_copy_subresource( struct fe11_context_copy_subresource_params *p )
{
    D3D11_BOX box;
    if (p->has_box)
    {
        box.left   = p->box_[0]; box.top    = p->box_[1]; box.front = p->box_[2];
        box.right  = p->box_[3]; box.bottom = p->box_[4]; box.back  = p->box_[5];
    }
    ID3D11DeviceContext_CopySubresourceRegion( fe11_ctx(p->context), fe11_res(p->dst),
            p->dst_subresource, p->dst_x, p->dst_y, p->dst_z, fe11_res(p->src),
            p->src_subresource, p->has_box ? &box : NULL );
}

void igx_fe11_op_device_create_texture3d( struct fe11_create_texture3d_params *p )
{
    D3D11_TEXTURE3D_DESC desc;
    ID3D11Texture3D *tex = NULL;
    HRESULT hr;

    p->texture = 0;
    memset( &desc, 0, sizeof(desc) );
    desc.Width = p->width;
    desc.Height = p->height;
    desc.Depth = p->depth;
    desc.MipLevels = p->mip_levels;
    desc.Format = (DXGI_FORMAT)p->format;
    desc.Usage = (D3D11_USAGE)p->usage;
    desc.BindFlags = p->bind_flags;
    desc.CPUAccessFlags = p->cpu_access_flags;
    desc.MiscFlags = p->misc_flags;

    hr = ID3D11Device_CreateTexture3D( fe11_dev(p->device), &desc,
            p->subresource_count ? (const D3D11_SUBRESOURCE_DATA *)(uintptr_t)p->initial_data_ptr : NULL,
            &tex );
    FE11_TRACE( "[iGameCX d3d11.so] CreateTexture3D(%ux%ux%u fmt=%u usage=%u bind=%#x) -> hr=%#x tex=%p\n",
             p->width, p->height, p->depth, p->format, p->usage, p->bind_flags, (unsigned int)hr, tex );
    p->texture = igx_slot_own( tex, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

static void fe11_set_srvs( ID3D11DeviceContext *ctx, uint32_t start, uint32_t num,
        const uint64_t *handles, int stage );
static void fe11_set_samplers( ID3D11DeviceContext *ctx, uint32_t start, uint32_t num,
        const uint64_t *handles, int stage );

void igx_fe11_op_device_create_compute_shader( struct fe11_create_shader_params *p )
{
    ID3D11ComputeShader *s = NULL;
    HRESULT hr = ID3D11Device_CreateComputeShader( fe11_dev(p->device),
            (const void *)(uintptr_t)p->bytecode_ptr, (SIZE_T)p->bytecode_size, NULL, &s );
    p->shader = igx_slot_own( s, IGX_SLOT_OBJECT, NULL ); p->hr = (uint32_t)hr;
}
void igx_fe11_op_device_create_geometry_shader( struct fe11_create_shader_params *p )
{
    ID3D11GeometryShader *s = NULL;
    HRESULT hr = ID3D11Device_CreateGeometryShader( fe11_dev(p->device),
            (const void *)(uintptr_t)p->bytecode_ptr, (SIZE_T)p->bytecode_size, NULL, &s );
    p->shader = igx_slot_own( s, IGX_SLOT_OBJECT, NULL ); p->hr = (uint32_t)hr;
}
void igx_fe11_op_device_create_so_shader( struct fe11_create_so_shader_params *p )
{
    D3D11_SO_DECLARATION_ENTRY declarations[FE11_MAX_SO_ENTRIES];
    ID3D11GeometryShader *shader = NULL;
    HRESULT hr;
    unsigned int i;
    p->shader = 0;
    if (p->entry_count > FE11_MAX_SO_ENTRIES || p->stride_count > 4)
    {
        p->hr = (uint32_t)E_NOTIMPL;
        return;
    }
    memset( declarations, 0, sizeof(declarations) );
    for (i = 0; i < p->entry_count; ++i)
    {
        const struct fe11_so_decl_entry *entry = &p->entries[i];
        if (entry->start_component > 255 || entry->component_count > 255
                || entry->output_slot > 255
                || (entry->has_name && !memchr( entry->semantic_name, 0,
                        sizeof(entry->semantic_name) )))
        {
            p->hr = (uint32_t)E_INVALIDARG;
            return;
        }
        declarations[i].Stream = entry->stream;
        declarations[i].SemanticName = entry->has_name ? entry->semantic_name : NULL;
        declarations[i].SemanticIndex = entry->semantic_index;
        declarations[i].StartComponent = entry->start_component;
        declarations[i].ComponentCount = entry->component_count;
        declarations[i].OutputSlot = entry->output_slot;
    }
    FE11_TRACE( "[iGameCX d3d11.so] CreateSOShader(entries=%u strides=%u)\n",
            p->entry_count, p->stride_count );
    hr = ID3D11Device_CreateGeometryShaderWithStreamOutput( fe11_dev(p->device),
            (const void *)(uintptr_t)p->bytecode_ptr, (SIZE_T)p->bytecode_size,
            p->entry_count ? declarations : NULL, p->entry_count,
            p->stride_count ? p->strides : NULL, p->stride_count,
            p->rasterized_stream, NULL, p->wants_output ? &shader : NULL );
    FE11_TRACE( "[iGameCX d3d11.so] CreateSOShader -> hr=%#x shader=%p\n", hr, shader );
    p->shader = igx_slot_own( shader, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}
void igx_fe11_op_context_so_set_targets( struct fe11_so_set_targets_params *p )
{
    ID3D11DeviceContext *ctx = fe11_ctx(p->context);
    ID3D11Buffer *targets[4] = {NULL, NULL, NULL, NULL};
    ID3D11Buffer *observed[4] = {NULL, NULL, NULL, NULL};
    unsigned int i;
    p->accepted = 0;
    if (p->count > 4) return;
    for (i = 0; i < p->count && i < 4; ++i)
        targets[i] = (ID3D11Buffer *)(uintptr_t)p->targets[i];
    ID3D11DeviceContext_SOSetTargets( ctx, p->count,
            p->has_targets ? targets : NULL,
            p->has_offsets ? p->offsets : NULL );
    ID3D11DeviceContext_SOGetTargets( ctx, 4, observed );
    p->accepted = 1;
    for (i = 0; i < 4; ++i)
    {
        if (observed[i] != (p->has_targets && i < p->count ? targets[i] : NULL))
            p->accepted = 0;
        if (observed[i]) ID3D11Buffer_Release( observed[i] );
    }
}
void igx_fe11_op_device_create_hull_shader( struct fe11_create_shader_params *p )
{
    ID3D11HullShader *s = NULL;
    HRESULT hr = ID3D11Device_CreateHullShader( fe11_dev(p->device),
            (const void *)(uintptr_t)p->bytecode_ptr, (SIZE_T)p->bytecode_size, NULL, &s );
    p->shader = igx_slot_own( s, IGX_SLOT_OBJECT, NULL ); p->hr = (uint32_t)hr;
}
void igx_fe11_op_device_create_domain_shader( struct fe11_create_shader_params *p )
{
    ID3D11DomainShader *s = NULL;
    HRESULT hr = ID3D11Device_CreateDomainShader( fe11_dev(p->device),
            (const void *)(uintptr_t)p->bytecode_ptr, (SIZE_T)p->bytecode_size, NULL, &s );
    p->shader = igx_slot_own( s, IGX_SLOT_OBJECT, NULL ); p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_uav( struct fe11_create_view_params *p )
{
    ID3D11UnorderedAccessView *uav = NULL;
    HRESULT hr = ID3D11Device_CreateUnorderedAccessView( fe11_dev(p->device), fe11_res(p->resource),
            p->has_desc ? (const D3D11_UNORDERED_ACCESS_VIEW_DESC *)(uintptr_t)p->desc_ptr : NULL, &uav );
    p->view = igx_slot_own( uav, IGX_SLOT_OBJECT, NULL ); p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_texture1d( struct fe11_create_texture1d_params *p )
{
    D3D11_TEXTURE1D_DESC desc;
    ID3D11Texture1D *tex = NULL;
    HRESULT hr;
    p->texture = 0;
    memset( &desc, 0, sizeof(desc) );
    desc.Width = p->width; desc.MipLevels = p->mip_levels; desc.ArraySize = p->array_size;
    desc.Format = (DXGI_FORMAT)p->format; desc.Usage = (D3D11_USAGE)p->usage;
    desc.BindFlags = p->bind_flags; desc.CPUAccessFlags = p->cpu_access_flags; desc.MiscFlags = p->misc_flags;
    hr = ID3D11Device_CreateTexture1D( fe11_dev(p->device), &desc,
            p->subresource_count ? (const D3D11_SUBRESOURCE_DATA *)(uintptr_t)p->initial_data_ptr : NULL, &tex );
    p->texture = igx_slot_own( tex, IGX_SLOT_OBJECT, NULL ); p->hr = (uint32_t)hr;
}

void igx_fe11_op_context_gs_set_shader( struct fe11_set_shader_params *p )
{ ID3D11DeviceContext_GSSetShader( fe11_ctx(p->context), (ID3D11GeometryShader *)(uintptr_t)p->shader, NULL, 0 ); }
void igx_fe11_op_context_hs_set_shader( struct fe11_set_shader_params *p )
{ ID3D11DeviceContext_HSSetShader( fe11_ctx(p->context), (ID3D11HullShader *)(uintptr_t)p->shader, NULL, 0 ); }
void igx_fe11_op_context_ds_set_shader( struct fe11_set_shader_params *p )
{ ID3D11DeviceContext_DSSetShader( fe11_ctx(p->context), (ID3D11DomainShader *)(uintptr_t)p->shader, NULL, 0 ); }
void igx_fe11_op_context_cs_set_shader( struct fe11_set_shader_params *p )
{ ID3D11DeviceContext_CSSetShader( fe11_ctx(p->context), (ID3D11ComputeShader *)(uintptr_t)p->shader, NULL, 0 ); }

void igx_fe11_op_context_gs_set_shader_resources( struct fe11_set_shader_resources_params *p )
{ fe11_set_srvs( fe11_ctx(p->context), p->start_slot, p->num, p->srvs, 2 ); }
void igx_fe11_op_context_hs_set_shader_resources( struct fe11_set_shader_resources_params *p )
{ fe11_set_srvs( fe11_ctx(p->context), p->start_slot, p->num, p->srvs, 3 ); }
void igx_fe11_op_context_ds_set_shader_resources( struct fe11_set_shader_resources_params *p )
{ fe11_set_srvs( fe11_ctx(p->context), p->start_slot, p->num, p->srvs, 4 ); }
void igx_fe11_op_context_cs_set_shader_resources( struct fe11_set_shader_resources_params *p )
{ fe11_set_srvs( fe11_ctx(p->context), p->start_slot, p->num, p->srvs, 5 ); }

void igx_fe11_op_context_gs_set_samplers( struct fe11_set_samplers_params *p )
{ fe11_set_samplers( fe11_ctx(p->context), p->start_slot, p->num, p->samplers, 2 ); }
void igx_fe11_op_context_hs_set_samplers( struct fe11_set_samplers_params *p )
{ fe11_set_samplers( fe11_ctx(p->context), p->start_slot, p->num, p->samplers, 3 ); }
void igx_fe11_op_context_ds_set_samplers( struct fe11_set_samplers_params *p )
{ fe11_set_samplers( fe11_ctx(p->context), p->start_slot, p->num, p->samplers, 4 ); }
void igx_fe11_op_context_cs_set_samplers( struct fe11_set_samplers_params *p )
{ fe11_set_samplers( fe11_ctx(p->context), p->start_slot, p->num, p->samplers, 5 ); }

static void fe11_set_cbs( ID3D11DeviceContext *ctx, uint32_t start, uint32_t num,
        const uint64_t *handles, int stage )
{
    ID3D11Buffer *bufs[FE11_MAX_CB];
    uint32_t i;
    if (num > FE11_MAX_CB) num = FE11_MAX_CB;
    for (i = 0; i < num; i++) bufs[i] = (ID3D11Buffer *)(uintptr_t)handles[i];
    switch (stage) {
    case 2:  ID3D11DeviceContext_GSSetConstantBuffers( ctx, start, num, bufs ); break;
    case 3:  ID3D11DeviceContext_HSSetConstantBuffers( ctx, start, num, bufs ); break;
    case 4:  ID3D11DeviceContext_DSSetConstantBuffers( ctx, start, num, bufs ); break;
    case 5:  ID3D11DeviceContext_CSSetConstantBuffers( ctx, start, num, bufs ); break;
    default: break;
    }
}
void igx_fe11_op_context_gs_set_constant_buffers( struct fe11_set_constant_buffers_params *p )
{ fe11_set_cbs( fe11_ctx(p->context), p->start_slot, p->num, p->buffers, 2 ); }
void igx_fe11_op_context_hs_set_constant_buffers( struct fe11_set_constant_buffers_params *p )
{ fe11_set_cbs( fe11_ctx(p->context), p->start_slot, p->num, p->buffers, 3 ); }
void igx_fe11_op_context_ds_set_constant_buffers( struct fe11_set_constant_buffers_params *p )
{ fe11_set_cbs( fe11_ctx(p->context), p->start_slot, p->num, p->buffers, 4 ); }
void igx_fe11_op_context_cs_set_constant_buffers( struct fe11_set_constant_buffers_params *p )
{ fe11_set_cbs( fe11_ctx(p->context), p->start_slot, p->num, p->buffers, 5 ); }

void igx_fe11_op_context_cs_set_uavs( struct fe11_set_uavs_params *p )
{
    ID3D11UnorderedAccessView *uavs[FE11_MAX_UAV];
    uint32_t i, n = p->num;
    if (n > FE11_MAX_UAV) n = FE11_MAX_UAV;
    for (i = 0; i < n; i++) uavs[i] = (ID3D11UnorderedAccessView *)(uintptr_t)p->uavs[i];
    ID3D11DeviceContext_CSSetUnorderedAccessViews( fe11_ctx(p->context), p->start_slot, n, uavs, p->initial_counts );
}

void igx_fe11_op_context_om_set_rt_uav( struct fe11_om_set_rt_uav_params *p )
{
    ID3D11RenderTargetView *rtvs[FE11_MAX_RTV];
    ID3D11UnorderedAccessView *uavs[FE11_MAX_UAV];
    uint32_t i;
    UINT num_rtvs = p->num_rtvs;
    UINT num_uavs = p->num_uavs;
    int keep_uavs = (num_uavs == D3D11_KEEP_UNORDERED_ACCESS_VIEWS);

    if ((num_rtvs != ~0u && num_rtvs > FE11_MAX_RTV) ||
        (!keep_uavs && (num_uavs > FE11_MAX_UAV || p->uav_start > FE11_MAX_UAV - num_uavs)))
    {
        static int told;
        if (!told++)
            fprintf( stderr, "[fe11] om_set_rt_uav: out-of-range counts on the wire "
                     "(rtvs=%u uav_start=%u uavs=%u, max rtv=%u uav=%u) -- dropping\n",
                     num_rtvs, p->uav_start, num_uavs, FE11_MAX_RTV, FE11_MAX_UAV );
        return;
    }
    for (i = 0; i < FE11_MAX_RTV && i < num_rtvs; i++) rtvs[i] = (ID3D11RenderTargetView *)(uintptr_t)p->rtvs[i];
    if (!keep_uavs)
        for (i = 0; i < FE11_MAX_UAV && i < num_uavs; i++) uavs[i] = (ID3D11UnorderedAccessView *)(uintptr_t)p->uavs[i];
    ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews( fe11_ctx(p->context),
            num_rtvs, (num_rtvs && num_rtvs != ~0u) ? rtvs : NULL,
            (ID3D11DepthStencilView *)(uintptr_t)p->dsv,
            p->uav_start, num_uavs,
            (keep_uavs || !num_uavs) ? NULL : uavs,
            (keep_uavs || !num_uavs) ? NULL : p->initial_counts );
}

void igx_fe11_op_context_clear_uav_uint( struct fe11_clear_uav_params *p )
{ ID3D11DeviceContext_ClearUnorderedAccessViewUint( fe11_ctx(p->context),
        (ID3D11UnorderedAccessView *)(uintptr_t)p->uav, p->values ); }
void igx_fe11_op_context_clear_uav_float( struct fe11_clear_uav_params *p )
{ ID3D11DeviceContext_ClearUnorderedAccessViewFloat( fe11_ctx(p->context),
        (ID3D11UnorderedAccessView *)(uintptr_t)p->uav, (const float *)p->values ); }

void igx_fe11_op_context_dispatch( struct fe11_dispatch_params *p )
{ ID3D11DeviceContext_Dispatch( fe11_ctx(p->context), p->x, p->y, p->z ); }
void igx_fe11_op_context_dispatch_indirect( struct fe11_indirect_params *p )
{ ID3D11DeviceContext_DispatchIndirect( fe11_ctx(p->context), (ID3D11Buffer *)(uintptr_t)p->buffer, p->offset ); }

void igx_fe11_op_context_draw_instanced( struct fe11_draw_instanced_params *p )
{ ID3D11DeviceContext_DrawInstanced( fe11_ctx(p->context), p->vertex_count_per_instance,
        p->instance_count, p->start_vertex, p->start_instance ); }
void igx_fe11_op_context_draw_indexed_instanced( struct fe11_draw_indexed_instanced_params *p )
{ ID3D11DeviceContext_DrawIndexedInstanced( fe11_ctx(p->context), p->index_count_per_instance,
        p->instance_count, p->start_index, p->base_vertex, p->start_instance ); }
void igx_fe11_op_context_draw_auto( struct fe11_context_flush_params *p )
{ ID3D11DeviceContext_DrawAuto( fe11_ctx(p->context) ); }
void igx_fe11_op_context_draw_instanced_indirect( struct fe11_indirect_params *p )
{ ID3D11DeviceContext_DrawInstancedIndirect( fe11_ctx(p->context), (ID3D11Buffer *)(uintptr_t)p->buffer, p->offset ); }
void igx_fe11_op_context_draw_indexed_instanced_indirect( struct fe11_indirect_params *p )
{ ID3D11DeviceContext_DrawIndexedInstancedIndirect( fe11_ctx(p->context), (ID3D11Buffer *)(uintptr_t)p->buffer, p->offset ); }

void igx_fe11_op_context_generate_mips( struct fe11_generate_mips_params *p )
{ ID3D11DeviceContext_GenerateMips( fe11_ctx(p->context), (ID3D11ShaderResourceView *)(uintptr_t)p->srv ); }
void igx_fe11_op_context_resolve_subresource( struct fe11_resolve_params *p )
{ ID3D11DeviceContext_ResolveSubresource( fe11_ctx(p->context), fe11_res(p->dst), p->dst_subresource,
        fe11_res(p->src), p->src_subresource, (DXGI_FORMAT)p->format ); }
void igx_fe11_op_context_copy_structure_count( struct fe11_copy_structure_count_params *p )
{ ID3D11DeviceContext_CopyStructureCount( fe11_ctx(p->context), (ID3D11Buffer *)(uintptr_t)p->dst_buffer,
        p->dst_offset, (ID3D11UnorderedAccessView *)(uintptr_t)p->uav ); }

void igx_fe11_op_context_clear_view( struct fe11_clear_view_params *p )
{ ID3D11DeviceContext1_ClearView( (ID3D11DeviceContext1 *)fe11_ctx(p->context),
        (ID3D11View *)(uintptr_t)p->view, p->color, NULL, 0 ); }

void igx_fe11_op_texture2d_get_desc( struct fe11_get_desc_params *p )
{ ID3D11Texture2D_GetDesc( (ID3D11Texture2D *)(uintptr_t)p->resource,
        (D3D11_TEXTURE2D_DESC *)(uintptr_t)p->desc_ptr ); }
void igx_fe11_op_texture3d_get_desc( struct fe11_get_desc_params *p )
{ ID3D11Texture3D_GetDesc( (ID3D11Texture3D *)(uintptr_t)p->resource,
        (D3D11_TEXTURE3D_DESC *)(uintptr_t)p->desc_ptr ); }
void igx_fe11_op_texture1d_get_desc( struct fe11_get_desc_params *p )
{ ID3D11Texture1D_GetDesc( (ID3D11Texture1D *)(uintptr_t)p->resource,
        (D3D11_TEXTURE1D_DESC *)(uintptr_t)p->desc_ptr ); }
void igx_fe11_op_buffer_get_desc( struct fe11_get_desc_params *p )
{ ID3D11Buffer_GetDesc( (ID3D11Buffer *)(uintptr_t)p->resource,
        (D3D11_BUFFER_DESC *)(uintptr_t)p->desc_ptr ); }

static ID3D11Buffer *fe11_buf( uint64_t h ) { return (ID3D11Buffer *)(uintptr_t)h; }

void igx_fe11_op_device_create_buffer( struct fe11_create_buffer_params *p )
{
    D3D11_BUFFER_DESC desc;
    D3D11_SUBRESOURCE_DATA data;
    ID3D11Buffer *buf = NULL;
    HRESULT hr;

    p->buffer = 0;
    memset( &desc, 0, sizeof(desc) );
    desc.ByteWidth = p->byte_width;
    desc.Usage = (D3D11_USAGE)p->usage;
    desc.BindFlags = p->bind_flags;
    desc.CPUAccessFlags = p->cpu_access_flags;
    desc.MiscFlags = p->misc_flags;
    desc.StructureByteStride = p->struct_byte_stride;

    if (p->has_initial_data)
    {
        memset( &data, 0, sizeof(data) );
        data.pSysMem = (const void *)(uintptr_t)p->initial_data_ptr;
    }
    hr = ID3D11Device_CreateBuffer( fe11_dev(p->device), &desc,
            p->has_initial_data ? &data : NULL, &buf );
    FE11_TRACE( "[iGameCX d3d11.so] CreateBuffer(bytes=%u usage=%u bind=%#x cpu=%#x init=%u) -> hr=%#x buf=%p\n",
             p->byte_width, p->usage, p->bind_flags, p->cpu_access_flags, p->has_initial_data,
             (unsigned int)hr, buf );
    p->buffer = igx_slot_own( buf, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_vertex_shader( struct fe11_create_shader_params *p )
{
    ID3D11VertexShader *vs = NULL;
    HRESULT hr = ID3D11Device_CreateVertexShader( fe11_dev(p->device),
            (const void *)(uintptr_t)p->bytecode_ptr, (SIZE_T)p->bytecode_size, NULL, &vs );
    FE11_TRACE( "[iGameCX d3d11.so] CreateVertexShader(bytes=%llu) -> hr=%#x vs=%p\n",
             (unsigned long long)p->bytecode_size, (unsigned int)hr, vs );
    p->shader = igx_slot_own( vs, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_pixel_shader( struct fe11_create_shader_params *p )
{
    ID3D11PixelShader *ps = NULL;
    HRESULT hr = ID3D11Device_CreatePixelShader( fe11_dev(p->device),
            (const void *)(uintptr_t)p->bytecode_ptr, (SIZE_T)p->bytecode_size, NULL, &ps );
    FE11_TRACE( "[iGameCX d3d11.so] CreatePixelShader(bytes=%llu) -> hr=%#x ps=%p\n",
             (unsigned long long)p->bytecode_size, (unsigned int)hr, ps );
    p->shader = igx_slot_own( ps, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_input_layout( struct fe11_create_input_layout_params *p )
{
    ID3D11InputLayout *il = NULL;
    HRESULT hr = ID3D11Device_CreateInputLayout( fe11_dev(p->device),
            (const D3D11_INPUT_ELEMENT_DESC *)(uintptr_t)p->elements_ptr, p->num_elements,
            (const void *)(uintptr_t)p->bytecode_ptr, (SIZE_T)p->bytecode_size, &il );
    FE11_TRACE( "[iGameCX d3d11.so] CreateInputLayout(n=%u) -> hr=%#x il=%p\n",
             p->num_elements, (unsigned int)hr, il );
    p->layout = igx_slot_own( il, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_context_om_set_render_targets( struct fe11_om_set_render_targets_params *p )
{
    ID3D11RenderTargetView *rtvs[FE11_MAX_RTV];
    uint32_t i, n = p->num_views;
    if (n > FE11_MAX_RTV) n = FE11_MAX_RTV;
    for (i = 0; i < n; i++) rtvs[i] = (ID3D11RenderTargetView *)(uintptr_t)p->rtvs[i];
    ID3D11DeviceContext_OMSetRenderTargets( fe11_ctx(p->context), n, rtvs,
            (ID3D11DepthStencilView *)(uintptr_t)p->dsv );
}

void igx_fe11_op_context_rs_set_viewports( struct fe11_rs_set_viewports_params *p )
{
    D3D11_VIEWPORT vps[FE11_MAX_VP];
    uint32_t i, n = p->num;
    if (n > FE11_MAX_VP) n = FE11_MAX_VP;
    for (i = 0; i < n; i++)
    {
        vps[i].TopLeftX = p->viewports[i * 6 + 0];
        vps[i].TopLeftY = p->viewports[i * 6 + 1];
        vps[i].Width    = p->viewports[i * 6 + 2];
        vps[i].Height   = p->viewports[i * 6 + 3];
        vps[i].MinDepth = p->viewports[i * 6 + 4];
        vps[i].MaxDepth = p->viewports[i * 6 + 5];
    }
    ID3D11DeviceContext_RSSetViewports( fe11_ctx(p->context), n, vps );
}

void igx_fe11_op_context_ia_set_input_layout( struct fe11_ia_set_input_layout_params *p )
{
    ID3D11DeviceContext_IASetInputLayout( fe11_ctx(p->context),
            (ID3D11InputLayout *)(uintptr_t)p->layout );
}

void igx_fe11_op_context_ia_set_vertex_buffers( struct fe11_ia_set_vertex_buffers_params *p )
{
    ID3D11Buffer *bufs[FE11_MAX_VB];
    uint32_t i, n = p->num;
    if (n > FE11_MAX_VB) n = FE11_MAX_VB;
    for (i = 0; i < n; i++) bufs[i] = fe11_buf( p->buffers[i] );
    ID3D11DeviceContext_IASetVertexBuffers( fe11_ctx(p->context), p->start_slot, n,
            bufs, p->strides, p->offsets );
}

void igx_fe11_op_context_ia_set_primitive_topology( struct fe11_ia_set_primitive_topology_params *p )
{
    ID3D11DeviceContext_IASetPrimitiveTopology( fe11_ctx(p->context),
            (D3D11_PRIMITIVE_TOPOLOGY)p->topology );
}

void igx_fe11_op_context_vs_set_shader( struct fe11_set_shader_params *p )
{
    ID3D11DeviceContext_VSSetShader( fe11_ctx(p->context),
            (ID3D11VertexShader *)(uintptr_t)p->shader, NULL, 0 );
}

void igx_fe11_op_context_ps_set_shader( struct fe11_set_shader_params *p )
{
    ID3D11DeviceContext_PSSetShader( fe11_ctx(p->context),
            (ID3D11PixelShader *)(uintptr_t)p->shader, NULL, 0 );
}

void igx_fe11_op_context_vs_set_constant_buffers( struct fe11_set_constant_buffers_params *p )
{
    ID3D11Buffer *bufs[FE11_MAX_CB];
    uint32_t i, n = p->num;
    if (n > FE11_MAX_CB) n = FE11_MAX_CB;
    for (i = 0; i < n; i++) bufs[i] = fe11_buf( p->buffers[i] );
    ID3D11DeviceContext_VSSetConstantBuffers( fe11_ctx(p->context), p->start_slot, n, bufs );
}

void igx_fe11_op_context_ps_set_constant_buffers( struct fe11_set_constant_buffers_params *p )
{
    ID3D11Buffer *bufs[FE11_MAX_CB];
    uint32_t i, n = p->num;
    if (n > FE11_MAX_CB) n = FE11_MAX_CB;
    for (i = 0; i < n; i++) bufs[i] = fe11_buf( p->buffers[i] );
    ID3D11DeviceContext_PSSetConstantBuffers( fe11_ctx(p->context), p->start_slot, n, bufs );
}

void igx_fe11_op_context_draw( struct fe11_draw_params *p )
{
    ID3D11DeviceContext_Draw( fe11_ctx(p->context), p->vertex_count, p->start_vertex );
}

void igx_fe11_op_device_get_fe_queue( struct fe11_get_fe_queue_params *p )
{
    ID3D12CommandQueue *queue = NULL;
    HRESULT hr;

    p->queue = 0;
    p->queue_type = p->queue_flags = p->queue_node_mask = 0;
    p->queue_priority = 0;

    hr = ID3D11Device_QueryInterface( fe11_dev(p->device), &kD12MT_IID_FEQueueAccess,
                                      (void **)&queue );
    if (SUCCEEDED(hr) && queue)
    {
        D3D12_COMMAND_QUEUE_DESC desc = ID3D12CommandQueue_GetDesc( queue );
        p->queue_type = desc.Type;
        p->queue_priority = desc.Priority;
        p->queue_flags = desc.Flags;
        p->queue_node_mask = desc.NodeMask;
        p->queue = igx_slot_own( queue, IGX_SLOT_QUEUE, NULL );
    }
    FE11_TRACE( "[iGameCX d3d11.so] get_fe_queue -> hr=%#x queue=%p type=%u\n",
             (unsigned int)hr, queue, p->queue_type );
    p->hr = (uint32_t)hr;
}

typedef struct fe11_IDXGIDevice1 fe11_IDXGIDevice1;
typedef struct fe11_IDXGIDevice1Vtbl
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)( fe11_IDXGIDevice1 *, REFIID, void ** );
    ULONG   (STDMETHODCALLTYPE *AddRef)( fe11_IDXGIDevice1 * );
    ULONG   (STDMETHODCALLTYPE *Release)( fe11_IDXGIDevice1 * );
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)( fe11_IDXGIDevice1 *, REFGUID, UINT, const void * );
    HRESULT (STDMETHODCALLTYPE *SetPrivateDataInterface)( fe11_IDXGIDevice1 *, REFGUID, const IUnknown * );
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)( fe11_IDXGIDevice1 *, REFGUID, UINT *, void * );
    HRESULT (STDMETHODCALLTYPE *GetParent)( fe11_IDXGIDevice1 *, REFIID, void ** );
    HRESULT (STDMETHODCALLTYPE *GetAdapter)( fe11_IDXGIDevice1 *, void ** );
    HRESULT (STDMETHODCALLTYPE *CreateSurface)( fe11_IDXGIDevice1 *, const void *, UINT, UINT,
                                                const void *, void ** );
    HRESULT (STDMETHODCALLTYPE *QueryResourceResidency)( fe11_IDXGIDevice1 *, IUnknown *const *,
                                                         UINT *, UINT );
    HRESULT (STDMETHODCALLTYPE *SetGPUThreadPriority)( fe11_IDXGIDevice1 *, INT );
    HRESULT (STDMETHODCALLTYPE *GetGPUThreadPriority)( fe11_IDXGIDevice1 *, INT * );
    HRESULT (STDMETHODCALLTYPE *SetMaximumFrameLatency)( fe11_IDXGIDevice1 *, UINT );
    HRESULT (STDMETHODCALLTYPE *GetMaximumFrameLatency)( fe11_IDXGIDevice1 *, UINT * );
} fe11_IDXGIDevice1Vtbl;
struct fe11_IDXGIDevice1 { const fe11_IDXGIDevice1Vtbl *lpVtbl; };

static const GUID fe11_IID_IDXGIDevice1 = { 0x77db970f, 0x6276, 0x48ba,
    { 0xba, 0x28, 0x07, 0x01, 0x43, 0xb4, 0x39, 0x2c } };

void igx_fe11_op_device_set_max_frame_latency( struct fe11_max_frame_latency_params *p )
{
    fe11_IDXGIDevice1 *dev1 = NULL;
    HRESULT hr = ID3D11Device_QueryInterface( fe11_dev(p->device), &fe11_IID_IDXGIDevice1,
                                              (void **)&dev1 );
    if (SUCCEEDED(hr) && dev1)
    {
        hr = dev1->lpVtbl->SetMaximumFrameLatency( dev1, p->latency );
        dev1->lpVtbl->Release( dev1 );
    }
    FE11_TRACE( "[iGameCX d3d11.so] set_max_frame_latency(%u) -> hr=%#x\n",
                (unsigned int)p->latency, (unsigned int)hr );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_get_max_frame_latency( struct fe11_max_frame_latency_params *p )
{
    fe11_IDXGIDevice1 *dev1 = NULL;
    UINT n = 0;
    HRESULT hr = ID3D11Device_QueryInterface( fe11_dev(p->device), &fe11_IID_IDXGIDevice1,
                                              (void **)&dev1 );
    if (SUCCEEDED(hr) && dev1)
    {
        hr = dev1->lpVtbl->GetMaximumFrameLatency( dev1, &n );
        dev1->lpVtbl->Release( dev1 );
    }
    p->latency = (uint32_t)n;
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_get_removed_reason( struct fe11_removed_reason_params *p )
{
    HRESULT hr = ID3D11Device_GetDeviceRemovedReason( fe11_dev(p->device) );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_get_wrap_device( struct fe11_get_wrap_device_params *p )
{
    ID3D11FEWrapDevice *wrapdev = NULL;
    HRESULT hr = ID3D11Device_QueryInterface( fe11_dev(p->device), &kD12MT_IID_FEWrapDevice,
                                              (void **)&wrapdev );
    FE11_TRACE( "[iGameCX d3d11.so] get_wrap_device -> hr=%#x wrapdev=%p\n",
             (unsigned int)hr, wrapdev );
    p->wrapdev = SUCCEEDED(hr) ? igx_slot_own( wrapdev, IGX_SLOT_OBJECT, NULL ) : 0;
    p->hr = (uint32_t)hr;
}

static ID3D11FEWrapDevice *fe11_wrapdev( uint64_t h ) { return (ID3D11FEWrapDevice *)(uintptr_t)h; }

void igx_fe11_op_wrap_create( struct fe11_wrap_create_params *p )
{
    ID3D11FEWrapDevice *wd = fe11_wrapdev( p->wrapdev );
    ID3D11Resource *wrapped = NULL;
    D3D11_RESOURCE_FLAGS flags11;
    HRESULT hr;

    p->wrapped11 = 0;
    flags11.BindFlags = p->bind_flags;
    flags11.MiscFlags = p->misc_flags;
    flags11.CPUAccessFlags = p->cpu_access_flags;
    flags11.StructureByteStride = p->struct_byte_stride;

    hr = wd->lpVtbl->CreateWrappedResource( wd, (ID3D12Resource *)(uintptr_t)p->resource12,
            &flags11, (D3D12_RESOURCE_STATES)p->in_state, (D3D12_RESOURCE_STATES)p->out_state,
            &IID_ID3D11Texture2D, (void **)&wrapped );
    FE11_TRACE( "[iGameCX d3d11.so] wrap_create(res12=%p bind=%#x) -> hr=%#x wrapped=%p\n",
             (void *)(uintptr_t)p->resource12, p->bind_flags, (unsigned int)hr, wrapped );
    p->wrapped11 = igx_slot_own( wrapped, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_wrap_acquire( struct fe11_wrap_acquire_release_params *p )
{
    ID3D11FEWrapDevice *wd = fe11_wrapdev( p->wrapdev );
    ID3D11Resource *res[FE11_MAX_WRAP];
    uint32_t i, n = p->count;
    if (n > FE11_MAX_WRAP) n = FE11_MAX_WRAP;
    for (i = 0; i < n; i++) res[i] = (ID3D11Resource *)(uintptr_t)p->resources[i];
    p->hr = (uint32_t)wd->lpVtbl->AcquireWrappedResources( wd, res, n );
}

void igx_fe11_op_wrap_release( struct fe11_wrap_acquire_release_params *p )
{
    ID3D11FEWrapDevice *wd = fe11_wrapdev( p->wrapdev );
    ID3D11Resource *res[FE11_MAX_WRAP];
    uint32_t i, n = p->count;
    if (n > FE11_MAX_WRAP) n = FE11_MAX_WRAP;
    for (i = 0; i < n; i++) res[i] = (ID3D11Resource *)(uintptr_t)p->resources[i];
    p->hr = (uint32_t)wd->lpVtbl->ReleaseWrappedResources( wd, res, n );
}

void igx_fe11_op_wrap_retarget( struct fe11_wrap_retarget_params *p )
{
    ID3D11FEWrapDevice *wd = fe11_wrapdev( p->wrapdev );
    p->hr = (uint32_t)wd->lpVtbl->RetargetWrappedResource( wd,
            (ID3D11Resource *)(uintptr_t)p->wrapped11,
            (ID3D12Resource *)(uintptr_t)p->new_resource12 );
}

void igx_fe11_op_device_create_srv( struct fe11_create_view_params *p )
{
    ID3D11ShaderResourceView *srv = NULL;
    HRESULT hr = ID3D11Device_CreateShaderResourceView( fe11_dev(p->device), fe11_res(p->resource),
            p->has_desc ? (const D3D11_SHADER_RESOURCE_VIEW_DESC *)(uintptr_t)p->desc_ptr : NULL, &srv );
    p->view = igx_slot_own( srv, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_sampler( struct fe11_create_state_params *p )
{
    ID3D11SamplerState *s = NULL;
    HRESULT hr = ID3D11Device_CreateSamplerState( fe11_dev(p->device),
            (const D3D11_SAMPLER_DESC *)(uintptr_t)p->desc_ptr, &s );
    p->state = igx_slot_own( s, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_rasterizer( struct fe11_create_state_params *p )
{
    ID3D11RasterizerState *s = NULL;
    HRESULT hr;

    if (p->pad)
    {
        ID3D11Device1 *device1 = NULL;
        ID3D11RasterizerState1 *s1 = NULL;

        hr = ID3D11Device_QueryInterface( fe11_dev(p->device), &IID_ID3D11Device1, (void **)&device1 );
        if (SUCCEEDED(hr))
        {
            hr = ID3D11Device1_CreateRasterizerState1( device1,
                    (const D3D11_RASTERIZER_DESC1 *)(uintptr_t)p->desc_ptr, &s1 );
            ID3D11Device1_Release( device1 );
            s = (ID3D11RasterizerState *)s1;
        }
    }
    else
        hr = ID3D11Device_CreateRasterizerState( fe11_dev(p->device),
                (const D3D11_RASTERIZER_DESC *)(uintptr_t)p->desc_ptr, &s );
    p->state = igx_slot_own( s, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_depth_stencil_state( struct fe11_create_state_params *p )
{
    ID3D11DepthStencilState *s = NULL;
    HRESULT hr = ID3D11Device_CreateDepthStencilState( fe11_dev(p->device),
            (const D3D11_DEPTH_STENCIL_DESC *)(uintptr_t)p->desc_ptr, &s );
    p->state = igx_slot_own( s, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_blend_state( struct fe11_create_state_params *p )
{
    ID3D11BlendState *s = NULL;
    HRESULT hr;

    if (p->pad)
    {
        ID3D11Device1 *device1 = NULL;
        ID3D11BlendState1 *s1 = NULL;

        hr = ID3D11Device_QueryInterface( fe11_dev(p->device), &IID_ID3D11Device1, (void **)&device1 );
        if (SUCCEEDED(hr))
        {
            hr = ID3D11Device1_CreateBlendState1( device1, (const D3D11_BLEND_DESC1 *)(uintptr_t)p->desc_ptr, &s1 );
            ID3D11Device1_Release( device1 );
        }
        s = (ID3D11BlendState *)s1;
    }
    else hr = ID3D11Device_CreateBlendState( fe11_dev(p->device),
            (const D3D11_BLEND_DESC *)(uintptr_t)p->desc_ptr, &s );
    p->state = igx_slot_own( s, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_create_dsv( struct fe11_create_view_params *p )
{
    ID3D11DepthStencilView *dsv = NULL;
    const D3D11_DEPTH_STENCIL_VIEW_DESC *d = p->has_desc
            ? (const D3D11_DEPTH_STENCIL_VIEW_DESC *)(uintptr_t)p->desc_ptr : NULL;
    HRESULT hr = ID3D11Device_CreateDepthStencilView( fe11_dev(p->device), fe11_res(p->resource),
            d, &dsv );
    if (d)
        FE11_TRACE( "[iGameCX d3d11.so] CreateDepthStencilView(res=%p desc: fmt=%u dim=%u "
                    "flags=%#x mip=%u) -> hr=%#x dsv=%p\n",
                 (void *)(uintptr_t)p->resource, (unsigned int)d->Format,
                 (unsigned int)d->ViewDimension, (unsigned int)d->Flags,
                 (unsigned int)d->Texture2D.MipSlice, (unsigned int)hr, dsv );
    else
        FE11_TRACE( "[iGameCX d3d11.so] CreateDepthStencilView(res=%p desc=NULL) -> hr=%#x dsv=%p\n",
                 (void *)(uintptr_t)p->resource, (unsigned int)hr, dsv );
    p->view = igx_slot_own( dsv, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_check_feature_support( struct fe11_check_feature_support_params *p )
{
    HRESULT hr = ID3D11Device_CheckFeatureSupport( fe11_dev(p->device),
            (D3D11_FEATURE)p->feature, p->data, p->size );
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_check_format_support( struct fe11_check_format_support_params *p )
{
    UINT support = 0;
    HRESULT hr = ID3D11Device_CheckFormatSupport( fe11_dev(p->device), (DXGI_FORMAT)p->format, &support );
    p->support = support;
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_device_check_msaa( struct fe11_check_msaa_params *p )
{
    UINT levels = 0;
    HRESULT hr = ID3D11Device_CheckMultisampleQualityLevels( fe11_dev(p->device),
            (DXGI_FORMAT)p->format, p->sample_count, &levels );
    p->quality_levels = levels;
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_context_ia_set_index_buffer( struct fe11_ia_set_index_buffer_params *p )
{
    ID3D11DeviceContext_IASetIndexBuffer( fe11_ctx(p->context), fe11_buf(p->buffer),
            (DXGI_FORMAT)p->format, p->offset );
}

void igx_fe11_op_context_draw_indexed( struct fe11_draw_indexed_params *p )
{
    ID3D11DeviceContext_DrawIndexed( fe11_ctx(p->context), p->index_count, p->start_index, p->base_vertex );
}

static void fe11_set_srvs( ID3D11DeviceContext *ctx, uint32_t start, uint32_t num,
        const uint64_t *handles, int pixel )
{
    ID3D11ShaderResourceView *srvs[FE11_MAX_SRV];
    uint32_t i;
    if (num > FE11_MAX_SRV) num = FE11_MAX_SRV;
    for (i = 0; i < num; i++) srvs[i] = (ID3D11ShaderResourceView *)(uintptr_t)handles[i];
    switch (pixel) {
    case 1:  ID3D11DeviceContext_PSSetShaderResources( ctx, start, num, srvs ); break;
    case 2:  ID3D11DeviceContext_GSSetShaderResources( ctx, start, num, srvs ); break;
    case 3:  ID3D11DeviceContext_HSSetShaderResources( ctx, start, num, srvs ); break;
    case 4:  ID3D11DeviceContext_DSSetShaderResources( ctx, start, num, srvs ); break;
    case 5:  ID3D11DeviceContext_CSSetShaderResources( ctx, start, num, srvs ); break;
    default: ID3D11DeviceContext_VSSetShaderResources( ctx, start, num, srvs ); break;
    }
}
void igx_fe11_op_context_vs_set_shader_resources( struct fe11_set_shader_resources_params *p )
{ fe11_set_srvs( fe11_ctx(p->context), p->start_slot, p->num, p->srvs, 0 ); }
void igx_fe11_op_context_ps_set_shader_resources( struct fe11_set_shader_resources_params *p )
{ fe11_set_srvs( fe11_ctx(p->context), p->start_slot, p->num, p->srvs, 1 ); }

static void fe11_set_samplers( ID3D11DeviceContext *ctx, uint32_t start, uint32_t num,
        const uint64_t *handles, int pixel )
{
    ID3D11SamplerState *samp[FE11_MAX_SAMP];
    uint32_t i;
    if (num > FE11_MAX_SAMP) num = FE11_MAX_SAMP;
    for (i = 0; i < num; i++) samp[i] = (ID3D11SamplerState *)(uintptr_t)handles[i];
    switch (pixel) {
    case 1:  ID3D11DeviceContext_PSSetSamplers( ctx, start, num, samp ); break;
    case 2:  ID3D11DeviceContext_GSSetSamplers( ctx, start, num, samp ); break;
    case 3:  ID3D11DeviceContext_HSSetSamplers( ctx, start, num, samp ); break;
    case 4:  ID3D11DeviceContext_DSSetSamplers( ctx, start, num, samp ); break;
    case 5:  ID3D11DeviceContext_CSSetSamplers( ctx, start, num, samp ); break;
    default: ID3D11DeviceContext_VSSetSamplers( ctx, start, num, samp ); break;
    }
}
void igx_fe11_op_context_vs_set_samplers( struct fe11_set_samplers_params *p )
{ fe11_set_samplers( fe11_ctx(p->context), p->start_slot, p->num, p->samplers, 0 ); }
void igx_fe11_op_context_ps_set_samplers( struct fe11_set_samplers_params *p )
{ fe11_set_samplers( fe11_ctx(p->context), p->start_slot, p->num, p->samplers, 1 ); }

void igx_fe11_op_context_om_set_blend_state( struct fe11_om_set_blend_state_params *p )
{
    ID3D11DeviceContext_OMSetBlendState( fe11_ctx(p->context),
            (ID3D11BlendState *)(uintptr_t)p->blend, p->blend_factor, p->sample_mask );
}

void igx_fe11_op_context_om_set_depth_stencil_state( struct fe11_om_set_depth_stencil_state_params *p )
{
    ID3D11DeviceContext_OMSetDepthStencilState( fe11_ctx(p->context),
            (ID3D11DepthStencilState *)(uintptr_t)p->dss, p->stencil_ref );
}

void igx_fe11_op_context_rs_set_state( struct fe11_rs_set_state_params *p )
{
    ID3D11DeviceContext_RSSetState( fe11_ctx(p->context), (ID3D11RasterizerState *)(uintptr_t)p->rs );
}

void igx_fe11_op_context_rs_set_scissor_rects( struct fe11_rs_set_scissor_rects_params *p )
{
    D3D11_RECT rects[FE11_MAX_SCISSOR];
    uint32_t i, n = p->num;
    if (n > FE11_MAX_SCISSOR) n = FE11_MAX_SCISSOR;
    for (i = 0; i < n; i++)
    {
        rects[i].left   = p->rects[i * 4 + 0];
        rects[i].top    = p->rects[i * 4 + 1];
        rects[i].right  = p->rects[i * 4 + 2];
        rects[i].bottom = p->rects[i * 4 + 3];
    }
    ID3D11DeviceContext_RSSetScissorRects( fe11_ctx(p->context), n, rects );
}

void igx_fe11_op_context_update_subresource( struct fe11_update_subresource_params *p )
{
    D3D11_BOX box;
    if (p->has_box)
    {
        box.left = p->box[0]; box.top = p->box[1]; box.front = p->box[2];
        box.right = p->box[3]; box.bottom = p->box[4]; box.back = p->box[5];
    }
    ID3D11DeviceContext_UpdateSubresource( fe11_ctx(p->context), fe11_res(p->resource),
            p->subresource, p->has_box ? &box : NULL, (const void *)(uintptr_t)p->data_ptr,
            p->row_pitch, p->depth_pitch );
}

void igx_fe11_op_context_clear_dsv( struct fe11_clear_dsv_params *p )
{
    ID3D11DeviceContext_ClearDepthStencilView( fe11_ctx(p->context),
            (ID3D11DepthStencilView *)(uintptr_t)p->dsv, p->clear_flags, p->depth, (UINT8)p->stencil );
}

void igx_fe11_op_context_clear_state( struct fe11_context_flush_params *p )
{
    ID3D11DeviceContext_ClearState( fe11_ctx(p->context) );
}

void igx_fe11_op_device_create_predicate( struct fe11_create_query_params *p )
{
    D3D11_QUERY_DESC desc;
    ID3D11Predicate *predicate = NULL;
    desc.Query = (D3D11_QUERY)p->query_type;
    desc.MiscFlags = p->misc_flags;
    p->query = 0;
    p->hr = (uint32_t)ID3D11Device_CreatePredicate( fe11_dev(p->device), &desc, &predicate );
    p->query = igx_slot_own( predicate, IGX_SLOT_OBJECT, NULL );
}

void igx_fe11_op_context_set_predication( struct fe11_set_predication_params *p )
{
    ID3D11DeviceContext_SetPredication( fe11_ctx(p->context),
            (ID3D11Predicate *)(uintptr_t)p->predicate, p->value );
}

static ID3D11DeviceChild *fe11_child( uint64_t h ) { return (ID3D11DeviceChild *)(uintptr_t)h; }

static ID12MTProxyQueue *fe11_proxy_queue;

void igx_fe11_op_child_attach( struct fe11_child_attach_params *p )
{
    static const GUID queue_guid = D12MT_PROXY_QUEUE_GUID, link_guid = D12MT_PROXY_LINK_GUID;
    static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    struct d12mt_proxy_link link = { sizeof(link), D12MT_PROXY_LINK_VERSION, NULL, p->proxy };
    UINT size = sizeof(link.queue);
    HRESULT hr = S_OK;

    pthread_mutex_lock( &mutex );
    if (!fe11_proxy_queue)
    {
        ID3D11Device *device = NULL;
        ID3D11DeviceChild_GetDevice( fe11_child(p->object), &device );
        hr = ID3D11Device_GetPrivateData( device, &queue_guid, &size, &link.queue );
        if (hr == S_OK)
        {
            igx_slot_own( link.queue, IGX_SLOT_OBJECT, NULL );
            fe11_proxy_queue = link.queue;
        }
        ID3D11Device_Release( device );
    }
    link.queue = fe11_proxy_queue;
    pthread_mutex_unlock( &mutex );
    if (hr == S_OK) hr = ID3D11DeviceChild_SetPrivateData( fe11_child(p->object), &link_guid, sizeof(link), &link );
    if (hr == S_FALSE)
    {
        size = sizeof(p->proxy);
        hr = ID3D11DeviceChild_GetPrivateData( fe11_child(p->object), &link_guid, &size, &p->proxy );
    }
    p->hr = (uint32_t)hr;
}

void igx_fe11_op_child_addref( struct fe11_child_addref_params *p )
{
    ID3D11DeviceChild_AddRef( fe11_child(p->object) );
    igx_slot_own( fe11_child(p->object), IGX_SLOT_OBJECT, NULL );
}

void igx_fe11_op_child_release( struct fe11_child_release_params *p )
{
    if (p->object)
    {
        igx_slot_disown( p->object );
        ID3D11DeviceChild_Release( fe11_child(p->object) );
    }
    p->dead_count = fe11_proxy_queue ? fe11_proxy_queue->lpVtbl->TakeDead( fe11_proxy_queue, p->dead, FE11_DEAD_MAX ) : 0;
}

static uint64_t fe11_proxy_of( void *object )
{
    static const GUID guid = D12MT_PROXY_LINK_GUID;
    uint64_t proxy = 0;
    UINT size = sizeof(proxy);

    if (!object) return 0;
    if (ID3D11DeviceChild_GetPrivateData( (ID3D11DeviceChild *)object, &guid, &size, &proxy ) != S_OK)
    {
        fprintf( stderr, "[iGameCX d3d11.so] bound object %p has no guest object\n", object );
        ID3D11DeviceChild_Release( (ID3D11DeviceChild *)object );
        return 0;
    }
    igx_slot_own( object, IGX_SLOT_OBJECT, NULL );
    return proxy;
}

#define FE11_GET_STAGE( p, ctx, what, ... )                                               \
    switch ((p)->stage)                                                                   \
    {                                                                                     \
    case FE11_STAGE_VS: ID3D11DeviceContext_VS##what( ctx, __VA_ARGS__ ); break;          \
    case FE11_STAGE_PS: ID3D11DeviceContext_PS##what( ctx, __VA_ARGS__ ); break;          \
    case FE11_STAGE_GS: ID3D11DeviceContext_GS##what( ctx, __VA_ARGS__ ); break;          \
    case FE11_STAGE_HS: ID3D11DeviceContext_HS##what( ctx, __VA_ARGS__ ); break;          \
    case FE11_STAGE_DS: ID3D11DeviceContext_DS##what( ctx, __VA_ARGS__ ); break;          \
    case FE11_STAGE_CS: ID3D11DeviceContext_CS##what( ctx, __VA_ARGS__ ); break;          \
    }

void igx_fe11_op_context_get( struct fe11_context_get_params *p )
{
    ID3D11DeviceContext *ctx = fe11_ctx(p->context);
    void *objects[FE11_MAX_SRV] = {0};
    uint32_t i, count = p->num;

    switch (p->what)
    {
    case FE11_GET_SHADER_RESOURCES:
        FE11_GET_STAGE( p, ctx, GetShaderResources, p->start, p->num, (ID3D11ShaderResourceView **)objects )
        break;
    case FE11_GET_SAMPLERS:
        FE11_GET_STAGE( p, ctx, GetSamplers, p->start, p->num, (ID3D11SamplerState **)objects )
        break;
    case FE11_GET_CONSTANT_BUFFERS:
    {
        ID3D11DeviceContext1 *ctx1 = (ID3D11DeviceContext1 *)ctx;
        ID3D11Buffer **buffers = (ID3D11Buffer **)objects;
        UINT *first = p->data, *constants = p->data + p->num;
        switch (p->stage)
        {
        case FE11_STAGE_VS: ID3D11DeviceContext1_VSGetConstantBuffers1( ctx1, p->start, p->num, buffers, first, constants ); break;
        case FE11_STAGE_PS: ID3D11DeviceContext1_PSGetConstantBuffers1( ctx1, p->start, p->num, buffers, first, constants ); break;
        case FE11_STAGE_GS: ID3D11DeviceContext1_GSGetConstantBuffers1( ctx1, p->start, p->num, buffers, first, constants ); break;
        case FE11_STAGE_HS: ID3D11DeviceContext1_HSGetConstantBuffers1( ctx1, p->start, p->num, buffers, first, constants ); break;
        case FE11_STAGE_DS: ID3D11DeviceContext1_DSGetConstantBuffers1( ctx1, p->start, p->num, buffers, first, constants ); break;
        case FE11_STAGE_CS: ID3D11DeviceContext1_CSGetConstantBuffers1( ctx1, p->start, p->num, buffers, first, constants ); break;
        }
        break;
    }
    case FE11_GET_SHADER:
        count = 1;
        switch (p->stage)
        {
        case FE11_STAGE_VS: ID3D11DeviceContext_VSGetShader( ctx, (ID3D11VertexShader **)objects, NULL, NULL ); break;
        case FE11_STAGE_PS: ID3D11DeviceContext_PSGetShader( ctx, (ID3D11PixelShader **)objects, NULL, NULL ); break;
        case FE11_STAGE_GS: ID3D11DeviceContext_GSGetShader( ctx, (ID3D11GeometryShader **)objects, NULL, NULL ); break;
        case FE11_STAGE_HS: ID3D11DeviceContext_HSGetShader( ctx, (ID3D11HullShader **)objects, NULL, NULL ); break;
        case FE11_STAGE_DS: ID3D11DeviceContext_DSGetShader( ctx, (ID3D11DomainShader **)objects, NULL, NULL ); break;
        case FE11_STAGE_CS: ID3D11DeviceContext_CSGetShader( ctx, (ID3D11ComputeShader **)objects, NULL, NULL ); break;
        }
        break;
    case FE11_GET_CS_UAVS:
        ID3D11DeviceContext_CSGetUnorderedAccessViews( ctx, p->start, p->num, (ID3D11UnorderedAccessView **)objects );
        break;
    case FE11_GET_INPUT_LAYOUT:
        count = 1;
        ID3D11DeviceContext_IAGetInputLayout( ctx, (ID3D11InputLayout **)objects );
        break;
    case FE11_GET_VERTEX_BUFFERS:
        ID3D11DeviceContext_IAGetVertexBuffers( ctx, p->start, p->num, (ID3D11Buffer **)objects, p->data, p->data + p->num );
        break;
    case FE11_GET_INDEX_BUFFER:
        count = 1;
        ID3D11DeviceContext_IAGetIndexBuffer( ctx, (ID3D11Buffer **)objects, (DXGI_FORMAT *)&p->data[0], &p->data[1] );
        break;
    case FE11_GET_TOPOLOGY:
        count = 0;
        ID3D11DeviceContext_IAGetPrimitiveTopology( ctx, (D3D11_PRIMITIVE_TOPOLOGY *)&p->data[0] );
        break;
    case FE11_GET_RENDER_TARGETS:
        count = p->num + 1 + p->num_uavs;
        ID3D11DeviceContext_OMGetRenderTargetsAndUnorderedAccessViews( ctx,
                p->num, p->num ? (ID3D11RenderTargetView **)objects : NULL,
                p->want_dsv ? (ID3D11DepthStencilView **)&objects[p->num] : NULL,
                p->start, p->num_uavs, p->num_uavs ? (ID3D11UnorderedAccessView **)&objects[p->num + 1] : NULL );
        break;
    case FE11_GET_BLEND_STATE:
        count = 1;
        ID3D11DeviceContext_OMGetBlendState( ctx, (ID3D11BlendState **)objects, (FLOAT *)&p->data[0], &p->data[4] );
        break;
    case FE11_GET_DEPTH_STENCIL_STATE:
        count = 1;
        ID3D11DeviceContext_OMGetDepthStencilState( ctx, (ID3D11DepthStencilState **)objects, &p->data[0] );
        break;
    case FE11_GET_RASTERIZER_STATE:
        count = 1;
        ID3D11DeviceContext_RSGetState( ctx, (ID3D11RasterizerState **)objects );
        break;
    case FE11_GET_VIEWPORTS:
        count = 0;
        ID3D11DeviceContext_RSGetViewports( ctx, &p->num, NULL );
        ID3D11DeviceContext_RSGetViewports( ctx, &p->num, (D3D11_VIEWPORT *)p->data );
        break;
    case FE11_GET_SCISSOR_RECTS:
        count = 0;
        ID3D11DeviceContext_RSGetScissorRects( ctx, &p->num, NULL );
        ID3D11DeviceContext_RSGetScissorRects( ctx, &p->num, (D3D11_RECT *)p->data );
        break;
    case FE11_GET_SO_TARGETS:
        ID3D11DeviceContext_SOGetTargets( ctx, p->num, (ID3D11Buffer **)objects );
        break;
    case FE11_GET_PREDICATION:
        count = 1;
        ID3D11DeviceContext_GetPredication( ctx, (ID3D11Predicate **)objects, (BOOL *)&p->data[0] );
        break;
    default:
        count = 0;
        break;
    }
    for (i = 0; i < count; i++) p->proxy[i] = fe11_proxy_of( objects[i] );
}

void igx_fe11_op_state_get_desc( struct fe11_state_get_desc_params *p )
{
    void *state = (void *)(uintptr_t)p->object;

    _Static_assert( sizeof(D3D11_BLEND_DESC1) <= sizeof(p->data), "data" );
    switch (p->kind)
    {
    case FE11_STATE_SAMPLER: ID3D11SamplerState_GetDesc( (ID3D11SamplerState *)state, (D3D11_SAMPLER_DESC *)p->data ); break;
    case FE11_STATE_RASTERIZER: ID3D11RasterizerState2_GetDesc2( (ID3D11RasterizerState2 *)state, (D3D11_RASTERIZER_DESC2 *)p->data ); break;
    case FE11_STATE_DEPTH_STENCIL: ID3D11DepthStencilState_GetDesc( (ID3D11DepthStencilState *)state, (D3D11_DEPTH_STENCIL_DESC *)p->data ); break;
    case FE11_STATE_BLEND: ID3D11BlendState1_GetDesc1( (ID3D11BlendState1 *)state, (D3D11_BLEND_DESC1 *)p->data ); break;
    }
}

void igx_fe11_op_device_create_context_state( struct fe11_create_context_state_params *p )
{
    ID3DDeviceContextState *state = NULL;
    D3D_FEATURE_LEVEL chosen = 0;
    IID iid;

    memcpy( &iid, p->iid, sizeof(iid) );
    p->hr = (uint32_t)ID3D11Device1_CreateDeviceContextState( (ID3D11Device1 *)fe11_dev(p->device), p->flags,
            p->level_count ? (const D3D_FEATURE_LEVEL *)p->levels : NULL, p->level_count, p->sdk_version, &iid,
            &chosen, p->want_state ? &state : NULL );
    p->chosen = chosen;
    p->state = igx_slot_own( state, IGX_SLOT_OBJECT, NULL );
}

void igx_fe11_op_context_swap_state( struct fe11_context_swap_state_params *p )
{
    static const GUID guid = D12MT_PROXY_LINK_GUID;
    ID3DDeviceContextState *previous = NULL;
    UINT size = sizeof(p->previous_proxy);

    ID3D11DeviceContext1_SwapDeviceContextState( (ID3D11DeviceContext1 *)fe11_ctx(p->context),
            (ID3DDeviceContextState *)(uintptr_t)p->state, &previous );
    p->previous_proxy = 0;
    if (previous) ID3DDeviceContextState_GetPrivateData( previous, &guid, &size, &p->previous_proxy );
    p->previous = igx_slot_own( previous, IGX_SLOT_OBJECT, NULL );
}

void igx_fe11_op_context_clear_view_rects( struct fe11_clear_view_rects_params *p )
{
    ID3D11DeviceContext1_ClearView( (ID3D11DeviceContext1 *)fe11_ctx(p->context), (ID3D11View *)(uintptr_t)p->view,
            p->color, (const D3D11_RECT *)(uintptr_t)p->rects_ptr, p->num_rects );
}

void igx_fe11_op_device_create_fence( struct fe11_create_fence_params *p )
{
    ID3D11Fence *fence = NULL;

    p->hr = (uint32_t)ID3D11Device5_CreateFence( (ID3D11Device5 *)fe11_dev(p->device), p->initial_value,
            (D3D11_FENCE_FLAG)p->flags, &IID_ID3D11Fence, (void **)&fence );
    p->fence = igx_slot_own( fence, IGX_SLOT_OBJECT, NULL );
}

void igx_fe11_op_fence_get_completed( struct fe11_fence_get_completed_params *p )
{
    p->value = ID3D11Fence_GetCompletedValue( (ID3D11Fence *)(uintptr_t)p->fence );
}

void igx_fe11_op_context_fence( struct fe11_context_fence_params *p )
{
    ID3D11DeviceContext4 *ctx = (ID3D11DeviceContext4 *)fe11_ctx(p->context);
    ID3D11Fence *fence = (ID3D11Fence *)(uintptr_t)p->fence;

    p->hr = (uint32_t)(p->wait ? ID3D11DeviceContext4_Wait( ctx, fence, p->value )
                               : ID3D11DeviceContext4_Signal( ctx, fence, p->value ));
}

void igx_fe11_op_shared_fence( struct fe11_shared_fence_params *p )
{
    if (p->device)
    {
        ID3D11Fence *fence = NULL;
        p->hr = (uint32_t)ID3D11Device5_OpenSharedFence( (ID3D11Device5 *)fe11_dev(p->device), (HANDLE)(uintptr_t)p->backend,
                &IID_ID3D11Fence, (void **)&fence );
        p->fence = igx_slot_own( fence, IGX_SLOT_OBJECT, NULL );
    }
    else
    {
        ID3D12Fence *fence = NULL;
        p->hr = (uint32_t)ID3D11Fence_QueryInterface( (ID3D11Fence *)(uintptr_t)p->fence, &IID_ID3D12Fence, (void **)&fence );
        p->backend = igx_slot_own( fence, IGX_SLOT_FENCE, NULL );
    }
}

__attribute__((visibility("default"))) int igx_slot_image_release( void )
{
    static const D3D11_QUERY_DESC desc = { D3D11_QUERY_EVENT, 0 };
    void *contexts[64];
    unsigned int i, wait, busy = 0, n = igx_slot_owned( IGX_SLOT_CONTEXT, contexts, 64 );

    for (i = 0; i < n; i++)
    {
        ID3D11DeviceContext *context = contexts[i];
        ID3D11Device *device = NULL;
        ID3D11Query *query = NULL;
        HRESULT hr;
        if (ID3D11DeviceContext_GetType( context ) != D3D11_DEVICE_CONTEXT_IMMEDIATE) continue;
        ID3D11DeviceContext_ClearState( context );
        ID3D11DeviceContext_GetDevice( context, &device );
        hr = device ? ID3D11Device_CreateQuery( device, &desc, &query ) : E_FAIL;
        if (SUCCEEDED(hr))
        {
            ID3D11DeviceContext_End( context, (ID3D11Asynchronous *)query );
            ID3D11DeviceContext_Flush( context );
            for (wait = 0; wait < 1000; wait++)
            {
                BOOL done = FALSE;
                hr = ID3D11DeviceContext_GetData( context, (ID3D11Asynchronous *)query, &done, sizeof(done), 0 );
                if (hr != S_FALSE) break;
                usleep( 1000 );
            }
            if (wait == 1000) busy = 1;
            ID3D11Query_Release( query );
        }
        if (device) ID3D11Device_Release( device );
    }
    return busy;
}
