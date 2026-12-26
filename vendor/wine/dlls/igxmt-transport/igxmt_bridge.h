#ifndef __IGXMT_BRIDGE_H
#define __IGXMT_BRIDGE_H

#include "windef.h"
#include "d3d12.h"

#define IGAMECX_D12MT_BRIDGE_ABI_V1 1u

struct igamecx_d12mt_proxy_bridge_v1
{
    HRESULT (WINAPI *box_queue)( UINT64 native_handle,
                                 const D3D12_COMMAND_QUEUE_DESC *desc,
                                 ID3D12CommandQueue **out );
    HRESULT (WINAPI *unbox_resource)( ID3D12Resource *proxy, UINT64 *out_handle );
};

HRESULT WINAPI igamecx_d12mt_get_proxy_bridge( UINT abi_version, void *out );

#endif
