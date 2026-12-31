#define COBJMACROS

#include <stdarg.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "d3d12.h"
#include "d3d11.h"
#include "d3d11on12.h"
#include "dxgi1_6.h"

#include "wine/debug.h"
#include "d12mt_fe_interop.h"

WINE_DEFAULT_DEBUG_CHANNEL(dxgi);

const GUID IID_D12MT_FEQueueAccess = { 0xd12f5001, 0x0c5c, 0x4b11, { 0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0xce, 0x11, 0x5e } };
const GUID IID_D12MT_FEWrapDevice  = { 0xd12f5002, 0x0c5c, 0x4b11, { 0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0xce, 0x11, 0x5e } };

static LONG g_d3d11on12_present_count;
static LONG g_d3d11on12_retarget_count;

struct d3d11on12_swapchain
{
    IDXGISwapChain4 IDXGISwapChain4_iface;
    LONG refcount;

    IDXGISwapChain3 *inner;
    IUnknown *fe_device;
    ID3D11DeviceContext *fe_ctx;
    ID3D11FEWrapDevice *wrapdev;
    ID3D11Resource *wrap;
    UINT samples, quality;
    ID3D11Texture2D *msaa;

    BOOL acquired;
    BOOL bitblt;
    BOOL terminal;

    BOOL diag_terminal_reported;
    BOOL diag_occluded_reported;
    BOOL diag_failed_reported;
    BOOL diag_release_reported;
    BOOL diag_acquire_reported;
    BOOL diag_retarget_reported;
    BOOL diag_test_after_occluded;
    BOOL diag_resize_reported;
    BOOL occluded_seen;
    BOOL diag_rebind_reported;
};

static inline struct d3d11on12_swapchain *impl_from_IDXGISwapChain4( IDXGISwapChain4 *iface )
{
    return CONTAINING_RECORD( iface, struct d3d11on12_swapchain, IDXGISwapChain4_iface );
}

static HRESULT swapchain_retarget_current( struct d3d11on12_swapchain *sc )
{
    ID3D12Resource *res = NULL;
    UINT idx = IDXGISwapChain3_GetCurrentBackBufferIndex( sc->inner );
    HRESULT hr = IDXGISwapChain3_GetBuffer( sc->inner, idx, &IID_ID3D12Resource, (void **)&res );
    if (FAILED(hr) || !res)
    {
        ERR( "inner GetBuffer(%u) failed, hr %#lx.\n", idx, (long)hr );
        return FAILED(hr) ? hr : E_FAIL;
    }
    hr = ID3D11FEWrapDevice_RetargetWrappedResource( sc->wrapdev, sc->wrap, res );
    ID3D12Resource_Release( res );
    if (SUCCEEDED(hr)) InterlockedIncrement( &g_d3d11on12_retarget_count );
    else if (!sc->diag_retarget_reported)
    {
        sc->diag_retarget_reported = TRUE;
        ERR( "iGameCX P6-193 present-boundary: RetargetWrappedResource failed hr %#lx at "
             "present #%ld — this latches terminal; every later Present returns DEVICE_REMOVED.\n",
             (long)hr, (long)g_d3d11on12_present_count );
    }
    return hr;
}

static HRESULT swapchain_setup_msaa( struct d3d11on12_swapchain *sc )
{
    D3D11_TEXTURE2D_DESC td = { 0 };
    DXGI_SWAP_CHAIN_DESC scd;
    ID3D11Device *dev11 = NULL;
    UINT levels = 0;
    HRESULT hr;

    if (sc->samples <= 1) return S_OK;
    if (FAILED(hr = IDXGISwapChain3_GetDesc( sc->inner, &scd ))) return hr;
    if (FAILED(hr = IUnknown_QueryInterface( sc->fe_device, &IID_ID3D11Device, (void **)&dev11 ))) return hr;
    hr = ID3D11Device_CheckMultisampleQualityLevels( dev11, scd.BufferDesc.Format, sc->samples, &levels );
    if (FAILED(hr) || sc->quality >= levels)
    {
        WARN( "%u samples of quality %u are not available for format %u.\n", sc->samples, sc->quality,
              scd.BufferDesc.Format );
        ID3D11Device_Release( dev11 );
        return DXGI_ERROR_INVALID_CALL;
    }
    td.Width = scd.BufferDesc.Width;
    td.Height = scd.BufferDesc.Height;
    td.MipLevels = td.ArraySize = 1;
    td.Format = scd.BufferDesc.Format;
    td.SampleDesc.Count = sc->samples;
    td.SampleDesc.Quality = sc->quality;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (scd.BufferUsage & DXGI_USAGE_SHADER_INPUT) td.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    hr = ID3D11Device_CreateTexture2D( dev11, &td, NULL, &sc->msaa );
    ID3D11Device_Release( dev11 );
    return hr;
}

