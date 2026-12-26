#define COBJMACROS

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "d12mt_proxy_private.h"
#include "d12mt_sparse_bridge.h"

#include "wine/debug.h"
#include "wine/wined3d.h"
#include "wine/winedxgi.h"

#include "d12mt_proxy.h"
#include "igxmt_bridge.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d12);
WINE_DECLARE_DEBUG_CHANNEL(winediag);

static BOOL d12mt_backend_requested(void)
{
    static int cached = -1;
    if (cached < 0)
    {
        const char *env = getenv( "IGAMECX_D3D12_BACKEND" );

        if (!env || !*env)
        {
            cached = 1;
            ERR_(winediag)( "iGameCX: IGAMECX_D3D12_BACKEND unset -> d12mt (DEFAULT) for D3D12. "
                            "Set IGAMECX_D3D12_BACKEND=vkd3d for the legacy stack.\n" );
        }
        else if (!strcmp( env, "d12mt-thin" ) || !strcmp( env, "d12mt" ))
        {
            cached = 1;
            ERR_(winediag)( "iGameCX: IGAMECX_D3D12_BACKEND=%s -> d12mt (explicit) for D3D12.%s\n",
                            env,
                            !strcmp( env, "d12mt-thin" )
                                ? " (\"d12mt-thin\" is a synonym here; D3D12 has no thin front end)"
                                : "" );
        }
        else if (!strcmp( env, "vkd3d" ) || !strcmp( env, "legacy" ))
        {
            cached = 0;
            ERR_(winediag)( "iGameCX: IGAMECX_D3D12_BACKEND=%s -> LEGACY stack (explicit opt-out, "
                            "debug/control only).\n", env );
        }
        else
        {
            cached = 0;
            ERR_(winediag)( "iGameCX: IGAMECX_D3D12_BACKEND=\"%s\" is not a known value (d12mt, d12mt-thin, vkd3d, legacy) "
                            "-- using the LEGACY stack. Fix the value.\n", env );
        }
    }
    return cached > 0;
}

static LONG d12mt_unixlib_state;

static BOOL WINAPI d12mt_unixlib_init_once( INIT_ONCE *once, void *param, void **context )
{
    struct d12mt_init_params params;
    NTSTATUS status;

    if (__wine_init_unix_call())
    {
        ERR( "d12mt: __wine_init_unix_call failed (d3d12.so missing from wine/aarch64-unix?).\n" );
        d12mt_unixlib_state = -1;
        return TRUE;
    }

    memset( &params, 0, sizeof(params) );
    params.magic = D12MT_ABI_MAGIC;
    params.abi_version = D12MT_ABI_VERSION;
    params.table_count = unix_d12mt_funcs_count;

    if ((status = D12MT_CALL( init, &params )))
    {
        ERR( "d12mt: unix init dispatch failed, status %#lx.\n", (long)status );
        d12mt_unixlib_state = -1;
        return TRUE;
    }
    if (FAILED( (HRESULT)params.hr ))
    {
        ERR( "d12mt: native load failed hr %#x: %s\n", params.hr, params.err );
        d12mt_unixlib_state = -1;
        return TRUE;
    }

    TRACE( "d12mt unixlib attached (ABI v%u, %u entries).\n",
           (unsigned int)D12MT_ABI_VERSION, (unsigned int)unix_d12mt_funcs_count );
    d12mt_unixlib_state = 1;
    return TRUE;
}

static BOOL d12mt_unixlib_ready(void)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    void *ctx = NULL;

    InitOnceExecuteOnce( &once, d12mt_unixlib_init_once, NULL, &ctx );
    return d12mt_unixlib_state == 1;
}

void d12mt_release_handle( UINT64 handle )
{
    struct d12mt_release_params params;
    NTSTATUS status;

    if (!handle) return;
    params.object = handle;
    params.refcount = 0xdeadbeef;
    if ((status = D12MT_CALL( release, &params )))
        ERR( "release dispatch failed, status %#lx.\n", (long)status );
    else
        TRACE( "released native %#I64x, refcount now %u.\n", handle, params.refcount );
}

struct d12mt_private_entry
{
    struct d12mt_private_entry *next;
    GUID tag;
    BOOL is_interface;
    UINT size;
    union { IUnknown *object; void *data; } u;
};

struct d12mt_private_store
{
    SRWLOCK lock;
    struct d12mt_private_entry *head;
};

static void d12mt_private_entry_free( struct d12mt_private_entry *entry )
{
    if (entry->is_interface) IUnknown_Release( entry->u.object );
    else free( entry->u.data );
    free( entry );
}

static void d12mt_private_store_cleanup( struct d12mt_private_store *store )
{
    struct d12mt_private_entry *entry;
    while ((entry = store->head))
    {
        store->head = entry->next;
        d12mt_private_entry_free( entry );
    }
}

static struct d12mt_private_entry **d12mt_private_store_find( struct d12mt_private_store *store, const GUID *tag )
{
    struct d12mt_private_entry **link;
    for (link = &store->head; *link; link = &(*link)->next)
        if (IsEqualGUID( &(*link)->tag, tag )) return link;
    return NULL;
}

static HRESULT d12mt_private_store_set( struct d12mt_private_store *store, REFGUID tag, UINT size,
        const void *data, BOOL is_interface )
{
    struct d12mt_private_entry *entry = NULL, **link;

    if (!tag) return E_INVALIDARG;
    if (is_interface && data) size = sizeof(IUnknown *);
    if (data)
    {
        if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
        entry->tag = *tag;
        entry->is_interface = is_interface;
        entry->size = size;
        if (is_interface)
        {
            entry->u.object = (IUnknown *)data;
            IUnknown_AddRef( entry->u.object );
        }
        else if (!(entry->u.data = malloc( size ? size : 1 )))
        {
            free( entry );
            return E_OUTOFMEMORY;
        }
        else memcpy( entry->u.data, data, size );
    }
    else if (size) return E_INVALIDARG;

    AcquireSRWLockExclusive( &store->lock );
    if ((link = d12mt_private_store_find( store, tag )))
    {
        struct d12mt_private_entry *old = *link;
        *link = old->next;
        d12mt_private_entry_free( old );
    }
    if (entry)
    {
        entry->next = store->head;
        store->head = entry;
    }
    ReleaseSRWLockExclusive( &store->lock );
    return S_OK;
}

static HRESULT d12mt_private_store_get( struct d12mt_private_store *store, REFGUID tag, UINT *size, void *data )
{
    struct d12mt_private_entry **link;
    HRESULT hr = S_OK;

    if (!size) return E_INVALIDARG;
    AcquireSRWLockShared( &store->lock );
    if (!tag || !(link = d12mt_private_store_find( store, tag )))
    {
        *size = 0;
        hr = DXGI_ERROR_NOT_FOUND;
    }
    else
    {
        struct d12mt_private_entry *entry = *link;
        if (!data) { *size = entry->size; hr = S_OK; }
        else if (*size < entry->size) { *size = entry->size; hr = DXGI_ERROR_MORE_DATA; }
        else
        {
            *size = entry->size;
            if (entry->is_interface)
            {
                memcpy( data, &entry->u.object, sizeof(IUnknown *) );
                IUnknown_AddRef( entry->u.object );
            }
            else memcpy( data, entry->u.data, entry->size );
        }
    }
    ReleaseSRWLockShared( &store->lock );
    return hr;
}

struct d12mt_queue
{
    ID3D12CommandQueue ID3D12CommandQueue_iface;
    IWineDXGISwapChainFactory IWineDXGISwapChainFactory_iface;
    LONG refcount;
    UINT64 handle;
    ID3D12Device *device;
    D3D12_COMMAND_QUEUE_DESC desc;
    struct d12mt_private_store private_store;
};

static inline struct d12mt_queue *impl_from_ID3D12CommandQueue( ID3D12CommandQueue *iface )
{
    return CONTAINING_RECORD( iface, struct d12mt_queue, ID3D12CommandQueue_iface );
}

static inline struct d12mt_queue *impl_from_IWineDXGISwapChainFactory( IWineDXGISwapChainFactory *iface )
{
    return CONTAINING_RECORD( iface, struct d12mt_queue, IWineDXGISwapChainFactory_iface );
}

static HRESULT STDMETHODCALLTYPE d12mt_scf_QueryInterface( IWineDXGISwapChainFactory *iface,
        REFIID riid, void **object )
{
    struct d12mt_queue *queue = impl_from_IWineDXGISwapChainFactory( iface );
    return ID3D12CommandQueue_QueryInterface( &queue->ID3D12CommandQueue_iface, riid, object );
}

static ULONG STDMETHODCALLTYPE d12mt_scf_AddRef( IWineDXGISwapChainFactory *iface )
{
    struct d12mt_queue *queue = impl_from_IWineDXGISwapChainFactory( iface );
    return ID3D12CommandQueue_AddRef( &queue->ID3D12CommandQueue_iface );
}

static ULONG STDMETHODCALLTYPE d12mt_scf_Release( IWineDXGISwapChainFactory *iface )
{
    struct d12mt_queue *queue = impl_from_IWineDXGISwapChainFactory( iface );
    return ID3D12CommandQueue_Release( &queue->ID3D12CommandQueue_iface );
}

static HRESULT STDMETHODCALLTYPE d12mt_scf_create_swapchain( IWineDXGISwapChainFactory *iface,
        IDXGIFactory *factory, HWND window, const DXGI_SWAP_CHAIN_DESC1 *desc,
        const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen_desc, IDXGIOutput *output,
        IDXGISwapChain1 **swapchain )
{
    struct d12mt_queue *queue = impl_from_IWineDXGISwapChainFactory( iface );

    TRACE( "iface %p, factory %p, window %p, desc %p, fullscreen_desc %p, output %p, swapchain %p.\n",
           iface, factory, window, desc, fullscreen_desc, output, swapchain );

    if (!desc || !swapchain) return E_INVALIDARG;
    if (queue->desc.Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
    {
        WARN( "swapchain requires a DIRECT queue (type %u).\n", queue->desc.Type );
        return DXGI_ERROR_INVALID_CALL;
    }
    return d12mt_swapchain_proxy_create( queue->handle, &queue->ID3D12CommandQueue_iface,
            (IUnknown *)factory, queue->desc.Type, window, desc, fullscreen_desc, output, swapchain );
}

static const IWineDXGISwapChainFactoryVtbl d12mt_scf_vtbl =
{
    d12mt_scf_QueryInterface,
    d12mt_scf_AddRef,
    d12mt_scf_Release,
    d12mt_scf_create_swapchain,
};

static HRESULT STDMETHODCALLTYPE d12mt_queue_QueryInterface( ID3D12CommandQueue *iface,
        REFIID riid, void **object )
{
    TRACE( "iface %p, riid %s, object %p.\n", iface, debugstr_guid(riid), object );

    if (!object) return E_POINTER;
    if (IsEqualGUID( riid, &IID_ID3D12CommandQueue )
            || IsEqualGUID( riid, &IID_ID3D12Pageable )
            || IsEqualGUID( riid, &IID_ID3D12DeviceChild )
            || IsEqualGUID( riid, &IID_ID3D12Object )
            || IsEqualGUID( riid, &IID_IUnknown ))
    {
        ID3D12CommandQueue_AddRef( iface );
        *object = iface;
        return S_OK;
    }
    if (IsEqualGUID( riid, &IID_IWineDXGISwapChainFactory ))
    {
        struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );
        ID3D12CommandQueue_AddRef( iface );
        *object = &queue->IWineDXGISwapChainFactory_iface;
        return S_OK;
    }
    FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d12mt_queue_AddRef( ID3D12CommandQueue *iface )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );
    ULONG refcount = InterlockedIncrement( &queue->refcount );
    TRACE( "%p increasing refcount to %lu.\n", queue, (unsigned long)refcount );
    return refcount;
}

