#define COBJMACROS

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "d12mt_proxy_private.h"
#include "dxgi1_5.h"

#include "wine/debug.h"
#include "wine/list.h"
#include "igx_covered_window.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d12);

#define D12MT_STATUS_DRAWABLE_UNAVAILABLE ((HRESULT)0x0D12A001L)
#define D12MT_STATUS_SURFACE_CHANGED      ((HRESULT)0x0D12A002L)

#ifndef DXGI_STATUS_OCCLUDED
#define DXGI_STATUS_OCCLUDED ((HRESULT)0x087A0001L)
#endif

#define D12MT_MAX_BACKBUFFERS 3
#define D12MT_NS_PER_60HZ_FRAME 16666667ull

struct d12mt_dxgi_swapchain
{
    IDXGISwapChain3 IDXGISwapChain3_iface;
    LONG refcount;
    UINT64 handle;
    ID3D12CommandQueue *queue;
    IUnknown *factory;
    HWND window;
    DXGI_SWAP_CHAIN_DESC1 desc;
    ID3D12Resource *buffers[D12MT_MAX_BACKBUFFERS];
    UINT buffer_count;
    UINT maximum_frame_latency;
    UINT64 latency_control;
    HANDLE frame_latency_semaphore;
    HANDLE frame_latency_thread;
    UINT64 present_total;
    UINT64 present_test;
    UINT64 present_real;
    UINT32 present_flags_seen;
    UINT32 present_sync_seen;
    UINT last_present_count;
    LARGE_INTEGER last_present_time;
    UINT source_width, source_height;
    struct list private_data;
    CRITICAL_SECTION fs_cs;
    LONG in_set_fullscreen;
    BOOL fullscreen;
    IDXGIOutput *target;
    struct covered_window *covered;
    HANDLE window_thread;
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC fullscreen_desc;
};

static DWORD WINAPI d12mt_frame_latency_relay( void *arg )
{
    struct d12mt_dxgi_swapchain *sc = arg;
    for (;;)
    {
        struct d12mt_swapchain_latency_params params = { sc->latency_control, 1000, E_FAIL };
        if (D12MT_CALL( swapchain_latency_wait, &params )) break;
        if ((HRESULT)params.hr == S_FALSE) continue;
        if (FAILED((HRESULT)params.hr)) break;
        if (!ReleaseSemaphore( sc->frame_latency_semaphore, 1, NULL ))
        {
            ERR( "failed to release frame latency semaphore, error %lu.\n", GetLastError() );
            break;
        }
    }
    return 0;
}

static BOOL d12mt_present_census_on(void)
{
    static int on = -1;
    if (on < 0)
    {
        const char *e = getenv( "D12MT_PRESENT_CENSUS" );
        on = (e && e[0] == '1') ? 1 : 0;
    }
    return on == 1;
}

static void d12mt_present_census_emit( struct d12mt_dxgi_swapchain *sc, const char *why )
{
    ERR( "d12mt present census (%s): total=%s test=%s real=%s flags_seen=%#x sync_seen=%#x\n",
         why, wine_dbgstr_longlong(sc->present_total), wine_dbgstr_longlong(sc->present_test),
         wine_dbgstr_longlong(sc->present_real), sc->present_flags_seen, sc->present_sync_seen );
}

static inline struct d12mt_dxgi_swapchain *impl_from_IDXGISwapChain3( IDXGISwapChain3 *iface )
{
    return CONTAINING_RECORD( iface, struct d12mt_dxgi_swapchain, IDXGISwapChain3_iface );
}

static HRESULT swapchain_fetch_buffers( struct d12mt_dxgi_swapchain *sc )
{
    UINT i;
    for (i = 0; i < sc->buffer_count; i++)
    {
        struct d12mt_swapchain_get_buffer_params params;
        ID3D12Device *device = NULL;
        NTSTATUS status;

        memset( &params, 0, sizeof(params) );
        params.swapchain = sc->handle;
        params.index = i;
        params.hr = (UINT32)E_FAIL;
        if ((status = D12MT_CALL( swapchain_get_buffer, &params )))
        {
            ERR( "get_buffer dispatch failed, status %#lx.\n", (long)status );
            return E_FAIL;
        }
        if (FAILED( (HRESULT)params.hr ) || !params.resource)
        {
            ERR( "d12mt get_buffer(%u) failed, hr %#x.\n", i, params.hr );
            return (HRESULT)params.hr;
        }
        ID3D12CommandQueue_GetDevice( sc->queue, &IID_ID3D12Device, (void **)&device );
        sc->buffers[i] = d12mt_resource_create( params.resource, device );
        if (device) ID3D12Device_Release( device );
        if (!sc->buffers[i])
        {
            struct d12mt_release_params rel = { params.resource, 0, 0 };
            D12MT_CALL( release, &rel );
            return E_OUTOFMEMORY;
        }
    }
    return S_OK;
}

static void swapchain_release_buffers( struct d12mt_dxgi_swapchain *sc )
{
    UINT i;
    for (i = 0; i < sc->buffer_count; i++)
    {
        if (sc->buffers[i]) ID3D12Resource_Release( sc->buffers[i] );
        sc->buffers[i] = NULL;
    }
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_QueryInterface( IDXGISwapChain3 *iface,
        REFIID riid, void **object )
{
    TRACE( "iface %p, riid %s, object %p.\n", iface, debugstr_guid(riid), object );

    if (!object) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IDXGISwapChain4 )
            || IsEqualGUID( riid, &IID_IDXGISwapChain3 )
            || IsEqualGUID( riid, &IID_IDXGISwapChain2 )
            || IsEqualGUID( riid, &IID_IDXGISwapChain1 )
            || IsEqualGUID( riid, &IID_IDXGISwapChain )
            || IsEqualGUID( riid, &IID_IDXGIDeviceSubObject )
            || IsEqualGUID( riid, &IID_IDXGIObject )
            || IsEqualGUID( riid, &IID_IUnknown ))
    {
        IDXGISwapChain3_AddRef( iface );
        *object = iface;
        return S_OK;
    }
    FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d12mt_dxgisc_AddRef( IDXGISwapChain3 *iface )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    return InterlockedIncrement( &sc->refcount );
}