static void swapchain_resolve_msaa( struct d3d11on12_swapchain *sc )
{
    D3D11_TEXTURE2D_DESC td;

    if (!sc->msaa || !sc->acquired) return;
    ID3D11Texture2D_GetDesc( sc->msaa, &td );
    ID3D11DeviceContext_ResolveSubresource( sc->fe_ctx, sc->wrap, 0, (ID3D11Resource *)sc->msaa, 0, td.Format );
}

static ID3D11Resource *swapchain_app_buffer( struct d3d11on12_swapchain *sc )
{
    return sc->msaa ? (ID3D11Resource *)sc->msaa : sc->wrap;
}

static HRESULT swapchain_acquire( struct d3d11on12_swapchain *sc )
{
    HRESULT hr = ID3D11FEWrapDevice_AcquireWrappedResources( sc->wrapdev, &sc->wrap, 1 );
    if (SUCCEEDED(hr)) sc->acquired = TRUE;
    else if (!sc->diag_acquire_reported)
    {
        sc->diag_acquire_reported = TRUE;
        ERR( "iGameCX P6-193 present-boundary: AcquireWrappedResources failed hr %#lx at "
             "present #%ld — the wrap is NOT acquired and the title was not told.\n",
             (long)hr, (long)g_d3d11on12_present_count );
    }
    return hr;
}

static HRESULT swapchain_release_wrap( struct d3d11on12_swapchain *sc )
{
    HRESULT hr = ID3D11FEWrapDevice_ReleaseWrappedResources( sc->wrapdev, &sc->wrap, 1 );
    sc->acquired = FALSE;
    if (FAILED(hr) && !sc->diag_release_reported)
    {
        sc->diag_release_reported = TRUE;
        ERR( "iGameCX P6-193 present-boundary: ReleaseWrappedResources failed hr %#lx at "
             "present #%ld — presenting anyway (call site discards this).\n",
             (long)hr, (long)g_d3d11on12_present_count );
    }
    ID3D11DeviceContext_Flush( sc->fe_ctx );
    return hr;
}

static HRESULT swapchain_setup_wrap( struct d3d11on12_swapchain *sc )
{
    ID3D12Resource *res = NULL;
    D3D11_RESOURCE_FLAGS flags11 = { 0 };
    UINT idx = IDXGISwapChain3_GetCurrentBackBufferIndex( sc->inner );
    HRESULT hr = IDXGISwapChain3_GetBuffer( sc->inner, idx, &IID_ID3D12Resource, (void **)&res );
    if (FAILED(hr) || !res) return FAILED(hr) ? hr : E_FAIL;
    flags11.BindFlags = D3D11_BIND_RENDER_TARGET;
    {
        DXGI_SWAP_CHAIN_DESC scd;
        if (SUCCEEDED( IDXGISwapChain3_GetDesc( sc->inner, &scd ) ))
        {
            if (scd.BufferUsage & DXGI_USAGE_SHADER_INPUT) flags11.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
            if (scd.Flags & DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE) flags11.MiscFlags |= D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
        }
    }
    hr = ID3D11FEWrapDevice_CreateWrappedResource( sc->wrapdev, res, &flags11,
            D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PRESENT,
            &IID_ID3D11Texture2D, (void **)&sc->wrap );
    ID3D12Resource_Release( res );
    if (FAILED(hr) || !sc->wrap) return FAILED(hr) ? hr : E_FAIL;
    return swapchain_acquire( sc );
}

