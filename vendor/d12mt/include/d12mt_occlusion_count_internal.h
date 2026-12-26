// SPDX-License-Identifier: MIT
#ifndef D12MT_OCCLUSION_COUNT_INTERNAL_H
#define D12MT_OCCLUSION_COUNT_INTERNAL_H

static const GUID kD12MT_IID_FEOcclusionCountV1 = {
    0xd12f5007, 0x0c5c, 0x4b11, {0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0xce, 0x11, 0x5e}
};

#if defined(__cplusplus) && !defined(CINTERFACE)
MIDL_INTERFACE("d12f5007-0c5c-4b11-9a11-d12fe0ce115e")
ID12MTFEOcclusionCountV1 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Reset(ID3D12Resource *accumulator) = 0;
    virtual HRESULT STDMETHODCALLTYPE Accumulate(ID3D12QueryHeap *heap,
            UINT index, ID3D12Resource *accumulator) = 0;
};
#ifdef __CRT_UUID_DECL
__CRT_UUID_DECL(ID12MTFEOcclusionCountV1, 0xd12f5007, 0x0c5c, 0x4b11,
        0x9a,0x11,0xd1,0x2f,0xe0,0xce,0x11,0x5e)
#endif
#else
typedef struct ID12MTFEOcclusionCountV1 ID12MTFEOcclusionCountV1;
typedef struct ID12MTFEOcclusionCountV1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTFEOcclusionCountV1 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTFEOcclusionCountV1 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTFEOcclusionCountV1 *);
    HRESULT (STDMETHODCALLTYPE *Reset)(ID12MTFEOcclusionCountV1 *, ID3D12Resource *);
    HRESULT (STDMETHODCALLTYPE *Accumulate)(ID12MTFEOcclusionCountV1 *, ID3D12QueryHeap *, UINT, ID3D12Resource *);
} ID12MTFEOcclusionCountV1Vtbl;
struct ID12MTFEOcclusionCountV1 { const ID12MTFEOcclusionCountV1Vtbl *lpVtbl; };
#endif
#endif