static ULONG STDMETHODCALLTYPE d12mt_queue_Release( ID3D12CommandQueue *iface )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );
    ULONG refcount = InterlockedDecrement( &queue->refcount );
    TRACE( "%p decreasing refcount to %lu.\n", queue, (unsigned long)refcount );
    if (!refcount)
    {
        d12mt_release_handle( queue->handle );
        if (queue->device) ID3D12Device_Release( queue->device );
        d12mt_private_store_cleanup( &queue->private_store );
        free( queue );
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE d12mt_queue_GetPrivateData( ID3D12CommandQueue *iface,
        REFGUID guid, UINT *data_size, void *data )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );

    TRACE( "iface %p, guid %s.\n", iface, debugstr_guid(guid) );
    return d12mt_private_store_get( &queue->private_store, guid, data_size, data );
}

static HRESULT STDMETHODCALLTYPE d12mt_queue_SetPrivateData( ID3D12CommandQueue *iface,
        REFGUID guid, UINT data_size, const void *data )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );

    TRACE( "iface %p, guid %s.\n", iface, debugstr_guid(guid) );
    return d12mt_private_store_set( &queue->private_store, guid, data_size, data, FALSE );
}

static HRESULT STDMETHODCALLTYPE d12mt_queue_SetPrivateDataInterface( ID3D12CommandQueue *iface,
        REFGUID guid, const IUnknown *data )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );

    TRACE( "iface %p, guid %s.\n", iface, debugstr_guid(guid) );
    return d12mt_private_store_set( &queue->private_store, guid, 0, data, TRUE );
}

static HRESULT STDMETHODCALLTYPE d12mt_queue_SetName( ID3D12CommandQueue *iface, const WCHAR *name )
{
    TRACE( "iface %p, name %s (accepted, not forwarded in M1a).\n", iface, debugstr_w(name) );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_queue_GetDevice( ID3D12CommandQueue *iface,
        REFIID riid, void **device )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );
    if (!device) return E_POINTER;
    *device = NULL;
    if (queue->device) return ID3D12Device_QueryInterface( queue->device, riid, device );
    FIXME( "iface %p stub (d12mt M1a).\n", iface );
    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d12mt_queue_UpdateTileMappings( ID3D12CommandQueue *iface,
        ID3D12Resource *resource, UINT region_count,
        const D3D12_TILED_RESOURCE_COORDINATE *region_start_coordinates,
        const D3D12_TILE_REGION_SIZE *region_sizes, ID3D12Heap *heap, UINT range_count,
        const D3D12_TILE_RANGE_FLAGS *range_flags, const UINT *heap_range_offsets,
        const UINT *range_tile_counts, D3D12_TILE_MAPPING_FLAGS flags )
{
    FIXME( "iface %p stub (d12mt M1a).\n", iface );
}

static void STDMETHODCALLTYPE d12mt_queue_CopyTileMappings( ID3D12CommandQueue *iface,
        ID3D12Resource *dst_resource, const D3D12_TILED_RESOURCE_COORDINATE *dst_region_start_coordinate,
        ID3D12Resource *src_resource, const D3D12_TILED_RESOURCE_COORDINATE *src_region_start_coordinate,
        const D3D12_TILE_REGION_SIZE *region_size, D3D12_TILE_MAPPING_FLAGS flags )
{
    FIXME( "iface %p stub (d12mt M1a).\n", iface );
}

static void STDMETHODCALLTYPE d12mt_queue_ExecuteCommandLists( ID3D12CommandQueue *iface,
        UINT command_list_count, ID3D12CommandList *const *command_lists )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );
    UINT done = 0;

    TRACE( "iface %p, count %u, lists %p.\n", iface, command_list_count, command_lists );

    while (done < command_list_count)
    {
        struct d12mt_execute_command_lists_params params;
        NTSTATUS status;
        UINT i, chunk = command_list_count - done;

        if (chunk > D12MT_MAX_LISTS) chunk = D12MT_MAX_LISTS;
        memset( &params, 0, sizeof(params) );
        params.queue = queue->handle;
        params.count = chunk;
        for (i = 0; i < chunk; i++)
            params.lists[i] = d12mt_handle_from_command_list( command_lists[done + i] );
        if ((status = D12MT_CALL( queue_execute_command_lists, &params )))
        {
            ERR( "dispatch failed, status %#lx.\n", (long)status );
            return;
        }
        done += chunk;
    }
}

static void STDMETHODCALLTYPE d12mt_queue_SetMarker( ID3D12CommandQueue *iface,
        UINT metadata, const void *data, UINT size )
{
    FIXME( "iface %p stub (d12mt M1a).\n", iface );
}

static void STDMETHODCALLTYPE d12mt_queue_BeginEvent( ID3D12CommandQueue *iface,
        UINT metadata, const void *data, UINT size )
{
    FIXME( "iface %p stub (d12mt M1a).\n", iface );
}

static void STDMETHODCALLTYPE d12mt_queue_EndEvent( ID3D12CommandQueue *iface )
{
    FIXME( "iface %p stub (d12mt M1a).\n", iface );
}

static HRESULT STDMETHODCALLTYPE d12mt_queue_Signal( ID3D12CommandQueue *iface,
        ID3D12Fence *fence, UINT64 value )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );
    struct d12mt_queue_signal_params params;
    NTSTATUS status;

    TRACE( "iface %p, fence %p, value %I64u.\n", iface, fence, value );
    memset( &params, 0, sizeof(params) );
    params.queue = queue->handle;
    params.fence = d12mt_handle_from_fence( fence );
    params.value = value;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( queue_signal, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d12mt_queue_Wait( ID3D12CommandQueue *iface,
        ID3D12Fence *fence, UINT64 value )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );
    struct d12mt_queue_wait_params params;
    NTSTATUS status;

    TRACE( "iface %p, fence %p, value %I64u.\n", iface, fence, value );

    if (!fence) return E_INVALIDARG;
    memset( &params, 0, sizeof(params) );
    params.queue = queue->handle;
    params.fence = d12mt_handle_from_fence( fence );
    params.value = value;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( queue_wait, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d12mt_queue_GetTimestampFrequency( ID3D12CommandQueue *iface,
        UINT64 *frequency )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );
    struct d12mt_queue_get_timestamp_frequency_params params;
    NTSTATUS status;

    TRACE( "iface %p, frequency %p.\n", iface, frequency );

    if (!frequency) return E_INVALIDARG;
    memset( &params, 0, sizeof(params) );
    params.queue = queue->handle;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( queue_get_timestamp_frequency, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    *frequency = params.frequency;
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d12mt_queue_GetClockCalibration( ID3D12CommandQueue *iface,
        UINT64 *gpu_timestamp, UINT64 *cpu_timestamp )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );
    struct d12mt_queue_get_clock_calibration_params params;
    LARGE_INTEGER qpc;
    NTSTATUS status;

    TRACE( "iface %p, gpu_timestamp %p, cpu_timestamp %p.\n", iface, gpu_timestamp, cpu_timestamp );

    if (!gpu_timestamp || !cpu_timestamp) return E_POINTER;
    memset( &params, 0, sizeof(params) );
    params.queue = queue->handle;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( queue_get_clock_calibration, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr )) return (HRESULT)params.hr;
    QueryPerformanceCounter( &qpc );
    *gpu_timestamp = params.gpu;
    *cpu_timestamp = qpc.QuadPart;
    return S_OK;
}

static D3D12_COMMAND_QUEUE_DESC * STDMETHODCALLTYPE d12mt_queue_GetDesc( ID3D12CommandQueue *iface,
        D3D12_COMMAND_QUEUE_DESC *__ret )
{
    struct d12mt_queue *queue = impl_from_ID3D12CommandQueue( iface );
    TRACE( "iface %p (served from creation desc).\n", iface );
    *__ret = queue->desc;
    return __ret;
}

static const ID3D12CommandQueueVtbl d12mt_queue_vtbl =
{
    d12mt_queue_QueryInterface,
    d12mt_queue_AddRef,
    d12mt_queue_Release,
    d12mt_queue_GetPrivateData,
    d12mt_queue_SetPrivateData,
    d12mt_queue_SetPrivateDataInterface,
    d12mt_queue_SetName,
    d12mt_queue_GetDevice,
    d12mt_queue_UpdateTileMappings,
    d12mt_queue_CopyTileMappings,
    d12mt_queue_ExecuteCommandLists,
    d12mt_queue_SetMarker,
    d12mt_queue_BeginEvent,
    d12mt_queue_EndEvent,
    d12mt_queue_Signal,
    d12mt_queue_Wait,
    d12mt_queue_GetTimestampFrequency,
    d12mt_queue_GetClockCalibration,
    d12mt_queue_GetDesc,
};

ID3D12CommandQueue *d12mt_queue_create( UINT64 handle, const D3D12_COMMAND_QUEUE_DESC *desc,
                                        ID3D12Device *device )
{
    struct d12mt_queue *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12CommandQueue_iface.lpVtbl = &d12mt_queue_vtbl;
    object->IWineDXGISwapChainFactory_iface.lpVtbl = &d12mt_scf_vtbl;
    object->refcount = 1;
    object->handle = handle;
    object->device = device;
    if (device) ID3D12Device_AddRef( device );
    object->desc = *desc;
    return &object->ID3D12CommandQueue_iface;
}

UINT64 d12mt_sparse_queue_handle(ID3D12CommandQueue *iface, ID3D12Device *device)
{
    struct d12mt_queue *queue;
    if (!iface || iface->lpVtbl != &d12mt_queue_vtbl) return 0;
    queue = impl_from_ID3D12CommandQueue(iface);
    return queue->device == device && queue->desc.Type == D3D12_COMMAND_LIST_TYPE_DIRECT ? queue->handle : 0;
}

struct d12mt_device
{
    ID3D12Device ID3D12Device_iface;
    LONG refcount;
    UINT64 handle;
    BOOL sparse_admitted;
    struct d12mt_private_store private_store;
    LUID adapter_luid;
    UINT descriptor_increments[4];
};

static inline struct d12mt_device *impl_from_ID3D12Device( ID3D12Device *iface )
{
    return CONTAINING_RECORD( iface, struct d12mt_device, ID3D12Device_iface );
}

static HRESULT STDMETHODCALLTYPE d12mt_device_QueryInterface( ID3D12Device *iface,
        REFIID riid, void **object )
{
    TRACE( "iface %p, riid %s, object %p.\n", iface, debugstr_guid(riid), object );

    if (!object) return E_POINTER;
    if (IsEqualGUID(riid, &IID_IGameCXSparseBridgeV1)) {
        struct d12mt_device *device = impl_from_ID3D12Device(iface);
        *object = NULL;
        return device->sparse_admitted ? d12mt_sparse_bridge_query(iface, device->handle, object) : E_NOINTERFACE;
    }
    if (IsEqualGUID( riid, &IID_ID3D12Device )
            || IsEqualGUID( riid, &IID_ID3D12Device1 )
            || IsEqualGUID( riid, &IID_ID3D12Device2 )
            || IsEqualGUID( riid, &IID_ID3D12Device3 )
            || IsEqualGUID( riid, &IID_ID3D12Device4 )
            || IsEqualGUID( riid, &IID_ID3D12Device5 )
            || IsEqualGUID( riid, &IID_ID3D12Device6 )
            || IsEqualGUID( riid, &IID_ID3D12Device7 )
            || IsEqualGUID( riid, &IID_ID3D12Device8 )
            || IsEqualGUID( riid, &IID_ID3D12Device9 )
            || IsEqualGUID( riid, &IID_ID3D12Object )
            || IsEqualGUID( riid, &IID_IUnknown ))
    {
        ID3D12Device_AddRef( iface );
        *object = iface;
        return S_OK;
    }
    FIXME( "unsupported riid %s (d12mt exposes ID3D12Device..Device9).\n", debugstr_guid(riid) );
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d12mt_device_AddRef( ID3D12Device *iface )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    ULONG refcount = InterlockedIncrement( &device->refcount );
    TRACE( "%p increasing refcount to %lu.\n", device, (unsigned long)refcount );
    return refcount;
}

