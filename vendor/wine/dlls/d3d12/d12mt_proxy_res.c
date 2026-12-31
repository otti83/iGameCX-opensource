#define COBJMACROS

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "d12mt_proxy_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d12);

#define DEFINE_D12MT_PROXY( name, itype )                                        \
struct name                                                                      \
{                                                                                \
    itype itype##_iface;                                                         \
    LONG refcount;                                                               \
    UINT64 handle;                                                               \
    ID3D12Device *device;                                                        \
    UINT sparse_kind;                                                           \
    struct d12mt_private_store private_store;                                    \
};                                                                               \
static inline struct name *name##_from_iface( itype *iface )                     \
{                                                                                \
    return CONTAINING_RECORD( iface, struct name, itype##_iface );               \
}                                                                                \
static ULONG STDMETHODCALLTYPE name##_AddRef( itype *iface )                     \
{                                                                                \
    struct name *object = name##_from_iface( iface );                            \
    ULONG refcount = InterlockedIncrement( &object->refcount );                  \
    TRACE( #name " %p increasing refcount to %lu.\n", object, (unsigned long)refcount ); \
    return refcount;                                                             \
}                                                                                \
static ULONG STDMETHODCALLTYPE name##_Release( itype *iface )                    \
{                                                                                \
    struct name *object = name##_from_iface( iface );                            \
    ULONG refcount = InterlockedDecrement( &object->refcount );                  \
    TRACE( #name " %p decreasing refcount to %lu.\n", object, (unsigned long)refcount ); \
    if (!refcount)                                                               \
    {                                                                            \
        d12mt_release_handle( object->handle );                                  \
        d12mt_private_store_cleanup( &object->private_store );                   \
        if (object->device) ID3D12Device_Release( object->device );              \
        free( object );                                                          \
    }                                                                            \
    return refcount;                                                             \
}                                                                                \
static HRESULT STDMETHODCALLTYPE name##_GetPrivateData( itype *iface,            \
        REFGUID guid, UINT *data_size, void *data )                              \
{                                                                                \
    return d12mt_private_store_get( &name##_from_iface( iface )->private_store, guid, data_size, data );\
}                                                                                \
static HRESULT STDMETHODCALLTYPE name##_SetPrivateData( itype *iface,            \
        REFGUID guid, UINT data_size, const void *data )                         \
{                                                                                \
    return d12mt_private_store_set( &name##_from_iface( iface )->private_store, guid, data_size, data, FALSE );\
}                                                                                \
static HRESULT STDMETHODCALLTYPE name##_SetPrivateDataInterface( itype *iface,   \
        REFGUID guid, const IUnknown *data )                                     \
{                                                                                \
    return d12mt_private_store_set( &name##_from_iface( iface )->private_store, guid, 0, data, TRUE );\
}                                                                                \
static HRESULT STDMETHODCALLTYPE name##_SetName( itype *iface, const WCHAR *n )  \
{                                                                                \
    TRACE( #name " %p, name %s (accepted, not forwarded).\n", iface, debugstr_w(n) ); \
    return S_OK;                                                                 \
}                                                                                \
static HRESULT STDMETHODCALLTYPE name##_GetDevice( itype *iface,                 \
        REFIID riid, void **device )                                             \
{                                                                                \
    struct name *object = name##_from_iface( iface );                            \
    if (!device) return E_POINTER;                                               \
    *device = NULL;                                                              \
    if (object->device)                                                          \
        return ID3D12Device_QueryInterface( object->device, riid, device );      \
    FIXME( #name " %p stub (d12mt M1).\n", iface );                              \
    return E_NOTIMPL;                                                            \
}

static HRESULT d12mt_qi( void *iface, REFIID riid, void **object, const IID *primary,
                         BOOL pageable, ULONG (STDMETHODCALLTYPE *addref)(void *) )
{
    if (!object) return E_POINTER;
    if (IsEqualGUID( riid, primary )
            || (pageable && IsEqualGUID( riid, &IID_ID3D12Pageable ))
            || IsEqualGUID( riid, &IID_ID3D12DeviceChild )
            || IsEqualGUID( riid, &IID_ID3D12Object )
            || IsEqualGUID( riid, &IID_IUnknown ))
    {
        addref( iface );
        *object = iface;
        return S_OK;
    }
    FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
    *object = NULL;
    return E_NOINTERFACE;
}

DEFINE_D12MT_PROXY( d12mt_allocator, ID3D12CommandAllocator )

static HRESULT STDMETHODCALLTYPE d12mt_allocator_QueryInterface( ID3D12CommandAllocator *iface,
        REFIID riid, void **object )
{
    return d12mt_qi( iface, riid, object, &IID_ID3D12CommandAllocator, TRUE,
                     (ULONG (STDMETHODCALLTYPE *)(void *))d12mt_allocator_AddRef );
}

static HRESULT STDMETHODCALLTYPE d12mt_allocator_Reset_impl( ID3D12CommandAllocator *iface )
{
    struct d12mt_allocator *allocator = d12mt_allocator_from_iface( iface );
    struct d12mt_allocator_reset_params params;
    NTSTATUS status;

    TRACE( "iface %p.\n", iface );
    memset( &params, 0, sizeof(params) );
    params.allocator = allocator->handle;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( allocator_reset, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params.hr;
}

static const ID3D12CommandAllocatorVtbl d12mt_allocator_vtbl =
{
    d12mt_allocator_QueryInterface,
    d12mt_allocator_AddRef,
    d12mt_allocator_Release,
    d12mt_allocator_GetPrivateData,
    d12mt_allocator_SetPrivateData,
    d12mt_allocator_SetPrivateDataInterface,
    d12mt_allocator_SetName,
    d12mt_allocator_GetDevice,
    d12mt_allocator_Reset_impl,
};

ID3D12CommandAllocator *d12mt_allocator_create( UINT64 handle )
{
    struct d12mt_allocator *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12CommandAllocator_iface.lpVtbl = &d12mt_allocator_vtbl;
    object->refcount = 1;
    object->handle = handle;
    return &object->ID3D12CommandAllocator_iface;
}

UINT64 d12mt_handle_from_allocator( ID3D12CommandAllocator *iface )
{
    return iface ? d12mt_allocator_from_iface( iface )->handle : 0;
}

DEFINE_D12MT_PROXY( d12mt_fence, ID3D12Fence )

static HRESULT STDMETHODCALLTYPE d12mt_fence_QueryInterface( ID3D12Fence *iface,
        REFIID riid, void **object )
{
    return d12mt_qi( iface, riid, object, &IID_ID3D12Fence, TRUE,
                     (ULONG (STDMETHODCALLTYPE *)(void *))d12mt_fence_AddRef );
}

static UINT64 STDMETHODCALLTYPE d12mt_fence_GetCompletedValue( ID3D12Fence *iface )
{
    struct d12mt_fence *fence = d12mt_fence_from_iface( iface );
    struct d12mt_fence_get_completed_value_params params;
    NTSTATUS status;

    memset( &params, 0, sizeof(params) );
    params.fence = fence->handle;
    if ((status = D12MT_CALL( fence_get_completed_value, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return 0;
    }
    TRACE( "iface %p -> %I64u.\n", iface, params.value );
    return params.value;
}

struct d12mt_fence_wait_ctx
{
    ID3D12Fence *fence;
    UINT64 value;
    HANDLE event;
};

struct d12mt_fence_pending
{
    struct d12mt_fence_pending *next;
    UINT64 value;
    HANDLE event;
};

struct d12mt_fence_broker
{
    struct d12mt_fence_broker *next;
    ID3D12Fence *fence;
    struct d12mt_fence_pending *head;
    UINT64 target;
    BOOL   blocked;
    BOOL   starting;
    BOOL   parked;
    HANDLE wake;
};

#define D12MT_FENCE_BROKER_IDLE_MS 5000

static struct d12mt_fence_broker *d12mt_fence_brokers;
static CRITICAL_SECTION d12mt_fence_broker_cs;
static CRITICAL_SECTION_DEBUG d12mt_fence_broker_cs_debug =
{
    0, 0, &d12mt_fence_broker_cs,
    { &d12mt_fence_broker_cs_debug.ProcessLocksList, &d12mt_fence_broker_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": d12mt fence broker") }
};
static CRITICAL_SECTION d12mt_fence_broker_cs = { &d12mt_fence_broker_cs_debug, -1, 0, 0, 0, 0 };

static LONG d12mt_fence_broker_threads;
static LONG d12mt_fence_broker_peak;
static LONG d12mt_fence_pending_live;
static LONG d12mt_fence_pending_peak;
static LONG d12mt_fence_fallback_regs;
static LONG d12mt_fence_registrations;
static LONG d12mt_fence_census_printed;

static void d12mt_fence_broker_census( const char *why )
{
    if (InterlockedIncrement( &d12mt_fence_census_printed ) > 128) return;
    ERR( "[P6-200 fence] %s: registrations=%ld pending_live=%ld pending_peak=%ld "
         "broker_threads=%ld broker_peak=%ld fallback_regs=%ld\n",
         why, (long)d12mt_fence_registrations,
         (long)d12mt_fence_pending_live, (long)d12mt_fence_pending_peak,
         (long)d12mt_fence_broker_threads, (long)d12mt_fence_broker_peak,
         (long)d12mt_fence_fallback_regs );
}

static BOOL d12mt_fence_note_peak( LONG *peak, LONG now )
{
    LONG seen = *peak;
    while (now > seen)
    {
        LONG prev = InterlockedCompareExchange( peak, now, seen );
        if (prev == seen) return TRUE;
        seen = prev;
    }
    return FALSE;
}

static DWORD WINAPI d12mt_fence_wait_thread( void *arg )
{
    struct d12mt_fence_wait_ctx *ctx = arg;
    struct d12mt_fence *fence = d12mt_fence_from_iface( ctx->fence );
    struct d12mt_fence_wait_params params;
    NTSTATUS status;

    memset( &params, 0, sizeof(params) );
    params.fence = fence->handle;
    params.value = ctx->value;
    params.timeout_ms = 0xFFFFFFFF;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( fence_wait, &params )))
        ERR( "async fence wait dispatch failed, status %#lx.\n", (long)status );
    else if (FAILED( (HRESULT)params.hr ))
        ERR( "async fence wait hr %#x.\n", params.hr );
    else if (params.timed_out)
        ERR( "async fence wait timed out unexpectedly (indefinite).\n" );
    else if (!SetEvent( ctx->event ))
        ERR( "async SetEvent(%p) failed, GLE %lu.\n", ctx->event, (unsigned long)GetLastError() );

    d12mt_fence_Release( ctx->fence );
    free( ctx );
    return 0;
}

static DWORD WINAPI d12mt_fence_broker_thread( void *arg )
{
    struct d12mt_fence_broker *b = arg;
    struct d12mt_fence *fence = d12mt_fence_from_iface( b->fence );
    unsigned query_failures = 0;

    for (;;)
    {
        struct d12mt_fence_wait_params params;
        struct d12mt_fence_get_completed_value_params gv;
        struct d12mt_fence_pending *done = NULL, *p;
        UINT64 target;

        EnterCriticalSection( &d12mt_fence_broker_cs );
        if (!b->head)
        {
            b->parked = TRUE;
            LeaveCriticalSection( &d12mt_fence_broker_cs );
            WaitForSingleObject( b->wake, D12MT_FENCE_BROKER_IDLE_MS );
            EnterCriticalSection( &d12mt_fence_broker_cs );
            b->parked = FALSE;
            if (!b->head)
            {
                struct d12mt_fence_broker **it = &d12mt_fence_brokers;
                while (*it && *it != b) it = &(*it)->next;
                if (*it) *it = b->next;
                LeaveCriticalSection( &d12mt_fence_broker_cs );
                InterlockedDecrement( &d12mt_fence_broker_threads );
                CloseHandle( b->wake );
                d12mt_fence_Release( b->fence );
                free( b );
                return 0;
            }
        }
        target = b->head->value;
        b->target = target;
        b->blocked = TRUE;
        LeaveCriticalSection( &d12mt_fence_broker_cs );

        memset( &params, 0, sizeof(params) );
        params.fence = fence->handle;
        params.value = target;
        params.timeout_ms = 0xFFFFFFFF;
        params.hr = (UINT32)E_FAIL;
        if (D12MT_CALL( fence_wait, &params ) || FAILED( (HRESULT)params.hr ))
            ERR( "broker fence wait failed for value %I64u.\n", target );

        memset( &gv, 0, sizeof(gv) );
        gv.fence = fence->handle;
        if (D12MT_CALL( fence_get_completed_value, &gv ))
        {
            if (++query_failures <= 8)
                ERR( "broker: fence_get_completed_value dispatch failed at %I64u; "
                     "signalling nothing and re-waiting (#%u).\n", target, query_failures );
            EnterCriticalSection( &d12mt_fence_broker_cs );
            b->blocked = FALSE;
            LeaveCriticalSection( &d12mt_fence_broker_cs );
            if (query_failures > 8) Sleep( 10 );
            continue;
        }
        query_failures = 0;

        EnterCriticalSection( &d12mt_fence_broker_cs );
        b->blocked = FALSE;
        while (b->head && b->head->value <= gv.value)
        {
            p = b->head; b->head = p->next; p->next = done; done = p;
        }
        LeaveCriticalSection( &d12mt_fence_broker_cs );

        while (done)
        {
            p = done; done = p->next;
            InterlockedDecrement( &d12mt_fence_pending_live );
            if (!SetEvent( p->event ))
                ERR( "broker SetEvent(%p) failed, GLE %lu.\n", p->event,
                     (unsigned long)GetLastError() );
            free( p );
        }
    }
}

static BOOL d12mt_fence_broker_register( ID3D12Fence *iface, UINT64 value, HANDLE event )
{
    struct d12mt_fence_broker *b;
    struct d12mt_fence_pending *node, **it;
    HANDLE thread;
    BOOL start = FALSE;

    if (!(node = calloc( 1, sizeof(*node) ))) return FALSE;
    node->value = value;
    node->event = event;

    EnterCriticalSection( &d12mt_fence_broker_cs );
    for (b = d12mt_fence_brokers; b; b = b->next) if (b->fence == iface) break;
    if (b && b->starting)
    {
        LeaveCriticalSection( &d12mt_fence_broker_cs );
        free( node );
        return FALSE;
    }
    if (b && b->blocked && value < b->target)
    {
        LeaveCriticalSection( &d12mt_fence_broker_cs );
        free( node );
        return FALSE;
    }
    if (!b)
    {
        if (!(b = calloc( 1, sizeof(*b) )))
        {
            LeaveCriticalSection( &d12mt_fence_broker_cs );
            free( node );
            return FALSE;
        }
        if (!(b->wake = CreateEventW( NULL, FALSE, FALSE, NULL )))
        {
            LeaveCriticalSection( &d12mt_fence_broker_cs );
            free( b );
            free( node );
            return FALSE;
        }
        b->fence = iface;
        b->starting = TRUE;
        b->next = d12mt_fence_brokers;
        d12mt_fence_brokers = b;
        start = TRUE;
    }
    for (it = &b->head; *it && (*it)->value <= value; it = &(*it)->next) {}
    node->next = *it;
    *it = node;
    {
        LONG live = InterlockedIncrement( &d12mt_fence_pending_live );
        if (d12mt_fence_note_peak( &d12mt_fence_pending_peak, live ))
            d12mt_fence_broker_census( "pending peak" );
    }
    if (!start)
    {
        if (b->parked) SetEvent( b->wake );
        LeaveCriticalSection( &d12mt_fence_broker_cs );
        return TRUE;
    }
    LeaveCriticalSection( &d12mt_fence_broker_cs );

    d12mt_fence_AddRef( iface );
    InterlockedIncrement( &d12mt_fence_broker_threads );
    d12mt_pin_module();
    if (!(thread = CreateThread( NULL, 0, d12mt_fence_broker_thread, b, 0, NULL )))
    {
        struct d12mt_fence_broker **bit;
        ERR( "broker CreateThread failed (GLE %lu) — falling back.\n",
             (unsigned long)GetLastError() );
        InterlockedDecrement( &d12mt_fence_broker_threads );
        EnterCriticalSection( &d12mt_fence_broker_cs );
        bit = &d12mt_fence_brokers;
        while (*bit && *bit != b) bit = &(*bit)->next;
        if (*bit) *bit = b->next;
        node = b->head;
        b->head = NULL;
        LeaveCriticalSection( &d12mt_fence_broker_cs );
        d12mt_fence_Release( iface );
        CloseHandle( b->wake );
        free( b );
        if (node && node->next)
            ERR( "broker rollback found more than one pending node — the starting "
                 "gate did not hold.\n" );
        while (node)
        {
            struct d12mt_fence_pending *n = node->next;
            InterlockedDecrement( &d12mt_fence_pending_live );
            free( node );
            node = n;
        }
        return FALSE;
    }
    CloseHandle( thread );
    EnterCriticalSection( &d12mt_fence_broker_cs );
    b->starting = FALSE;
    LeaveCriticalSection( &d12mt_fence_broker_cs );
    if (d12mt_fence_note_peak( &d12mt_fence_broker_peak, d12mt_fence_broker_threads ))
        d12mt_fence_broker_census( "broker peak" );
    return TRUE;
}

static HRESULT STDMETHODCALLTYPE d12mt_fence_SetEventOnCompletion( ID3D12Fence *iface,
        UINT64 value, HANDLE event )
{
    struct d12mt_fence *fence = d12mt_fence_from_iface( iface );
    struct d12mt_fence_get_completed_value_params gv;
    struct d12mt_fence_wait_ctx *ctx;
    struct d12mt_fence_wait_params params;
    NTSTATUS status;
    HANDLE thread;

    TRACE( "iface %p, value %I64u, event %p.\n", iface, value, event );

    if (!event)
    {
        memset( &params, 0, sizeof(params) );
        params.fence = fence->handle;
        params.value = value;
        params.timeout_ms = 0xFFFFFFFF;
        params.hr = (UINT32)E_FAIL;
        if ((status = D12MT_CALL( fence_wait, &params )))
        {
            ERR( "dispatch failed, status %#lx.\n", (long)status );
            return E_FAIL;
        }
        return (HRESULT)params.hr;
    }

    memset( &gv, 0, sizeof(gv) );
    gv.fence = fence->handle;
    if (!D12MT_CALL( fence_get_completed_value, &gv ) && gv.value >= value)
    {
        if (!SetEvent( event ))
        {
            ERR( "SetEvent(%p) failed, GLE %lu.\n", event, (unsigned long)GetLastError() );
            return E_FAIL;
        }
        return S_OK;
    }

    InterlockedIncrement( &d12mt_fence_registrations );
    if (d12mt_fence_broker_register( iface, value, event )) return S_OK;
    InterlockedIncrement( &d12mt_fence_fallback_regs );

    if (!(ctx = calloc( 1, sizeof(*ctx) ))) return E_OUTOFMEMORY;
    d12mt_fence_AddRef( iface );
    ctx->fence = iface;
    ctx->value = value;
    ctx->event = event;
    d12mt_pin_module();
    if (!(thread = CreateThread( NULL, 0, d12mt_fence_wait_thread, ctx, 0, NULL )))
    {
        ERR( "CreateThread failed (GLE %lu) — falling back to synchronous wait.\n",
             (unsigned long)GetLastError() );
        d12mt_fence_Release( iface );
        free( ctx );
        memset( &params, 0, sizeof(params) );
        params.fence = fence->handle;
        params.value = value;
        params.timeout_ms = 0xFFFFFFFF;
        params.hr = (UINT32)E_FAIL;
        if (D12MT_CALL( fence_wait, &params ) || FAILED( (HRESULT)params.hr )) return E_FAIL;
        if (!SetEvent( event )) return E_FAIL;
        return S_OK;
    }
    CloseHandle( thread );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_fence_Signal( ID3D12Fence *iface, UINT64 value )
{
    struct d12mt_fence_signal_params params;
    memset( &params, 0, sizeof(params) );
    params.fence = d12mt_fence_from_iface( iface )->handle;
    params.value = value;
    params.hr = (UINT32)E_FAIL;
    if (D12MT_CALL( fence_signal, &params )) return E_FAIL;
    return (HRESULT)params.hr;
}

static const ID3D12FenceVtbl d12mt_fence_vtbl =
{
    d12mt_fence_QueryInterface,
    d12mt_fence_AddRef,
    d12mt_fence_Release,
    d12mt_fence_GetPrivateData,
    d12mt_fence_SetPrivateData,
    d12mt_fence_SetPrivateDataInterface,
    d12mt_fence_SetName,
    d12mt_fence_GetDevice,
    d12mt_fence_GetCompletedValue,
    d12mt_fence_SetEventOnCompletion,
    d12mt_fence_Signal,
};

ID3D12Fence *d12mt_fence_create( UINT64 handle )
{
    struct d12mt_fence *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12Fence_iface.lpVtbl = &d12mt_fence_vtbl;
    object->refcount = 1;
    object->handle = handle;
    return &object->ID3D12Fence_iface;
}

UINT64 d12mt_handle_from_fence( ID3D12Fence *iface )
{
    return iface ? d12mt_fence_from_iface( iface )->handle : 0;
}

UINT64 d12mt_handle_from_fence_checked( ID3D12Fence *iface )
{
    return iface && iface->lpVtbl == &d12mt_fence_vtbl
            ? d12mt_fence_from_iface( iface )->handle : 0;
}

DEFINE_D12MT_PROXY( d12mt_resource, ID3D12Resource )

static HRESULT STDMETHODCALLTYPE d12mt_resource_QueryInterface( ID3D12Resource *iface,
        REFIID riid, void **object )
{
    return d12mt_qi( iface, riid, object, &IID_ID3D12Resource, TRUE,
                     (ULONG (STDMETHODCALLTYPE *)(void *))d12mt_resource_AddRef );
}

static HRESULT STDMETHODCALLTYPE d12mt_resource_Map( ID3D12Resource *iface,
        UINT sub_resource, const D3D12_RANGE *read_range, void **data )
{
    struct d12mt_resource *resource = d12mt_resource_from_iface( iface );
    struct d12mt_resource_map_params params;
    NTSTATUS status;

    TRACE( "iface %p, sub_resource %u, read_range %p, data %p.\n",
           iface, sub_resource, read_range, data );

    memset( &params, 0, sizeof(params) );
    params.resource = resource->handle;
    params.subresource = sub_resource;
    params.range_ptr = (UINT64)(UINT_PTR)read_range;
    params.hr = (UINT32)E_FAIL;
    params.data = !data;
    if ((status = D12MT_CALL( resource_map, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (data) *data = (void *)(UINT_PTR)params.data;
    TRACE( "mapped -> %p, hr %#x.\n", (void *)(UINT_PTR)params.data, params.hr );
    return (HRESULT)params.hr;
}

static void STDMETHODCALLTYPE d12mt_resource_Unmap( ID3D12Resource *iface,
        UINT sub_resource, const D3D12_RANGE *written_range )
{
    struct d12mt_resource *resource = d12mt_resource_from_iface( iface );
    struct d12mt_resource_unmap_params params;
    NTSTATUS status;

    TRACE( "iface %p, sub_resource %u, written_range %p.\n", iface, sub_resource, written_range );

    memset( &params, 0, sizeof(params) );
    params.resource = resource->handle;
    params.subresource = sub_resource;
    params.range_ptr = (UINT64)(UINT_PTR)written_range;
    if ((status = D12MT_CALL( resource_unmap, &params )))
        ERR( "dispatch failed, status %#lx.\n", (long)status );
}

C_ASSERT( sizeof(D3D12_RESOURCE_DESC) == D12MT_RESOURCE_DESC_SIZE );

static D3D12_RESOURCE_DESC * STDMETHODCALLTYPE d12mt_resource_GetDesc( ID3D12Resource *iface,
        D3D12_RESOURCE_DESC *__ret )
{
    struct d12mt_resource *resource = d12mt_resource_from_iface( iface );
    struct d12mt_resource_get_desc_params params;
    NTSTATUS status;

    TRACE( "iface %p.\n", iface );

    memset( __ret, 0, sizeof(*__ret) );
    memset( &params, 0, sizeof(params) );
    params.resource = resource->handle;
    if ((status = D12MT_CALL( resource_get_desc, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return __ret;
    }
    memcpy( __ret, params.desc, sizeof(*__ret) );
    return __ret;
}

static D3D12_GPU_VIRTUAL_ADDRESS STDMETHODCALLTYPE d12mt_resource_GetGPUVirtualAddress(
        ID3D12Resource *iface )
{
    struct d12mt_resource *resource = d12mt_resource_from_iface( iface );
    struct d12mt_resource_get_gpu_va_params params;
    NTSTATUS status;

    memset( &params, 0, sizeof(params) );
    params.resource = resource->handle;
    if ((status = D12MT_CALL( resource_get_gpu_va, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return 0;
    }
    TRACE( "iface %p -> %#I64x.\n", iface, params.va );
    return params.va;
}

static HRESULT d12mt_resource_subresource( struct d12mt_resource *resource, enum d12mt_funcs func, UINT sub_resource,
        const D3D12_BOX *box, const void *data, UINT row_pitch, UINT slice_pitch )
{
    struct d12mt_resource_subresource_params params;
    NTSTATUS status;

    memset( &params, 0, sizeof(params) );
    params.resource = resource->handle;
    params.data = (UINT64)(UINT_PTR)data;
    params.box_ptr = (UINT64)(UINT_PTR)box;
    params.subresource = sub_resource;
    params.row_pitch = row_pitch;
    params.slice_pitch = slice_pitch;
    params.hr = (UINT32)E_FAIL;
    status = func == unix_d12mt_resource_write_subresource ? D12MT_CALL( resource_write_subresource, &params )
                                                           : D12MT_CALL( resource_read_subresource, &params );
    if (status)
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d12mt_resource_WriteToSubresource( ID3D12Resource *iface,
        UINT dst_sub_resource, const D3D12_BOX *dst_box, const void *src_data,
        UINT src_row_pitch, UINT src_slice_pitch )
{
    TRACE( "iface %p, sub_resource %u, box %p, data %p.\n", iface, dst_sub_resource, dst_box, src_data );
    return d12mt_resource_subresource( d12mt_resource_from_iface( iface ), unix_d12mt_resource_write_subresource,
            dst_sub_resource, dst_box, src_data, src_row_pitch, src_slice_pitch );
}

static HRESULT STDMETHODCALLTYPE d12mt_resource_ReadFromSubresource( ID3D12Resource *iface,
        void *dst_data, UINT dst_row_pitch, UINT dst_slice_pitch, UINT src_sub_resource,
        const D3D12_BOX *src_box )
{
    TRACE( "iface %p, sub_resource %u, box %p, data %p.\n", iface, src_sub_resource, src_box, dst_data );
    return d12mt_resource_subresource( d12mt_resource_from_iface( iface ), unix_d12mt_resource_read_subresource,
            src_sub_resource, src_box, dst_data, dst_row_pitch, dst_slice_pitch );
}

static HRESULT STDMETHODCALLTYPE d12mt_resource_GetHeapProperties( ID3D12Resource *iface,
        D3D12_HEAP_PROPERTIES *heap_properties, D3D12_HEAP_FLAGS *flags )
{
    struct d12mt_resource *resource = d12mt_resource_from_iface( iface );
    struct d12mt_resource_get_heap_properties_params params;
    C_ASSERT( sizeof(*heap_properties) == sizeof(params.heap_properties) );
    memset( &params, 0, sizeof(params) );
    params.resource = resource->handle;
    params.output_mask = (heap_properties ? 1u : 0u) | (flags ? 2u : 0u);
    params.hr = E_FAIL;
    if (D12MT_CALL( resource_get_heap_properties, &params )) return E_FAIL;
    if (SUCCEEDED((HRESULT)params.hr))
    {
        if (heap_properties) memcpy( heap_properties, params.heap_properties, sizeof(*heap_properties) );
        if (flags) *flags = params.heap_flags;
    }
    return (HRESULT)params.hr;
}

static const ID3D12ResourceVtbl d12mt_resource_vtbl =
{
    d12mt_resource_QueryInterface,
    d12mt_resource_AddRef,
    d12mt_resource_Release,
    d12mt_resource_GetPrivateData,
    d12mt_resource_SetPrivateData,
    d12mt_resource_SetPrivateDataInterface,
    d12mt_resource_SetName,
    d12mt_resource_GetDevice,
    d12mt_resource_Map,
    d12mt_resource_Unmap,
    d12mt_resource_GetDesc,
    d12mt_resource_GetGPUVirtualAddress,
    d12mt_resource_WriteToSubresource,
    d12mt_resource_ReadFromSubresource,
    d12mt_resource_GetHeapProperties,
};

ID3D12Resource *d12mt_resource_create( UINT64 handle, ID3D12Device *device )
{
    struct d12mt_resource *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12Resource_iface.lpVtbl = &d12mt_resource_vtbl;
    object->refcount = 1;
    object->handle = handle;
    object->device = device;
    if (device) ID3D12Device_AddRef( device );
    return &object->ID3D12Resource_iface;
}

UINT64 d12mt_handle_from_resource( ID3D12Resource *iface )
{
    return iface ? d12mt_resource_from_iface( iface )->handle : 0;
}

UINT64 d12mt_resource_unbox_tagged( ID3D12Resource *iface )
{
    if (!iface) return 0;
    if (iface->lpVtbl != &d12mt_resource_vtbl) return 0;
    return d12mt_resource_from_iface( iface )->handle;
}

ID3D12Resource *d12mt_sparse_resource_create(UINT64 handle, ID3D12Device *device, UINT kind)
{
    ID3D12Resource *resource = d12mt_resource_create(handle, device);
    if (resource) d12mt_resource_from_iface(resource)->sparse_kind = kind;
    return resource;
}

UINT64 d12mt_sparse_resource_handle(ID3D12Resource *iface, ID3D12Device *device, UINT *kind)
{
    struct d12mt_resource *object;
    *kind = 0;
    if (!d12mt_resource_unbox_tagged(iface)) return 0;
    object = d12mt_resource_from_iface(iface);
    if (object->device != device || !object->sparse_kind) return 0;
    *kind = object->sparse_kind;
    return object->handle;
}

struct d12mt_descriptor_heap
{
    ID3D12DescriptorHeap ID3D12DescriptorHeap_iface;
    LONG refcount;
    UINT64 handle;
    UINT64 cpu_handle_start;
    UINT64 gpu_handle_start;
    LONG   gpu_cached;
    D3D12_DESCRIPTOR_HEAP_DESC desc;
    struct d12mt_private_store private_store;
};

static inline struct d12mt_descriptor_heap *d12mt_descriptor_heap_from_iface( ID3D12DescriptorHeap *iface )
{
    return CONTAINING_RECORD( iface, struct d12mt_descriptor_heap, ID3D12DescriptorHeap_iface );
}

static ULONG STDMETHODCALLTYPE d12mt_descriptor_heap_AddRef( ID3D12DescriptorHeap *iface )
{
    struct d12mt_descriptor_heap *heap = d12mt_descriptor_heap_from_iface( iface );
    return InterlockedIncrement( &heap->refcount );
}

static ULONG STDMETHODCALLTYPE d12mt_descriptor_heap_Release( ID3D12DescriptorHeap *iface )
{
    struct d12mt_descriptor_heap *heap = d12mt_descriptor_heap_from_iface( iface );
    ULONG refcount = InterlockedDecrement( &heap->refcount );
    if (!refcount)
    {
        d12mt_release_handle( heap->handle );
        d12mt_private_store_cleanup( &heap->private_store );
        free( heap );
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE d12mt_descriptor_heap_QueryInterface( ID3D12DescriptorHeap *iface,
        REFIID riid, void **object )
{
    return d12mt_qi( iface, riid, object, &IID_ID3D12DescriptorHeap, TRUE,
                     (ULONG (STDMETHODCALLTYPE *)(void *))d12mt_descriptor_heap_AddRef );
}

static HRESULT STDMETHODCALLTYPE d12mt_descriptor_heap_GetPrivateData( ID3D12DescriptorHeap *iface,
        REFGUID guid, UINT *data_size, void *data )
{
    return d12mt_private_store_get( &d12mt_descriptor_heap_from_iface( iface )->private_store, guid, data_size, data );
}

static HRESULT STDMETHODCALLTYPE d12mt_descriptor_heap_SetPrivateData( ID3D12DescriptorHeap *iface,
        REFGUID guid, UINT data_size, const void *data )
{
    return d12mt_private_store_set( &d12mt_descriptor_heap_from_iface( iface )->private_store, guid, data_size, data, FALSE );
}

static HRESULT STDMETHODCALLTYPE d12mt_descriptor_heap_SetPrivateDataInterface( ID3D12DescriptorHeap *iface,
        REFGUID guid, const IUnknown *data )
{
    return d12mt_private_store_set( &d12mt_descriptor_heap_from_iface( iface )->private_store, guid, 0, data, TRUE );
}

static HRESULT STDMETHODCALLTYPE d12mt_descriptor_heap_SetName( ID3D12DescriptorHeap *iface,
        const WCHAR *name )
{
    TRACE( "iface %p, name %s (accepted, not forwarded).\n", iface, debugstr_w(name) );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_descriptor_heap_GetDevice( ID3D12DescriptorHeap *iface,
        REFIID riid, void **device )
{
    FIXME( "iface %p stub (d12mt M1).\n", iface );
    return E_NOTIMPL;
}

static D3D12_DESCRIPTOR_HEAP_DESC * STDMETHODCALLTYPE d12mt_descriptor_heap_GetDesc(
        ID3D12DescriptorHeap *iface, D3D12_DESCRIPTOR_HEAP_DESC *__ret )
{
    struct d12mt_descriptor_heap *heap = d12mt_descriptor_heap_from_iface( iface );
    TRACE( "iface %p (served from creation desc).\n", iface );
    *__ret = heap->desc;
    return __ret;
}

static D3D12_CPU_DESCRIPTOR_HANDLE * STDMETHODCALLTYPE d12mt_descriptor_heap_GetCPUDescriptorHandleForHeapStart(
        ID3D12DescriptorHeap *iface, D3D12_CPU_DESCRIPTOR_HANDLE *__ret )
{
    struct d12mt_descriptor_heap *heap = d12mt_descriptor_heap_from_iface( iface );
    TRACE( "iface %p -> %#I64x (cached at creation).\n", iface, heap->cpu_handle_start );
    __ret->ptr = (SIZE_T)heap->cpu_handle_start;
    return __ret;
}

static D3D12_GPU_DESCRIPTOR_HANDLE * STDMETHODCALLTYPE d12mt_descriptor_heap_GetGPUDescriptorHandleForHeapStart(
        ID3D12DescriptorHeap *iface, D3D12_GPU_DESCRIPTOR_HANDLE *__ret )
{
    struct d12mt_descriptor_heap *heap = d12mt_descriptor_heap_from_iface( iface );

    if (!InterlockedCompareExchange( &heap->gpu_cached, 0, 0 ))
    {
        struct d12mt_get_gpu_handle_params params;
        NTSTATUS status;
        memset( &params, 0, sizeof(params) );
        params.heap = heap->handle;
        if ((status = D12MT_CALL( descriptor_heap_get_gpu_handle, &params )))
            ERR( "dispatch failed, status %#lx.\n", (long)status );
        heap->gpu_handle_start = params.gpu_handle;
        InterlockedExchange( &heap->gpu_cached, 1 );
    }
    TRACE( "iface %p -> %#I64x (cached).\n", iface, heap->gpu_handle_start );
    __ret->ptr = heap->gpu_handle_start;
    return __ret;
}

static const ID3D12DescriptorHeapVtbl d12mt_descriptor_heap_vtbl =
{
    d12mt_descriptor_heap_QueryInterface,
    d12mt_descriptor_heap_AddRef,
    d12mt_descriptor_heap_Release,
    d12mt_descriptor_heap_GetPrivateData,
    d12mt_descriptor_heap_SetPrivateData,
    d12mt_descriptor_heap_SetPrivateDataInterface,
    d12mt_descriptor_heap_SetName,
    d12mt_descriptor_heap_GetDevice,
    d12mt_descriptor_heap_GetDesc,
    d12mt_descriptor_heap_GetCPUDescriptorHandleForHeapStart,
    d12mt_descriptor_heap_GetGPUDescriptorHandleForHeapStart,
};

ID3D12DescriptorHeap *d12mt_descriptor_heap_create( UINT64 handle, UINT64 cpu_handle_start,
                                                    const D3D12_DESCRIPTOR_HEAP_DESC *desc )
{
    struct d12mt_descriptor_heap *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12DescriptorHeap_iface.lpVtbl = &d12mt_descriptor_heap_vtbl;
    object->refcount = 1;
    object->handle = handle;
    object->cpu_handle_start = cpu_handle_start;
    object->desc = *desc;
    return &object->ID3D12DescriptorHeap_iface;
}

UINT64 d12mt_handle_from_descriptor_heap( ID3D12DescriptorHeap *iface )
{
    return iface ? d12mt_descriptor_heap_from_iface( iface )->handle : 0;
}

struct d12mt_heap
{
    ID3D12Heap ID3D12Heap_iface;
    LONG refcount;
    UINT64 handle;
    D3D12_HEAP_DESC desc;
    ID3D12Device *sparse_device;
    UINT sparse_kind;
    struct d12mt_private_store private_store;
};

static inline struct d12mt_heap *d12mt_heap_from_iface( ID3D12Heap *iface )
{
    return CONTAINING_RECORD( iface, struct d12mt_heap, ID3D12Heap_iface );
}

static ULONG STDMETHODCALLTYPE d12mt_heap_AddRef( ID3D12Heap *iface )
{
    struct d12mt_heap *heap = d12mt_heap_from_iface( iface );
    return InterlockedIncrement( &heap->refcount );
}

static ULONG STDMETHODCALLTYPE d12mt_heap_Release( ID3D12Heap *iface )
{
    struct d12mt_heap *heap = d12mt_heap_from_iface( iface );
    ULONG refcount = InterlockedDecrement( &heap->refcount );
    if (!refcount)
    {
        d12mt_release_handle( heap->handle );
        d12mt_private_store_cleanup( &heap->private_store );
        if (heap->sparse_device) ID3D12Device_Release(heap->sparse_device);
        free( heap );
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE d12mt_heap_QueryInterface( ID3D12Heap *iface,
        REFIID riid, void **object )
{
    return d12mt_qi( iface, riid, object, &IID_ID3D12Heap, TRUE,
                     (ULONG (STDMETHODCALLTYPE *)(void *))d12mt_heap_AddRef );
}

static HRESULT STDMETHODCALLTYPE d12mt_heap_GetPrivateData( ID3D12Heap *iface,
        REFGUID guid, UINT *data_size, void *data )
{
    return d12mt_private_store_get( &d12mt_heap_from_iface( iface )->private_store, guid, data_size, data );
}

static HRESULT STDMETHODCALLTYPE d12mt_heap_SetPrivateData( ID3D12Heap *iface,
        REFGUID guid, UINT data_size, const void *data )
{
    return d12mt_private_store_set( &d12mt_heap_from_iface( iface )->private_store, guid, data_size, data, FALSE );
}

static HRESULT STDMETHODCALLTYPE d12mt_heap_SetPrivateDataInterface( ID3D12Heap *iface,
        REFGUID guid, const IUnknown *data )
{
    return d12mt_private_store_set( &d12mt_heap_from_iface( iface )->private_store, guid, 0, data, TRUE );
}

static HRESULT STDMETHODCALLTYPE d12mt_heap_SetName( ID3D12Heap *iface, const WCHAR *name )
{
    TRACE( "iface %p, name %s (accepted, not forwarded).\n", iface, debugstr_w(name) );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_heap_GetDevice( ID3D12Heap *iface,
        REFIID riid, void **device )
{
    struct d12mt_heap *heap = d12mt_heap_from_iface(iface);
    if (!device) return E_POINTER;
    *device = NULL;
    if (heap->sparse_device) return ID3D12Device_QueryInterface(heap->sparse_device, riid, device);
    FIXME( "iface %p stub (d12mt M1).\n", iface );
    return E_NOTIMPL;
}

static D3D12_HEAP_DESC * STDMETHODCALLTYPE d12mt_heap_GetDesc( ID3D12Heap *iface,
        D3D12_HEAP_DESC *__ret )
{
    struct d12mt_heap *heap = d12mt_heap_from_iface( iface );
    TRACE( "iface %p (served from creation desc).\n", iface );
    *__ret = heap->desc;
    return __ret;
}

static const ID3D12HeapVtbl d12mt_heap_vtbl =
{
    d12mt_heap_QueryInterface,
    d12mt_heap_AddRef,
    d12mt_heap_Release,
    d12mt_heap_GetPrivateData,
    d12mt_heap_SetPrivateData,
    d12mt_heap_SetPrivateDataInterface,
    d12mt_heap_SetName,
    d12mt_heap_GetDevice,
    d12mt_heap_GetDesc,
};

ID3D12Heap *d12mt_heap_create( UINT64 handle, const D3D12_HEAP_DESC *desc )
{
    struct d12mt_heap *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12Heap_iface.lpVtbl = &d12mt_heap_vtbl;
    object->refcount = 1;
    object->handle = handle;
    object->desc = *desc;
    return &object->ID3D12Heap_iface;
}

UINT64 d12mt_handle_from_heap( ID3D12Heap *iface )
{
    return iface ? d12mt_heap_from_iface( iface )->handle : 0;
}

ID3D12Heap *d12mt_sparse_heap_create(UINT64 handle, const D3D12_HEAP_DESC *desc,
        ID3D12Device *device, UINT kind)
{
    ID3D12Heap *iface = d12mt_heap_create(handle, desc);
    if (iface) {
        struct d12mt_heap *heap = d12mt_heap_from_iface(iface);
        heap->sparse_kind = kind; heap->sparse_device = device;
        ID3D12Device_AddRef(device);
    }
    return iface;
}

UINT64 d12mt_sparse_heap_handle(ID3D12Heap *iface, ID3D12Device *device, UINT kind)
{
    struct d12mt_heap *heap;
    if (!iface || iface->lpVtbl != &d12mt_heap_vtbl) return 0;
    heap = d12mt_heap_from_iface(iface);
    return heap->sparse_device == device && heap->sparse_kind == kind ? heap->handle : 0;
}

DEFINE_D12MT_PROXY( d12mt_root_signature, ID3D12RootSignature )

static HRESULT STDMETHODCALLTYPE d12mt_root_signature_QueryInterface( ID3D12RootSignature *iface,
        REFIID riid, void **object )
{
    return d12mt_qi( iface, riid, object, &IID_ID3D12RootSignature, FALSE,
                     (ULONG (STDMETHODCALLTYPE *)(void *))d12mt_root_signature_AddRef );
}

static const ID3D12RootSignatureVtbl d12mt_root_signature_vtbl =
{
    d12mt_root_signature_QueryInterface,
    d12mt_root_signature_AddRef,
    d12mt_root_signature_Release,
    d12mt_root_signature_GetPrivateData,
    d12mt_root_signature_SetPrivateData,
    d12mt_root_signature_SetPrivateDataInterface,
    d12mt_root_signature_SetName,
    d12mt_root_signature_GetDevice,
};

ID3D12RootSignature *d12mt_root_signature_create( UINT64 handle )
{
    struct d12mt_root_signature *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12RootSignature_iface.lpVtbl = &d12mt_root_signature_vtbl;
    object->refcount = 1;
    object->handle = handle;
    return &object->ID3D12RootSignature_iface;
}

UINT64 d12mt_handle_from_root_signature( ID3D12RootSignature *iface )
{
    return iface ? d12mt_root_signature_from_iface( iface )->handle : 0;
}

DEFINE_D12MT_PROXY( d12mt_pipeline_state, ID3D12PipelineState )

static HRESULT STDMETHODCALLTYPE d12mt_pipeline_state_QueryInterface( ID3D12PipelineState *iface,
        REFIID riid, void **object )
{
    return d12mt_qi( iface, riid, object, &IID_ID3D12PipelineState, TRUE,
                     (ULONG (STDMETHODCALLTYPE *)(void *))d12mt_pipeline_state_AddRef );
}

static HRESULT STDMETHODCALLTYPE d12mt_pipeline_state_GetCachedBlob( ID3D12PipelineState *iface,
        ID3DBlob **blob )
{
    struct d12mt_pso_cached_blob_params params;
    NTSTATUS status;

    TRACE( "iface %p, blob %p.\n", iface, blob );

    if (!blob) return E_INVALIDARG;
    *blob = NULL;

    memset( &params, 0, sizeof(params) );
    params.pipeline_state = d12mt_pipeline_state_from_iface( iface )->handle;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( pipeline_state_get_cached_blob, &params )))
    {
        ERR( "cached-blob dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED((HRESULT)params.hr) || !params.blob)
    {
        WARN( "d12mt GetCachedBlob refused, hr %#x.\n", params.hr );
        return FAILED((HRESULT)params.hr) ? (HRESULT)params.hr : E_FAIL;
    }

    if (!(*blob = d12mt_blob_create( params.blob, (void *)(UINT_PTR)params.data,
                                     (SIZE_T)params.size )))
    {
        d12mt_release_handle( params.blob );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static const ID3D12PipelineStateVtbl d12mt_pipeline_state_vtbl =
{
    d12mt_pipeline_state_QueryInterface,
    d12mt_pipeline_state_AddRef,
    d12mt_pipeline_state_Release,
    d12mt_pipeline_state_GetPrivateData,
    d12mt_pipeline_state_SetPrivateData,
    d12mt_pipeline_state_SetPrivateDataInterface,
    d12mt_pipeline_state_SetName,
    d12mt_pipeline_state_GetDevice,
    d12mt_pipeline_state_GetCachedBlob,
};

ID3D12PipelineState *d12mt_pipeline_state_create( UINT64 handle )
{
    struct d12mt_pipeline_state *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12PipelineState_iface.lpVtbl = &d12mt_pipeline_state_vtbl;
    object->refcount = 1;
    object->handle = handle;
    return &object->ID3D12PipelineState_iface;
}

UINT64 d12mt_handle_from_pipeline_state( ID3D12PipelineState *iface )
{
    return iface ? d12mt_pipeline_state_from_iface( iface )->handle : 0;
}

DEFINE_D12MT_PROXY( d12mt_command_signature, ID3D12CommandSignature )

static HRESULT STDMETHODCALLTYPE d12mt_command_signature_QueryInterface( ID3D12CommandSignature *iface,
        REFIID riid, void **object )
{
    return d12mt_qi( iface, riid, object, &IID_ID3D12CommandSignature, TRUE,
                     (ULONG (STDMETHODCALLTYPE *)(void *))d12mt_command_signature_AddRef );
}

static const ID3D12CommandSignatureVtbl d12mt_command_signature_vtbl =
{
    d12mt_command_signature_QueryInterface,
    d12mt_command_signature_AddRef,
    d12mt_command_signature_Release,
    d12mt_command_signature_GetPrivateData,
    d12mt_command_signature_SetPrivateData,
    d12mt_command_signature_SetPrivateDataInterface,
    d12mt_command_signature_SetName,
    d12mt_command_signature_GetDevice,
};

ID3D12CommandSignature *d12mt_command_signature_create( UINT64 handle )
{
    struct d12mt_command_signature *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12CommandSignature_iface.lpVtbl = &d12mt_command_signature_vtbl;
    object->refcount = 1;
    object->handle = handle;
    return &object->ID3D12CommandSignature_iface;
}

UINT64 d12mt_handle_from_command_signature( ID3D12CommandSignature *iface )
{
    return iface ? d12mt_command_signature_from_iface( iface )->handle : 0;
}

DEFINE_D12MT_PROXY( d12mt_query_heap, ID3D12QueryHeap )

static HRESULT STDMETHODCALLTYPE d12mt_query_heap_QueryInterface( ID3D12QueryHeap *iface,
        REFIID riid, void **object )
{
    return d12mt_qi( iface, riid, object, &IID_ID3D12QueryHeap, TRUE,
                     (ULONG (STDMETHODCALLTYPE *)(void *))d12mt_query_heap_AddRef );
}

static const ID3D12QueryHeapVtbl d12mt_query_heap_vtbl =
{
    d12mt_query_heap_QueryInterface,
    d12mt_query_heap_AddRef,
    d12mt_query_heap_Release,
    d12mt_query_heap_GetPrivateData,
    d12mt_query_heap_SetPrivateData,
    d12mt_query_heap_SetPrivateDataInterface,
    d12mt_query_heap_SetName,
    d12mt_query_heap_GetDevice,
};

ID3D12QueryHeap *d12mt_query_heap_create( UINT64 handle )
{
    struct d12mt_query_heap *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12QueryHeap_iface.lpVtbl = &d12mt_query_heap_vtbl;
    object->refcount = 1;
    object->handle = handle;
    return &object->ID3D12QueryHeap_iface;
}

UINT64 d12mt_query_heap_unbox_tagged( ID3D12QueryHeap *iface )
{
    if (!iface || iface->lpVtbl != &d12mt_query_heap_vtbl) return 0;
    return d12mt_query_heap_from_iface( iface )->handle;
}

UINT64 d12mt_handle_from_query_heap( ID3D12QueryHeap *iface )
{
    return iface ? d12mt_query_heap_from_iface( iface )->handle : 0;
}

struct d12mt_blob
{
    ID3DBlob ID3DBlob_iface;
    LONG refcount;
    UINT64 native_blob;
    void *data;
    SIZE_T size;
};

static inline struct d12mt_blob *d12mt_blob_from_iface( ID3DBlob *iface )
{
    return CONTAINING_RECORD( iface, struct d12mt_blob, ID3DBlob_iface );
}

static HRESULT STDMETHODCALLTYPE d12mt_blob_QueryInterface( ID3DBlob *iface,
        REFIID riid, void **object )
{
    if (!object) return E_POINTER;
    if (IsEqualGUID( riid, &IID_ID3D10Blob ) || IsEqualGUID( riid, &IID_IUnknown ))
    {
        ID3D10Blob_AddRef( iface );
        *object = iface;
        return S_OK;
    }
    FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d12mt_blob_AddRef( ID3DBlob *iface )
{
    struct d12mt_blob *blob = d12mt_blob_from_iface( iface );
    return InterlockedIncrement( &blob->refcount );
}

static ULONG STDMETHODCALLTYPE d12mt_blob_Release( ID3DBlob *iface )
{
    struct d12mt_blob *blob = d12mt_blob_from_iface( iface );
    ULONG refcount = InterlockedDecrement( &blob->refcount );
    if (!refcount)
    {
        d12mt_release_handle( blob->native_blob );
        free( blob );
    }
    return refcount;
}

static void * STDMETHODCALLTYPE d12mt_blob_GetBufferPointer( ID3DBlob *iface )
{
    struct d12mt_blob *blob = d12mt_blob_from_iface( iface );
    TRACE( "iface %p -> %p.\n", iface, blob->data );
    return blob->data;
}

static SIZE_T STDMETHODCALLTYPE d12mt_blob_GetBufferSize( ID3DBlob *iface )
{
    struct d12mt_blob *blob = d12mt_blob_from_iface( iface );
    return blob->size;
}

static const ID3D10BlobVtbl d12mt_blob_vtbl =
{
    d12mt_blob_QueryInterface,
    d12mt_blob_AddRef,
    d12mt_blob_Release,
    d12mt_blob_GetBufferPointer,
    d12mt_blob_GetBufferSize,
};

ID3DBlob *d12mt_blob_create( UINT64 native_blob, void *data, SIZE_T size )
{
    struct d12mt_blob *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3DBlob_iface.lpVtbl = &d12mt_blob_vtbl;
    object->refcount = 1;
    object->native_blob = native_blob;
    object->data = data;
    object->size = size;
    return &object->ID3DBlob_iface;
}
