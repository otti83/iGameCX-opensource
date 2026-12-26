/*
 * SPDX-License-Identifier: MIT
 */
#ifndef __WINE_D12MT_SPARSE_BRIDGE_H
#define __WINE_D12MT_SPARSE_BRIDGE_H

static const GUID IID_IGameCXSparseBridgeV1 =
    {0xfcb51779,0xc29e,0x40bc,{0xad,0xf8,0x15,0x90,0x44,0x5b,0x12,0x01}};
enum { IGAMECX_SPARSE_BUFFER = 1, IGAMECX_SPARSE_TEXTURE = 2 };
typedef struct IGameCXSparseBridgeV1 IGameCXSparseBridgeV1;
typedef struct IGameCXSparseBridgeV1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IGameCXSparseBridgeV1 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(IGameCXSparseBridgeV1 *);
    ULONG (STDMETHODCALLTYPE *Release)(IGameCXSparseBridgeV1 *);
    HRESULT (STDMETHODCALLTYPE *CreateResource)(IGameCXSparseBridgeV1 *, UINT kind,
            const D3D12_RESOURCE_DESC *, ID3D12Resource **);
    HRESULT (STDMETHODCALLTYPE *CreateTileHeap)(IGameCXSparseBridgeV1 *, UINT kind,
            const D3D12_HEAP_DESC *, ID3D12Heap **);
    HRESULT (STDMETHODCALLTYPE *UpdateMapping)(IGameCXSparseBridgeV1 *, ID3D12CommandQueue *,
            ID3D12Resource *, const D3D12_TILED_RESOURCE_COORDINATE *, const D3D12_TILE_REGION_SIZE *,
            ID3D12Heap *, D3D12_TILE_RANGE_FLAGS, UINT heap_offset, UINT tile_count);
    HRESULT (STDMETHODCALLTYPE *CopyMapping)(IGameCXSparseBridgeV1 *, ID3D12CommandQueue *,
            ID3D12Resource *, const D3D12_TILED_RESOURCE_COORDINATE *, ID3D12Resource *,
            const D3D12_TILED_RESOURCE_COORDINATE *, const D3D12_TILE_REGION_SIZE *);
    HRESULT (STDMETHODCALLTYPE *GetTiling)(IGameCXSparseBridgeV1 *, ID3D12Resource *,
            UINT *, D3D12_PACKED_MIP_INFO *, D3D12_TILE_SHAPE *, UINT *, UINT first,
            D3D12_SUBRESOURCE_TILING *);
} IGameCXSparseBridgeV1Vtbl;
struct IGameCXSparseBridgeV1 { const IGameCXSparseBridgeV1Vtbl *lpVtbl; };
#endif