static ULONG STDMETHODCALLTYPE d12mt_device_Release( ID3D12Device *iface )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    ULONG refcount = InterlockedDecrement( &device->refcount );
    TRACE( "%p decreasing refcount to %lu.\n", device, (unsigned long)refcount );
    if (!refcount)
    {
        d12mt_release_handle( device->handle );
        d12mt_private_store_cleanup( &device->private_store );
        free( device );
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_GetPrivateData( ID3D12Device *iface,
        REFGUID guid, UINT *data_size, void *data )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );

    TRACE( "iface %p, guid %s.\n", iface, debugstr_guid(guid) );
    return d12mt_private_store_get( &device->private_store, guid, data_size, data );
}

static HRESULT STDMETHODCALLTYPE d12mt_device_SetPrivateData( ID3D12Device *iface,
        REFGUID guid, UINT data_size, const void *data )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );

    TRACE( "iface %p, guid %s.\n", iface, debugstr_guid(guid) );
    return d12mt_private_store_set( &device->private_store, guid, data_size, data, FALSE );
}

static HRESULT STDMETHODCALLTYPE d12mt_device_SetPrivateDataInterface( ID3D12Device *iface,
        REFGUID guid, const IUnknown *data )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );

    TRACE( "iface %p, guid %s.\n", iface, debugstr_guid(guid) );
    return d12mt_private_store_set( &device->private_store, guid, 0, data, TRUE );
}

static HRESULT STDMETHODCALLTYPE d12mt_device_SetName( ID3D12Device *iface, const WCHAR *name )
{
    TRACE( "iface %p, name %s (accepted, not forwarded in M1a).\n", iface, debugstr_w(name) );
    return S_OK;
}

static UINT STDMETHODCALLTYPE d12mt_device_GetNodeCount( ID3D12Device *iface )
{
    TRACE( "iface %p (d12mt is single-node).\n", iface );
    return 1;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateCommandQueue( ID3D12Device *iface,
        const D3D12_COMMAND_QUEUE_DESC *desc, REFIID riid, void **command_queue )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_command_queue_params params;
    ID3D12CommandQueue *queue_iface;
    NTSTATUS status;

    TRACE( "iface %p, desc %p, riid %s, command_queue %p.\n",
           iface, desc, debugstr_guid(riid), command_queue );

    if (!desc || !command_queue) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12CommandQueue ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        *command_queue = NULL;
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.type = desc->Type;
    params.priority = desc->Priority;
    params.flags = desc->Flags;
    params.node_mask = desc->NodeMask;
    params.hr = (UINT32)E_FAIL;

    if ((status = D12MT_CALL( device_create_command_queue, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.queue)
    {
        WARN( "d12mt CreateCommandQueue failed, hr %#x.\n", params.hr );
        *command_queue = NULL;
        return (HRESULT)params.hr;
    }

    if (!(queue_iface = d12mt_queue_create( params.queue, desc, iface )))
    {
        d12mt_release_handle( params.queue );
        return E_OUTOFMEMORY;
    }

    TRACE( "created queue proxy %p (native %#I64x).\n", queue_iface, params.queue );
    *command_queue = queue_iface;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateCommandAllocator( ID3D12Device *iface,
        D3D12_COMMAND_LIST_TYPE type, REFIID riid, void **command_allocator )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_command_allocator_params params;
    NTSTATUS status;

    TRACE( "iface %p, type %u, riid %s.\n", iface, type, debugstr_guid(riid) );

    if (!command_allocator) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12CommandAllocator ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.type = type;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_command_allocator, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.allocator) return (HRESULT)params.hr;

    if (!(*command_allocator = d12mt_allocator_create( params.allocator )))
    {
        d12mt_release_handle( params.allocator );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateGraphicsPipelineState( ID3D12Device *iface,
        const D3D12_GRAPHICS_PIPELINE_STATE_DESC *desc, REFIID riid, void **pipeline_state )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_pipeline_state_params params;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc_copy;
    NTSTATUS status;

    TRACE( "iface %p, desc %p, riid %s.\n", iface, desc, debugstr_guid(riid) );

    if (!pipeline_state) return E_INVALIDARG;
    *pipeline_state = NULL;
    if (!desc) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12PipelineState ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    desc_copy = *desc;
    desc_copy.pRootSignature =
            (ID3D12RootSignature *)(UINT_PTR)d12mt_handle_from_root_signature( desc->pRootSignature );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.desc_ptr = (UINT64)(UINT_PTR)&desc_copy;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_pipeline_state, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.pipeline_state)
    {
        WARN( "d12mt CreateGraphicsPipelineState failed, hr %#x.\n", params.hr );
        return (HRESULT)params.hr;
    }

    if (!(*pipeline_state = d12mt_pipeline_state_create( params.pipeline_state )))
    {
        d12mt_release_handle( params.pipeline_state );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateComputePipelineState( ID3D12Device *iface,
        const D3D12_COMPUTE_PIPELINE_STATE_DESC *desc, REFIID riid, void **pipeline_state )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc_copy;
    struct d12mt_create_compute_pso_params params;
    NTSTATUS status;

    TRACE( "iface %p, desc %p, riid %s.\n", iface, desc, debugstr_guid(riid) );

    if (!pipeline_state) return E_INVALIDARG;
    *pipeline_state = NULL;
    if (!desc) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12PipelineState ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    desc_copy = *desc;
    desc_copy.pRootSignature =
            (ID3D12RootSignature *)(UINT_PTR)d12mt_handle_from_root_signature( desc->pRootSignature );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.desc_ptr = (UINT64)(UINT_PTR)&desc_copy;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_compute_pipeline_state, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.pipeline_state)
    {
        WARN( "d12mt CreateComputePipelineState failed, hr %#x.\n", params.hr );
        return (HRESULT)params.hr;
    }

    if (!(*pipeline_state = d12mt_pipeline_state_create( params.pipeline_state )))
    {
        d12mt_release_handle( params.pipeline_state );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateCommandList( ID3D12Device *iface,
        UINT node_mask, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator *command_allocator,
        ID3D12PipelineState *initial_pipeline_state, REFIID riid, void **command_list )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_command_list_params params;
    NTSTATUS status;

    TRACE( "iface %p, node_mask %u, type %u, allocator %p, pso %p, riid %s.\n",
           iface, node_mask, type, command_allocator, initial_pipeline_state, debugstr_guid(riid) );

    if (!command_list) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList1 )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList2 )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList3 )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList4 )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList5 )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList6 )
            && !IsEqualGUID( riid, &IID_ID3D12CommandList )
            && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.node_mask = node_mask;
    params.type = type;
    params.allocator = d12mt_handle_from_allocator( command_allocator );
    params.initial_pso = d12mt_handle_from_pipeline_state( initial_pipeline_state );
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_command_list, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.list) return (HRESULT)params.hr;

    if (!(*command_list = d12mt_list_create( params.list, type )))
    {
        d12mt_release_handle( params.list );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CheckFeatureSupport( ID3D12Device *iface,
        D3D12_FEATURE feature, void *feature_data, UINT feature_data_size )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_check_feature_support_params params;
    NTSTATUS status;

    TRACE( "iface %p, feature %#x, feature_data %p, feature_data_size %u.\n",
           iface, feature, feature_data, feature_data_size );

    if (!feature_data) return E_INVALIDARG;
    if (feature_data_size > D12MT_FEATURE_DATA_MAX)
    {
        FIXME( "feature %#x data size %u exceeds inline marshal max %u.\n",
               feature, feature_data_size, (unsigned int)D12MT_FEATURE_DATA_MAX );
        return E_INVALIDARG;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.feature = feature;
    params.size = feature_data_size;
    params.hr = (UINT32)E_FAIL;
    memcpy( params.data, feature_data, feature_data_size );

    if (feature == D3D12_FEATURE_FEATURE_LEVELS && feature_data_size == sizeof(D3D12_FEATURE_DATA_FEATURE_LEVELS))
    {
        const D3D12_FEATURE_DATA_FEATURE_LEVELS *levels = feature_data;
        const UINT offset = (feature_data_size + 7) & ~7u;
        if (!levels->NumFeatureLevels || !levels->pFeatureLevelsRequested
                || levels->NumFeatureLevels > (D12MT_FEATURE_DATA_MAX - offset) / sizeof(D3D_FEATURE_LEVEL))
            return E_INVALIDARG;
        memcpy( params.data + offset, levels->pFeatureLevelsRequested,
                levels->NumFeatureLevels * sizeof(D3D_FEATURE_LEVEL) );
        params.inline_array_offset = offset;
    }

    if ((status = D12MT_CALL( device_check_feature_support, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (SUCCEEDED( (HRESULT)params.hr ) || feature == D3D12_FEATURE_FEATURE_LEVELS)
    {
        const D3D_FEATURE_LEVEL *guest_levels = NULL;
        if (feature == D3D12_FEATURE_FEATURE_LEVELS && feature_data_size == sizeof(D3D12_FEATURE_DATA_FEATURE_LEVELS))
            guest_levels = ((D3D12_FEATURE_DATA_FEATURE_LEVELS *)feature_data)->pFeatureLevelsRequested;
        memcpy( feature_data, params.data, feature_data_size );
        if (feature == D3D12_FEATURE_FEATURE_LEVELS && feature_data_size == sizeof(D3D12_FEATURE_DATA_FEATURE_LEVELS))
            ((D3D12_FEATURE_DATA_FEATURE_LEVELS *)feature_data)->pFeatureLevelsRequested = guest_levels;

        if (feature == D3D12_FEATURE_D3D12_OPTIONS12 &&
            feature_data_size >= sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS12))
        {
            D3D12_FEATURE_DATA_D3D12_OPTIONS12 *o = feature_data;
            if (o->EnhancedBarriersSupported)
            {
                TRACE( "clearing EnhancedBarriersSupported (proxy does not wire the "
                       "enhanced Barrier() API yet).\n" );
                o->EnhancedBarriersSupported = FALSE;
            }
        }
    }
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateDescriptorHeap( ID3D12Device *iface,
        const D3D12_DESCRIPTOR_HEAP_DESC *desc, REFIID riid, void **descriptor_heap )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_descriptor_heap_params params;
    NTSTATUS status;

    TRACE( "iface %p, desc %p, riid %s.\n", iface, desc, debugstr_guid(riid) );

    if (!desc || !descriptor_heap) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12DescriptorHeap ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.type = desc->Type;
    params.num_descriptors = desc->NumDescriptors;
    params.flags = desc->Flags;
    params.node_mask = desc->NodeMask;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_descriptor_heap, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.heap) return (HRESULT)params.hr;

    if (!(*descriptor_heap = d12mt_descriptor_heap_create( params.heap, params.cpu_handle_start, desc )))
    {
        d12mt_release_handle( params.heap );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static UINT STDMETHODCALLTYPE d12mt_device_GetDescriptorHandleIncrementSize( ID3D12Device *iface,
        D3D12_DESCRIPTOR_HEAP_TYPE descriptor_heap_type )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );

    TRACE( "iface %p, type %u.\n", iface, descriptor_heap_type );
    if (descriptor_heap_type >= 4)
    {
        WARN( "invalid descriptor heap type %u.\n", descriptor_heap_type );
        return 0;
    }
    return device->descriptor_increments[descriptor_heap_type];
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateRootSignature( ID3D12Device *iface,
        UINT node_mask, const void *bytecode, SIZE_T bytecode_length, REFIID riid,
        void **root_signature )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_root_signature_params params;
    NTSTATUS status;

    TRACE( "iface %p, node_mask %u, bytecode %p, length %Iu, riid %s.\n",
           iface, node_mask, bytecode, bytecode_length, debugstr_guid(riid) );

    if (!bytecode || !root_signature) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12RootSignature ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.node_mask = node_mask;
    params.blob_ptr = (UINT64)(UINT_PTR)bytecode;
    params.blob_size = bytecode_length;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_root_signature, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.root_signature) return (HRESULT)params.hr;

    if (!(*root_signature = d12mt_root_signature_create( params.root_signature )))
    {
        d12mt_release_handle( params.root_signature );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static void STDMETHODCALLTYPE d12mt_device_CreateConstantBufferView( ID3D12Device *iface,
        const D3D12_CONSTANT_BUFFER_VIEW_DESC *desc, D3D12_CPU_DESCRIPTOR_HANDLE descriptor )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_cbv_params params;
    NTSTATUS status;

    TRACE( "iface %p, desc %p, descriptor %#Ix.\n", iface, desc, (ULONG_PTR)descriptor.ptr );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.cpu_handle = descriptor.ptr;
    if ((status = D12MT_CALL( device_create_constant_buffer_view, &params )))
        ERR( "dispatch failed, status %#lx.\n", (long)status );
}

static void STDMETHODCALLTYPE d12mt_device_CreateShaderResourceView( ID3D12Device *iface,
        ID3D12Resource *resource, const D3D12_SHADER_RESOURCE_VIEW_DESC *desc,
        D3D12_CPU_DESCRIPTOR_HANDLE descriptor )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_srv_params params;
    NTSTATUS status;

    TRACE( "iface %p, resource %p, desc %p, descriptor %#Ix.\n",
           iface, resource, desc, (ULONG_PTR)descriptor.ptr );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.resource = d12mt_handle_from_resource( resource );
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.cpu_handle = descriptor.ptr;
    if ((status = D12MT_CALL( device_create_shader_resource_view, &params )))
        ERR( "dispatch failed, status %#lx.\n", (long)status );
}

static void STDMETHODCALLTYPE d12mt_device_CreateUnorderedAccessView( ID3D12Device *iface,
        ID3D12Resource *resource, ID3D12Resource *counter_resource,
        const D3D12_UNORDERED_ACCESS_VIEW_DESC *desc, D3D12_CPU_DESCRIPTOR_HANDLE descriptor )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_uav_params params;
    NTSTATUS status;

    TRACE( "iface %p, resource %p, counter %p, desc %p, descriptor %#Ix.\n",
           iface, resource, counter_resource, desc, (ULONG_PTR)descriptor.ptr );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.resource = d12mt_handle_from_resource( resource );
    params.counter_resource = d12mt_handle_from_resource( counter_resource );
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.cpu_handle = descriptor.ptr;
    if ((status = D12MT_CALL( device_create_unordered_access_view, &params )))
        ERR( "dispatch failed, status %#lx.\n", (long)status );
}

