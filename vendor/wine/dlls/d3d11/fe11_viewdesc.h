#ifndef __WINE_D3D11_FE11_VIEWDESC_H
#define __WINE_D3D11_FE11_VIEWDESC_H

#include "windef.h"
#include "d3d11.h"

HRESULT d3d11_resolve_rtv_desc(D3D11_RENDER_TARGET_VIEW_DESC *out,
        const D3D11_RENDER_TARGET_VIEW_DESC *desc, ID3D11Resource *resource);
HRESULT d3d11_resolve_srv_desc(D3D11_SHADER_RESOURCE_VIEW_DESC *out,
        const D3D11_SHADER_RESOURCE_VIEW_DESC *desc, ID3D11Resource *resource);
HRESULT d3d11_resolve_dsv_desc(D3D11_DEPTH_STENCIL_VIEW_DESC *out,
        const D3D11_DEPTH_STENCIL_VIEW_DESC *desc, ID3D11Resource *resource);
HRESULT d3d11_resolve_uav_desc(D3D11_UNORDERED_ACCESS_VIEW_DESC *out,
        const D3D11_UNORDERED_ACCESS_VIEW_DESC *desc, ID3D11Resource *resource);

#endif