static void swapchain_drain_fe( struct d3d11on12_swapchain *sc )
{
    ID3D11Device *dev11 = NULL;
    ID3D11Query *query = NULL;
    D3D11_QUERY_DESC qd = { D3D11_QUERY_EVENT, 0 };
    int spins;

    if (FAILED(IUnknown_QueryInterface( sc->fe_device, &IID_ID3D11Device, (void **)&dev11 )) || !dev11)
        return;
    if (SUCCEEDED(ID3D11Device_CreateQuery( dev11, &qd, &query )) && query)
    {
        BOOL done = FALSE;
        ID3D11DeviceContext_End( sc->fe_ctx, (ID3D11Asynchronous *)query );
        for (spins = 0; spins < 100000; ++spins)
        {
            HRESULT gh = ID3D11DeviceContext_GetData( sc->fe_ctx,
                    (ID3D11Asynchronous *)query, &done, sizeof(done), 0 );
            if (gh == S_OK && done) break;
        }
        ID3D11Query_Release( query );
    }
    ID3D11DeviceContext_Flush( sc->fe_ctx );
    ID3D11Device_Release( dev11 );
}

static void swapchain_unbind_wrap_rtvs( struct d3d11on12_swapchain *sc )
{
    ID3D11RenderTargetView *rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = { 0 };
    ID3D11DepthStencilView *dsv = NULL;
    IUnknown *wrap_unk = NULL;
    UINT i, n = 0;
    BOOL hit = FALSE;

    if (!sc->fe_ctx || !sc->wrap) return;
    if (FAILED(ID3D11Resource_QueryInterface( swapchain_app_buffer( sc ), &IID_IUnknown, (void **)&wrap_unk ))) return;
    ID3D11DeviceContext_OMGetRenderTargets( sc->fe_ctx, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, &dsv );
    for (i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++)
    {
        ID3D11Resource *res = NULL;
        IUnknown *unk = NULL;
        if (!rtvs[i]) continue;
        n = i + 1;
        ID3D11RenderTargetView_GetResource( rtvs[i], &res );
        if (res && SUCCEEDED(ID3D11Resource_QueryInterface( res, &IID_IUnknown, (void **)&unk )))
        {
            if (unk == wrap_unk)
            {
                ID3D11RenderTargetView_Release( rtvs[i] );
                rtvs[i] = NULL;
                hit = TRUE;
            }
            IUnknown_Release( unk );
        }
        if (res) ID3D11Resource_Release( res );
    }
    if (hit)
    {
        TRACE( "unbinding the backbuffer RTV the app left bound across ResizeBuffers\n" );
        ID3D11DeviceContext_OMSetRenderTargets( sc->fe_ctx, n, rtvs, dsv );
    }
    for (i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++)
        if (rtvs[i]) ID3D11RenderTargetView_Release( rtvs[i] );
    if (dsv) ID3D11DepthStencilView_Release( dsv );
    IUnknown_Release( wrap_unk );
}