static void STDMETHODCALLTYPE d12mt_device_CreateRenderTargetView( ID3D12Device *iface,
        ID3D12Resource *resource, const D3D12_RENDER_TARGET_VIEW_DESC *desc,
        D3D12_CPU_DESCRIPTOR_HANDLE descriptor )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_rtv_params params;
    NTSTATUS status;

    TRACE( "iface %p, resource %p, desc %p, descriptor %#Ix.\n",
           iface, resource, desc, (ULONG_PTR)descriptor.ptr );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.resource = d12mt_handle_from_resource( resource );
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.cpu_handle = descriptor.ptr;
    if ((status = D12MT_CALL( device_create_render_target_view, &params )))
        ERR( "dispatch failed, status %#lx.\n", (long)status );
}

static void STDMETHODCALLTYPE d12mt_device_CreateDepthStencilView( ID3D12Device *iface,
        ID3D12Resource *resource, const D3D12_DEPTH_STENCIL_VIEW_DESC *desc,
        D3D12_CPU_DESCRIPTOR_HANDLE descriptor )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_dsv_params params;
    NTSTATUS status;

    TRACE( "iface %p, resource %p, desc %p, descriptor %#Ix.\n",
           iface, resource, desc, (ULONG_PTR)descriptor.ptr );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.resource = d12mt_handle_from_resource( resource );
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.cpu_handle = descriptor.ptr;
    if ((status = D12MT_CALL( device_create_depth_stencil_view, &params )))
        ERR( "dispatch failed, status %#lx.\n", (long)status );
}

static void STDMETHODCALLTYPE d12mt_device_CreateSampler( ID3D12Device *iface,
        const D3D12_SAMPLER_DESC *desc, D3D12_CPU_DESCRIPTOR_HANDLE descriptor )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_sampler_params params;
    NTSTATUS status;

    TRACE( "iface %p, desc %p, descriptor %#Ix.\n", iface, desc, (ULONG_PTR)descriptor.ptr );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.cpu_handle = descriptor.ptr;
    if ((status = D12MT_CALL( device_create_sampler, &params )))
        ERR( "dispatch failed, status %#lx.\n", (long)status );
}

static void STDMETHODCALLTYPE d12mt_device_CopyDescriptors( ID3D12Device *iface,
        UINT dst_descriptor_range_count, const D3D12_CPU_DESCRIPTOR_HANDLE *dst_descriptor_range_offsets,
        const UINT *dst_descriptor_range_sizes, UINT src_descriptor_range_count,
        const D3D12_CPU_DESCRIPTOR_HANDLE *src_descriptor_range_offsets,
        const UINT *src_descriptor_range_sizes, D3D12_DESCRIPTOR_HEAP_TYPE descriptor_heap_type )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_copy_descriptors_params params;
    NTSTATUS status;

    TRACE( "iface %p, dst_ranges %u, src_ranges %u, heap_type %u.\n",
           iface, dst_descriptor_range_count, src_descriptor_range_count, descriptor_heap_type );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.dst_offsets_ptr = (UINT64)(UINT_PTR)dst_descriptor_range_offsets;
    params.dst_sizes_ptr = (UINT64)(UINT_PTR)dst_descriptor_range_sizes;
    params.src_offsets_ptr = (UINT64)(UINT_PTR)src_descriptor_range_offsets;
    params.src_sizes_ptr = (UINT64)(UINT_PTR)src_descriptor_range_sizes;
    params.dst_range_count = dst_descriptor_range_count;
    params.src_range_count = src_descriptor_range_count;
    params.heap_type = descriptor_heap_type;
    if ((status = D12MT_CALL( device_copy_descriptors, &params )))
        ERR( "dispatch failed, status %#lx.\n", (long)status );
}

static void STDMETHODCALLTYPE d12mt_device_CopyDescriptorsSimple( ID3D12Device *iface,
        UINT descriptor_count, const D3D12_CPU_DESCRIPTOR_HANDLE dst_descriptor_range_offset,
        const D3D12_CPU_DESCRIPTOR_HANDLE src_descriptor_range_offset,
        D3D12_DESCRIPTOR_HEAP_TYPE descriptor_heap_type )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_copy_descriptors_simple_params params;
    NTSTATUS status;

    TRACE( "iface %p, count %u, heap_type %u.\n", iface, descriptor_count, descriptor_heap_type );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.dst_start = dst_descriptor_range_offset.ptr;
    params.src_start = src_descriptor_range_offset.ptr;
    params.count = descriptor_count;
    params.heap_type = descriptor_heap_type;
    if ((status = D12MT_CALL( device_copy_descriptors_simple, &params )))
        ERR( "dispatch failed, status %#lx.\n", (long)status );
}