static void private_data_free( struct d12mt_dxgi_swapchain *sc );

static ULONG STDMETHODCALLTYPE d12mt_dxgisc_Release( IDXGISwapChain3 *iface )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    ULONG refcount = InterlockedDecrement( &sc->refcount );

    TRACE( "%p decreasing refcount to %lu.\n", sc, (unsigned long)refcount );
    if (!refcount)
    {
        struct d12mt_swapchain_destroy_params params;
        if (sc->fullscreen)
        {
            InterlockedExchange( &sc->refcount, 0x40000000 );
            IDXGISwapChain3_SetFullscreenState( iface, FALSE, NULL );
        }
        if (sc->latency_control)
        {
            struct d12mt_swapchain_latency_params ctl = { sc->latency_control, 0, E_FAIL };
            D12MT_CALL( swapchain_latency_cancel, &ctl );
            if (sc->frame_latency_thread)
                WaitForSingleObject( sc->frame_latency_thread, INFINITE );
        }
        if (d12mt_present_census_on()) d12mt_present_census_emit( sc, "final" );
        swapchain_release_buffers( sc );
        params.swapchain = sc->handle;
        D12MT_CALL( swapchain_destroy, &params );
        if (sc->frame_latency_thread) CloseHandle( sc->frame_latency_thread );
        if (sc->frame_latency_semaphore) CloseHandle( sc->frame_latency_semaphore );
        if (sc->target) IDXGIOutput_Release( sc->target );
        if (sc->window_thread) CloseHandle( sc->window_thread );
        covered_window_release( sc->covered );
        DeleteCriticalSection( &sc->fs_cs );
        private_data_free( sc );
        if (sc->queue) ID3D12CommandQueue_Release( sc->queue );
        if (sc->factory) IUnknown_Release( sc->factory );
        free( sc );
    }
    return refcount;
}

struct swapchain_private_data
{
    struct list entry;
    GUID guid;
    IUnknown *object;
    UINT size;
    BYTE data[1];
};

static struct swapchain_private_data *private_data_find( struct d12mt_dxgi_swapchain *sc, REFGUID guid )
{
    struct swapchain_private_data *entry;
    LIST_FOR_EACH_ENTRY( entry, &sc->private_data, struct swapchain_private_data, entry )
        if (IsEqualGUID( &entry->guid, guid )) return entry;
    return NULL;
}

static void private_data_remove( struct swapchain_private_data *entry )
{
    list_remove( &entry->entry );
    if (entry->object) IUnknown_Release( entry->object );
    free( entry );
}

static void private_data_free( struct d12mt_dxgi_swapchain *sc )
{
    while (!list_empty( &sc->private_data ))
        private_data_remove( LIST_ENTRY( list_head( &sc->private_data ), struct swapchain_private_data, entry ) );
}

