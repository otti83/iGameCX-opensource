/*
 * SPDX-License-Identifier: MIT
 */
#define COBJMACROS
#include <stdlib.h>
#include <string.h>
#include "d12mt_proxy_private.h"
#include "d12mt_sparse_bridge.h"

struct sparse_bridge {
    IGameCXSparseBridgeV1 iface;
    LONG refs;
    ID3D12Device *device;
    UINT64 handle;
};
static struct sparse_bridge *bridge(IGameCXSparseBridgeV1 *iface)
{ return CONTAINING_RECORD(iface, struct sparse_bridge, iface); }

static ULONG STDMETHODCALLTYPE sparse_AddRef(IGameCXSparseBridgeV1 *iface)
{ return InterlockedIncrement(&bridge(iface)->refs); }
static ULONG STDMETHODCALLTYPE sparse_Release(IGameCXSparseBridgeV1 *iface)
{
    struct sparse_bridge *b = bridge(iface);
    ULONG refs = InterlockedDecrement(&b->refs);
    if (!refs) { ID3D12Device_Release(b->device); free(b); }
    return refs;
}
static HRESULT STDMETHODCALLTYPE sparse_QueryInterface(IGameCXSparseBridgeV1 *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IGameCXSparseBridgeV1)) {
        sparse_AddRef(iface); *out = iface; return S_OK;
    }
    return ID3D12Device_QueryInterface(bridge(iface)->device, iid, out);
}

