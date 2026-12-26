// SPDX-License-Identifier: MIT
#pragma once
#include "d12mt_partial_factory.h"
#ifdef __cplusplus
namespace d12mt {
#endif
static const GUID IID_ID12MTSparseTextureProbeV1 = {
    0x2d0ee574, 0xc8d5, 0x421a, {0xb3, 0x36, 0xf3, 0xe5, 0x64, 0x82, 0x64, 0x01}};
#ifdef __cplusplus
struct ID12MTSparseTextureProbeV1 : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateReservedTexture(const D3D12_RESOURCE_DESC *desc,
            REFIID riid, void **resource) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateTextureTileHeap(const D3D12_HEAP_DESC *desc,
            REFIID riid, void **heap) = 0;
};
}
#else
typedef struct ID12MTSparseTextureProbeV1 ID12MTSparseTextureProbeV1;
typedef struct ID12MTSparseTextureProbeV1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTSparseTextureProbeV1 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTSparseTextureProbeV1 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTSparseTextureProbeV1 *);
    HRESULT (STDMETHODCALLTYPE *CreateReservedTexture)(ID12MTSparseTextureProbeV1 *, const D3D12_RESOURCE_DESC *, REFIID, void **);
    HRESULT (STDMETHODCALLTYPE *CreateTextureTileHeap)(ID12MTSparseTextureProbeV1 *, const D3D12_HEAP_DESC *, REFIID, void **);
} ID12MTSparseTextureProbeV1Vtbl;
struct ID12MTSparseTextureProbeV1 { const ID12MTSparseTextureProbeV1Vtbl *lpVtbl; };
#endif
