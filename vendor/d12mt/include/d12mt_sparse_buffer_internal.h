// SPDX-License-Identifier: MIT
#pragma once
#include "d12mt_partial_factory.h"
#ifdef __cplusplus
namespace d12mt {
#endif
static const GUID IID_ID12MTSparseBufferProbeV1 = {
    0xc610ed64, 0x8e46, 0x4669, {0xb5, 0x33, 0x4c, 0x94, 0x13, 0x06, 0x64, 0x01}};
#ifdef __cplusplus
struct ID12MTSparseBufferProbeV1 : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateReservedBuffer(const D3D12_RESOURCE_DESC *desc,
            REFIID riid, void **resource) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateTileHeap(const D3D12_HEAP_DESC *desc,
            REFIID riid, void **heap) = 0;
};
}
#else
typedef struct ID12MTSparseBufferProbeV1 ID12MTSparseBufferProbeV1;
typedef struct ID12MTSparseBufferProbeV1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTSparseBufferProbeV1 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTSparseBufferProbeV1 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTSparseBufferProbeV1 *);
    HRESULT (STDMETHODCALLTYPE *CreateReservedBuffer)(ID12MTSparseBufferProbeV1 *, const D3D12_RESOURCE_DESC *, REFIID, void **);
    HRESULT (STDMETHODCALLTYPE *CreateTileHeap)(ID12MTSparseBufferProbeV1 *, const D3D12_HEAP_DESC *, REFIID, void **);
} ID12MTSparseBufferProbeV1Vtbl;
struct ID12MTSparseBufferProbeV1 { const ID12MTSparseBufferProbeV1Vtbl *lpVtbl; };
#endif
