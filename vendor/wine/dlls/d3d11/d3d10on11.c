/*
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

#define COBJMACROS
#include <stdarg.h>
#include <string.h>
#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "d3d10on11.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d11);

static inline void *d11_of( const void *face )
{
    return face ? (void *)((void **)face - 1) : NULL;
}

static inline void *d10_of( const void *d11 )
{
    return d11 ? (void *)((void **)d11 + 1) : NULL;
}

static inline void *set_face( void *d11, const void *vtbl )
{
    ((const void **)d11)[1] = vtbl;
    return (void **)d11 + 1;
}

static inline struct d3d10on11_device *impl_from_ID3D10Device1( ID3D10Device1 *iface )
{
    return CONTAINING_RECORD( iface, struct d3d10on11_device, vtbl );
}

static HRESULT STDMETHODCALLTYPE child_QueryInterface( ID3D10DeviceChild *iface, REFIID iid, void **out )
{
    return IUnknown_QueryInterface( (IUnknown *)d11_of( iface ), iid, out );
}

static ULONG STDMETHODCALLTYPE child_AddRef( ID3D10DeviceChild *iface )
{
    return IUnknown_AddRef( (IUnknown *)d11_of( iface ) );
}

static ULONG STDMETHODCALLTYPE child_Release( ID3D10DeviceChild *iface )
{
    return IUnknown_Release( (IUnknown *)d11_of( iface ) );
}

static void STDMETHODCALLTYPE child_GetDevice( ID3D10DeviceChild *iface, ID3D10Device **device )
{
    ID3D11Device *d11;

    ID3D11DeviceChild_GetDevice( (ID3D11DeviceChild *)d11_of( iface ), &d11 );
    if (FAILED( ID3D11Device_QueryInterface( d11, &IID_ID3D10Device, (void **)device ) )) *device = NULL;
    ID3D11Device_Release( d11 );
}

static HRESULT STDMETHODCALLTYPE child_GetPrivateData( ID3D10DeviceChild *iface, REFGUID guid, UINT *size, void *data )
{
    return ID3D11DeviceChild_GetPrivateData( (ID3D11DeviceChild *)d11_of( iface ), guid, size, data );
}

static HRESULT STDMETHODCALLTYPE child_SetPrivateData( ID3D10DeviceChild *iface, REFGUID guid, UINT size, const void *data )
{
    return ID3D11DeviceChild_SetPrivateData( (ID3D11DeviceChild *)d11_of( iface ), guid, size, data );
}

static HRESULT STDMETHODCALLTYPE child_SetPrivateDataInterface( ID3D10DeviceChild *iface, REFGUID guid, const IUnknown *object )
{
    return ID3D11DeviceChild_SetPrivateDataInterface( (ID3D11DeviceChild *)d11_of( iface ), guid, object );
}

#define CHILD_SLOTS( IFACE )                                                                \
    (HRESULT (STDMETHODCALLTYPE *)( IFACE *, REFIID, void ** ))child_QueryInterface,        \
    (ULONG (STDMETHODCALLTYPE *)( IFACE * ))child_AddRef,                                   \
    (ULONG (STDMETHODCALLTYPE *)( IFACE * ))child_Release,                                  \
    (void (STDMETHODCALLTYPE *)( IFACE *, ID3D10Device ** ))child_GetDevice,                \
    (HRESULT (STDMETHODCALLTYPE *)( IFACE *, REFGUID, UINT *, void * ))child_GetPrivateData, \
    (HRESULT (STDMETHODCALLTYPE *)( IFACE *, REFGUID, UINT, const void * ))child_SetPrivateData, \
    (HRESULT (STDMETHODCALLTYPE *)( IFACE *, REFGUID, const IUnknown * ))child_SetPrivateDataInterface

static void STDMETHODCALLTYPE resource_GetType( ID3D10Resource *iface, D3D10_RESOURCE_DIMENSION *dimension )
{
    ID3D11Resource_GetType( (ID3D11Resource *)d11_of( iface ), (D3D11_RESOURCE_DIMENSION *)dimension );
}

static void STDMETHODCALLTYPE resource_SetEvictionPriority( ID3D10Resource *iface, UINT priority )
{
    ID3D11Resource_SetEvictionPriority( (ID3D11Resource *)d11_of( iface ), priority );
}

static UINT STDMETHODCALLTYPE resource_GetEvictionPriority( ID3D10Resource *iface )
{
    return ID3D11Resource_GetEvictionPriority( (ID3D11Resource *)d11_of( iface ) );
}

#define RESOURCE_SLOTS( IFACE )                                                             \
    CHILD_SLOTS( IFACE ),                                                                   \
    (void (STDMETHODCALLTYPE *)( IFACE *, D3D10_RESOURCE_DIMENSION * ))resource_GetType,    \
    (void (STDMETHODCALLTYPE *)( IFACE *, UINT ))resource_SetEvictionPriority,              \
    (UINT (STDMETHODCALLTYPE *)( IFACE * ))resource_GetEvictionPriority

static HRESULT resource_map( const void *iface, UINT sub_resource, D3D10_MAP type, UINT flags,
        D3D11_MAPPED_SUBRESOURCE *mapped )
{
    ID3D11DeviceContext *context;
    ID3D11Device *device;
    HRESULT hr;

    ID3D11DeviceChild_GetDevice( (ID3D11DeviceChild *)d11_of( iface ), &device );
    ID3D11Device_GetImmediateContext( device, &context );
    memset( mapped, 0, sizeof(*mapped) );
    hr = ID3D11DeviceContext_Map( context, (ID3D11Resource *)d11_of( iface ), sub_resource, (D3D11_MAP)type, flags, mapped );
    ID3D11DeviceContext_Release( context );
    ID3D11Device_Release( device );
    return hr;
}

static void resource_unmap( const void *iface, UINT sub_resource )
{
    ID3D11DeviceContext *context;
    ID3D11Device *device;

    ID3D11DeviceChild_GetDevice( (ID3D11DeviceChild *)d11_of( iface ), &device );
    ID3D11Device_GetImmediateContext( device, &context );
    ID3D11DeviceContext_Unmap( context, (ID3D11Resource *)d11_of( iface ), sub_resource );
    ID3D11DeviceContext_Release( context );
    ID3D11Device_Release( device );
}

static UINT d10_misc_flags( UINT misc )
{
    UINT ret = misc & (D3D11_RESOURCE_MISC_GENERATE_MIPS | D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_TEXTURECUBE);
    if (misc & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) ret |= D3D10_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    if (misc & D3D11_RESOURCE_MISC_GDI_COMPATIBLE) ret |= D3D10_RESOURCE_MISC_GDI_COMPATIBLE;
    return ret;
}

static BOOL d11_misc_flags( UINT misc, UINT *ret )
{
    if (misc & ~(D3D10_RESOURCE_MISC_GENERATE_MIPS | D3D10_RESOURCE_MISC_SHARED | D3D10_RESOURCE_MISC_TEXTURECUBE
            | D3D10_RESOURCE_MISC_SHARED_KEYEDMUTEX | D3D10_RESOURCE_MISC_GDI_COMPATIBLE)) return FALSE;
    *ret = misc & (D3D10_RESOURCE_MISC_GENERATE_MIPS | D3D10_RESOURCE_MISC_SHARED | D3D10_RESOURCE_MISC_TEXTURECUBE);
    if (misc & D3D10_RESOURCE_MISC_SHARED_KEYEDMUTEX) *ret |= D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    if (misc & D3D10_RESOURCE_MISC_GDI_COMPATIBLE) *ret |= D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
    return TRUE;
}

static HRESULT STDMETHODCALLTYPE buffer_Map( ID3D10Buffer *iface, D3D10_MAP type, UINT flags, void **data )
{
    D3D11_MAPPED_SUBRESOURCE mapped;
    HRESULT hr;

    if (!data) return E_INVALIDARG;
    hr = resource_map( iface, 0, type, flags, &mapped );
    *data = SUCCEEDED(hr) ? mapped.pData : NULL;
    return hr;
}

static void STDMETHODCALLTYPE buffer_Unmap( ID3D10Buffer *iface )
{
    resource_unmap( iface, 0 );
}

static void STDMETHODCALLTYPE buffer_GetDesc( ID3D10Buffer *iface, D3D10_BUFFER_DESC *desc )
{
    D3D11_BUFFER_DESC d;

    ID3D11Buffer_GetDesc( (ID3D11Buffer *)d11_of( iface ), &d );
    desc->ByteWidth = d.ByteWidth;
    desc->Usage = (D3D10_USAGE)d.Usage;
    desc->BindFlags = d.BindFlags;
    desc->CPUAccessFlags = d.CPUAccessFlags;
    desc->MiscFlags = d10_misc_flags( d.MiscFlags );
}

static const ID3D10BufferVtbl buffer_vtbl =
{
    RESOURCE_SLOTS( ID3D10Buffer ),
    buffer_Map,
    buffer_Unmap,
    buffer_GetDesc,
};

static HRESULT STDMETHODCALLTYPE tex1d_Map( ID3D10Texture1D *iface, UINT sub_resource, D3D10_MAP type, UINT flags, void **data )
{
    D3D11_MAPPED_SUBRESOURCE mapped;
    HRESULT hr;

    if (!data) return E_INVALIDARG;
    hr = resource_map( iface, sub_resource, type, flags, &mapped );
    *data = SUCCEEDED(hr) ? mapped.pData : NULL;
    return hr;
}

static void STDMETHODCALLTYPE tex1d_Unmap( ID3D10Texture1D *iface, UINT sub_resource )
{
    resource_unmap( iface, sub_resource );
}

static void STDMETHODCALLTYPE tex1d_GetDesc( ID3D10Texture1D *iface, D3D10_TEXTURE1D_DESC *desc )
{
    ID3D11Texture1D_GetDesc( (ID3D11Texture1D *)d11_of( iface ), (D3D11_TEXTURE1D_DESC *)desc );
    desc->MiscFlags = d10_misc_flags( desc->MiscFlags );
}

static const ID3D10Texture1DVtbl tex1d_vtbl =
{
    RESOURCE_SLOTS( ID3D10Texture1D ),
    tex1d_Map,
    tex1d_Unmap,
    tex1d_GetDesc,
};

static HRESULT STDMETHODCALLTYPE tex2d_Map( ID3D10Texture2D *iface, UINT sub_resource, D3D10_MAP type, UINT flags,
        D3D10_MAPPED_TEXTURE2D *data )
{
    D3D11_MAPPED_SUBRESOURCE mapped;
    HRESULT hr;

    if (!data) return E_INVALIDARG;
    hr = resource_map( iface, sub_resource, type, flags, &mapped );
    data->pData = SUCCEEDED(hr) ? mapped.pData : NULL;
    data->RowPitch = SUCCEEDED(hr) ? mapped.RowPitch : 0;
    return hr;
}

static void STDMETHODCALLTYPE tex2d_Unmap( ID3D10Texture2D *iface, UINT sub_resource )
{
    resource_unmap( iface, sub_resource );
}

static void STDMETHODCALLTYPE tex2d_GetDesc( ID3D10Texture2D *iface, D3D10_TEXTURE2D_DESC *desc )
{
    ID3D11Texture2D_GetDesc( (ID3D11Texture2D *)d11_of( iface ), (D3D11_TEXTURE2D_DESC *)desc );
    desc->MiscFlags = d10_misc_flags( desc->MiscFlags );
}

static const ID3D10Texture2DVtbl texture_vtbl =
{
    RESOURCE_SLOTS( ID3D10Texture2D ),
    tex2d_Map,
    tex2d_Unmap,
    tex2d_GetDesc,
};

static HRESULT STDMETHODCALLTYPE tex3d_Map( ID3D10Texture3D *iface, UINT sub_resource, D3D10_MAP type, UINT flags,
        D3D10_MAPPED_TEXTURE3D *data )
{
    D3D11_MAPPED_SUBRESOURCE mapped;
    HRESULT hr;

    if (!data) return E_INVALIDARG;
    hr = resource_map( iface, sub_resource, type, flags, &mapped );
    data->pData = SUCCEEDED(hr) ? mapped.pData : NULL;
    data->RowPitch = SUCCEEDED(hr) ? mapped.RowPitch : 0;
    data->DepthPitch = SUCCEEDED(hr) ? mapped.DepthPitch : 0;
    return hr;
}

static void STDMETHODCALLTYPE tex3d_Unmap( ID3D10Texture3D *iface, UINT sub_resource )
{
    resource_unmap( iface, sub_resource );
}

static void STDMETHODCALLTYPE tex3d_GetDesc( ID3D10Texture3D *iface, D3D10_TEXTURE3D_DESC *desc )
{
    ID3D11Texture3D_GetDesc( (ID3D11Texture3D *)d11_of( iface ), (D3D11_TEXTURE3D_DESC *)desc );
    desc->MiscFlags = d10_misc_flags( desc->MiscFlags );
}

static const ID3D10Texture3DVtbl tex3d_vtbl =
{
    RESOURCE_SLOTS( ID3D10Texture3D ),
    tex3d_Map,
    tex3d_Unmap,
    tex3d_GetDesc,
};

static void STDMETHODCALLTYPE view_GetResource( ID3D10View *iface, ID3D10Resource **resource )
{
    D3D11_RESOURCE_DIMENSION dimension;
    ID3D11Resource *d11;

    ID3D11View_GetResource( (ID3D11View *)d11_of( iface ), &d11 );
    ID3D11Resource_GetType( d11, &dimension );
    switch (dimension)
    {
    case D3D11_RESOURCE_DIMENSION_BUFFER:    *resource = set_face( d11, &buffer_vtbl ); break;
    case D3D11_RESOURCE_DIMENSION_TEXTURE1D: *resource = set_face( d11, &tex1d_vtbl ); break;
    case D3D11_RESOURCE_DIMENSION_TEXTURE2D: *resource = set_face( d11, &texture_vtbl ); break;
    default:                                 *resource = set_face( d11, &tex3d_vtbl ); break;
    }
}

#define VIEW_SLOTS( IFACE )                                                                 \
    CHILD_SLOTS( IFACE ),                                                                   \
    (void (STDMETHODCALLTYPE *)( IFACE *, ID3D10Resource ** ))view_GetResource

static void STDMETHODCALLTYPE rtv_GetDesc( ID3D10RenderTargetView *iface, D3D10_RENDER_TARGET_VIEW_DESC *desc )
{
    C_ASSERT( sizeof(D3D10_RENDER_TARGET_VIEW_DESC) == sizeof(D3D11_RENDER_TARGET_VIEW_DESC) );
    ID3D11RenderTargetView_GetDesc( (ID3D11RenderTargetView *)d11_of( iface ), (D3D11_RENDER_TARGET_VIEW_DESC *)desc );
}

static const ID3D10RenderTargetViewVtbl rtv_vtbl =
{
    VIEW_SLOTS( ID3D10RenderTargetView ),
    rtv_GetDesc,
};

static void STDMETHODCALLTYPE srv_GetDesc1( ID3D10ShaderResourceView1 *iface, D3D10_SHADER_RESOURCE_VIEW_DESC1 *desc )
{
    C_ASSERT( sizeof(D3D10_SHADER_RESOURCE_VIEW_DESC1) == sizeof(D3D11_SHADER_RESOURCE_VIEW_DESC) );
    ID3D11ShaderResourceView_GetDesc( (ID3D11ShaderResourceView *)d11_of( iface ), (D3D11_SHADER_RESOURCE_VIEW_DESC *)desc );
}

static void STDMETHODCALLTYPE srv_GetDesc( ID3D10ShaderResourceView1 *iface, D3D10_SHADER_RESOURCE_VIEW_DESC *desc )
{
    D3D11_SHADER_RESOURCE_VIEW_DESC d;

    memset( &d, 0, sizeof(d) );
    ID3D11ShaderResourceView_GetDesc( (ID3D11ShaderResourceView *)d11_of( iface ), &d );
    memcpy( desc, &d, sizeof(*desc) );
}

static const ID3D10ShaderResourceView1Vtbl srv_vtbl =
{
    VIEW_SLOTS( ID3D10ShaderResourceView1 ),
    srv_GetDesc,
    srv_GetDesc1,
};

static void STDMETHODCALLTYPE dsv_GetDesc( ID3D10DepthStencilView *iface, D3D10_DEPTH_STENCIL_VIEW_DESC *desc )
{
    D3D11_DEPTH_STENCIL_VIEW_DESC d;

    memset( &d, 0, sizeof(d) );
    ID3D11DepthStencilView_GetDesc( (ID3D11DepthStencilView *)d11_of( iface ), &d );
    desc->Format = d.Format;
    desc->ViewDimension = (D3D10_DSV_DIMENSION)d.ViewDimension;
    memcpy( &desc->Texture1D, &d.Texture1D, sizeof(desc->Texture2DArray) );
}

static const ID3D10DepthStencilViewVtbl dsv_vtbl =
{
    VIEW_SLOTS( ID3D10DepthStencilView ),
    dsv_GetDesc,
};

static const ID3D10VertexShaderVtbl vs_vtbl = { CHILD_SLOTS( ID3D10VertexShader ) };
static const ID3D10PixelShaderVtbl ps_vtbl = { CHILD_SLOTS( ID3D10PixelShader ) };
static const ID3D10GeometryShaderVtbl gs_vtbl = { CHILD_SLOTS( ID3D10GeometryShader ) };
static const ID3D10InputLayoutVtbl il_vtbl = { CHILD_SLOTS( ID3D10InputLayout ) };

static void STDMETHODCALLTYPE sampler_GetDesc( ID3D10SamplerState *iface, D3D10_SAMPLER_DESC *desc )
{
    ID3D11SamplerState_GetDesc( (ID3D11SamplerState *)d11_of( iface ), (D3D11_SAMPLER_DESC *)desc );
}

static const ID3D10SamplerStateVtbl sampler_vtbl = { CHILD_SLOTS( ID3D10SamplerState ), sampler_GetDesc };

static void STDMETHODCALLTYPE rs_GetDesc( ID3D10RasterizerState *iface, D3D10_RASTERIZER_DESC *desc )
{
    ID3D11RasterizerState_GetDesc( (ID3D11RasterizerState *)d11_of( iface ), (D3D11_RASTERIZER_DESC *)desc );
}

static const ID3D10RasterizerStateVtbl rs_vtbl = { CHILD_SLOTS( ID3D10RasterizerState ), rs_GetDesc };

static void STDMETHODCALLTYPE dss_GetDesc( ID3D10DepthStencilState *iface, D3D10_DEPTH_STENCIL_DESC *desc )
{
    ID3D11DepthStencilState_GetDesc( (ID3D11DepthStencilState *)d11_of( iface ), (D3D11_DEPTH_STENCIL_DESC *)desc );
}

static const ID3D10DepthStencilStateVtbl dss_vtbl = { CHILD_SLOTS( ID3D10DepthStencilState ), dss_GetDesc };

static void STDMETHODCALLTYPE bs_GetDesc1( ID3D10BlendState1 *iface, D3D10_BLEND_DESC1 *desc )
{
    C_ASSERT( sizeof(D3D10_BLEND_DESC1) == sizeof(D3D11_BLEND_DESC) );
    ID3D11BlendState_GetDesc( (ID3D11BlendState *)d11_of( iface ), (D3D11_BLEND_DESC *)desc );
}

static void STDMETHODCALLTYPE bs_GetDesc( ID3D10BlendState1 *iface, D3D10_BLEND_DESC *desc )
{
    const D3D11_RENDER_TARGET_BLEND_DESC *factors;
    D3D11_BLEND_DESC d;
    unsigned int i;

    ID3D11BlendState_GetDesc( (ID3D11BlendState *)d11_of( iface ), &d );
    factors = &d.RenderTarget[0];
    for (i = 0; i < 8; i++)
    {
        const D3D11_RENDER_TARGET_BLEND_DESC *rt = &d.RenderTarget[d.IndependentBlendEnable ? i : 0];

        desc->BlendEnable[i] = rt->BlendEnable;
        desc->RenderTargetWriteMask[i] = rt->RenderTargetWriteMask;
        if (rt->BlendEnable && !factors->BlendEnable) factors = rt;
    }
    desc->AlphaToCoverageEnable = d.AlphaToCoverageEnable;
    desc->SrcBlend = (D3D10_BLEND)factors->SrcBlend;
    desc->DestBlend = (D3D10_BLEND)factors->DestBlend;
    desc->BlendOp = (D3D10_BLEND_OP)factors->BlendOp;
    desc->SrcBlendAlpha = (D3D10_BLEND)factors->SrcBlendAlpha;
    desc->DestBlendAlpha = (D3D10_BLEND)factors->DestBlendAlpha;
    desc->BlendOpAlpha = (D3D10_BLEND_OP)factors->BlendOpAlpha;
}

static const ID3D10BlendState1Vtbl bs_vtbl = { CHILD_SLOTS( ID3D10BlendState1 ), bs_GetDesc, bs_GetDesc1 };

static ID3D11DeviceContext *async_context( const void *iface )
{
    ID3D11DeviceContext *context;
    ID3D11Device *device;

    ID3D11DeviceChild_GetDevice( (ID3D11DeviceChild *)d11_of( iface ), &device );
    ID3D11Device_GetImmediateContext( device, &context );
    ID3D11DeviceContext_Release( context );
    ID3D11Device_Release( device );
    return context;
}

static void STDMETHODCALLTYPE query_Begin( ID3D10Query *iface )
{
    ID3D11DeviceContext_Begin( async_context( iface ), (ID3D11Asynchronous *)d11_of( iface ) );
}

static void STDMETHODCALLTYPE query_End( ID3D10Query *iface )
{
    ID3D11DeviceContext_End( async_context( iface ), (ID3D11Asynchronous *)d11_of( iface ) );
}

static UINT STDMETHODCALLTYPE query_GetDataSize( ID3D10Query *iface )
{
    UINT size = ID3D11Asynchronous_GetDataSize( (ID3D11Asynchronous *)d11_of( iface ) );

    if (size == sizeof(D3D11_QUERY_DATA_PIPELINE_STATISTICS)) return sizeof(D3D10_QUERY_DATA_PIPELINE_STATISTICS);
    return size;
}

static HRESULT STDMETHODCALLTYPE query_GetData( ID3D10Query *iface, void *data, UINT size, UINT flags )
{
    ID3D11Asynchronous *async = (ID3D11Asynchronous *)d11_of( iface );
    D3D11_QUERY_DATA_PIPELINE_STATISTICS statistics;
    HRESULT hr;

    if (ID3D11Asynchronous_GetDataSize( async ) != sizeof(statistics))
        return ID3D11DeviceContext_GetData( async_context( iface ), async, data, size, flags );
    if (size && size != sizeof(D3D10_QUERY_DATA_PIPELINE_STATISTICS)) return E_INVALIDARG;
    hr = ID3D11DeviceContext_GetData( async_context( iface ), async, size ? &statistics : NULL,
            size ? sizeof(statistics) : 0, flags );
    if (hr == S_OK && data && size) memcpy( data, &statistics, size );
    return hr;
}

static void STDMETHODCALLTYPE query_GetDesc( ID3D10Query *iface, D3D10_QUERY_DESC *desc )
{
    ID3D11Query_GetDesc( (ID3D11Query *)d11_of( iface ), (D3D11_QUERY_DESC *)desc );
}

#define QUERY_SLOTS( IFACE )                                                                \
    CHILD_SLOTS( IFACE ),                                                                   \
    (void (STDMETHODCALLTYPE *)( IFACE * ))query_Begin,                                     \
    (void (STDMETHODCALLTYPE *)( IFACE * ))query_End,                                       \
    (HRESULT (STDMETHODCALLTYPE *)( IFACE *, void *, UINT, UINT ))query_GetData,            \
    (UINT (STDMETHODCALLTYPE *)( IFACE * ))query_GetDataSize,                               \
    (void (STDMETHODCALLTYPE *)( IFACE *, D3D10_QUERY_DESC * ))query_GetDesc

static const ID3D10QueryVtbl query_vtbl = { QUERY_SLOTS( ID3D10Query ) };
static const ID3D10PredicateVtbl predicate_vtbl = { QUERY_SLOTS( ID3D10Predicate ) };

const void *d3d10on11_face( enum d3d10on11_kind kind, REFIID riid )
{
#define IS( IFACE ) IsEqualGUID( riid, &IID_##IFACE )
    BOOL child = IS( ID3D10DeviceChild ), resource = child || IS( ID3D10Resource ), view = child || IS( ID3D10View );
    BOOL async = child || IS( ID3D10Asynchronous ) || IS( ID3D10Query );

    switch (kind)
    {
    case D3D10ON11_buffer:    return resource || IS( ID3D10Buffer ) ? &buffer_vtbl : NULL;
    case D3D10ON11_tex1d:     return resource || IS( ID3D10Texture1D ) ? &tex1d_vtbl : NULL;
    case D3D10ON11_texture:   return resource || IS( ID3D10Texture2D ) ? &texture_vtbl : NULL;
    case D3D10ON11_tex3d:     return resource || IS( ID3D10Texture3D ) ? &tex3d_vtbl : NULL;
    case D3D10ON11_rtv:       return view || IS( ID3D10RenderTargetView ) ? &rtv_vtbl : NULL;
    case D3D10ON11_srv:       return view || IS( ID3D10ShaderResourceView ) || IS( ID3D10ShaderResourceView1 ) ? &srv_vtbl : NULL;
    case D3D10ON11_dsv:       return view || IS( ID3D10DepthStencilView ) ? &dsv_vtbl : NULL;
    case D3D10ON11_vs:        return child || IS( ID3D10VertexShader ) ? &vs_vtbl : NULL;
    case D3D10ON11_ps:        return child || IS( ID3D10PixelShader ) ? &ps_vtbl : NULL;
    case D3D10ON11_gs:        return child || IS( ID3D10GeometryShader ) ? &gs_vtbl : NULL;
    case D3D10ON11_il:        return child || IS( ID3D10InputLayout ) ? &il_vtbl : NULL;
    case D3D10ON11_sampler:   return child || IS( ID3D10SamplerState ) ? &sampler_vtbl : NULL;
    case D3D10ON11_rs:        return child || IS( ID3D10RasterizerState ) ? &rs_vtbl : NULL;
    case D3D10ON11_dss:       return child || IS( ID3D10DepthStencilState ) ? &dss_vtbl : NULL;
    case D3D10ON11_bs:        return child || IS( ID3D10BlendState ) || IS( ID3D10BlendState1 ) ? &bs_vtbl : NULL;
    case D3D10ON11_query:     return async ? &query_vtbl : NULL;
    case D3D10ON11_predicate: return async || IS( ID3D10Predicate ) ? &predicate_vtbl : NULL;
    default:                  return NULL;
    }
#undef IS
}

#define DEV( iface ) (impl_from_ID3D10Device1( iface )->d11)
#define CTX( iface ) (impl_from_ID3D10Device1( iface )->context)

static HRESULT STDMETHODCALLTYPE device_QueryInterface( ID3D10Device1 *iface, REFIID riid, void **object )
{
    return ID3D11Device_QueryInterface( DEV( iface ), riid, object );
}

static ULONG STDMETHODCALLTYPE device_AddRef( ID3D10Device1 *iface )
{
    return ID3D11Device_AddRef( DEV( iface ) );
}

static ULONG STDMETHODCALLTYPE device_Release( ID3D10Device1 *iface )
{
    return ID3D11Device_Release( DEV( iface ) );
}

#define UNWRAP( type, array, faces, count, max )                                            \
    type *array[max];                                                                       \
    UINT i_;                                                                                \
    if ((count) > (max)) { WARN( "%u is more than %u slots.\n", (count), (max) ); return; } \
    for (i_ = 0; i_ < (count); i_++) array[i_] = (faces) ? d11_of( (faces)[i_] ) : NULL

static void wrap_array( void **objects, UINT count )
{
    UINT i;
    if (objects) for (i = 0; i < count; i++) objects[i] = d10_of( objects[i] );
}

#define STAGE_METHODS( Stage, Shader, tag )                                                 \
static void STDMETHODCALLTYPE device_##Stage##SetShader( ID3D10Device1 *iface, ID3D10##Shader *shader ) \
{ ID3D11DeviceContext_##Stage##SetShader( CTX( iface ), d11_of( shader ), NULL, 0 ); }      \
static void STDMETHODCALLTYPE device_##Stage##GetShader( ID3D10Device1 *iface, ID3D10##Shader **shader ) \
{                                                                                          \
    ID3D11##Shader *d11 = NULL;                                                            \
    ID3D11DeviceContext_##Stage##GetShader( CTX( iface ), &d11, NULL, NULL );               \
    *shader = d10_of( d11 );                                                               \
}                                                                                          \
static void STDMETHODCALLTYPE device_##Stage##SetConstantBuffers( ID3D10Device1 *iface,     \
        UINT start, UINT count, ID3D10Buffer *const *buffers )                             \
{                                                                                          \
    UNWRAP( ID3D11Buffer, d11, buffers, count, D3D10_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT ); \
    ID3D11DeviceContext_##Stage##SetConstantBuffers( CTX( iface ), start, count, d11 );     \
}                                                                                          \
static void STDMETHODCALLTYPE device_##Stage##GetConstantBuffers( ID3D10Device1 *iface,     \
        UINT start, UINT count, ID3D10Buffer **buffers )                                   \
{                                                                                          \
    ID3D11DeviceContext_##Stage##GetConstantBuffers( CTX( iface ), start, count, (ID3D11Buffer **)buffers ); \
    wrap_array( (void **)buffers, count );                                                 \
}                                                                                          \
static void STDMETHODCALLTYPE device_##Stage##SetShaderResources( ID3D10Device1 *iface,     \
        UINT start, UINT count, ID3D10ShaderResourceView *const *views )                   \
{                                                                                          \
    UNWRAP( ID3D11ShaderResourceView, d11, views, count, D3D10_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT ); \
    ID3D11DeviceContext_##Stage##SetShaderResources( CTX( iface ), start, count, d11 );     \
}                                                                                          \
static void STDMETHODCALLTYPE device_##Stage##GetShaderResources( ID3D10Device1 *iface,     \
        UINT start, UINT count, ID3D10ShaderResourceView **views )                         \
{                                                                                          \
    ID3D11DeviceContext_##Stage##GetShaderResources( CTX( iface ), start, count, (ID3D11ShaderResourceView **)views ); \
    wrap_array( (void **)views, count );                                                   \
}                                                                                          \
static void STDMETHODCALLTYPE device_##Stage##SetSamplers( ID3D10Device1 *iface,            \
        UINT start, UINT count, ID3D10SamplerState *const *samplers )                      \
{                                                                                          \
    UNWRAP( ID3D11SamplerState, d11, samplers, count, D3D10_COMMONSHADER_SAMPLER_SLOT_COUNT ); \
    ID3D11DeviceContext_##Stage##SetSamplers( CTX( iface ), start, count, d11 );            \
}                                                                                          \
static void STDMETHODCALLTYPE device_##Stage##GetSamplers( ID3D10Device1 *iface,            \
        UINT start, UINT count, ID3D10SamplerState **samplers )                            \
{                                                                                          \
    ID3D11DeviceContext_##Stage##GetSamplers( CTX( iface ), start, count, (ID3D11SamplerState **)samplers ); \
    wrap_array( (void **)samplers, count );                                                \
}

STAGE_METHODS( VS, VertexShader, vs )
STAGE_METHODS( GS, GeometryShader, gs )
STAGE_METHODS( PS, PixelShader, ps )

static void STDMETHODCALLTYPE device_DrawIndexed( ID3D10Device1 *iface, UINT count, UINT start, INT base )
{
    ID3D11DeviceContext_DrawIndexed( CTX( iface ), count, start, base );
}

static void STDMETHODCALLTYPE device_Draw( ID3D10Device1 *iface, UINT count, UINT start )
{
    ID3D11DeviceContext_Draw( CTX( iface ), count, start );
}

static void STDMETHODCALLTYPE device_DrawIndexedInstanced( ID3D10Device1 *iface, UINT count, UINT instances,
        UINT start, INT base, UINT start_instance )
{
    ID3D11DeviceContext_DrawIndexedInstanced( CTX( iface ), count, instances, start, base, start_instance );
}

static void STDMETHODCALLTYPE device_DrawInstanced( ID3D10Device1 *iface, UINT count, UINT instances,
        UINT start, UINT start_instance )
{
    ID3D11DeviceContext_DrawInstanced( CTX( iface ), count, instances, start, start_instance );
}

static void STDMETHODCALLTYPE device_DrawAuto( ID3D10Device1 *iface )
{
    ID3D11DeviceContext_DrawAuto( CTX( iface ) );
}

static void STDMETHODCALLTYPE device_IASetInputLayout( ID3D10Device1 *iface, ID3D10InputLayout *layout )
{
    ID3D11DeviceContext_IASetInputLayout( CTX( iface ), d11_of( layout ) );
}

static void STDMETHODCALLTYPE device_IAGetInputLayout( ID3D10Device1 *iface, ID3D10InputLayout **layout )
{
    ID3D11InputLayout *d11 = NULL;
    ID3D11DeviceContext_IAGetInputLayout( CTX( iface ), &d11 );
    *layout = d10_of( d11 );
}

static void STDMETHODCALLTYPE device_IASetVertexBuffers( ID3D10Device1 *iface, UINT start, UINT count,
        ID3D10Buffer *const *buffers, const UINT *strides, const UINT *offsets )
{
    UNWRAP( ID3D11Buffer, d11, buffers, count, D3D10_1_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT );
    ID3D11DeviceContext_IASetVertexBuffers( CTX( iface ), start, count, d11, strides, offsets );
}

static void STDMETHODCALLTYPE device_IAGetVertexBuffers( ID3D10Device1 *iface, UINT start, UINT count,
        ID3D10Buffer **buffers, UINT *strides, UINT *offsets )
{
    ID3D11DeviceContext_IAGetVertexBuffers( CTX( iface ), start, count, (ID3D11Buffer **)buffers, strides, offsets );
    wrap_array( (void **)buffers, count );
}

static void STDMETHODCALLTYPE device_IASetIndexBuffer( ID3D10Device1 *iface, ID3D10Buffer *buffer, DXGI_FORMAT format,
        UINT offset )
{
    ID3D11DeviceContext_IASetIndexBuffer( CTX( iface ), d11_of( buffer ), format, offset );
}

static void STDMETHODCALLTYPE device_IAGetIndexBuffer( ID3D10Device1 *iface, ID3D10Buffer **buffer, DXGI_FORMAT *format,
        UINT *offset )
{
    ID3D11Buffer *d11 = NULL;
    ID3D11DeviceContext_IAGetIndexBuffer( CTX( iface ), buffer ? &d11 : NULL, format, offset );
    if (buffer) *buffer = d10_of( d11 );
}

static void STDMETHODCALLTYPE device_IASetPrimitiveTopology( ID3D10Device1 *iface, D3D10_PRIMITIVE_TOPOLOGY topology )
{
    ID3D11DeviceContext_IASetPrimitiveTopology( CTX( iface ), (D3D11_PRIMITIVE_TOPOLOGY)topology );
}

static void STDMETHODCALLTYPE device_IAGetPrimitiveTopology( ID3D10Device1 *iface, D3D10_PRIMITIVE_TOPOLOGY *topology )
{
    ID3D11DeviceContext_IAGetPrimitiveTopology( CTX( iface ), (D3D11_PRIMITIVE_TOPOLOGY *)topology );
}

static void STDMETHODCALLTYPE device_SetPredication( ID3D10Device1 *iface, ID3D10Predicate *predicate, BOOL value )
{
    ID3D11DeviceContext_SetPredication( CTX( iface ), d11_of( predicate ), value );
}

static void STDMETHODCALLTYPE device_GetPredication( ID3D10Device1 *iface, ID3D10Predicate **predicate, BOOL *value )
{
    ID3D11Predicate *d11 = NULL;
    ID3D11DeviceContext_GetPredication( CTX( iface ), predicate ? &d11 : NULL, value );
    if (predicate) *predicate = d10_of( d11 );
}

static void STDMETHODCALLTYPE device_OMSetRenderTargets( ID3D10Device1 *iface, UINT count,
        ID3D10RenderTargetView *const *views, ID3D10DepthStencilView *depth )
{
    UNWRAP( ID3D11RenderTargetView, d11, views, count, D3D10_SIMULTANEOUS_RENDER_TARGET_COUNT );
    ID3D11DeviceContext_OMSetRenderTargets( CTX( iface ), count, d11, d11_of( depth ) );
}

static void STDMETHODCALLTYPE device_OMGetRenderTargets( ID3D10Device1 *iface, UINT count,
        ID3D10RenderTargetView **views, ID3D10DepthStencilView **depth )
{
    ID3D11DepthStencilView *d11_depth = NULL;
    ID3D11DeviceContext_OMGetRenderTargets( CTX( iface ), count, (ID3D11RenderTargetView **)views,
            depth ? &d11_depth : NULL );
    wrap_array( (void **)views, count );
    if (depth) *depth = d10_of( d11_depth );
}

static void STDMETHODCALLTYPE device_OMSetBlendState( ID3D10Device1 *iface, ID3D10BlendState *state,
        const FLOAT factor[4], UINT mask )
{
    ID3D11DeviceContext_OMSetBlendState( CTX( iface ), d11_of( state ), factor, mask );
}

static void STDMETHODCALLTYPE device_OMGetBlendState( ID3D10Device1 *iface, ID3D10BlendState **state,
        FLOAT factor[4], UINT *mask )
{
    ID3D11BlendState *d11 = NULL;
    ID3D11DeviceContext_OMGetBlendState( CTX( iface ), state ? &d11 : NULL, factor, mask );
    if (state) *state = d10_of( d11 );
}

static void STDMETHODCALLTYPE device_OMSetDepthStencilState( ID3D10Device1 *iface, ID3D10DepthStencilState *state,
        UINT reference )
{
    ID3D11DeviceContext_OMSetDepthStencilState( CTX( iface ), d11_of( state ), reference );
}

static void STDMETHODCALLTYPE device_OMGetDepthStencilState( ID3D10Device1 *iface, ID3D10DepthStencilState **state,
        UINT *reference )
{
    ID3D11DepthStencilState *d11 = NULL;
    ID3D11DeviceContext_OMGetDepthStencilState( CTX( iface ), state ? &d11 : NULL, reference );
    if (state) *state = d10_of( d11 );
}

static void STDMETHODCALLTYPE device_SOSetTargets( ID3D10Device1 *iface, UINT count, ID3D10Buffer *const *buffers,
        const UINT *offsets )
{
    struct d3d10on11_device *device = impl_from_ID3D10Device1( iface );
    UINT i;
    UNWRAP( ID3D11Buffer, d11, buffers, count, D3D10_SO_BUFFER_SLOT_COUNT );

    ID3D11Multithread_Enter( device->multithread );
    for (i = 0; i < D3D10_SO_BUFFER_SLOT_COUNT; i++)
        device->so_offsets[i] = i < count && offsets ? offsets[i] : 0;
    ID3D11DeviceContext_SOSetTargets( device->context, count, d11, offsets );
    ID3D11Multithread_Leave( device->multithread );
}

static void STDMETHODCALLTYPE device_SOGetTargets( ID3D10Device1 *iface, UINT count, ID3D10Buffer **buffers, UINT *offsets )
{
    struct d3d10on11_device *device = impl_from_ID3D10Device1( iface );
    ID3D11Buffer *d11[D3D10_SO_BUFFER_SLOT_COUNT] = {0};
    UINT i;

    ID3D11Multithread_Enter( device->multithread );
    ID3D11DeviceContext_SOGetTargets( device->context, D3D10_SO_BUFFER_SLOT_COUNT, d11 );
    for (i = 0; i < count; i++)
    {
        ID3D11Buffer *buffer = i < D3D10_SO_BUFFER_SLOT_COUNT ? d11[i] : NULL;

        if (offsets) offsets[i] = buffer ? device->so_offsets[i] : 0;
        if (buffers) buffers[i] = d10_of( buffer );
    }
    ID3D11Multithread_Leave( device->multithread );
    for (i = 0; i < D3D10_SO_BUFFER_SLOT_COUNT; i++)
        if (d11[i] && (!buffers || i >= count)) ID3D11Buffer_Release( d11[i] );
}

static void STDMETHODCALLTYPE device_RSSetState( ID3D10Device1 *iface, ID3D10RasterizerState *state )
{
    ID3D11DeviceContext_RSSetState( CTX( iface ), d11_of( state ) );
}

static void STDMETHODCALLTYPE device_RSGetState( ID3D10Device1 *iface, ID3D10RasterizerState **state )
{
    ID3D11RasterizerState *d11 = NULL;
    ID3D11DeviceContext_RSGetState( CTX( iface ), &d11 );
    *state = d10_of( d11 );
}

static void STDMETHODCALLTYPE device_RSSetViewports( ID3D10Device1 *iface, UINT count, const D3D10_VIEWPORT *viewports )
{
    D3D11_VIEWPORT d11[D3D10_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT i;

    if (count > ARRAY_SIZE(d11) || (count && !viewports)) return;
    for (i = 0; i < count; i++)
    {
        d11[i].TopLeftX = viewports[i].TopLeftX;
        d11[i].TopLeftY = viewports[i].TopLeftY;
        d11[i].Width = viewports[i].Width;
        d11[i].Height = viewports[i].Height;
        d11[i].MinDepth = viewports[i].MinDepth;
        d11[i].MaxDepth = viewports[i].MaxDepth;
    }
    ID3D11DeviceContext_RSSetViewports( CTX( iface ), count, d11 );
}

static void STDMETHODCALLTYPE device_RSGetViewports( ID3D10Device1 *iface, UINT *count, D3D10_VIEWPORT *viewports )
{
    D3D11_VIEWPORT d11[D3D10_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT i, set = ARRAY_SIZE(d11);

    if (!count) return;
    ID3D11DeviceContext_RSGetViewports( CTX( iface ), &set, d11 );
    if (!viewports)
    {
        *count = set;
        return;
    }
    set = min( set, *count );
    memset( viewports, 0, *count * sizeof(*viewports) );
    for (i = 0; i < set; i++)
    {
        viewports[i].TopLeftX = d11[i].TopLeftX;
        viewports[i].TopLeftY = d11[i].TopLeftY;
        viewports[i].Width = d11[i].Width;
        viewports[i].Height = d11[i].Height;
        viewports[i].MinDepth = d11[i].MinDepth;
        viewports[i].MaxDepth = d11[i].MaxDepth;
    }
    *count = set;
}

static void STDMETHODCALLTYPE device_RSSetScissorRects( ID3D10Device1 *iface, UINT count, const D3D10_RECT *rects )
{
    ID3D11DeviceContext_RSSetScissorRects( CTX( iface ), count, rects );
}

static void STDMETHODCALLTYPE device_RSGetScissorRects( ID3D10Device1 *iface, UINT *count, D3D10_RECT *rects )
{
    ID3D11DeviceContext_RSGetScissorRects( CTX( iface ), count, rects );
}

static void STDMETHODCALLTYPE device_CopySubresourceRegion( ID3D10Device1 *iface, ID3D10Resource *dst, UINT dst_sub,
        UINT x, UINT y, UINT z, ID3D10Resource *src, UINT src_sub, const D3D10_BOX *box )
{
    ID3D11DeviceContext_CopySubresourceRegion( CTX( iface ), d11_of( dst ), dst_sub, x, y, z,
            d11_of( src ), src_sub, (const D3D11_BOX *)box );
}

static void STDMETHODCALLTYPE device_CopyResource( ID3D10Device1 *iface, ID3D10Resource *dst, ID3D10Resource *src )
{
    ID3D11DeviceContext_CopyResource( CTX( iface ), d11_of( dst ), d11_of( src ) );
}

static void STDMETHODCALLTYPE device_UpdateSubresource( ID3D10Device1 *iface, ID3D10Resource *resource, UINT sub,
        const D3D10_BOX *box, const void *data, UINT row_pitch, UINT depth_pitch )
{
    ID3D11DeviceContext_UpdateSubresource( CTX( iface ), d11_of( resource ), sub, (const D3D11_BOX *)box,
            data, row_pitch, depth_pitch );
}

static void STDMETHODCALLTYPE device_ClearRenderTargetView( ID3D10Device1 *iface, ID3D10RenderTargetView *view,
        const FLOAT color[4] )
{
    ID3D11DeviceContext_ClearRenderTargetView( CTX( iface ), d11_of( view ), color );
}

static void STDMETHODCALLTYPE device_ClearDepthStencilView( ID3D10Device1 *iface, ID3D10DepthStencilView *view,
        UINT flags, FLOAT depth, UINT8 stencil )
{
    ID3D11DeviceContext_ClearDepthStencilView( CTX( iface ), d11_of( view ), flags, depth, stencil );
}

static void STDMETHODCALLTYPE device_GenerateMips( ID3D10Device1 *iface, ID3D10ShaderResourceView *view )
{
    ID3D11DeviceContext_GenerateMips( CTX( iface ), d11_of( view ) );
}

static void STDMETHODCALLTYPE device_ResolveSubresource( ID3D10Device1 *iface, ID3D10Resource *dst, UINT dst_sub,
        ID3D10Resource *src, UINT src_sub, DXGI_FORMAT format )
{
    ID3D11DeviceContext_ResolveSubresource( CTX( iface ), d11_of( dst ), dst_sub, d11_of( src ), src_sub, format );
}

static HRESULT STDMETHODCALLTYPE device_GetDeviceRemovedReason( ID3D10Device1 *iface )
{
    return ID3D11Device_GetDeviceRemovedReason( DEV( iface ) );
}

static HRESULT STDMETHODCALLTYPE device_SetExceptionMode( ID3D10Device1 *iface, UINT flags )
{
    return ID3D11Device_SetExceptionMode( DEV( iface ), flags );
}

static UINT STDMETHODCALLTYPE device_GetExceptionMode( ID3D10Device1 *iface )
{
    return ID3D11Device_GetExceptionMode( DEV( iface ) );
}

static HRESULT STDMETHODCALLTYPE device_GetPrivateData( ID3D10Device1 *iface, REFGUID guid, UINT *size, void *data )
{
    return ID3D11Device_GetPrivateData( DEV( iface ), guid, size, data );
}

static HRESULT STDMETHODCALLTYPE device_SetPrivateData( ID3D10Device1 *iface, REFGUID guid, UINT size, const void *data )
{
    return ID3D11Device_SetPrivateData( DEV( iface ), guid, size, data );
}

static HRESULT STDMETHODCALLTYPE device_SetPrivateDataInterface( ID3D10Device1 *iface, REFGUID guid, const IUnknown *object )
{
    return ID3D11Device_SetPrivateDataInterface( DEV( iface ), guid, object );
}

static void STDMETHODCALLTYPE device_ClearState( ID3D10Device1 *iface )
{
    struct d3d10on11_device *device = impl_from_ID3D10Device1( iface );

    ID3D11Multithread_Enter( device->multithread );
    memset( device->so_offsets, 0, sizeof(device->so_offsets) );
    ID3D11DeviceContext_ClearState( device->context );
    ID3D11Multithread_Leave( device->multithread );
}

static void STDMETHODCALLTYPE device_Flush( ID3D10Device1 *iface )
{
    ID3D11DeviceContext_Flush( CTX( iface ) );
}

static BOOL d10_format( DXGI_FORMAT format )
{
    return format < DXGI_FORMAT_BC6H_TYPELESS || format > DXGI_FORMAT_BC7_UNORM_SRGB;
}

static HRESULT created( HRESULT hr, void *object, const void *vtbl, void *out )
{
    if (out && object) *(void **)out = set_face( object, vtbl );
    return hr;
}

#define CREATE_BEGIN( type )                                                                \
    type *object = NULL;                                                                    \
    HRESULT hr;                                                                             \
    if (out) *out = NULL

static HRESULT STDMETHODCALLTYPE device_CreateBuffer( ID3D10Device1 *iface, const D3D10_BUFFER_DESC *desc,
        const D3D10_SUBRESOURCE_DATA *data, ID3D10Buffer **out )
{
    D3D11_BUFFER_DESC d = {0};
    CREATE_BEGIN( ID3D11Buffer );

    if (!desc || !d11_misc_flags( desc->MiscFlags, &d.MiscFlags )) return E_INVALIDARG;
    d.ByteWidth = desc->ByteWidth;
    d.Usage = (D3D11_USAGE)desc->Usage;
    d.BindFlags = desc->BindFlags;
    d.CPUAccessFlags = desc->CPUAccessFlags;
    hr = ID3D11Device_CreateBuffer( DEV( iface ), &d, (const D3D11_SUBRESOURCE_DATA *)data, out ? &object : NULL );
    return created( hr, object, &buffer_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateTexture1D( ID3D10Device1 *iface, const D3D10_TEXTURE1D_DESC *desc,
        const D3D10_SUBRESOURCE_DATA *data, ID3D10Texture1D **out )
{
    D3D11_TEXTURE1D_DESC d;
    CREATE_BEGIN( ID3D11Texture1D );

    if (!desc) return E_INVALIDARG;
    memcpy( &d, desc, sizeof(d) );
    if (!d11_misc_flags( desc->MiscFlags, &d.MiscFlags ) || !d10_format( d.Format )
            || d.Width > D3D10_REQ_TEXTURE1D_U_DIMENSION || d.ArraySize > D3D10_REQ_TEXTURE1D_ARRAY_AXIS_DIMENSION)
        return E_INVALIDARG;
    hr = ID3D11Device_CreateTexture1D( DEV( iface ), &d, (const D3D11_SUBRESOURCE_DATA *)data, out ? &object : NULL );
    return created( hr, object, &tex1d_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateTexture2D( ID3D10Device1 *iface, const D3D10_TEXTURE2D_DESC *desc,
        const D3D10_SUBRESOURCE_DATA *data, ID3D10Texture2D **out )
{
    D3D11_TEXTURE2D_DESC d;
    CREATE_BEGIN( ID3D11Texture2D );

    if (!desc) return E_INVALIDARG;
    memcpy( &d, desc, sizeof(d) );
    if (!d11_misc_flags( desc->MiscFlags, &d.MiscFlags ) || !d10_format( d.Format )
            || d.Width > D3D10_REQ_TEXTURE2D_U_OR_V_DIMENSION || d.Height > D3D10_REQ_TEXTURE2D_U_OR_V_DIMENSION
            || d.ArraySize > D3D10_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION)
        return E_INVALIDARG;
    hr = ID3D11Device_CreateTexture2D( DEV( iface ), &d, (const D3D11_SUBRESOURCE_DATA *)data, out ? &object : NULL );
    return created( hr, object, &texture_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateTexture3D( ID3D10Device1 *iface, const D3D10_TEXTURE3D_DESC *desc,
        const D3D10_SUBRESOURCE_DATA *data, ID3D10Texture3D **out )
{
    D3D11_TEXTURE3D_DESC d;
    CREATE_BEGIN( ID3D11Texture3D );

    if (!desc) return E_INVALIDARG;
    memcpy( &d, desc, sizeof(d) );
    if (!d11_misc_flags( desc->MiscFlags, &d.MiscFlags ) || !d10_format( d.Format )
            || d.Width > D3D10_REQ_TEXTURE3D_U_V_OR_W_DIMENSION || d.Height > D3D10_REQ_TEXTURE3D_U_V_OR_W_DIMENSION
            || d.Depth > D3D10_REQ_TEXTURE3D_U_V_OR_W_DIMENSION)
        return E_INVALIDARG;
    hr = ID3D11Device_CreateTexture3D( DEV( iface ), &d, (const D3D11_SUBRESOURCE_DATA *)data, out ? &object : NULL );
    return created( hr, object, &tex3d_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateShaderResourceView1( ID3D10Device1 *iface, ID3D10Resource *resource,
        const D3D10_SHADER_RESOURCE_VIEW_DESC1 *desc, ID3D10ShaderResourceView1 **out )
{
    CREATE_BEGIN( ID3D11ShaderResourceView );

    if (!resource) return E_INVALIDARG;
    hr = ID3D11Device_CreateShaderResourceView( DEV( iface ), d11_of( resource ),
            (const D3D11_SHADER_RESOURCE_VIEW_DESC *)desc, out ? &object : NULL );
    return created( hr, object, &srv_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateShaderResourceView( ID3D10Device1 *iface, ID3D10Resource *resource,
        const D3D10_SHADER_RESOURCE_VIEW_DESC *desc, ID3D10ShaderResourceView **out )
{
    D3D11_SHADER_RESOURCE_VIEW_DESC d;
    CREATE_BEGIN( ID3D11ShaderResourceView );

    if (!resource) return E_INVALIDARG;
    if (desc)
    {
        if (desc->ViewDimension > D3D10_SRV_DIMENSION_TEXTURECUBE) return E_INVALIDARG;
        memset( &d, 0, sizeof(d) );
        memcpy( &d, desc, sizeof(*desc) );
    }
    hr = ID3D11Device_CreateShaderResourceView( DEV( iface ), d11_of( resource ), desc ? &d : NULL, out ? &object : NULL );
    return created( hr, object, &srv_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateRenderTargetView( ID3D10Device1 *iface, ID3D10Resource *resource,
        const D3D10_RENDER_TARGET_VIEW_DESC *desc, ID3D10RenderTargetView **out )
{
    CREATE_BEGIN( ID3D11RenderTargetView );

    if (!resource) return E_INVALIDARG;
    hr = ID3D11Device_CreateRenderTargetView( DEV( iface ), d11_of( resource ),
            (const D3D11_RENDER_TARGET_VIEW_DESC *)desc, out ? &object : NULL );
    return created( hr, object, &rtv_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateDepthStencilView( ID3D10Device1 *iface, ID3D10Resource *resource,
        const D3D10_DEPTH_STENCIL_VIEW_DESC *desc, ID3D10DepthStencilView **out )
{
    D3D11_DEPTH_STENCIL_VIEW_DESC d;
    CREATE_BEGIN( ID3D11DepthStencilView );

    if (!resource) return E_INVALIDARG;
    if (desc)
    {
        memset( &d, 0, sizeof(d) );
        d.Format = desc->Format;
        d.ViewDimension = (D3D11_DSV_DIMENSION)desc->ViewDimension;
        memcpy( &d.Texture1D, &desc->Texture1D, sizeof(desc->Texture2DArray) );
    }
    hr = ID3D11Device_CreateDepthStencilView( DEV( iface ), d11_of( resource ), desc ? &d : NULL, out ? &object : NULL );
    return created( hr, object, &dsv_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateInputLayout( ID3D10Device1 *iface, const D3D10_INPUT_ELEMENT_DESC *elements,
        UINT count, const void *code, SIZE_T length, ID3D10InputLayout **out )
{
    CREATE_BEGIN( ID3D11InputLayout );

    hr = ID3D11Device_CreateInputLayout( DEV( iface ), (const D3D11_INPUT_ELEMENT_DESC *)elements, count,
            code, length, out ? &object : NULL );
    return created( hr, object, &il_vtbl, out );
}

static BOOL shader_model_allowed( const struct d3d10on11_device *device, const void *code, SIZE_T length )
{
    const BYTE *data = code;
    UINT i, count, offset, version, max_minor = device->level >= D3D10_FEATURE_LEVEL_10_1;

    if (length < 32 || memcmp( data, "DXBC", 4 )) return TRUE;
    memcpy( &count, data + 28, 4 );
    for (i = 0; i < count && 32 + 4 * (SIZE_T)(i + 1) <= length; i++)
    {
        memcpy( &offset, data + 32 + 4 * i, 4 );
        if (offset > length || length - offset < 12) continue;
        if (memcmp( data + offset, "SHDR", 4 ) && memcmp( data + offset, "SHEX", 4 )) continue;
        memcpy( &version, data + offset + 8, 4 );
        return ((version >> 4) & 0xf) < 4 || (((version >> 4) & 0xf) == 4 && (version & 0xf) <= max_minor);
    }
    return TRUE;
}

#define CREATE_SHADER( Name, tag )                                                          \
static HRESULT STDMETHODCALLTYPE device_Create##Name( ID3D10Device1 *iface, const void *code, SIZE_T length, \
        ID3D10##Name **out )                                                               \
{                                                                                          \
    CREATE_BEGIN( ID3D11##Name );                                                          \
    if (!code || !shader_model_allowed( impl_from_ID3D10Device1( iface ), code, length )) return E_INVALIDARG; \
    hr = ID3D11Device_Create##Name( DEV( iface ), code, length, NULL, out ? &object : NULL ); \
    return created( hr, object, &tag##_vtbl, out );                                        \
}
CREATE_SHADER( VertexShader, vs )
CREATE_SHADER( GeometryShader, gs )
CREATE_SHADER( PixelShader, ps )

static HRESULT STDMETHODCALLTYPE device_CreateGeometryShaderWithStreamOutput( ID3D10Device1 *iface, const void *code,
        SIZE_T length, const D3D10_SO_DECLARATION_ENTRY *entries, UINT count, UINT stride, ID3D10GeometryShader **out )
{
    D3D11_SO_DECLARATION_ENTRY d[D3D10_SO_SINGLE_BUFFER_COMPONENT_LIMIT];
    UINT strides[D3D10_SO_BUFFER_SLOT_COUNT] = {0}, stride_count = 0, max_slot = 0, i;
    CREATE_BEGIN( ID3D11GeometryShader );

    if (!code || (count && !entries) || count > ARRAY_SIZE(d)
            || !shader_model_allowed( impl_from_ID3D10Device1( iface ), code, length ))
        return E_INVALIDARG;
    for (i = 0; i < count; i++)
    {
        d[i].Stream = 0;
        d[i].SemanticName = entries[i].SemanticName;
        d[i].SemanticIndex = entries[i].SemanticIndex;
        d[i].StartComponent = entries[i].StartComponent;
        d[i].ComponentCount = entries[i].ComponentCount;
        d[i].OutputSlot = entries[i].OutputSlot;
        if (entries[i].OutputSlot >= D3D10_SO_BUFFER_SLOT_COUNT) return E_INVALIDARG;
        max_slot = max( max_slot, entries[i].OutputSlot );
        strides[entries[i].OutputSlot] += entries[i].ComponentCount * sizeof(float);
    }
    if (stride && (max_slot || !count)) return E_INVALIDARG;
    if (max_slot)
        stride_count = max_slot + 1;
    else if (stride)
    {
        strides[0] = stride;
        stride_count = 1;
    }
    hr = ID3D11Device_CreateGeometryShaderWithStreamOutput( DEV( iface ), code, length, count ? d : NULL, count,
            stride_count ? strides : NULL, stride_count, 0, NULL, out ? &object : NULL );
    return created( hr, object, &gs_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateBlendState1( ID3D10Device1 *iface, const D3D10_BLEND_DESC1 *desc,
        ID3D10BlendState1 **out )
{
    CREATE_BEGIN( ID3D11BlendState );

    if (!desc) return E_INVALIDARG;
    hr = ID3D11Device_CreateBlendState( DEV( iface ), (const D3D11_BLEND_DESC *)desc, out ? &object : NULL );
    return created( hr, object, &bs_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateBlendState( ID3D10Device1 *iface, const D3D10_BLEND_DESC *desc,
        ID3D10BlendState **out )
{
    D3D11_BLEND_DESC d;
    unsigned int i;
    CREATE_BEGIN( ID3D11BlendState );

    if (!desc) return E_INVALIDARG;
    memset( &d, 0, sizeof(d) );
    d.AlphaToCoverageEnable = desc->AlphaToCoverageEnable;
    for (i = 0; i < 8; i++)
    {
        D3D11_RENDER_TARGET_BLEND_DESC *rt = &d.RenderTarget[i];

        rt->BlendEnable = desc->BlendEnable[i];
        rt->SrcBlend = (D3D11_BLEND)desc->SrcBlend;
        rt->DestBlend = (D3D11_BLEND)desc->DestBlend;
        rt->BlendOp = (D3D11_BLEND_OP)desc->BlendOp;
        rt->SrcBlendAlpha = (D3D11_BLEND)desc->SrcBlendAlpha;
        rt->DestBlendAlpha = (D3D11_BLEND)desc->DestBlendAlpha;
        rt->BlendOpAlpha = (D3D11_BLEND_OP)desc->BlendOpAlpha;
        rt->RenderTargetWriteMask = desc->RenderTargetWriteMask[i];
        if (desc->BlendEnable[i] != desc->BlendEnable[0]
                || desc->RenderTargetWriteMask[i] != desc->RenderTargetWriteMask[0])
            d.IndependentBlendEnable = TRUE;
    }
    hr = ID3D11Device_CreateBlendState( DEV( iface ), &d, out ? &object : NULL );
    return created( hr, object, &bs_vtbl, out );
}

#define CREATE_STATE( Name, Desc10, Desc11, tag )                                           \
static HRESULT STDMETHODCALLTYPE device_Create##Name( ID3D10Device1 *iface, const Desc10 *desc, ID3D10##Name **out ) \
{                                                                                          \
    C_ASSERT( sizeof(Desc10) == sizeof(Desc11) );                                          \
    CREATE_BEGIN( ID3D11##Name );                                                          \
    if (!desc) return E_INVALIDARG;                                                        \
    hr = ID3D11Device_Create##Name( DEV( iface ), (const Desc11 *)desc, out ? &object : NULL ); \
    return created( hr, object, &tag##_vtbl, out );                                        \
}
CREATE_STATE( DepthStencilState, D3D10_DEPTH_STENCIL_DESC, D3D11_DEPTH_STENCIL_DESC, dss )
CREATE_STATE( RasterizerState, D3D10_RASTERIZER_DESC, D3D11_RASTERIZER_DESC, rs )
CREATE_STATE( SamplerState, D3D10_SAMPLER_DESC, D3D11_SAMPLER_DESC, sampler )

static HRESULT STDMETHODCALLTYPE device_CreateQuery( ID3D10Device1 *iface, const D3D10_QUERY_DESC *desc, ID3D10Query **out )
{
    CREATE_BEGIN( ID3D11Query );

    if (!desc || desc->Query > D3D10_QUERY_SO_OVERFLOW_PREDICATE) return E_INVALIDARG;
    hr = ID3D11Device_CreateQuery( DEV( iface ), (const D3D11_QUERY_DESC *)desc, out ? &object : NULL );
    return created( hr, object, &query_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreatePredicate( ID3D10Device1 *iface, const D3D10_QUERY_DESC *desc,
        ID3D10Predicate **out )
{
    CREATE_BEGIN( ID3D11Predicate );

    if (!desc || desc->Query > D3D10_QUERY_SO_OVERFLOW_PREDICATE) return E_INVALIDARG;
    hr = ID3D11Device_CreatePredicate( DEV( iface ), (const D3D11_QUERY_DESC *)desc, out ? &object : NULL );
    return created( hr, object, &predicate_vtbl, out );
}

static HRESULT STDMETHODCALLTYPE device_CreateCounter( ID3D10Device1 *iface, const D3D10_COUNTER_DESC *desc,
        ID3D10Counter **out )
{
    if (out) *out = NULL;
    return ID3D11Device_CreateCounter( DEV( iface ), (const D3D11_COUNTER_DESC *)desc, NULL );
}

static HRESULT STDMETHODCALLTYPE device_CheckFormatSupport( ID3D10Device1 *iface, DXGI_FORMAT format, UINT *support )
{
    HRESULT hr;

    if (!support) return E_INVALIDARG;
    *support = 0;
    if (!d10_format( format )) return E_FAIL;
    hr = ID3D11Device_CheckFormatSupport( DEV( iface ), format, support );
    *support &= (D3D10_FORMAT_SUPPORT_BACK_BUFFER_CAST << 1) - 1;
    return hr;
}

static HRESULT STDMETHODCALLTYPE device_CheckMultisampleQualityLevels( ID3D10Device1 *iface, DXGI_FORMAT format,
        UINT samples, UINT *levels )
{
    if (!d10_format( format ))
    {
        if (levels) *levels = 0;
        return E_FAIL;
    }
    return ID3D11Device_CheckMultisampleQualityLevels( DEV( iface ), format, samples, levels );
}

static void STDMETHODCALLTYPE device_CheckCounterInfo( ID3D10Device1 *iface, D3D10_COUNTER_INFO *info )
{
    ID3D11Device_CheckCounterInfo( DEV( iface ), (D3D11_COUNTER_INFO *)info );
}

static HRESULT STDMETHODCALLTYPE device_CheckCounter( ID3D10Device1 *iface, const D3D10_COUNTER_DESC *desc,
        D3D10_COUNTER_TYPE *type, UINT *counters, char *name, UINT *name_length, char *units, UINT *units_length,
        char *description, UINT *description_length )
{
    return ID3D11Device_CheckCounter( DEV( iface ), (const D3D11_COUNTER_DESC *)desc, (D3D11_COUNTER_TYPE *)type,
            counters, name, name_length, units, units_length, description, description_length );
}

static UINT STDMETHODCALLTYPE device_GetCreationFlags( ID3D10Device1 *iface )
{
    return impl_from_ID3D10Device1( iface )->flags;
}

static HRESULT STDMETHODCALLTYPE device_OpenSharedResource( ID3D10Device1 *iface, HANDLE handle, REFIID riid, void **out )
{
    ID3D11Resource *resource = NULL;
    HRESULT hr;

    if (!out) return E_INVALIDARG;
    *out = NULL;
    if (FAILED( hr = ID3D11Device_OpenSharedResource( DEV( iface ), handle, &IID_ID3D11Resource, (void **)&resource ) ))
        return hr;
    hr = ID3D11Resource_QueryInterface( resource, riid, out );
    ID3D11Resource_Release( resource );
    return hr;
}

static void STDMETHODCALLTYPE device_SetTextFilterSize( ID3D10Device1 *iface, UINT width, UINT height )
{
    impl_from_ID3D10Device1( iface )->text_filter_width = width;
    impl_from_ID3D10Device1( iface )->text_filter_height = height;
}

static void STDMETHODCALLTYPE device_GetTextFilterSize( ID3D10Device1 *iface, UINT *width, UINT *height )
{
    if (width) *width = impl_from_ID3D10Device1( iface )->text_filter_width;
    if (height) *height = impl_from_ID3D10Device1( iface )->text_filter_height;
}

static D3D10_FEATURE_LEVEL1 STDMETHODCALLTYPE device_GetFeatureLevel( ID3D10Device1 *iface )
{
    return impl_from_ID3D10Device1( iface )->level;
}

static const ID3D10Device1Vtbl device_vtbl =
{
    device_QueryInterface,
    device_AddRef,
    device_Release,
    device_VSSetConstantBuffers,
    device_PSSetShaderResources,
    device_PSSetShader,
    device_PSSetSamplers,
    device_VSSetShader,
    device_DrawIndexed,
    device_Draw,
    device_PSSetConstantBuffers,
    device_IASetInputLayout,
    device_IASetVertexBuffers,
    device_IASetIndexBuffer,
    device_DrawIndexedInstanced,
    device_DrawInstanced,
    device_GSSetConstantBuffers,
    device_GSSetShader,
    device_IASetPrimitiveTopology,
    device_VSSetShaderResources,
    device_VSSetSamplers,
    device_SetPredication,
    device_GSSetShaderResources,
    device_GSSetSamplers,
    device_OMSetRenderTargets,
    device_OMSetBlendState,
    device_OMSetDepthStencilState,
    device_SOSetTargets,
    device_DrawAuto,
    device_RSSetState,
    device_RSSetViewports,
    device_RSSetScissorRects,
    device_CopySubresourceRegion,
    device_CopyResource,
    device_UpdateSubresource,
    device_ClearRenderTargetView,
    device_ClearDepthStencilView,
    device_GenerateMips,
    device_ResolveSubresource,
    device_VSGetConstantBuffers,
    device_PSGetShaderResources,
    device_PSGetShader,
    device_PSGetSamplers,
    device_VSGetShader,
    device_PSGetConstantBuffers,
    device_IAGetInputLayout,
    device_IAGetVertexBuffers,
    device_IAGetIndexBuffer,
    device_GSGetConstantBuffers,
    device_GSGetShader,
    device_IAGetPrimitiveTopology,
    device_VSGetShaderResources,
    device_VSGetSamplers,
    device_GetPredication,
    device_GSGetShaderResources,
    device_GSGetSamplers,
    device_OMGetRenderTargets,
    device_OMGetBlendState,
    device_OMGetDepthStencilState,
    device_SOGetTargets,
    device_RSGetState,
    device_RSGetViewports,
    device_RSGetScissorRects,
    device_GetDeviceRemovedReason,
    device_SetExceptionMode,
    device_GetExceptionMode,
    device_GetPrivateData,
    device_SetPrivateData,
    device_SetPrivateDataInterface,
    device_ClearState,
    device_Flush,
    device_CreateBuffer,
    device_CreateTexture1D,
    device_CreateTexture2D,
    device_CreateTexture3D,
    device_CreateShaderResourceView,
    device_CreateRenderTargetView,
    device_CreateDepthStencilView,
    device_CreateInputLayout,
    device_CreateVertexShader,
    device_CreateGeometryShader,
    device_CreateGeometryShaderWithStreamOutput,
    device_CreatePixelShader,
    device_CreateBlendState,
    device_CreateDepthStencilState,
    device_CreateRasterizerState,
    device_CreateSamplerState,
    device_CreateQuery,
    device_CreatePredicate,
    device_CreateCounter,
    device_CheckFormatSupport,
    device_CheckMultisampleQualityLevels,
    device_CheckCounterInfo,
    device_CheckCounter,
    device_GetCreationFlags,
    device_OpenSharedResource,
    device_SetTextFilterSize,
    device_GetTextFilterSize,
    device_CreateShaderResourceView1,
    device_CreateBlendState1,
    device_GetFeatureLevel,
};

void d3d10on11_device_init( struct d3d10on11_device *device, ID3D11Device *d11, ID3D11DeviceContext *context,
        ID3D11Multithread *multithread, UINT flags, D3D10_FEATURE_LEVEL1 level )
{
    device->vtbl = &device_vtbl;
    device->d11 = d11;
    device->context = context;
    device->multithread = multithread;
    device->flags = flags;
    device->level = level;
}