static HRESULT private_data_set( struct d12mt_dxgi_swapchain *sc, REFGUID guid, UINT size, const void *data,
        IUnknown *object )
{
    struct swapchain_private_data *entry, *old;

    EnterCriticalSection( &sc->fs_cs );
    old = private_data_find( sc, guid );
    if (!data && !object)
    {
        if (old) private_data_remove( old );
        LeaveCriticalSection( &sc->fs_cs );
        return old ? S_OK : S_FALSE;
    }
    if (!(entry = calloc( 1, FIELD_OFFSET( struct swapchain_private_data, data ) + size )))
    {
        LeaveCriticalSection( &sc->fs_cs );
        return E_OUTOFMEMORY;
    }
    entry->guid = *guid;
    entry->size = size;
    if (object)
    {
        entry->object = object;
        IUnknown_AddRef( object );
    }
    else memcpy( entry->data, data, size );
    if (old) private_data_remove( old );
    list_add_tail( &sc->private_data, &entry->entry );
    LeaveCriticalSection( &sc->fs_cs );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_SetPrivateData( IDXGISwapChain3 *iface,
        REFGUID guid, UINT data_size, const void *data )
{
    TRACE( "iface %p, guid %s, size %u.\n", iface, debugstr_guid(guid), data_size );
    return private_data_set( impl_from_IDXGISwapChain3( iface ), guid, data ? data_size : 0, data, NULL );
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_SetPrivateDataInterface( IDXGISwapChain3 *iface,
        REFGUID guid, const IUnknown *data )
{
    TRACE( "iface %p, guid %s.\n", iface, debugstr_guid(guid) );
    return private_data_set( impl_from_IDXGISwapChain3( iface ), guid, data ? sizeof(data) : 0, NULL,
                             (IUnknown *)data );
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetPrivateData( IDXGISwapChain3 *iface,
        REFGUID guid, UINT *data_size, void *data )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    struct swapchain_private_data *entry;
    HRESULT hr = S_OK;

    TRACE( "iface %p, guid %s.\n", iface, debugstr_guid(guid) );
    if (!data_size) return E_INVALIDARG;
    EnterCriticalSection( &sc->fs_cs );
    if (!(entry = private_data_find( sc, guid )))
    {
        *data_size = 0;
        hr = DXGI_ERROR_NOT_FOUND;
    }
    else if (!data) *data_size = entry->size;
    else if (*data_size < entry->size)
    {
        *data_size = entry->size;
        hr = DXGI_ERROR_MORE_DATA;
    }
    else
    {
        *data_size = entry->size;
        if (entry->object)
        {
            IUnknown_AddRef( entry->object );
            *(IUnknown **)data = entry->object;
        }
        else memcpy( data, entry->data, entry->size );
    }
    LeaveCriticalSection( &sc->fs_cs );
    return hr;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetParent( IDXGISwapChain3 *iface,
        REFIID riid, void **parent )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    TRACE( "iface %p, riid %s.\n", iface, debugstr_guid(riid) );
    if (!parent) return E_POINTER;
    *parent = NULL;
    if (!sc->factory) return E_NOINTERFACE;
    return IUnknown_QueryInterface( sc->factory, riid, parent );
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetDevice( IDXGISwapChain3 *iface,
        REFIID riid, void **device )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    TRACE( "iface %p, riid %s.\n", iface, debugstr_guid(riid) );
    if (!device) return E_POINTER;
    return ID3D12CommandQueue_QueryInterface( sc->queue, riid, device );
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_Present( IDXGISwapChain3 *iface,
        UINT sync_interval, UINT flags )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    struct d12mt_swapchain_present_params params;
    NTSTATUS status;
    int attempt;

    TRACE( "iface %p, sync_interval %u, flags %#x.\n", iface, sync_interval, flags );

    if (d12mt_present_census_on())
    {
        sc->present_total++;
        sc->present_flags_seen |= flags;
        if (sync_interval < 32) sc->present_sync_seen |= (1u << sync_interval);
        if (!(sc->present_total & 0xFFF))
            d12mt_present_census_emit( sc, "every 4096" );
    }

    if (flags & DXGI_PRESENT_TEST)
    {
        if (d12mt_present_census_on()) sc->present_test++;
        return S_OK;
    }
    if (d12mt_present_census_on()) sc->present_real++;

    for (attempt = 0; attempt < 4; attempt++)
    {
        memset( &params, 0, sizeof(params) );
        params.swapchain = sc->handle;
        params.minimum_display_duration_ns = (uint64_t)sync_interval * D12MT_NS_PER_60HZ_FRAME;
        params.flags = 0;
        params.hr = (UINT32)E_FAIL;
        params.source_width = sc->source_width;
        params.source_height = sc->source_height;
        if ((status = D12MT_CALL( swapchain_present, &params )))
        {
            ERR( "present dispatch failed, status %#lx.\n", (long)status );
            return E_FAIL;
        }

        if ((HRESULT)params.hr == D12MT_STATUS_DRAWABLE_UNAVAILABLE)
        {
            TRACE( "drawable unavailable (attempt %d).\n", attempt );
            continue;
        }
        if ((HRESULT)params.hr == D12MT_STATUS_SURFACE_CHANGED)
        {
            ERR( "d12mt SURFACE_CHANGED — layer drawableSize != swapchain %ux%u.\n",
                 sc->desc.Width, sc->desc.Height );
            return DXGI_ERROR_INVALID_CALL;
        }
        if (SUCCEEDED((HRESULT)params.hr))
        {
            sc->last_present_count++;
            QueryPerformanceCounter( &sc->last_present_time );
        }
        return (HRESULT)params.hr;
    }
    {
        static LONG reported;
        if (!InterlockedCompareExchange( &reported, 1, 0 ))
            ERR( "iGameCX P6-193: drawable unavailable after %d retries — returning "
                 "DXGI_STATUS_OCCLUDED to the title. If graphics go quiet after this line, "
                 "the title parked its renderer because WE said occluded.\n", attempt );
        else
            WARN( "drawable unavailable after retries — reporting occluded.\n" );
    }
    return DXGI_STATUS_OCCLUDED;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetBuffer( IDXGISwapChain3 *iface,
        UINT buffer_idx, REFIID riid, void **surface )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );

    TRACE( "iface %p, buffer_idx %u, riid %s.\n", iface, buffer_idx, debugstr_guid(riid) );

    if (!surface) return E_POINTER;
    *surface = NULL;
    if (buffer_idx >= sc->buffer_count || !sc->buffers[buffer_idx]) return DXGI_ERROR_INVALID_CALL;
    if (!IsEqualGUID( riid, &IID_ID3D12Resource ) && !IsEqualGUID( riid, &IID_IUnknown ))
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }
    ID3D12Resource_AddRef( sc->buffers[buffer_idx] );
    *surface = sc->buffers[buffer_idx];
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_SetFullscreenState( IDXGISwapChain3 *iface,
        BOOL fullscreen, IDXGIOutput *target )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    DXGI_OUTPUT_DESC output_desc;
    HRESULT hr;

    TRACE( "iface %p, fullscreen %d, target %p.\n", iface, fullscreen, target );

    if (!fullscreen && target) return DXGI_ERROR_INVALID_CALL;
    if (fullscreen && !IsWindow( sc->window )) return DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;

    if (InterlockedExchange( &sc->in_set_fullscreen, 1 ))
    {
        WARN( "nested call.\n" );
        return sc->fullscreen == !!fullscreen ? S_OK : DXGI_STATUS_MODE_CHANGE_IN_PROGRESS;
    }

    if (fullscreen)
    {
        hr = S_OK;
        if (target) IDXGIOutput_AddRef( target );
        else hr = IDXGISwapChain3_GetContainingOutput( iface, &target );
        if (!target)
        {
            WARN( "no output for the window, hr %#lx.\n", (long)hr );
            InterlockedExchange( &sc->in_set_fullscreen, 0 );
            return hr;
        }
        if (SUCCEEDED(hr = IDXGIOutput_GetDesc( target, &output_desc )))
            hr = covered_window_change( sc->covered, &sc->window_thread, TRUE, &output_desc.DesktopCoordinates );
        if (FAILED(hr))
        {
            WARN( "cannot go fullscreen, hr %#lx.\n", (long)hr );
            IDXGIOutput_Release( target );
            InterlockedExchange( &sc->in_set_fullscreen, 0 );
            return DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;
        }
    }
    else if (sc->fullscreen && IsWindow( sc->window ) && FAILED(hr = covered_window_change( sc->covered, &sc->window_thread, FALSE, NULL )))
    {
        InterlockedExchange( &sc->in_set_fullscreen, 0 );
        return DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;
    }

    EnterCriticalSection( &sc->fs_cs );
    sc->fullscreen = !!fullscreen;
    sc->fullscreen_desc.Windowed = !fullscreen;
    if (sc->target) IDXGIOutput_Release( sc->target );
    sc->target = fullscreen ? target : NULL;
    LeaveCriticalSection( &sc->fs_cs );
    InterlockedExchange( &sc->in_set_fullscreen, 0 );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetFullscreenState( IDXGISwapChain3 *iface,
        BOOL *fullscreen, IDXGIOutput **target )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );

    TRACE( "iface %p, fullscreen %p, target %p.\n", iface, fullscreen, target );
    EnterCriticalSection( &sc->fs_cs );
    if (fullscreen) *fullscreen = sc->fullscreen;
    if (target && (*target = sc->target)) IDXGIOutput_AddRef( *target );
    LeaveCriticalSection( &sc->fs_cs );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetDesc( IDXGISwapChain3 *iface,
        DXGI_SWAP_CHAIN_DESC *desc )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );

    TRACE( "iface %p, desc %p.\n", iface, desc );
    if (!desc) return E_INVALIDARG;
    memset( desc, 0, sizeof(*desc) );
    desc->BufferDesc.Width = sc->desc.Width;
    desc->BufferDesc.Height = sc->desc.Height;
    desc->BufferDesc.RefreshRate = sc->fullscreen_desc.RefreshRate;
    desc->BufferDesc.ScanlineOrdering = sc->fullscreen_desc.ScanlineOrdering;
    desc->BufferDesc.Scaling = sc->fullscreen_desc.Scaling;
    desc->BufferDesc.Format = sc->desc.Format;
    desc->SampleDesc = sc->desc.SampleDesc;
    desc->BufferUsage = sc->desc.BufferUsage;
    desc->BufferCount = sc->desc.BufferCount;
    desc->OutputWindow = sc->window;
    desc->Windowed = !sc->fullscreen;
    desc->SwapEffect = sc->desc.SwapEffect;
    desc->Flags = sc->desc.Flags;
    return S_OK;
}