static D3D12_RESOURCE_ALLOCATION_INFO * STDMETHODCALLTYPE d12mt_device_GetResourceAllocationInfo(
        ID3D12Device *iface, D3D12_RESOURCE_ALLOCATION_INFO *__ret, UINT visible_mask,
        UINT reource_desc_count, const D3D12_RESOURCE_DESC *resource_descs )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_get_alloc_info_params params;
    NTSTATUS status;

    TRACE( "iface %p, visible_mask %#x, desc_count %u, descs %p.\n",
           iface, visible_mask, reource_desc_count, resource_descs );

    memset( __ret, 0, sizeof(*__ret) );
    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.descs_ptr = (UINT64)(UINT_PTR)resource_descs;
    params.visible_mask = visible_mask;
    params.desc_count = reource_desc_count;
    params.size = ~(UINT64)0;
    if ((status = D12MT_CALL( device_get_resource_allocation_info, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        __ret->SizeInBytes = ~(UINT64)0;
        return __ret;
    }
    __ret->SizeInBytes = params.size;
    __ret->Alignment = params.alignment;
    return __ret;
}

static D3D12_RESOURCE_ALLOCATION_INFO * STDMETHODCALLTYPE d12mt_device4_GetResourceAllocationInfo1(
        ID3D12Device4 *iface, D3D12_RESOURCE_ALLOCATION_INFO *__ret, UINT visible_mask,
        UINT resource_desc_count, const D3D12_RESOURCE_DESC *resource_descs,
        D3D12_RESOURCE_ALLOCATION_INFO1 *resource_allocation_infos )
{
    struct d12mt_device *device = impl_from_ID3D12Device( (ID3D12Device *)iface );
    struct d12mt_get_alloc_info1_params params;
    NTSTATUS status;

    memset( __ret, 0, sizeof(*__ret) );
    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.descs_ptr = (UINT64)(UINT_PTR)resource_descs;
    params.infos_ptr = (UINT64)(UINT_PTR)resource_allocation_infos;
    params.visible_mask = visible_mask;
    params.desc_count = resource_desc_count;
    params.size = ~(UINT64)0;
    if ((status = D12MT_CALL( device_get_resource_allocation_info1, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        __ret->SizeInBytes = ~(UINT64)0;
        return __ret;
    }
    __ret->SizeInBytes = params.size;
    __ret->Alignment = params.alignment;
    return __ret;
}

static D3D12_HEAP_PROPERTIES * STDMETHODCALLTYPE d12mt_device_GetCustomHeapProperties(
        ID3D12Device *iface, D3D12_HEAP_PROPERTIES *__ret, UINT node_mask, D3D12_HEAP_TYPE heap_type )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_device_get_custom_heap_properties_params params;
    NTSTATUS status;

    TRACE( "iface %p, node_mask %#x, heap_type %#x.\n", iface, node_mask, heap_type );

    memset( __ret, 0, sizeof(*__ret) );
    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.node_mask = node_mask;
    params.heap_type = heap_type;
    if ((status = D12MT_CALL( device_get_custom_heap_properties, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        __ret->Type = D3D12_HEAP_TYPE_CUSTOM;
        return __ret;
    }
    memcpy( __ret, params.heap_properties, sizeof(*__ret) );
    return __ret;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateCommittedResource( ID3D12Device *iface,
        const D3D12_HEAP_PROPERTIES *heap_properties, D3D12_HEAP_FLAGS heap_flags,
        const D3D12_RESOURCE_DESC *desc, D3D12_RESOURCE_STATES initial_state,
        const D3D12_CLEAR_VALUE *optimized_clear_value, REFIID riid, void **resource )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_committed_resource_params params;
    NTSTATUS status;

    TRACE( "iface %p, heap_properties %p, heap_flags %#x, desc %p, state %#x, clear %p, riid %s.\n",
           iface, heap_properties, heap_flags, desc, initial_state, optimized_clear_value,
           debugstr_guid(riid) );

    if (!heap_properties || !desc || !resource) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12Resource ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.heap_props_ptr = (UINT64)(UINT_PTR)heap_properties;
    params.heap_flags = heap_flags;
    params.initial_state = initial_state;
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.clear_value_ptr = (UINT64)(UINT_PTR)optimized_clear_value;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_committed_resource, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.resource)
    {
        WARN( "d12mt CreateCommittedResource failed, hr %#x.\n", params.hr );
        return (HRESULT)params.hr;
    }

    if (!(*resource = d12mt_resource_create( params.resource, iface )))
    {
        d12mt_release_handle( params.resource );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateHeap( ID3D12Device *iface,
        const D3D12_HEAP_DESC *desc, REFIID riid, void **heap )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_heap_params params;
    NTSTATUS status;

    TRACE( "iface %p, desc %p, riid %s.\n", iface, desc, debugstr_guid(riid) );

    if (!desc || !heap) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12Heap ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_heap, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.heap)
    {
        WARN( "d12mt CreateHeap failed, hr %#x.\n", params.hr );
        return (HRESULT)params.hr;
    }

    if (!(*heap = d12mt_heap_create( params.heap, desc )))
    {
        d12mt_release_handle( params.heap );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreatePlacedResource( ID3D12Device *iface,
        ID3D12Heap *heap, UINT64 heap_offset, const D3D12_RESOURCE_DESC *desc,
        D3D12_RESOURCE_STATES initial_state, const D3D12_CLEAR_VALUE *optimized_clear_value,
        REFIID riid, void **resource )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_placed_resource_params params;
    NTSTATUS status;

    TRACE( "iface %p, heap %p, offset %I64u, desc %p, state %#x, riid %s.\n",
           iface, heap, heap_offset, desc, initial_state, debugstr_guid(riid) );

    if (!heap || !desc || !resource) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12Resource ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.heap = d12mt_handle_from_heap( heap );
    params.heap_offset = heap_offset;
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.initial_state = initial_state;
    params.clear_value_ptr = (UINT64)(UINT_PTR)optimized_clear_value;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_placed_resource, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.resource)
    {
        WARN( "d12mt CreatePlacedResource failed, hr %#x.\n", params.hr );
        return (HRESULT)params.hr;
    }

    if (!(*resource = d12mt_resource_create( params.resource, iface )))
    {
        d12mt_release_handle( params.resource );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateReservedResource( ID3D12Device *iface,
        const D3D12_RESOURCE_DESC *desc, D3D12_RESOURCE_STATES initial_state,
        const D3D12_CLEAR_VALUE *optimized_clear_value, REFIID riid, void **resource )
{
    if (!resource) return E_POINTER;
    *resource = NULL;
    FIXME( "iface %p stub (d12mt M1a).\n", iface );
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateSharedHandle( ID3D12Device *iface,
        ID3D12DeviceChild *object, const SECURITY_ATTRIBUTES *attributes, DWORD access,
        const WCHAR *name, HANDLE *handle )
{
    struct d12mt_fence_archive_params params;
    ID3D12Fence *fence = NULL;
    UINT64 native;
    HANDLE mapping;
    struct { UINT32 magic, size; BYTE bytes[D12MT_SHARED_FENCE_ARCHIVE_MAX]; } *view;
    if (!handle) return E_POINTER;
    *handle = NULL;
    if (!object || FAILED(ID3D12DeviceChild_QueryInterface(object,
            &IID_ID3D12Fence, (void **)&fence))) return E_NOINTERFACE;
    native = d12mt_handle_from_fence_checked( fence );
    ID3D12Fence_Release( fence );
    if (!native) return E_INVALIDARG;
    memset( &params, 0, sizeof(params) );
    params.object = native;
    params.hr = E_FAIL;
    if (D12MT_CALL( fence_export_archive, &params )) return E_FAIL;
    if (FAILED((HRESULT)params.hr)) return (HRESULT)params.hr;
    mapping = CreateFileMappingW( INVALID_HANDLE_VALUE, attributes, PAGE_READWRITE,
            0, 8 + D12MT_SHARED_FENCE_ARCHIVE_MAX, name );
    if (!mapping) return HRESULT_FROM_WIN32( GetLastError() );
    if (name && GetLastError() == ERROR_ALREADY_EXISTS)
    { CloseHandle(mapping); return DXGI_ERROR_NAME_ALREADY_EXISTS; }
    if (!(view = MapViewOfFile( mapping, FILE_MAP_WRITE, 0, 0, 0 )))
    { HRESULT hr = HRESULT_FROM_WIN32(GetLastError()); CloseHandle(mapping); return hr; }
    view->magic = 0x53465849u;
    view->size = params.size;
    memcpy( view->bytes, params.bytes, params.size );
    UnmapViewOfFile( view );
    *handle = mapping;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_OpenSharedHandle( ID3D12Device *iface,
        HANDLE handle, REFIID riid, void **object )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_fence_archive_params params;
    const struct { UINT32 magic, size; BYTE bytes[D12MT_SHARED_FENCE_ARCHIVE_MAX]; } *view;
    if (!object) return E_POINTER;
    *object = NULL;
    if (!IsEqualGUID(riid, &IID_ID3D12Fence) && !IsEqualGUID(riid, &IID_IUnknown))
        return E_NOINTERFACE;
    if (!(view = MapViewOfFile( handle, FILE_MAP_READ, 0, 0, 0 )))
        return E_INVALIDARG;
    if (view->magic != 0x53465849u || !view->size ||
            view->size > D12MT_SHARED_FENCE_ARCHIVE_MAX)
    { UnmapViewOfFile(view); return E_INVALIDARG; }
    memset( &params, 0, sizeof(params) );
    params.object = device->handle;
    params.size = view->size;
    memcpy( params.bytes, view->bytes, view->size );
    UnmapViewOfFile( view );
    params.hr = E_FAIL;
    if (D12MT_CALL( fence_import_archive, &params )) return E_FAIL;
    if (FAILED((HRESULT)params.hr) || !params.fence) return (HRESULT)params.hr;
    if (!(*object = d12mt_fence_create(params.fence)))
    { d12mt_release_handle(params.fence); return E_OUTOFMEMORY; }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_OpenSharedHandleByName( ID3D12Device *iface,
        const WCHAR *name, DWORD access, HANDLE *handle )
{
    HANDLE h;
    if (!handle) return E_POINTER;
    *handle = NULL;
    if (!name) return E_INVALIDARG;
    h = OpenFileMappingW( access ? access : FILE_MAP_READ, FALSE, name );
    if (!h) return HRESULT_FROM_WIN32( GetLastError() );
    *handle = h;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_MakeResident( ID3D12Device *iface,
        UINT object_count, ID3D12Pageable *const *objects )
{
    TRACE( "iface %p, object_count %u (UMA no-op success).\n", iface, object_count );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_Evict( ID3D12Device *iface,
        UINT object_count, ID3D12Pageable *const *objects )
{
    TRACE( "iface %p, object_count %u (UMA no-op success).\n", iface, object_count );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateFence( ID3D12Device *iface,
        UINT64 initial_value, D3D12_FENCE_FLAGS flags, REFIID riid, void **fence )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_fence_params params;
    NTSTATUS status;

    TRACE( "iface %p, initial_value %I64u, flags %#x, riid %s.\n",
           iface, initial_value, flags, debugstr_guid(riid) );

    if (!fence) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12Fence ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.initial_value = initial_value;
    params.flags = flags;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_fence, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.fence) return (HRESULT)params.hr;

    if (!(*fence = d12mt_fence_create( params.fence )))
    {
        d12mt_release_handle( params.fence );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_GetDeviceRemovedReason( ID3D12Device *iface )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_device_removed_reason_params params = {device->handle, E_FAIL, 0};
    NTSTATUS status;

    TRACE( "iface %p.\n", iface );
    if ((status = D12MT_CALL( device_get_removed_reason, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params.hr;
}

static void STDMETHODCALLTYPE d12mt_device_GetCopyableFootprints( ID3D12Device *iface,
        const D3D12_RESOURCE_DESC *desc, UINT first_sub_resource, UINT sub_resource_count,
        UINT64 base_offset, D3D12_PLACED_SUBRESOURCE_FOOTPRINT *layouts, UINT *row_count,
        UINT64 *row_size, UINT64 *total_bytes )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_get_copyable_footprints_params params;
    NTSTATUS status;

    TRACE( "iface %p, desc %p, first %u, count %u, base_offset %I64u.\n",
           iface, desc, first_sub_resource, sub_resource_count, base_offset );

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.first = first_sub_resource;
    params.count = sub_resource_count;
    params.base_offset = base_offset;
    params.layouts_ptr = (UINT64)(UINT_PTR)layouts;
    params.row_counts_ptr = (UINT64)(UINT_PTR)row_count;
    params.row_sizes_ptr = (UINT64)(UINT_PTR)row_size;
    params.total_ptr = (UINT64)(UINT_PTR)total_bytes;
    if ((status = D12MT_CALL( device_get_copyable_footprints, &params )))
        ERR( "dispatch failed, status %#lx.\n", (long)status );
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateQueryHeap( ID3D12Device *iface,
        const D3D12_QUERY_HEAP_DESC *desc, REFIID riid, void **heap )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_query_heap_params params;
    NTSTATUS status;

    TRACE( "iface %p, desc %p, riid %s.\n", iface, desc, debugstr_guid(riid) );

    if (!desc || !heap) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12QueryHeap ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.type = desc->Type;
    params.count = desc->Count;
    params.node_mask = desc->NodeMask;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_query_heap, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.query_heap)
    {
        WARN( "d12mt CreateQueryHeap failed, hr %#x.\n", params.hr );
        return (HRESULT)params.hr;
    }

    if (!(*heap = d12mt_query_heap_create( params.query_heap )))
    {
        d12mt_release_handle( params.query_heap );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_SetStablePowerState( ID3D12Device *iface, BOOL enable )
{
    TRACE( "iface %p, enable %d (no-op success).\n", iface, enable );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateCommandSignature( ID3D12Device *iface,
        const D3D12_COMMAND_SIGNATURE_DESC *desc, ID3D12RootSignature *root_signature,
        REFIID riid, void **command_signature )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );
    struct d12mt_create_command_signature_params params;
    NTSTATUS status;

    TRACE( "iface %p, desc %p, root_signature %p, riid %s.\n",
           iface, desc, root_signature, debugstr_guid(riid) );

    if (!desc || !command_signature) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12CommandSignature ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.root_signature = d12mt_handle_from_root_signature( root_signature );
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_command_signature, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.command_signature)
    {
        WARN( "d12mt CreateCommandSignature failed, hr %#x.\n", params.hr );
        return (HRESULT)params.hr;
    }

    if (!(*command_signature = d12mt_command_signature_create( params.command_signature )))
    {
        d12mt_release_handle( params.command_signature );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static void STDMETHODCALLTYPE d12mt_device_GetResourceTiling( ID3D12Device *iface,
        ID3D12Resource *resource, UINT *total_tile_count, D3D12_PACKED_MIP_INFO *packed_mip_info,
        D3D12_TILE_SHAPE *standard_tile_shape, UINT *sub_resource_tiling_count,
        UINT first_sub_resource_tiling, D3D12_SUBRESOURCE_TILING *sub_resource_tilings )
{
    FIXME( "iface %p stub (d12mt M1a).\n", iface );
}

static LUID * STDMETHODCALLTYPE d12mt_device_GetAdapterLuid( ID3D12Device *iface, LUID *__ret )
{
    struct d12mt_device *device = impl_from_ID3D12Device( iface );

    TRACE( "iface %p.\n", iface );
    *__ret = device->adapter_luid;
    return __ret;
}

static inline struct d12mt_device *impl_from_ID3D12Device4( ID3D12Device4 *iface )
{
    return CONTAINING_RECORD( (ID3D12Device *)iface, struct d12mt_device, ID3D12Device_iface );
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_CreatePipelineLibrary( ID3D12Device4 *iface,
        const void *blob, SIZE_T blob_size, REFIID iid, void **lib )
{
    FIXME( "iface %p stub (d12mt has no pipeline library cache).\n", iface );
    if (lib) *lib = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_SetEventOnMultipleFenceCompletion( ID3D12Device4 *iface,
        ID3D12Fence *const *fences, const UINT64 *values, UINT fence_count,
        D3D12_MULTIPLE_FENCE_WAIT_FLAGS flags, HANDLE event )
{
    FIXME( "iface %p stub.\n", iface );
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_SetResidencyPriority( ID3D12Device4 *iface,
        UINT object_count, ID3D12Pageable *const *objects, const D3D12_RESIDENCY_PRIORITY *priorities )
{
    TRACE( "iface %p, object_count %u (UMA no-op success).\n", iface, object_count );
    return S_OK;
}

#define PSO_WRAP_STRIDE(T) \
    (((sizeof(struct { D3D12_PIPELINE_STATE_SUBOBJECT_TYPE t_; T d_; }) + sizeof(void *) - 1)) \
     & ~((SIZE_T)sizeof(void *) - 1))

struct pso_rootsig_subobject { D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type; ID3D12RootSignature *rs; };

static SIZE_T pso_stream_subobject_stride( D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type )
{
    switch (type)
    {
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE:      return PSO_WRAP_STRIDE(ID3D12RootSignature *);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_HS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_GS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS:                  return PSO_WRAP_STRIDE(D3D12_SHADER_BYTECODE);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_STREAM_OUTPUT:       return PSO_WRAP_STRIDE(D3D12_STREAM_OUTPUT_DESC);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND:              return PSO_WRAP_STRIDE(D3D12_BLEND_DESC);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK:        return PSO_WRAP_STRIDE(UINT);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER:         return PSO_WRAP_STRIDE(D3D12_RASTERIZER_DESC);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL:      return PSO_WRAP_STRIDE(D3D12_DEPTH_STENCIL_DESC);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL1:     return PSO_WRAP_STRIDE(D3D12_DEPTH_STENCIL_DESC1);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT:       return PSO_WRAP_STRIDE(D3D12_INPUT_LAYOUT_DESC);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_IB_STRIP_CUT_VALUE: return PSO_WRAP_STRIDE(D3D12_INDEX_BUFFER_STRIP_CUT_VALUE);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY: return PSO_WRAP_STRIDE(D3D12_PRIMITIVE_TOPOLOGY_TYPE);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS: return PSO_WRAP_STRIDE(struct D3D12_RT_FORMAT_ARRAY);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT: return PSO_WRAP_STRIDE(DXGI_FORMAT);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC:        return PSO_WRAP_STRIDE(DXGI_SAMPLE_DESC);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_NODE_MASK:          return PSO_WRAP_STRIDE(UINT);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CACHED_PSO:         return PSO_WRAP_STRIDE(D3D12_CACHED_PIPELINE_STATE);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_FLAGS:             return PSO_WRAP_STRIDE(D3D12_PIPELINE_STATE_FLAGS);
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VIEW_INSTANCING:    return PSO_WRAP_STRIDE(D3D12_VIEW_INSTANCING_DESC);
    default: return 0;
    }
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_CreatePipelineState( ID3D12Device4 *iface,
        const D3D12_PIPELINE_STATE_STREAM_DESC *desc, REFIID riid, void **pipeline_state )
{
    struct d12mt_device *device = impl_from_ID3D12Device4( iface );
    struct d12mt_create_pso_stream_params params;
    NTSTATUS status;
    BYTE *copy;
    SIZE_T pos;

    TRACE( "iface %p, desc %p, riid %s.\n", iface, desc, debugstr_guid(riid) );

    if (!pipeline_state) return E_INVALIDARG;
    *pipeline_state = NULL;
    if (!desc || !desc->pPipelineStateSubobjectStream || !desc->SizeInBytes) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12PipelineState ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    if (!(copy = malloc( desc->SizeInBytes ))) return E_OUTOFMEMORY;
    memcpy( copy, desc->pPipelineStateSubobjectStream, desc->SizeInBytes );

    pos = 0;
    while (pos + sizeof(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE) <= desc->SizeInBytes)
    {
        D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type = *(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE *)(copy + pos);
        SIZE_T stride = pso_stream_subobject_stride( type );

        if (type == D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE)
        {
            struct pso_rootsig_subobject *so = (struct pso_rootsig_subobject *)(copy + pos);
            so->rs = (ID3D12RootSignature *)(UINT_PTR)d12mt_handle_from_root_signature( so->rs );
        }
        if (!stride)
        {
            FIXME( "unknown PSO subobject type %u at +%Iu — forwarding remainder unswizzled.\n",
                   type, pos );
            break;
        }
        pos += stride;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.stream_ptr = (UINT64)(UINT_PTR)copy;
    params.stream_size = desc->SizeInBytes;
    params.hr = (UINT32)E_FAIL;
    status = D12MT_CALL( device_create_pipeline_state_stream, &params );
    free( copy );
    if (status)
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.pipeline_state)
    {
        WARN( "d12mt CreatePipelineState(stream) failed, hr %#x.\n", params.hr );
        return (HRESULT)params.hr;
    }

    if (!(*pipeline_state = d12mt_pipeline_state_create( params.pipeline_state )))
    {
        d12mt_release_handle( params.pipeline_state );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_OpenExistingHeapFromAddress( ID3D12Device4 *iface,
        const void *address, REFIID riid, void **heap )
{
    FIXME( "iface %p stub.\n", iface );
    if (heap) *heap = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_OpenExistingHeapFromFileMapping( ID3D12Device4 *iface,
        HANDLE file_mapping, REFIID riid, void **heap )
{
    FIXME( "iface %p stub.\n", iface );
    if (heap) *heap = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_EnqueueMakeResident( ID3D12Device4 *iface,
        D3D12_RESIDENCY_FLAGS flags, UINT num_objects, ID3D12Pageable *const *objects,
        ID3D12Fence *fence, UINT64 fence_value )
{
    TRACE( "iface %p, num_objects %u (UMA no-op; signaling fence).\n", iface, num_objects );
    if (fence) return ID3D12Fence_Signal( fence, fence_value );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_CreateCommandList1( ID3D12Device4 *iface,
        UINT node_mask, D3D12_COMMAND_LIST_TYPE type, D3D12_COMMAND_LIST_FLAGS flags,
        REFIID riid, void **command_list )
{
    struct d12mt_device *device = impl_from_ID3D12Device4( iface );
    struct d12mt_create_command_list1_params params;
    NTSTATUS status;

    TRACE( "iface %p, node_mask %u, type %u, flags %#x, riid %s.\n",
           iface, node_mask, type, flags, debugstr_guid(riid) );

    if (!command_list) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList1 )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList2 )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList3 )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList4 )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList5 )
            && !IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList6 )
            && !IsEqualGUID( riid, &IID_ID3D12CommandList )
            && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.node_mask = node_mask;
    params.type = type;
    params.flags = flags;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( device_create_command_list1, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.list) return (HRESULT)params.hr;

    if (!(*command_list = d12mt_list_create( params.list, type )))
    {
        d12mt_release_handle( params.list );
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_CreateProtectedResourceSession( ID3D12Device4 *iface,
        const D3D12_PROTECTED_RESOURCE_SESSION_DESC *desc, REFIID riid, void **session )
{
    FIXME( "iface %p stub (no protected content on Metal).\n", iface );
    if (session) *session = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_CreateCommittedResource1( ID3D12Device4 *iface,
        const D3D12_HEAP_PROPERTIES *heap_props, D3D12_HEAP_FLAGS heap_flags,
        const D3D12_RESOURCE_DESC *desc, D3D12_RESOURCE_STATES state,
        const D3D12_CLEAR_VALUE *clear, ID3D12ProtectedResourceSession *session,
        REFIID riid, void **resource )
{
    if (session)
    {
        FIXME( "iface %p protected session unsupported.\n", iface );
        if (resource) *resource = NULL;
        return E_NOTIMPL;
    }
    return d12mt_device_CreateCommittedResource( (ID3D12Device *)iface,
            heap_props, heap_flags, desc, state, clear, riid, resource );
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_CreateHeap1( ID3D12Device4 *iface,
        const D3D12_HEAP_DESC *desc, ID3D12ProtectedResourceSession *session,
        REFIID riid, void **heap )
{
    if (session)
    {
        FIXME( "iface %p protected session unsupported.\n", iface );
        if (heap) *heap = NULL;
        return E_NOTIMPL;
    }
    return d12mt_device_CreateHeap( (ID3D12Device *)iface, desc, riid, heap );
}

static HRESULT STDMETHODCALLTYPE d12mt_device4_CreateReservedResource1( ID3D12Device4 *iface,
        const D3D12_RESOURCE_DESC *desc, D3D12_RESOURCE_STATES state,
        const D3D12_CLEAR_VALUE *clear, ID3D12ProtectedResourceSession *session,
        REFIID riid, void **resource )
{
    FIXME( "iface %p stub (reserved/tiled resources not supported by d12mt).\n", iface );
    if (resource) *resource = NULL;
    return E_NOTIMPL;
}

#define DEV4_(fn) (void *)d12mt_device_##fn
#define DEV4X_(fn) (void *)d12mt_device4_##fn

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateLifetimeTracker( ID3D12Device5 *iface,
        ID3D12LifetimeOwner *owner, REFIID riid, void **tracker )
{
    FIXME( "iface %p, owner %p, riid %s — ID3D12Device5::CreateLifetimeTracker not implemented.\n",
           iface, owner, debugstr_guid(riid) );
    if (tracker) *tracker = NULL;
    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d12mt_device_RemoveDevice( ID3D12Device5 *iface )
{
    FIXME( "iface %p — ID3D12Device5::RemoveDevice not implemented.\n", iface );
}

static HRESULT STDMETHODCALLTYPE d12mt_device_EnumerateMetaCommands( ID3D12Device5 *iface,
        UINT *num_meta_commands, D3D12_META_COMMAND_DESC *descs )
{
    TRACE( "iface %p, num_meta_commands %p, descs %p.\n", iface, num_meta_commands, descs );
    if (num_meta_commands) *num_meta_commands = 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_EnumerateMetaCommandParameters( ID3D12Device5 *iface,
        REFGUID command_id, D3D12_META_COMMAND_PARAMETER_STAGE stage, UINT *total_structure_size,
        UINT *parameter_count, D3D12_META_COMMAND_PARAMETER_DESC *parameter_descs )
{
    FIXME( "iface %p, command_id %s — no meta command exists.\n", iface, debugstr_guid(command_id) );
    return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateMetaCommand( ID3D12Device5 *iface,
        REFGUID command_id, UINT node_mask, const void *parameters_data,
        SIZE_T data_size, REFIID riid, void **meta_command )
{
    FIXME( "iface %p, command_id %s — ID3D12Device5::CreateMetaCommand not implemented.\n",
           iface, debugstr_guid(command_id) );
    if (meta_command) *meta_command = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_CreateStateObject( ID3D12Device5 *iface,
        const D3D12_STATE_OBJECT_DESC *desc, REFIID riid, void **state_object )
{
    FIXME( "iface %p, desc %p — ID3D12Device5::CreateStateObject (DXR / work graphs) "
           "not implemented; RaytracingTier and WorkGraphsTier are honestly 0.\n", iface, desc );
    if (state_object) *state_object = NULL;
    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d12mt_device_GetRaytracingAccelerationStructurePrebuildInfo(
        ID3D12Device5 *iface, const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS *desc,
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO *info )
{
    FIXME( "iface %p, desc %p — no raytracing; returning zero sizes.\n", iface, desc );
    if (info)
    {
        info->ResultDataMaxSizeInBytes = 0;
        info->ScratchDataSizeInBytes = 0;
        info->UpdateScratchDataSizeInBytes = 0;
    }
}

static D3D12_DRIVER_MATCHING_IDENTIFIER_STATUS STDMETHODCALLTYPE
d12mt_device_CheckDriverMatchingIdentifier( ID3D12Device5 *iface,
        D3D12_SERIALIZED_DATA_TYPE serialized_data_type,
        const D3D12_SERIALIZED_DATA_DRIVER_MATCHING_IDENTIFIER *identifier )
{
    FIXME( "iface %p — no serialized raytracing data is portable here.\n", iface );
    return D3D12_DRIVER_MATCHING_IDENTIFIER_UNSUPPORTED_TYPE;
}

static HRESULT STDMETHODCALLTYPE d12mt_device_SetBackgroundProcessingMode( ID3D12Device6 *iface,
        D3D12_BACKGROUND_PROCESSING_MODE mode, D3D12_MEASUREMENTS_ACTION action,
        HANDLE event, BOOL *further_measurements_desired )
{
    FIXME( "iface %p, mode %u — ID3D12Device6::SetBackgroundProcessingMode not implemented.\n",
           iface, mode );
    if (further_measurements_desired) *further_measurements_desired = FALSE;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device9_AddToStateObject( ID3D12Device9 *iface,
        const D3D12_STATE_OBJECT_DESC *addition, ID3D12StateObject *old_state,
        REFIID riid, void **new_state )
{
    FIXME( "iface %p: ray tracing state objects are unsupported.\n", iface );
    if (new_state) *new_state = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device9_CreateProtectedResourceSession1( ID3D12Device9 *iface,
        const D3D12_PROTECTED_RESOURCE_SESSION_DESC1 *desc, REFIID riid, void **session )
{
    FIXME( "iface %p: protected resources are unsupported.\n", iface );
    if (session) *session = NULL;
    return E_NOTIMPL;
}

static BOOL d12mt_resource_desc1_to_desc( const D3D12_RESOURCE_DESC1 *in,
        D3D12_RESOURCE_DESC *out )
{
    if (!in || in->SamplerFeedbackMipRegion.Width || in->SamplerFeedbackMipRegion.Height
            || in->SamplerFeedbackMipRegion.Depth) return FALSE;
    out->Dimension = in->Dimension;
    out->Alignment = in->Alignment;
    out->Width = in->Width;
    out->Height = in->Height;
    out->DepthOrArraySize = in->DepthOrArraySize;
    out->MipLevels = in->MipLevels;
    out->Format = in->Format;
    out->SampleDesc = in->SampleDesc;
    out->Layout = in->Layout;
    out->Flags = in->Flags;
    return TRUE;
}

static D3D12_RESOURCE_ALLOCATION_INFO * STDMETHODCALLTYPE d12mt_device9_GetResourceAllocationInfo2(
        ID3D12Device9 *iface, D3D12_RESOURCE_ALLOCATION_INFO *__ret, UINT visible_mask,
        UINT count, const D3D12_RESOURCE_DESC1 *descs,
        D3D12_RESOURCE_ALLOCATION_INFO1 *infos )
{
    D3D12_RESOURCE_DESC *classic = NULL;
    UINT i;

    TRACE( "iface %p, visible_mask %#x, count %u, descs %p.\n",
           iface, visible_mask, count, descs );
    __ret->SizeInBytes = ~(UINT64)0;
    __ret->Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    if (!count || !descs) return __ret;
    if (!(classic = malloc( count * sizeof(*classic) ))) return __ret;
    for (i = 0; i < count; ++i)
        if (!d12mt_resource_desc1_to_desc( &descs[i], &classic[i] ))
        {
            free( classic );
            return __ret;
        }
    d12mt_device4_GetResourceAllocationInfo1( (ID3D12Device4 *)iface, __ret,
            visible_mask, count, classic, infos );
    free( classic );
    return __ret;
}

static HRESULT STDMETHODCALLTYPE d12mt_device9_CreateCommittedResource2( ID3D12Device9 *iface,
        const D3D12_HEAP_PROPERTIES *heap_props, D3D12_HEAP_FLAGS heap_flags,
        const D3D12_RESOURCE_DESC1 *desc, D3D12_RESOURCE_STATES state,
        const D3D12_CLEAR_VALUE *clear, ID3D12ProtectedResourceSession *session,
        REFIID riid, void **resource )
{
    D3D12_RESOURCE_DESC classic;
    TRACE( "iface %p, desc %p, state %#x, riid %s.\n",
           iface, desc, state, debugstr_guid(riid) );
    if (resource) *resource = NULL;
    if (session) return E_NOTIMPL;
    if (!desc) return E_INVALIDARG;
    if (!d12mt_resource_desc1_to_desc( desc, &classic )) return E_NOTIMPL;
    return d12mt_device_CreateCommittedResource( (ID3D12Device *)iface,
            heap_props, heap_flags, &classic, state, clear, riid, resource );
}

static HRESULT STDMETHODCALLTYPE d12mt_device9_CreatePlacedResource1( ID3D12Device9 *iface,
        ID3D12Heap *heap, UINT64 offset, const D3D12_RESOURCE_DESC1 *desc,
        D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE *clear, REFIID riid,
        void **resource )
{
    D3D12_RESOURCE_DESC classic;
    TRACE( "iface %p, heap %p, offset %I64u, desc %p.\n",
           iface, heap, offset, desc );
    if (resource) *resource = NULL;
    if (!desc) return E_INVALIDARG;
    if (!d12mt_resource_desc1_to_desc( desc, &classic )) return E_NOTIMPL;
    return d12mt_device_CreatePlacedResource( (ID3D12Device *)iface, heap, offset,
            &classic, state, clear, riid, resource );
}

static void STDMETHODCALLTYPE d12mt_device9_CreateSamplerFeedbackUnorderedAccessView(
        ID3D12Device9 *iface, ID3D12Resource *target, ID3D12Resource *feedback,
        D3D12_CPU_DESCRIPTOR_HANDLE descriptor )
{
    FIXME( "iface %p: sampler feedback is unsupported.\n", iface );
}

static void STDMETHODCALLTYPE d12mt_device9_GetCopyableFootprints1( ID3D12Device9 *iface,
        const D3D12_RESOURCE_DESC1 *desc, UINT first, UINT count, UINT64 offset,
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT *layouts, UINT *rows,
        UINT64 *row_sizes, UINT64 *total )
{
    D3D12_RESOURCE_DESC classic;
    TRACE( "iface %p, desc %p, first %u, count %u.\n", iface, desc, first, count );
    if (!d12mt_resource_desc1_to_desc( desc, &classic ))
    {
        if (total) *total = ~(UINT64)0;
        return;
    }
    d12mt_device_GetCopyableFootprints( (ID3D12Device *)iface, &classic,
            first, count, offset, layouts, rows, row_sizes, total );
}

static HRESULT STDMETHODCALLTYPE d12mt_device9_CreateShaderCacheSession( ID3D12Device9 *iface,
        const D3D12_SHADER_CACHE_SESSION_DESC *desc, REFIID riid, void **session )
{
    FIXME( "iface %p: shader cache sessions are unsupported.\n", iface );
    if (session) *session = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device9_ShaderCacheControl( ID3D12Device9 *iface,
        D3D12_SHADER_CACHE_KIND_FLAGS kinds, D3D12_SHADER_CACHE_CONTROL_FLAGS control )
{
    FIXME( "iface %p: shader cache control is unsupported.\n", iface );
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_device9_CreateCommandQueue1( ID3D12Device9 *iface,
        const D3D12_COMMAND_QUEUE_DESC *desc, REFIID creator_id, REFIID riid,
        void **queue )
{
    TRACE( "iface %p, desc %p, creator_id %s.\n", iface, desc, debugstr_guid(creator_id) );
    return d12mt_device_CreateCommandQueue( (ID3D12Device *)iface, desc, riid, queue );
}

C_ASSERT( offsetof(ID3D12Device9Vtbl, GetResourceAllocationInfo1) == 56 * sizeof(void *) );
C_ASSERT( offsetof(ID3D12Device9Vtbl, SetBackgroundProcessingMode) == 65 * sizeof(void *) );
C_ASSERT( offsetof(ID3D12Device9Vtbl, CreateCommandQueue1) == 75 * sizeof(void *) );
C_ASSERT( sizeof(D3D12_RESOURCE_ALLOCATION_INFO1) == 24 );
static const ID3D12Device9Vtbl d12mt_device9_vtbl =
{
    DEV4_(QueryInterface),
    DEV4_(AddRef),
    DEV4_(Release),
    DEV4_(GetPrivateData),
    DEV4_(SetPrivateData),
    DEV4_(SetPrivateDataInterface),
    DEV4_(SetName),
    DEV4_(GetNodeCount),
    DEV4_(CreateCommandQueue),
    DEV4_(CreateCommandAllocator),
    DEV4_(CreateGraphicsPipelineState),
    DEV4_(CreateComputePipelineState),
    DEV4_(CreateCommandList),
    DEV4_(CheckFeatureSupport),
    DEV4_(CreateDescriptorHeap),
    DEV4_(GetDescriptorHandleIncrementSize),
    DEV4_(CreateRootSignature),
    DEV4_(CreateConstantBufferView),
    DEV4_(CreateShaderResourceView),
    DEV4_(CreateUnorderedAccessView),
    DEV4_(CreateRenderTargetView),
    DEV4_(CreateDepthStencilView),
    DEV4_(CreateSampler),
    DEV4_(CopyDescriptors),
    DEV4_(CopyDescriptorsSimple),
    DEV4_(GetResourceAllocationInfo),
    DEV4_(GetCustomHeapProperties),
    DEV4_(CreateCommittedResource),
    DEV4_(CreateHeap),
    DEV4_(CreatePlacedResource),
    DEV4_(CreateReservedResource),
    DEV4_(CreateSharedHandle),
    DEV4_(OpenSharedHandle),
    DEV4_(OpenSharedHandleByName),
    DEV4_(MakeResident),
    DEV4_(Evict),
    DEV4_(CreateFence),
    DEV4_(GetDeviceRemovedReason),
    DEV4_(GetCopyableFootprints),
    DEV4_(CreateQueryHeap),
    DEV4_(SetStablePowerState),
    DEV4_(CreateCommandSignature),
    DEV4_(GetResourceTiling),
    DEV4_(GetAdapterLuid),
    DEV4X_(CreatePipelineLibrary),
    DEV4X_(SetEventOnMultipleFenceCompletion),
    DEV4X_(SetResidencyPriority),
    DEV4X_(CreatePipelineState),
    DEV4X_(OpenExistingHeapFromAddress),
    DEV4X_(OpenExistingHeapFromFileMapping),
    DEV4X_(EnqueueMakeResident),
    DEV4X_(CreateCommandList1),
    DEV4X_(CreateProtectedResourceSession),
    DEV4X_(CreateCommittedResource1),
    DEV4X_(CreateHeap1),
    DEV4X_(CreateReservedResource1),
    .GetResourceAllocationInfo1 = DEV4X_(GetResourceAllocationInfo1),
    DEV4_(CreateLifetimeTracker),
    DEV4_(RemoveDevice),
    DEV4_(EnumerateMetaCommands),
    DEV4_(EnumerateMetaCommandParameters),
    DEV4_(CreateMetaCommand),
    DEV4_(CreateStateObject),
    DEV4_(GetRaytracingAccelerationStructurePrebuildInfo),
    DEV4_(CheckDriverMatchingIdentifier),
    .SetBackgroundProcessingMode = DEV4_(SetBackgroundProcessingMode),
    d12mt_device9_AddToStateObject,
    d12mt_device9_CreateProtectedResourceSession1,
    d12mt_device9_GetResourceAllocationInfo2,
    d12mt_device9_CreateCommittedResource2,
    d12mt_device9_CreatePlacedResource1,
    d12mt_device9_CreateSamplerFeedbackUnorderedAccessView,
    d12mt_device9_GetCopyableFootprints1,
    d12mt_device9_CreateShaderCacheSession,
    d12mt_device9_ShaderCacheControl,
    .CreateCommandQueue1 = d12mt_device9_CreateCommandQueue1,
};

#undef DEV4_
#undef DEV4X_

static const ID3D12DeviceVtbl d12mt_device_vtbl =
{
    d12mt_device_QueryInterface,
    d12mt_device_AddRef,
    d12mt_device_Release,
    d12mt_device_GetPrivateData,
    d12mt_device_SetPrivateData,
    d12mt_device_SetPrivateDataInterface,
    d12mt_device_SetName,
    d12mt_device_GetNodeCount,
    d12mt_device_CreateCommandQueue,
    d12mt_device_CreateCommandAllocator,
    d12mt_device_CreateGraphicsPipelineState,
    d12mt_device_CreateComputePipelineState,
    d12mt_device_CreateCommandList,
    d12mt_device_CheckFeatureSupport,
    d12mt_device_CreateDescriptorHeap,
    d12mt_device_GetDescriptorHandleIncrementSize,
    d12mt_device_CreateRootSignature,
    d12mt_device_CreateConstantBufferView,
    d12mt_device_CreateShaderResourceView,
    d12mt_device_CreateUnorderedAccessView,
    d12mt_device_CreateRenderTargetView,
    d12mt_device_CreateDepthStencilView,
    d12mt_device_CreateSampler,
    d12mt_device_CopyDescriptors,
    d12mt_device_CopyDescriptorsSimple,
    d12mt_device_GetResourceAllocationInfo,
    d12mt_device_GetCustomHeapProperties,
    d12mt_device_CreateCommittedResource,
    d12mt_device_CreateHeap,
    d12mt_device_CreatePlacedResource,
    d12mt_device_CreateReservedResource,
    d12mt_device_CreateSharedHandle,
    d12mt_device_OpenSharedHandle,
    d12mt_device_OpenSharedHandleByName,
    d12mt_device_MakeResident,
    d12mt_device_Evict,
    d12mt_device_CreateFence,
    d12mt_device_GetDeviceRemovedReason,
    d12mt_device_GetCopyableFootprints,
    d12mt_device_CreateQueryHeap,
    d12mt_device_SetStablePowerState,
    d12mt_device_CreateCommandSignature,
    d12mt_device_GetResourceTiling,
    d12mt_device_GetAdapterLuid,
};

BOOL igamecx_d12mt_try_create_device( IUnknown *adapter, D3D_FEATURE_LEVEL minimum_feature_level,
                                      REFIID iid, void **device, HRESULT *hr )
{
    struct d12mt_create_device_params params;
    struct d12mt_get_adapter_luid_params native_luid;
    struct d12mt_device *object;
    struct wine_dxgi_adapter_info adapter_info, default_info;
    IWineDXGIAdapter *wine_adapter = NULL, *default_wine_adapter = NULL;
    IDXGIFactory4 *factory = NULL;
    IDXGIAdapter *default_adapter = NULL;
    NTSTATUS status;

    if (!d12mt_backend_requested()) return FALSE;

    if (FAILED( *hr = CreateDXGIFactory2( 0, &IID_IDXGIFactory4, (void **)&factory ) )
            || FAILED( *hr = IDXGIFactory4_EnumAdapters( factory, 0, &default_adapter ) )
            || FAILED( *hr = IDXGIAdapter_QueryInterface( default_adapter,
                    &IID_IWineDXGIAdapter, (void **)&default_wine_adapter ) )
            || FAILED( *hr = IWineDXGIAdapter_get_adapter_info( default_wine_adapter,
                    &default_info ) ))
        goto adapter_done;

    if (adapter)
    {
        if (FAILED( *hr = IUnknown_QueryInterface( adapter, &IID_IWineDXGIAdapter,
                (void **)&wine_adapter ) )
                || FAILED( *hr = IWineDXGIAdapter_get_adapter_info( wine_adapter,
                        &adapter_info ) ))
            goto adapter_done;
        if (adapter_info.luid.LowPart != default_info.luid.LowPart
                || adapter_info.luid.HighPart != default_info.luid.HighPart)
        {
            WARN( "d12mt cannot select non-default adapter LUID %08lx:%08lx; "
                    "default is %08lx:%08lx.\n", adapter_info.luid.HighPart,
                    adapter_info.luid.LowPart, default_info.luid.HighPart,
                    default_info.luid.LowPart );
            *hr = DXGI_ERROR_UNSUPPORTED;
            goto adapter_done;
        }
    }
    else adapter_info = default_info;

    *hr = S_OK;

adapter_done:
    if (wine_adapter) IWineDXGIAdapter_Release( wine_adapter );
    if (default_wine_adapter) IWineDXGIAdapter_Release( default_wine_adapter );
    if (default_adapter) IDXGIAdapter_Release( default_adapter );
    if (factory) IDXGIFactory4_Release( factory );
    if (FAILED( *hr )) return TRUE;

    if (!d12mt_unixlib_ready())
    {
        ERR( "d12mt backend selected but unixlib unavailable (see errors above).\n" );
        *hr = E_FAIL;
        return TRUE;
    }

    if (!IsEqualGUID( iid, &IID_ID3D12Device ) && !IsEqualGUID( iid, &IID_ID3D12Device1 )
            && !IsEqualGUID( iid, &IID_ID3D12Device2 ) && !IsEqualGUID( iid, &IID_ID3D12Device3 )
            && !IsEqualGUID( iid, &IID_ID3D12Device4 ) && !IsEqualGUID( iid, &IID_IUnknown ))
    {
        FIXME( "unsupported iid %s (d12mt exposes ID3D12Device..Device6).\n", debugstr_guid(iid) );
        *hr = E_NOINTERFACE;
        return TRUE;
    }

    memset( &params, 0, sizeof(params) );
    params.minimum_feature_level = minimum_feature_level;
    params.hr = (UINT32)E_FAIL;

    if ((status = D12MT_CALL( create_device, &params )))
    {
        ERR( "create_device dispatch failed, status %#lx.\n", (long)status );
        *hr = E_FAIL;
        return TRUE;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.device)
    {
        ERR_(winediag)( "iGameCX d12mt: native D3D12CreateDevice failed, hr %#x.\n", params.hr );
        *hr = (HRESULT)params.hr;
        return TRUE;
    }

    memset( &native_luid, 0, sizeof(native_luid) );
    native_luid.device = params.device;
    if ((status = D12MT_CALL( device_get_adapter_luid, &native_luid ))
            || (DWORD)native_luid.low != adapter_info.luid.LowPart
            || native_luid.high != adapter_info.luid.HighPart)
    {
        ERR( "native Metal device LUID %08x:%08x does not match selected DXGI LUID %08lx:%08lx.\n",
                native_luid.high, native_luid.low, adapter_info.luid.HighPart,
                adapter_info.luid.LowPart );
        d12mt_release_handle( params.device );
        *hr = DXGI_ERROR_UNSUPPORTED;
        return TRUE;
    }

    if (!device)
    {
        d12mt_release_handle( params.device );
        *hr = S_FALSE;
        return TRUE;
    }

    if (!(object = calloc( 1, sizeof(*object) )))
    {
        d12mt_release_handle( params.device );
        *hr = E_OUTOFMEMORY;
        return TRUE;
    }
    object->ID3D12Device_iface.lpVtbl = (const ID3D12DeviceVtbl *)&d12mt_device9_vtbl;
    object->refcount = 1;
    object->handle = params.device;
    {
        struct d12mt_sparse_available_params admission = {params.device, E_FAIL, 0};
        if ((status = D12MT_CALL(sparse_available, &admission))) {
            d12mt_release_handle(params.device); free(object); *hr = E_FAIL;
            return TRUE;
        }
        object->sparse_admitted = SUCCEEDED((HRESULT)admission.hr);
    }
    object->adapter_luid = adapter_info.luid;
    memcpy( object->descriptor_increments, params.descriptor_increments,
            sizeof(object->descriptor_increments) );

    ERR_(winediag)( "iGameCX d12mt: device created (proxy %p, native %#I64x, incr %u/%u/%u/%u).\n",
                    object, params.device, params.descriptor_increments[0],
                    params.descriptor_increments[1], params.descriptor_increments[2],
                    params.descriptor_increments[3] );
    *device = &object->ID3D12Device_iface;
    *hr = S_OK;
    return TRUE;
}

BOOL igamecx_d12mt_serialize_root_signature( const D3D12_ROOT_SIGNATURE_DESC *desc,
                                             D3D_ROOT_SIGNATURE_VERSION version,
                                             ID3DBlob **blob, ID3DBlob **error_blob, HRESULT *hr )
{
    struct d12mt_serialize_root_signature_params params;
    ID3DBlob *object;
    NTSTATUS status;

    if (!d12mt_backend_requested()) return FALSE;

    TRACE( "desc %p, version %#x, blob %p, error_blob %p (d12mt native serializer).\n",
           desc, version, blob, error_blob );

    if (error_blob) *error_blob = NULL;
    if (!desc || !blob) { *hr = E_INVALIDARG; return TRUE; }

    if (!d12mt_unixlib_ready())
    {
        ERR( "d12mt backend selected but unixlib unavailable.\n" );
        *hr = E_FAIL;
        return TRUE;
    }

    memset( &params, 0, sizeof(params) );
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.version = version;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( serialize_root_signature, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        *hr = E_FAIL;
        return TRUE;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.blob)
    {
        WARN( "d12mt SerializeRootSignature failed, hr %#x.\n", params.hr );
        *hr = (HRESULT)params.hr;
        return TRUE;
    }

    if (!(object = d12mt_blob_create( params.blob, (void *)(UINT_PTR)params.data,
                                      (SIZE_T)params.size )))
    {
        d12mt_release_handle( params.blob );
        *hr = E_OUTOFMEMORY;
        return TRUE;
    }
    *blob = object;
    *hr = S_OK;
    return TRUE;
}

static HRESULT WINAPI d12mt_bridge_box_queue( UINT64 native_handle,
        const D3D12_COMMAND_QUEUE_DESC *desc, ID3D12CommandQueue **out )
{
    ID3D12CommandQueue *queue;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!native_handle || !desc) return E_INVALIDARG;

    if (!d12mt_unixlib_ready())
    {
        ERR( "d12mt bridge: unixlib unavailable — cannot box the FE queue.\n" );
        return E_FAIL;
    }
    if (!(queue = d12mt_queue_create( native_handle, desc, NULL )))
        return E_OUTOFMEMORY;
    *out = queue;
    return S_OK;
}

static HRESULT WINAPI d12mt_bridge_unbox_resource( ID3D12Resource *proxy, UINT64 *out_handle )
{
    if (!out_handle) return E_POINTER;
    *out_handle = 0;
    if (!proxy) return E_INVALIDARG;
    *out_handle = d12mt_resource_unbox_tagged( proxy );
    return *out_handle ? S_OK : E_INVALIDARG;
}

static const struct igamecx_d12mt_proxy_bridge_v1 d12mt_bridge_v1 =
{
    d12mt_bridge_box_queue,
    d12mt_bridge_unbox_resource,
};

HRESULT WINAPI igamecx_d12mt_get_proxy_bridge( UINT abi_version, void *out )
{
    if (!out) return E_POINTER;
    if (abi_version != IGAMECX_D12MT_BRIDGE_ABI_V1)
    {
        ERR( "d12mt bridge: unsupported ABI version %u (have %u).\n",
             abi_version, IGAMECX_D12MT_BRIDGE_ABI_V1 );
        return E_NOINTERFACE;
    }
    *(struct igamecx_d12mt_proxy_bridge_v1 *)out = d12mt_bridge_v1;
    return S_OK;
}