static HRESULT swapchain_do_resize( struct d3d11on12_swapchain *sc,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags )
{
    HRESULT hr;

    if (sc->terminal) return DXGI_ERROR_DEVICE_REMOVED;

    swapchain_unbind_wrap_rtvs( sc );
    if (sc->acquired) swapchain_release_wrap( sc );
    if (sc->wrap) { ID3D11Resource_Release( sc->wrap ); sc->wrap = NULL; }
    if (sc->msaa) { ID3D11Texture2D_Release( sc->msaa ); sc->msaa = NULL; }
    swapchain_drain_fe( sc );

    hr = IDXGISwapChain3_ResizeBuffers( sc->inner, buffer_count, width, height, format, flags );
    if (FAILED(hr))
    {
        if (hr != DXGI_ERROR_INVALID_CALL) sc->terminal = TRUE;
        if (!sc->terminal && (FAILED(swapchain_setup_wrap( sc )) || FAILED(swapchain_setup_msaa( sc ))))
            sc->terminal = TRUE;
        if (sc->terminal && !sc->diag_resize_reported)
        {
            sc->diag_resize_reported = TRUE;
            ERR( "iGameCX P6-193 present-boundary: ResizeBuffers(%ux%u count %u fmt %u) failed "
                 "hr %#lx — latching terminal; every later Present returns DEVICE_REMOVED.\n",
                 width, height, buffer_count, (unsigned)format, (long)hr );
        }
        return hr;
    }
    hr = swapchain_setup_wrap( sc );
    if (SUCCEEDED(hr)) hr = swapchain_setup_msaa( sc );
    if (FAILED(hr))
    {
        sc->terminal = TRUE;
        if (!sc->diag_resize_reported)
        {
            sc->diag_resize_reported = TRUE;
            ERR( "iGameCX P6-193 present-boundary: post-resize re-wrap failed hr %#lx "
                 "(%ux%u) — latching terminal; every later Present returns DEVICE_REMOVED.\n",
                 (long)hr, width, height );
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_QueryInterface( IDXGISwapChain4 *iface,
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
        IDXGISwapChain4_AddRef( iface );
        *object = iface;
        return S_OK;
    }
    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(riid) );
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d3d11on12_swapchain_AddRef( IDXGISwapChain4 *iface )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    ULONG refcount = InterlockedIncrement( &sc->refcount );
    TRACE( "%p increasing refcount to %lu.\n", sc, refcount );
    return refcount;
}

static ULONG STDMETHODCALLTYPE d3d11on12_swapchain_Release( IDXGISwapChain4 *iface )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    ULONG refcount = InterlockedDecrement( &sc->refcount );
    TRACE( "%p decreasing refcount to %lu.\n", sc, refcount );
    if (!refcount)
    {
        BOOL fullscreen = FALSE;

        if (sc->inner) IDXGISwapChain3_GetFullscreenState( sc->inner, &fullscreen, NULL );
        if (fullscreen)
        {
            InterlockedExchange( &sc->refcount, 0x40000000 );
            IDXGISwapChain3_SetFullscreenState( sc->inner, FALSE, NULL );
        }
        if (sc->acquired && !sc->terminal)
            swapchain_release_wrap( sc );
        if (sc->wrap) ID3D11Resource_Release( sc->wrap );
        if (sc->msaa) ID3D11Texture2D_Release( sc->msaa );
        if (sc->wrapdev) ID3D11FEWrapDevice_Release( sc->wrapdev );
        if (sc->fe_ctx) ID3D11DeviceContext_Release( sc->fe_ctx );
        if (sc->fe_device) IUnknown_Release( sc->fe_device );
        if (sc->inner) IDXGISwapChain3_Release( sc->inner );
        free( sc );
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_SetPrivateData( IDXGISwapChain4 *iface,
        REFGUID guid, UINT data_size, const void *data )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_SetPrivateData( sc->inner, guid, data_size, data );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_SetPrivateDataInterface( IDXGISwapChain4 *iface,
        REFGUID guid, const IUnknown *data )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_SetPrivateDataInterface( sc->inner, guid, data );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetPrivateData( IDXGISwapChain4 *iface,
        REFGUID guid, UINT *data_size, void *data )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetPrivateData( sc->inner, guid, data_size, data );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetParent( IDXGISwapChain4 *iface,
        REFIID riid, void **parent )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetParent( sc->inner, riid, parent );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetDevice( IDXGISwapChain4 *iface,
        REFIID riid, void **device )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    TRACE( "iface %p, riid %s.\n", iface, debugstr_guid(riid) );
    if (!device) return E_POINTER;
    return IUnknown_QueryInterface( sc->fe_device, riid, device );
}

struct wrap_om_binding
{
    ID3D11RenderTargetView *rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    ID3D11DepthStencilView *dsv;
    UINT count;
    BOOL hit;
};

static void swapchain_note_wrap_binding( struct d3d11on12_swapchain *sc, struct wrap_om_binding *om )
{
    IUnknown *wrap_unk = NULL;
    UINT i;

    memset( om, 0, sizeof(*om) );
    if (!sc->bitblt || !sc->fe_ctx || !sc->wrap) return;
    if (FAILED(ID3D11Resource_QueryInterface( sc->wrap, &IID_IUnknown, (void **)&wrap_unk ))) return;
    ID3D11DeviceContext_OMGetRenderTargets( sc->fe_ctx, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, om->rtvs, &om->dsv );
    for (i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++)
    {
        ID3D11Resource *res = NULL;
        IUnknown *unk = NULL;
        if (!om->rtvs[i]) continue;
        om->count = i + 1;
        ID3D11RenderTargetView_GetResource( om->rtvs[i], &res );
        if (res && SUCCEEDED(ID3D11Resource_QueryInterface( res, &IID_IUnknown, (void **)&unk )))
        {
            if (unk == wrap_unk) om->hit = TRUE;
            IUnknown_Release( unk );
        }
        if (res) ID3D11Resource_Release( res );
    }
    IUnknown_Release( wrap_unk );
}

static void swapchain_restore_wrap_binding( struct d3d11on12_swapchain *sc, struct wrap_om_binding *om, BOOL rebind )
{
    UINT i;

    if (om->hit && rebind && sc->acquired)
    {
        ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews( sc->fe_ctx, om->count, om->rtvs, om->dsv,
                0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, NULL, NULL );
        if (!sc->diag_rebind_reported)
        {
            sc->diag_rebind_reported = TRUE;
            TRACE( "bitblt swap chain: back buffer re-bound after Present (%u slots)\n", om->count );
        }
    }
    for (i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++)
        if (om->rtvs[i]) ID3D11RenderTargetView_Release( om->rtvs[i] );
    if (om->dsv) ID3D11DepthStencilView_Release( om->dsv );
    memset( om, 0, sizeof(*om) );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_Present( IDXGISwapChain4 *iface,
        UINT sync_interval, UINT flags )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    struct wrap_om_binding om;
    HRESULT hr;

    TRACE( "iface %p, sync_interval %u, flags %#x.\n", iface, sync_interval, flags );

    if (sc->terminal)
    {
        if (!sc->diag_terminal_reported)
        {
            sc->diag_terminal_reported = TRUE;
            ERR( "iGameCX P6-193 present-boundary: Present refused, terminal latched — "
                 "returning DXGI_ERROR_DEVICE_REMOVED for this and every later Present "
                 "(last present #%ld). Nothing logged this before P6-193.\n",
                 (long)g_d3d11on12_present_count );
        }
        return DXGI_ERROR_DEVICE_REMOVED;
    }
    if (flags & DXGI_PRESENT_TEST)
    {
        hr = IDXGISwapChain3_Present( sc->inner, sync_interval, flags );
        if (sc->occluded_seen && !sc->diag_test_after_occluded)
        {
            sc->diag_test_after_occluded = TRUE;
            ERR( "iGameCX P6-193 present-boundary: first DXGI_PRESENT_TEST after an occluded "
                 "result, hr %#lx — the title IS in the DXGI standby poll. TEST presents are "
                 "counted by neither the outer counter nor the backend present trace.\n",
                 (long)hr );
        }
        return hr;
    }

    swapchain_resolve_msaa( sc );

    swapchain_note_wrap_binding( sc, &om );
    swapchain_release_wrap( sc );

    hr = IDXGISwapChain3_Present( sc->inner, sync_interval, flags );
    InterlockedIncrement( &g_d3d11on12_present_count );

    if (hr == S_OK)
    {
        HRESULT rr = swapchain_retarget_current( sc );
        if (FAILED(rr)) { sc->terminal = TRUE; swapchain_restore_wrap_binding( sc, &om, FALSE ); return rr; }
        swapchain_acquire( sc );
        swapchain_restore_wrap_binding( sc, &om, TRUE );
        return S_OK;
    }
    if (SUCCEEDED(hr))
    {
        if (!sc->diag_occluded_reported)
        {
            sc->diag_occluded_reported = TRUE;
            ERR( "iGameCX P6-193 present-boundary: inner Present returned SUCCEEDED-but-not-S_OK "
                 "hr %#lx (DXGI_STATUS_OCCLUDED is 0x087a0001) at present #%ld. A title is "
                 "entitled to answer this by parking its renderer; if the graphics then go "
                 "quiet, THIS is where we told it to.\n",
                 (long)hr, (long)g_d3d11on12_present_count );
        }
        sc->occluded_seen = TRUE;
        swapchain_acquire( sc );
        swapchain_restore_wrap_binding( sc, &om, TRUE );
        return hr;
    }
    if (!sc->diag_failed_reported)
    {
        sc->diag_failed_reported = TRUE;
        ERR( "iGameCX P6-193 present-boundary: inner Present FAILED hr %#lx at present #%ld — "
             "latching terminal; every later Present returns DEVICE_REMOVED without rendering.\n",
             (long)hr, (long)g_d3d11on12_present_count );
    }
    sc->terminal = TRUE;
    swapchain_restore_wrap_binding( sc, &om, FALSE );
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetBuffer( IDXGISwapChain4 *iface,
        UINT buffer_idx, REFIID riid, void **surface )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );

    TRACE( "iface %p, buffer_idx %u, riid %s.\n", iface, buffer_idx, debugstr_guid(riid) );

    if (!surface) return E_POINTER;
    *surface = NULL;
    if (buffer_idx != 0)
    {
        WARN( "buffer_idx %u unsupported (D3D11 flip: only buffer 0).\n", buffer_idx );
        return DXGI_ERROR_UNSUPPORTED;
    }
    return ID3D11Resource_QueryInterface( swapchain_app_buffer( sc ), riid, surface );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_SetFullscreenState( IDXGISwapChain4 *iface,
        BOOL fullscreen, IDXGIOutput *target )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_SetFullscreenState( sc->inner, fullscreen, target );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetFullscreenState( IDXGISwapChain4 *iface,
        BOOL *fullscreen, IDXGIOutput **target )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetFullscreenState( sc->inner, fullscreen, target );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetDesc( IDXGISwapChain4 *iface,
        DXGI_SWAP_CHAIN_DESC *desc )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    HRESULT hr = IDXGISwapChain3_GetDesc( sc->inner, desc );
    if (SUCCEEDED(hr))
    {
        desc->SampleDesc.Count = sc->samples;
        desc->SampleDesc.Quality = sc->quality;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_ResizeBuffers( IDXGISwapChain4 *iface,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    TRACE( "iface %p, buffer_count %u, %ux%u, format %u, flags %#x.\n",
           iface, buffer_count, width, height, format, flags );
    return swapchain_do_resize( sc, buffer_count, width, height, format, flags );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_ResizeTarget( IDXGISwapChain4 *iface,
        const DXGI_MODE_DESC *target_mode_desc )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_ResizeTarget( sc->inner, target_mode_desc );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetContainingOutput( IDXGISwapChain4 *iface,
        IDXGIOutput **output )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetContainingOutput( sc->inner, output );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetFrameStatistics( IDXGISwapChain4 *iface,
        DXGI_FRAME_STATISTICS *stats )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetFrameStatistics( sc->inner, stats );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetLastPresentCount( IDXGISwapChain4 *iface,
        UINT *last_present_count )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetLastPresentCount( sc->inner, last_present_count );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetDesc1( IDXGISwapChain4 *iface,
        DXGI_SWAP_CHAIN_DESC1 *desc )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    HRESULT hr = IDXGISwapChain3_GetDesc1( sc->inner, desc );
    if (SUCCEEDED(hr))
    {
        desc->SampleDesc.Count = sc->samples;
        desc->SampleDesc.Quality = sc->quality;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetFullscreenDesc( IDXGISwapChain4 *iface,
        DXGI_SWAP_CHAIN_FULLSCREEN_DESC *desc )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetFullscreenDesc( sc->inner, desc );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetHwnd( IDXGISwapChain4 *iface, HWND *hwnd )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetHwnd( sc->inner, hwnd );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetCoreWindow( IDXGISwapChain4 *iface,
        REFIID riid, void **core_window )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetCoreWindow( sc->inner, riid, core_window );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_Present1( IDXGISwapChain4 *iface,
        UINT sync_interval, UINT flags, const DXGI_PRESENT_PARAMETERS *params )
{
    return d3d11on12_swapchain_Present( iface, sync_interval, flags );
}

static BOOL STDMETHODCALLTYPE d3d11on12_swapchain_IsTemporaryMonoSupported( IDXGISwapChain4 *iface )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_IsTemporaryMonoSupported( sc->inner );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetRestrictToOutput( IDXGISwapChain4 *iface,
        IDXGIOutput **output )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetRestrictToOutput( sc->inner, output );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_SetBackgroundColor( IDXGISwapChain4 *iface,
        const DXGI_RGBA *color )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_SetBackgroundColor( sc->inner, color );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetBackgroundColor( IDXGISwapChain4 *iface,
        DXGI_RGBA *color )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetBackgroundColor( sc->inner, color );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_SetRotation( IDXGISwapChain4 *iface,
        DXGI_MODE_ROTATION rotation )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_SetRotation( sc->inner, rotation );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetRotation( IDXGISwapChain4 *iface,
        DXGI_MODE_ROTATION *rotation )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetRotation( sc->inner, rotation );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_SetSourceSize( IDXGISwapChain4 *iface,
        UINT width, UINT height )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_SetSourceSize( sc->inner, width, height );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetSourceSize( IDXGISwapChain4 *iface,
        UINT *width, UINT *height )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetSourceSize( sc->inner, width, height );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_SetMaximumFrameLatency( IDXGISwapChain4 *iface,
        UINT max_latency )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_SetMaximumFrameLatency( sc->inner, max_latency );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetMaximumFrameLatency( IDXGISwapChain4 *iface,
        UINT *max_latency )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetMaximumFrameLatency( sc->inner, max_latency );
}

static HANDLE STDMETHODCALLTYPE d3d11on12_swapchain_GetFrameLatencyWaitableObject( IDXGISwapChain4 *iface )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetFrameLatencyWaitableObject( sc->inner );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_SetMatrixTransform( IDXGISwapChain4 *iface,
        const DXGI_MATRIX_3X2_F *matrix )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_SetMatrixTransform( sc->inner, matrix );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_GetMatrixTransform( IDXGISwapChain4 *iface,
        DXGI_MATRIX_3X2_F *matrix )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetMatrixTransform( sc->inner, matrix );
}

static UINT STDMETHODCALLTYPE d3d11on12_swapchain_GetCurrentBackBufferIndex( IDXGISwapChain4 *iface )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_GetCurrentBackBufferIndex( sc->inner );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_CheckColorSpaceSupport( IDXGISwapChain4 *iface,
        DXGI_COLOR_SPACE_TYPE color_space, UINT *color_space_support )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_CheckColorSpaceSupport( sc->inner, color_space, color_space_support );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_SetColorSpace1( IDXGISwapChain4 *iface,
        DXGI_COLOR_SPACE_TYPE color_space )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    return IDXGISwapChain3_SetColorSpace1( sc->inner, color_space );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_ResizeBuffers1( IDXGISwapChain4 *iface,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags,
        const UINT *node_mask, IUnknown *const *present_queue )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    TRACE( "iface %p, buffer_count %u, %ux%u, format %u, flags %#x (node/queue ignored).\n",
           iface, buffer_count, width, height, format, flags );
    return swapchain_do_resize( sc, buffer_count, width, height, format, flags );
}

static HRESULT STDMETHODCALLTYPE d3d11on12_swapchain_SetHDRMetaData( IDXGISwapChain4 *iface,
        DXGI_HDR_METADATA_TYPE type, UINT size, void *metadata )
{
    struct d3d11on12_swapchain *sc = impl_from_IDXGISwapChain4( iface );
    IDXGISwapChain4 *inner;
    HRESULT hr;

    if (FAILED(hr = IDXGISwapChain3_QueryInterface( sc->inner, &IID_IDXGISwapChain4, (void **)&inner ))) return hr;
    hr = IDXGISwapChain4_SetHDRMetaData( inner, type, size, metadata );
    IDXGISwapChain4_Release( inner );
    return hr;
}

static const IDXGISwapChain4Vtbl d3d11on12_swapchain_vtbl =
{
    d3d11on12_swapchain_QueryInterface,
    d3d11on12_swapchain_AddRef,
    d3d11on12_swapchain_Release,
    d3d11on12_swapchain_SetPrivateData,
    d3d11on12_swapchain_SetPrivateDataInterface,
    d3d11on12_swapchain_GetPrivateData,
    d3d11on12_swapchain_GetParent,
    d3d11on12_swapchain_GetDevice,
    d3d11on12_swapchain_Present,
    d3d11on12_swapchain_GetBuffer,
    d3d11on12_swapchain_SetFullscreenState,
    d3d11on12_swapchain_GetFullscreenState,
    d3d11on12_swapchain_GetDesc,
    d3d11on12_swapchain_ResizeBuffers,
    d3d11on12_swapchain_ResizeTarget,
    d3d11on12_swapchain_GetContainingOutput,
    d3d11on12_swapchain_GetFrameStatistics,
    d3d11on12_swapchain_GetLastPresentCount,
    d3d11on12_swapchain_GetDesc1,
    d3d11on12_swapchain_GetFullscreenDesc,
    d3d11on12_swapchain_GetHwnd,
    d3d11on12_swapchain_GetCoreWindow,
    d3d11on12_swapchain_Present1,
    d3d11on12_swapchain_IsTemporaryMonoSupported,
    d3d11on12_swapchain_GetRestrictToOutput,
    d3d11on12_swapchain_SetBackgroundColor,
    d3d11on12_swapchain_GetBackgroundColor,
    d3d11on12_swapchain_SetRotation,
    d3d11on12_swapchain_GetRotation,
    d3d11on12_swapchain_SetSourceSize,
    d3d11on12_swapchain_GetSourceSize,
    d3d11on12_swapchain_SetMaximumFrameLatency,
    d3d11on12_swapchain_GetMaximumFrameLatency,
    d3d11on12_swapchain_GetFrameLatencyWaitableObject,
    d3d11on12_swapchain_SetMatrixTransform,
    d3d11on12_swapchain_GetMatrixTransform,
    d3d11on12_swapchain_GetCurrentBackBufferIndex,
    d3d11on12_swapchain_CheckColorSpaceSupport,
    d3d11on12_swapchain_SetColorSpace1,
    d3d11on12_swapchain_ResizeBuffers1,
    d3d11on12_swapchain_SetHDRMetaData,
};

HRESULT d3d11on12_swapchain_create( IUnknown *fe_device, IDXGISwapChain1 *inner1,
        const DXGI_SWAP_CHAIN_DESC1 *desc, IDXGISwapChain1 **swapchain )
{
    struct d3d11on12_swapchain *sc;
    ID3D11Device *fe_dev11 = NULL;
    HRESULT hr;

    *swapchain = NULL;

    if (!(sc = calloc( 1, sizeof(*sc) )))
        return E_OUTOFMEMORY;
    sc->IDXGISwapChain4_iface.lpVtbl = &d3d11on12_swapchain_vtbl;
    sc->refcount = 1;
    sc->bitblt = desc->SwapEffect == DXGI_SWAP_EFFECT_DISCARD || desc->SwapEffect == DXGI_SWAP_EFFECT_SEQUENTIAL;
    sc->samples = max( desc->SampleDesc.Count, 1 );
    sc->quality = sc->samples > 1 ? desc->SampleDesc.Quality : 0;

    if (FAILED(hr = IDXGISwapChain1_QueryInterface( inner1, &IID_IDXGISwapChain3, (void **)&sc->inner )))
    {
        ERR( "inner swapchain has no IDXGISwapChain3 (hr %#lx).\n", (long)hr );
        goto fail;
    }
    IUnknown_AddRef( fe_device );
    sc->fe_device = fe_device;
    if (FAILED(hr = IUnknown_QueryInterface( fe_device, &IID_D12MT_FEWrapDevice, (void **)&sc->wrapdev )))
    {
        ERR( "FE device has no wrap facet (IID_D12MT_FEWrapDevice, hr %#lx).\n", (long)hr );
        goto fail;
    }
    if (FAILED(hr = IUnknown_QueryInterface( fe_device, &IID_ID3D11Device, (void **)&fe_dev11 )))
    {
        ERR( "FE device has no ID3D11Device (hr %#lx).\n", (long)hr );
        goto fail;
    }
    ID3D11Device_GetImmediateContext( fe_dev11, &sc->fe_ctx );
    ID3D11Device_Release( fe_dev11 );
    fe_dev11 = NULL;
    if (!sc->fe_ctx) { hr = E_FAIL; goto fail; }

    if (FAILED(hr = swapchain_setup_wrap( sc )))
    {
        ERR( "initial wrap setup failed (hr %#lx).\n", (long)hr );
        goto fail;
    }
    if (FAILED(hr = swapchain_setup_msaa( sc )))
    {
        ERR( "%u-sample back buffer failed (hr %#lx).\n", sc->samples, (long)hr );
        goto fail;
    }

    TRACE( "FE (d12mt) D3D11 outer swapchain %p over inner %p, wrap %p.\n",
           sc, sc->inner, sc->wrap );
    *swapchain = (IDXGISwapChain1 *)&sc->IDXGISwapChain4_iface;
    return S_OK;

fail:
    if (fe_dev11) ID3D11Device_Release( fe_dev11 );
    IDXGISwapChain4_Release( &sc->IDXGISwapChain4_iface );
    return hr;
}