static const GUID igx_composition_window =
        {0x9c1d4a52, 0x6f1e, 0x4b6a, {0x9d, 0x0e, 0x1a, 0x5b, 0x2c, 0x7e, 0x4f, 0x10}};

static void resize_composition_window( struct d12mt_dxgi_swapchain *sc, UINT old_width, UINT old_height )
{
    UINT size = sizeof(HWND);
    RECT client;
    HWND window;

    if (!old_width || !old_height || (sc->desc.Width == old_width && sc->desc.Height == old_height)) return;
    if (FAILED(d12mt_dxgisc_GetPrivateData( &sc->IDXGISwapChain3_iface, &igx_composition_window, &size, &window ))) return;
    if (!GetClientRect( window, &client )) return;
    SetWindowPos( window, 0, 0, 0, MulDiv( client.right, sc->desc.Width, old_width ), MulDiv( client.bottom, sc->desc.Height, old_height ),
                  SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS );
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_ResizeBuffers( IDXGISwapChain3 *iface,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    struct d12mt_swapchain_resize_params params;
    UINT old_width, old_height;
    NTSTATUS status;
    UINT i, new_count;

    TRACE( "iface %p, buffer_count %u, %ux%u, format %u, flags %#x.\n",
           iface, buffer_count, width, height, format, flags );

    for (i = 0; i < sc->buffer_count; i++)
    {
        if (sc->buffers[i])
        {
            ULONG rc = ID3D12Resource_AddRef( sc->buffers[i] );
            ID3D12Resource_Release( sc->buffers[i] );
            if (rc != 2)
            {
                WARN( "backbuffer %u still referenced (rc=%lu) — ResizeBuffers rejected.\n",
                      i, (unsigned long)rc );
                return DXGI_ERROR_INVALID_CALL;
            }
        }
    }

    new_count = buffer_count ? buffer_count : sc->desc.BufferCount;
    if (new_count < 2) new_count = 2;
    if (new_count > D12MT_MAX_BACKBUFFERS) new_count = D12MT_MAX_BACKBUFFERS;
    if (!width || !height)
    {
        RECT client = {0};
        GetClientRect( sc->window, &client );
        if (!width) width = client.right > 0 ? client.right : sc->desc.Width;
        if (!height) height = client.bottom > 0 ? client.bottom : sc->desc.Height;
    }
    if (format == DXGI_FORMAT_UNKNOWN) format = sc->desc.Format;

    swapchain_release_buffers( sc );

    memset( &params, 0, sizeof(params) );
    params.swapchain = sc->handle;
    params.width = width;
    params.height = height;
    params.format = format;
    params.buffer_count = new_count;
    params.flags = 0;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( swapchain_resize, &params )))
    {
        ERR( "resize dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ))
    {
        WARN( "d12mt resize failed hr %#x — restoring old buffers.\n", params.hr );
        swapchain_fetch_buffers( sc );
        return (HRESULT)params.hr;
    }

    old_width = sc->desc.Width;
    old_height = sc->desc.Height;
    sc->desc.Width = width;
    sc->desc.Height = height;
    sc->source_width = sc->source_height = 0;
    sc->desc.Format = format;
    sc->desc.BufferCount = new_count;
    sc->buffer_count = new_count;
    resize_composition_window( sc, old_width, old_height );
    return swapchain_fetch_buffers( sc );
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_ResizeTarget( IDXGISwapChain3 *iface,
        const DXGI_MODE_DESC *target_mode_desc )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    DXGI_OUTPUT_DESC output_desc;
    IDXGIOutput *target;
    RECT rect, window;
    BOOL fullscreen;
    HRESULT hr;

    TRACE( "iface %p, mode %p.\n", iface, target_mode_desc );

    if (!target_mode_desc) return DXGI_ERROR_INVALID_CALL;
    if (!sc->window || !IsWindow( sc->window )) return DXGI_ERROR_INVALID_CALL;
    IDXGISwapChain3_GetFullscreenState( iface, &fullscreen, &target );
    if (fullscreen)
    {
        hr = IDXGIOutput_GetDesc( target, &output_desc );
        IDXGIOutput_Release( target );
        if (FAILED(hr)) return hr;
        rect = output_desc.DesktopCoordinates;
    }
    else
    {
        SetRect( &rect, 0, 0, target_mode_desc->Width, target_mode_desc->Height );
        AdjustWindowRectEx( &rect, GetWindowLongW( sc->window, GWL_STYLE ), FALSE,
                            GetWindowLongW( sc->window, GWL_EXSTYLE ) );
        GetWindowRect( sc->window, &window );
        OffsetRect( &rect, window.left - rect.left, window.top - rect.top );
    }
    return MoveWindow( sc->window, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, TRUE )
           ? S_OK : HRESULT_FROM_WIN32( GetLastError() );
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetContainingOutput( IDXGISwapChain3 *iface,
        IDXGIOutput **output )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    IDXGIAdapter *adapter;
    IDXGIFactory *factory;
    HMONITOR monitor;
    UINT i, j;
    HRESULT hr;

    TRACE( "iface %p, output %p.\n", iface, output );

    if (!output) return DXGI_ERROR_INVALID_CALL;
    *output = NULL;
    EnterCriticalSection( &sc->fs_cs );
    if ((*output = sc->target)) IDXGIOutput_AddRef( *output );
    LeaveCriticalSection( &sc->fs_cs );
    if (*output) return S_OK;

    if (!(monitor = MonitorFromWindow( sc->window, MONITOR_DEFAULTTONEAREST ))) return DXGI_ERROR_INVALID_CALL;
    if (!sc->factory) return DXGI_ERROR_NOT_FOUND;
    if (FAILED(hr = IUnknown_QueryInterface( sc->factory, &IID_IDXGIFactory, (void **)&factory ))) return hr;
    for (i = 0; !*output && SUCCEEDED(IDXGIFactory_EnumAdapters( factory, i, &adapter )); i++)
    {
        IDXGIOutput *candidate;
        for (j = 0; !*output && SUCCEEDED(IDXGIAdapter_EnumOutputs( adapter, j, &candidate )); j++)
        {
            DXGI_OUTPUT_DESC desc;
            if (SUCCEEDED(IDXGIOutput_GetDesc( candidate, &desc )) && desc.Monitor == monitor) *output = candidate;
            else IDXGIOutput_Release( candidate );
        }
        IDXGIAdapter_Release( adapter );
    }
    IDXGIFactory_Release( factory );
    if (*output) return S_OK;
    WARN( "no output shows window %p.\n", sc->window );
    return DXGI_ERROR_NOT_FOUND;
}

static HRESULT swapchain_display( struct d12mt_dxgi_swapchain *sc, struct d12mt_swapchain_display_params *params,
        UINT op, UINT value, UINT value2 )
{
    NTSTATUS status;

    memset( params, 0, sizeof(*params) );
    params->swapchain = sc->handle;
    params->op = op;
    params->value = value;
    params->value2 = value2;
    if ((status = D12MT_CALL( swapchain_display, params )))
    {
        ERR( "swapchain_display dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params->hr;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetFrameStatistics( IDXGISwapChain3 *iface,
        DXGI_FRAME_STATISTICS *stats )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    struct d12mt_swapchain_display_params params;
    LARGE_INTEGER frequency, time;
    UINT count;

    TRACE( "iface %p, stats %p.\n", iface, stats );
    if (!stats) return E_INVALIDARG;
    memset( stats, 0, sizeof(*stats) );
    if (!sc->last_present_count) return DXGI_ERROR_FRAME_STATISTICS_DISJOINT;
    QueryPerformanceFrequency( &frequency );
    count = sc->last_present_count;
    time = sc->last_present_time;
    if (swapchain_display( sc, &params, D12MT_DISPLAY_SHOWN, 0, 0 ) == S_OK && params.behind < count)
    {
        count -= params.behind;
        QueryPerformanceCounter( &time );
        time.QuadPart -= (LONGLONG)(params.age_ns / 1000000000.0 * frequency.QuadPart);
    }
    stats->PresentCount = count;
    stats->PresentRefreshCount = stats->SyncRefreshCount = (UINT)(time.QuadPart / (frequency.QuadPart / 60));
    stats->SyncQPCTime = time;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetLastPresentCount( IDXGISwapChain3 *iface,
        UINT *last_present_count )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    TRACE( "iface %p, last_present_count %p.\n", iface, last_present_count );
    if (!last_present_count) return E_INVALIDARG;
    *last_present_count = sc->last_present_count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetDesc1( IDXGISwapChain3 *iface,
        DXGI_SWAP_CHAIN_DESC1 *desc )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    TRACE( "iface %p, desc %p.\n", iface, desc );
    if (!desc) return E_INVALIDARG;
    *desc = sc->desc;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetFullscreenDesc( IDXGISwapChain3 *iface,
        DXGI_SWAP_CHAIN_FULLSCREEN_DESC *desc )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    TRACE( "iface %p, desc %p.\n", iface, desc );
    if (!desc) return E_INVALIDARG;
    *desc = sc->fullscreen_desc;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetHwnd( IDXGISwapChain3 *iface, HWND *hwnd )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    TRACE( "iface %p, hwnd %p.\n", iface, hwnd );
    if (!hwnd) return E_POINTER;
    *hwnd = sc->window;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetCoreWindow( IDXGISwapChain3 *iface,
        REFIID refiid, void **unk )
{
    FIXME( "iface %p stub (d12mt M2).\n", iface );
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_Present1( IDXGISwapChain3 *iface,
        UINT sync_interval, UINT flags, const DXGI_PRESENT_PARAMETERS *present_params )
{
    TRACE( "iface %p, sync_interval %u, flags %#x — forwarding to Present.\n",
           iface, sync_interval, flags );
    return d12mt_dxgisc_Present( iface, sync_interval, flags );
}

static BOOL STDMETHODCALLTYPE d12mt_dxgisc_IsTemporaryMonoSupported( IDXGISwapChain3 *iface )
{
    TRACE( "iface %p.\n", iface );
    return FALSE;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetRestrictToOutput( IDXGISwapChain3 *iface,
        IDXGIOutput **output )
{
    FIXME( "iface %p stub (d12mt M2).\n", iface );
    if (output) *output = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_SetBackgroundColor( IDXGISwapChain3 *iface,
        const DXGI_RGBA *color )
{
    FIXME( "iface %p stub (d12mt M2).\n", iface );
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetBackgroundColor( IDXGISwapChain3 *iface,
        DXGI_RGBA *color )
{
    FIXME( "iface %p stub (d12mt M2).\n", iface );
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_SetRotation( IDXGISwapChain3 *iface,
        DXGI_MODE_ROTATION rotation )
{
    if (rotation == DXGI_MODE_ROTATION_IDENTITY || rotation == DXGI_MODE_ROTATION_UNSPECIFIED) return S_OK;
    FIXME( "iface %p rotation %u: only IDENTITY is supported.\n", iface, rotation );
    return DXGI_ERROR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetRotation( IDXGISwapChain3 *iface,
        DXGI_MODE_ROTATION *rotation )
{
    if (!rotation) return E_INVALIDARG;
    *rotation = DXGI_MODE_ROTATION_IDENTITY;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_SetSourceSize( IDXGISwapChain3 *iface,
        UINT width, UINT height )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );

    TRACE( "iface %p, %ux%u.\n", iface, width, height );
    if (!width || !height || width > sc->desc.Width || height > sc->desc.Height) return E_INVALIDARG;
    sc->source_width = width;
    sc->source_height = height;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetSourceSize( IDXGISwapChain3 *iface,
        UINT *width, UINT *height )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    if (width) *width = sc->source_width ? sc->source_width : sc->desc.Width;
    if (height) *height = sc->source_height ? sc->source_height : sc->desc.Height;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_SetMaximumFrameLatency( IDXGISwapChain3 *iface,
        UINT max_latency )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    struct d12mt_swapchain_latency_params params;
    if (!(sc->desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))
        return DXGI_ERROR_INVALID_CALL;
    if (!max_latency || max_latency > 16) return DXGI_ERROR_INVALID_CALL;
    params.control = sc->latency_control;
    params.value = max_latency;
    params.hr = E_FAIL;
    if (D12MT_CALL( swapchain_latency_set, &params )) return E_FAIL;
    if (FAILED((HRESULT)params.hr)) return (HRESULT)params.hr;
    if (max_latency > sc->maximum_frame_latency && !ReleaseSemaphore(
            sc->frame_latency_semaphore, max_latency - sc->maximum_frame_latency, NULL))
        return HRESULT_FROM_WIN32( GetLastError() );
    sc->maximum_frame_latency = max_latency;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetMaximumFrameLatency( IDXGISwapChain3 *iface,
        UINT *max_latency )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    if (!(sc->desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))
        return DXGI_ERROR_INVALID_CALL;
    if (!max_latency) return E_INVALIDARG;
    *max_latency = sc->maximum_frame_latency;
    return S_OK;
}

static HANDLE STDMETHODCALLTYPE d12mt_dxgisc_GetFrameLatencyWaitableObject( IDXGISwapChain3 *iface )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    HANDLE dup = NULL;
    if (!(sc->desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))
        return NULL;
    if (!DuplicateHandle( GetCurrentProcess(), sc->frame_latency_semaphore,
            GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS ))
        return NULL;
    return dup;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_SetMatrixTransform( IDXGISwapChain3 *iface,
        const DXGI_MATRIX_3X2_F *matrix )
{
    FIXME( "iface %p stub (d12mt M2).\n", iface );
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_GetMatrixTransform( IDXGISwapChain3 *iface,
        DXGI_MATRIX_3X2_F *matrix )
{
    FIXME( "iface %p stub (d12mt M2).\n", iface );
    return E_NOTIMPL;
}

static UINT STDMETHODCALLTYPE d12mt_dxgisc_GetCurrentBackBufferIndex( IDXGISwapChain3 *iface )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    struct d12mt_swapchain_get_current_index_params params;
    NTSTATUS status;

    memset( &params, 0, sizeof(params) );
    params.swapchain = sc->handle;
    if ((status = D12MT_CALL( swapchain_get_current_index, &params )))
    {
        ERR( "get_current_index dispatch failed, status %#lx.\n", (long)status );
        return 0;
    }
    return params.index;
}

static BOOL swapchain_shows_colour_space( struct d12mt_dxgi_swapchain *sc, DXGI_COLOR_SPACE_TYPE colour_space )
{
    struct d12mt_swapchain_display_params params;

    if (sc->desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT)
        return colour_space == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
    if (colour_space == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709) return TRUE;
    return colour_space == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020
            && sc->desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM
            && swapchain_display( sc, &params, D12MT_DISPLAY_HEADROOM, 0, 0 ) == S_OK && params.behind > 1000;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_CheckColorSpaceSupport( IDXGISwapChain3 *iface,
        DXGI_COLOR_SPACE_TYPE colour_space, UINT *support )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );

    TRACE( "iface %p, colour_space %u.\n", iface, colour_space );
    if (!support) return E_INVALIDARG;
    *support = swapchain_shows_colour_space( sc, colour_space )
            ? DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT : 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_SetColorSpace1( IDXGISwapChain3 *iface,
        DXGI_COLOR_SPACE_TYPE colour_space )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( iface );
    struct d12mt_swapchain_display_params params;
    HRESULT hr;

    TRACE( "iface %p, colour_space %u.\n", iface, colour_space );
    if (!swapchain_shows_colour_space( sc, colour_space ))
    {
        WARN( "colour space %u is not shown for this format.\n", colour_space );
        return E_INVALIDARG;
    }
    hr = swapchain_display( sc, &params, D12MT_DISPLAY_COLOR_SPACE, colour_space, 0 );
    return hr == E_NOTIMPL && !colour_space ? S_OK : hr;
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_ResizeBuffers1( IDXGISwapChain3 *iface,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags,
        const UINT *node_mask, IUnknown *const *present_queue )
{
    FIXME( "iface %p — routing to ResizeBuffers (per-buffer node/queue ignored).\n", iface );
    return d12mt_dxgisc_ResizeBuffers( iface, buffer_count, width, height, format, flags );
}

static HRESULT STDMETHODCALLTYPE d12mt_dxgisc_SetHDRMetaData( IDXGISwapChain4 *iface,
        DXGI_HDR_METADATA_TYPE type, UINT size, void *metadata )
{
    struct d12mt_dxgi_swapchain *sc = impl_from_IDXGISwapChain3( (IDXGISwapChain3 *)iface );
    struct d12mt_swapchain_display_params params;
    const DXGI_HDR_METADATA_HDR10 *hdr10 = metadata;

    TRACE( "iface %p, type %#x, size %u, metadata %p.\n", iface, type, size, metadata );
    if (type == DXGI_HDR_METADATA_TYPE_NONE) return S_OK;
    if (type != DXGI_HDR_METADATA_TYPE_HDR10 || size != sizeof(*hdr10) || !metadata) return E_INVALIDARG;
    return swapchain_display( sc, &params, D12MT_DISPLAY_METADATA, hdr10->MinMasteringLuminance,
            hdr10->MaxMasteringLuminance );
}
C_ASSERT( offsetof(IDXGISwapChain4Vtbl, SetHDRMetaData) == 40 * sizeof(void *) );
#define SC4_(fn) (void *)d12mt_dxgisc_##fn
static const IDXGISwapChain4Vtbl d12mt_dxgisc_vtbl =
{
    SC4_(QueryInterface),
    SC4_(AddRef),
    SC4_(Release),
    SC4_(SetPrivateData),
    SC4_(SetPrivateDataInterface),
    SC4_(GetPrivateData),
    SC4_(GetParent),
    SC4_(GetDevice),
    SC4_(Present),
    SC4_(GetBuffer),
    SC4_(SetFullscreenState),
    SC4_(GetFullscreenState),
    SC4_(GetDesc),
    SC4_(ResizeBuffers),
    SC4_(ResizeTarget),
    SC4_(GetContainingOutput),
    SC4_(GetFrameStatistics),
    SC4_(GetLastPresentCount),
    SC4_(GetDesc1),
    SC4_(GetFullscreenDesc),
    SC4_(GetHwnd),
    SC4_(GetCoreWindow),
    SC4_(Present1),
    SC4_(IsTemporaryMonoSupported),
    SC4_(GetRestrictToOutput),
    SC4_(SetBackgroundColor),
    SC4_(GetBackgroundColor),
    SC4_(SetRotation),
    SC4_(GetRotation),
    SC4_(SetSourceSize),
    SC4_(GetSourceSize),
    SC4_(SetMaximumFrameLatency),
    SC4_(GetMaximumFrameLatency),
    SC4_(GetFrameLatencyWaitableObject),
    SC4_(SetMatrixTransform),
    SC4_(GetMatrixTransform),
    SC4_(GetCurrentBackBufferIndex),
    SC4_(CheckColorSpaceSupport),
    SC4_(SetColorSpace1),
    SC4_(ResizeBuffers1),
    .SetHDRMetaData = SC4_(SetHDRMetaData),
};
#undef SC4_

HRESULT d12mt_swapchain_proxy_create( UINT64 queue_handle, ID3D12CommandQueue *queue_iface,
        IUnknown *factory, D3D12_COMMAND_LIST_TYPE queue_type, HWND window,
        const DXGI_SWAP_CHAIN_DESC1 *desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen_desc,
        IDXGIOutput *output, IDXGISwapChain1 **out )
{
    struct d12mt_swapchain_create_params params;
    struct d12mt_dxgi_swapchain *sc;
    NTSTATUS status;
    UINT width, height, count;
    HRESULT hr;

    TRACE( "queue %#I64x, window %p, desc %p.\n", queue_handle, window, desc );

    if (!out) return E_POINTER;
    *out = NULL;
    if (!desc) return E_INVALIDARG;

    if (desc->Format != DXGI_FORMAT_R8G8B8A8_UNORM &&
        desc->Format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB &&
        desc->Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
        desc->Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB &&
        desc->Format != DXGI_FORMAT_R10G10B10A2_UNORM &&
        desc->Format != DXGI_FORMAT_R16G16B16A16_FLOAT)
    {
        WARN( "unsupported swapchain format %u (d12mt capability set = "
              "RGBA8(28) / RGBA8_SRGB(29) / BGRA8(87) / BGRA8_SRGB(91) / RGB10A2(24) / RGBA16F(10)).\n", desc->Format );
        return DXGI_ERROR_UNSUPPORTED;
    }

    width = desc->Width;
    height = desc->Height;
    if ((!width || !height) && window)
    {
        RECT rc;
        if (GetClientRect( window, &rc ))
        {
            if (!width)  width  = rc.right - rc.left;
            if (!height) height = rc.bottom - rc.top;
        }
    }
    if (!width || !height) { WARN( "unresolved swapchain size.\n" ); return E_INVALIDARG; }
    count = desc->BufferCount ? desc->BufferCount : 2;
    if (count < 2) count = 2;
    if (count > D12MT_MAX_BACKBUFFERS) count = D12MT_MAX_BACKBUFFERS;

    {
        RECT wr = {0}, cr = {0};
        if (window) { GetWindowRect( window, &wr ); GetClientRect( window, &cr ); }
        ERR( "iGameCX P6-190 swapchain: hwnd=%p incoming=%ux%u resolved=%ux%u "
                        "client=%ldx%ld window=(%ld,%ld)-(%ld,%ld) fmt=%u count=%u flags=%#x\n",
                        window, desc->Width, desc->Height, width, height,
                        (long)(cr.right - cr.left), (long)(cr.bottom - cr.top),
                        (long)wr.left, (long)wr.top, (long)wr.right, (long)wr.bottom,
                        desc->Format, count, desc->Flags );
    }

    memset( &params, 0, sizeof(params) );
    params.queue = queue_handle;
    params.width = width;
    params.height = height;
    params.format = desc->Format;
    params.buffer_count = count;
    params.flags = (desc->Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) ? 1 : 0;
    params.hr = (UINT32)E_FAIL;
    params.hwnd = (UINT64)(ULONG_PTR)window;
    params.root_hwnd = (UINT64)(ULONG_PTR)(window ? GetAncestor( window, GA_ROOT ) : NULL);
    params.pid = GetCurrentProcessId();
    params.owner_abi = D12MT_SWAPCHAIN_OWNER_ABI;
    if ((status = D12MT_CALL( swapchain_create, &params )))
    {
        ERR( "swapchain_create dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.swapchain )
    {
        WARN( "d12mt swapchain_create failed, hr %#x.\n", params.hr );
        return (HRESULT)params.hr;
    }

    if (!(sc = calloc( 1, sizeof(*sc) )) || !(sc->covered = covered_window_create( window )))
    {
        struct d12mt_swapchain_destroy_params d = { params.swapchain };
        if (params.latency_control)
        {
            struct d12mt_swapchain_latency_params ctl = { params.latency_control, 0, E_FAIL };
            D12MT_CALL( swapchain_latency_cancel, &ctl );
        }
        D12MT_CALL( swapchain_destroy, &d );
        free( sc );
        return E_OUTOFMEMORY;
    }
    sc->IDXGISwapChain3_iface.lpVtbl = (const IDXGISwapChain3Vtbl *)&d12mt_dxgisc_vtbl;
    sc->refcount = 1;
    list_init( &sc->private_data );
    InitializeCriticalSection( &sc->fs_cs );
    if (fullscreen_desc) sc->fullscreen_desc = *fullscreen_desc;
    sc->fullscreen_desc.Windowed = TRUE;
    sc->handle = params.swapchain;
    sc->queue = queue_iface;
    ID3D12CommandQueue_AddRef( queue_iface );
    sc->window = window;
    if ((sc->factory = factory)) IUnknown_AddRef( factory );
    sc->desc = *desc;
    sc->desc.Width = width;
    sc->desc.Height = height;
    sc->source_width = sc->source_height = 0;
    sc->desc.BufferCount = count;
    sc->buffer_count = count;
    if (desc->Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)
    {
        sc->maximum_frame_latency = 1;
        sc->latency_control = params.latency_control;
        if (!sc->latency_control || !(sc->frame_latency_semaphore =
                CreateSemaphoreW( NULL, 1, LONG_MAX, NULL )))
        {
            IDXGISwapChain3_Release( &sc->IDXGISwapChain3_iface );
            return E_OUTOFMEMORY;
        }
        d12mt_pin_module();
        if (!(sc->frame_latency_thread = CreateThread( NULL, 0,
                d12mt_frame_latency_relay, sc, 0, NULL )))
        {
            IDXGISwapChain3_Release( &sc->IDXGISwapChain3_iface );
            return HRESULT_FROM_WIN32( GetLastError() );
        }
    }

    if (FAILED( hr = swapchain_fetch_buffers( sc ) ))
    {
        IDXGISwapChain3_Release( &sc->IDXGISwapChain3_iface );
        return hr;
    }

    TRACE( "created swapchain proxy %p (native %#I64x, %ux%u n=%u).\n",
           sc, params.swapchain, width, height, count );
    if (fullscreen_desc && !fullscreen_desc->Windowed
            && FAILED( hr = IDXGISwapChain3_SetFullscreenState( &sc->IDXGISwapChain3_iface, TRUE, output ) ))
        WARN( "created windowed, hr %#lx.\n", (long)hr );
    *out = (IDXGISwapChain1 *)&sc->IDXGISwapChain3_iface;
    return S_OK;
}