static HRESULT STDMETHODCALLTYPE sparse_CreateResource(IGameCXSparseBridgeV1 *iface,
        UINT kind, const D3D12_RESOURCE_DESC *desc, ID3D12Resource **out)
{
    struct sparse_bridge *b = bridge(iface);
    struct d12mt_sparse_create_params p = {0};
    if (!out) return E_POINTER;
    *out = NULL;
    if (!desc || (kind != 1 && kind != 2)) return E_INVALIDARG;
    C_ASSERT(sizeof(*desc) == sizeof(p.desc));
    p.device = b->handle; p.kind = kind; p.hr = E_FAIL;
    memcpy(p.desc, desc, sizeof(*desc));
    if (D12MT_CALL(sparse_create, &p)) return E_FAIL;
    if (FAILED((HRESULT)p.hr)) return (HRESULT)p.hr;
    if (!p.object) return E_FAIL;
    *out = d12mt_sparse_resource_create(p.object, b->device, kind);
    if (!*out) { d12mt_release_handle(p.object); return E_OUTOFMEMORY; }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE sparse_CreateTileHeap(IGameCXSparseBridgeV1 *iface,
        UINT kind, const D3D12_HEAP_DESC *desc, ID3D12Heap **out)
{
    struct sparse_bridge *b = bridge(iface);
    struct d12mt_sparse_create_params p = {0};
    if (!out) return E_POINTER;
    *out = NULL;
    if (!desc || (kind != 1 && kind != 2)) return E_INVALIDARG;
    C_ASSERT(sizeof(*desc) <= sizeof(p.desc));
    p.device = b->handle; p.kind = kind; p.heap = 1; p.hr = E_FAIL;
    memcpy(p.desc, desc, sizeof(*desc));
    if (D12MT_CALL(sparse_create, &p)) return E_FAIL;
    if (FAILED((HRESULT)p.hr)) return (HRESULT)p.hr;
    if (!p.object) return E_FAIL;
    *out = d12mt_sparse_heap_create(p.object, desc, b->device, kind);
    if (!*out) { d12mt_release_handle(p.object); return E_OUTOFMEMORY; }
    return S_OK;
}

static void mapping_input(struct d12mt_sparse_mapping_params *p,
        const D3D12_TILED_RESOURCE_COORDINATE *coord, const D3D12_TILE_REGION_SIZE *region)
{
    p->coord[0] = coord->X; p->coord[1] = coord->Y; p->coord[2] = coord->Z; p->coord[3] = coord->Subresource;
    p->region[0] = region->NumTiles; p->region[1] = region->UseBox;
    p->region[2] = region->Width; p->region[3] = region->Height; p->region[4] = region->Depth;
}
static HRESULT STDMETHODCALLTYPE sparse_UpdateMapping(IGameCXSparseBridgeV1 *iface,
        ID3D12CommandQueue *queue, ID3D12Resource *resource, const D3D12_TILED_RESOURCE_COORDINATE *coord,
        const D3D12_TILE_REGION_SIZE *region, ID3D12Heap *heap, D3D12_TILE_RANGE_FLAGS flags,
        UINT offset, UINT tiles)
{
    struct sparse_bridge *b = bridge(iface);
    struct d12mt_sparse_mapping_params p = {0};
    UINT kind;
    if (!coord || !region || !region->NumTiles || region->UseBox < 0 || region->UseBox > 1 || tiles != region->NumTiles) return E_INVALIDARG;
    if (flags != D3D12_TILE_RANGE_FLAG_NONE && flags != D3D12_TILE_RANGE_FLAG_NULL) return E_NOTIMPL;
    p.device = b->handle; p.queue = d12mt_sparse_queue_handle(queue, b->device);
    p.resource = d12mt_sparse_resource_handle(resource, b->device, &kind);
    if (!p.queue || !p.resource) return E_INVALIDARG;
    if (flags == D3D12_TILE_RANGE_FLAG_NULL) {
        if (heap || offset) return E_INVALIDARG;
    } else {
        p.other = d12mt_sparse_heap_handle(heap, b->device, kind);
        if (!p.other) return E_INVALIDARG;
    }
    mapping_input(&p, coord, region);
    p.range_flags = flags; p.heap_offset = offset; p.tile_count = tiles; p.hr = E_FAIL;
    if (D12MT_CALL(sparse_update, &p)) return E_FAIL;
    return (HRESULT)p.hr;
}
static HRESULT STDMETHODCALLTYPE sparse_CopyMapping(IGameCXSparseBridgeV1 *iface,
        ID3D12CommandQueue *queue, ID3D12Resource *destination, const D3D12_TILED_RESOURCE_COORDINATE *coord,
        ID3D12Resource *source, const D3D12_TILED_RESOURCE_COORDINATE *other,
        const D3D12_TILE_REGION_SIZE *region)
{
    struct sparse_bridge *b = bridge(iface);
    struct d12mt_sparse_mapping_params p = {0};
    UINT kind, other_kind;
    if (!coord || !other || !region || !region->NumTiles || region->UseBox < 0 || region->UseBox > 1) return E_INVALIDARG;
    p.device = b->handle; p.queue = d12mt_sparse_queue_handle(queue, b->device);
    p.resource = d12mt_sparse_resource_handle(destination, b->device, &kind);
    p.other = d12mt_sparse_resource_handle(source, b->device, &other_kind);
    if (!p.queue || !p.resource || !p.other || kind != other_kind) return E_INVALIDARG;
    mapping_input(&p, coord, region);
    p.other_coord[0] = other->X; p.other_coord[1] = other->Y; p.other_coord[2] = other->Z; p.other_coord[3] = other->Subresource;
    p.hr = E_FAIL;
    if (D12MT_CALL(sparse_copy, &p)) return E_FAIL;
    return (HRESULT)p.hr;
}
static HRESULT STDMETHODCALLTYPE sparse_GetTiling(IGameCXSparseBridgeV1 *iface, ID3D12Resource *resource,
        UINT *total, D3D12_PACKED_MIP_INFO *packed, D3D12_TILE_SHAPE *shape, UINT *count, UINT first,
        D3D12_SUBRESOURCE_TILING *tilings)
{
    struct sparse_bridge *b = bridge(iface);
    struct d12mt_sparse_tiling_params p = {0};
    UINT capacity = count && tilings ? *count : 0, kind, i;
    if (total) *total = 0;
    if (packed) memset(packed, 0, sizeof(*packed));
    if (shape) memset(shape, 0, sizeof(*shape));
    if (count) *count = 0;
    p.resource = d12mt_sparse_resource_handle(resource, b->device, &kind);
    if (!p.resource || capacity > (kind == 1 ? 1u : 9u)) return E_INVALIDARG;
    p.device = b->handle; p.first = first; p.capacity = capacity; p.hr = E_FAIL;
    if (D12MT_CALL(sparse_tiling, &p)) return E_FAIL;
    if (FAILED((HRESULT)p.hr)) return (HRESULT)p.hr;
    if (p.count > capacity) return E_FAIL;
    if (total) *total = p.total;
    if (packed) {
        packed->NumStandardMips = p.packed[0]; packed->NumPackedMips = p.packed[1];
        packed->NumTilesForPackedMips = p.packed[2]; packed->StartTileIndexInOverallResource = p.packed[3];
    }
    if (shape) *shape = (D3D12_TILE_SHAPE){p.shape[0],p.shape[1],p.shape[2]};
    if (count) *count = p.count;
    for (i = 0; i < p.count; ++i)
        tilings[i] = (D3D12_SUBRESOURCE_TILING){p.tilings[i][0],p.tilings[i][1],p.tilings[i][2],p.tilings[i][3]};
    return S_OK;
}

static const IGameCXSparseBridgeV1Vtbl sparse_vtbl = {sparse_QueryInterface, sparse_AddRef, sparse_Release,
    sparse_CreateResource, sparse_CreateTileHeap, sparse_UpdateMapping, sparse_CopyMapping, sparse_GetTiling};

HRESULT d12mt_sparse_bridge_query(ID3D12Device *device, UINT64 handle, void **out)
{
    struct sparse_bridge *b;
    *out = NULL;
    if (!(b = calloc(1, sizeof(*b)))) return E_OUTOFMEMORY;
    b->iface.lpVtbl = &sparse_vtbl; b->refs = 1; b->device = device; b->handle = handle;
    ID3D12Device_AddRef(device); *out = &b->iface;
    return S_OK;
}
