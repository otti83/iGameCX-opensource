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

#define IGAMECX_D12MT_BRIDGE_ABI_V2 2u

struct igamecx_d12mt_proxy_bridge_v2
{
    struct igamecx_d12mt_proxy_bridge_v1 v1;
    HRESULT (WINAPI *unbox_device)( ID3D12Device *proxy, UINT64 *out_handle );
    HRESULT (WINAPI *unbox_queue)( ID3D12CommandQueue *proxy, ID3D12Device *device, UINT64 *out_handle );
};

#define IGAMECX_D12MT_BRIDGE_ABI_V3 3u

struct igamecx_d12mt_proxy_bridge_v3
{
    struct igamecx_d12mt_proxy_bridge_v1 v1;
    HRESULT (WINAPI *unbox_device)( ID3D12Device *proxy, UINT64 *out_handle );
    HRESULT (WINAPI *unbox_queue)( ID3D12CommandQueue *proxy, ID3D12Device *device, UINT64 *out_handle );
    HRESULT (WINAPI *share_fence)( UINT64 native_fence, const SECURITY_ATTRIBUTES *attributes, const WCHAR *name, HANDLE *handle );
    HRESULT (WINAPI *open_fence)( HANDLE handle, ID3D12Fence **fence, UINT64 *native_fence );
};

HRESULT WINAPI igamecx_d12mt_get_proxy_bridge( UINT abi_version, void *out );

#endif
