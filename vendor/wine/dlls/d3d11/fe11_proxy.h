#ifndef __WINE_D3D11_FE11_PROXY_H
#define __WINE_D3D11_FE11_PROXY_H

#include "windef.h"
#include "d3d11.h"

BOOL igamecx_d11thin_try_create_device( IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, UINT flags,
        const D3D_FEATURE_LEVEL *feature_levels, UINT levels,
        ID3D11Device **device_out, D3D_FEATURE_LEVEL *obtained_fl,
        ID3D11DeviceContext **immediate_context, HRESULT *hr );

BOOL igamecx_d3d11on12_create_device( IUnknown *device, UINT flags, const D3D_FEATURE_LEVEL *feature_levels,
        UINT levels, IUnknown *const *queues, UINT queue_count, UINT node_mask, ID3D11Device **device_out,
        ID3D11DeviceContext **immediate_context, D3D_FEATURE_LEVEL *obtained_fl, HRESULT *hr );

#endif
