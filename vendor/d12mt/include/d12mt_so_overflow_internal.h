// SPDX-License-Identifier: MIT
#ifndef D12MT_SO_OVERFLOW_INTERNAL_H
#define D12MT_SO_OVERFLOW_INTERNAL_H

static const GUID kD12MT_IID_FESOOverflow = {
    0xd12f5005, 0x0c5c, 0x4b11, {0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0xce, 0x11, 0x5e}
};

#if defined(__cplusplus) && !defined(CINTERFACE)
MIDL_INTERFACE("d12f5005-0c5c-4b11-9a11-d12fe0ce115e")
ID12MTFESOOverflow : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Reset(ID3D12Resource *accumulator) = 0;
    virtual HRESULT STDMETHODCALLTYPE Accumulate(ID3D12QueryHeap *heap,
            UINT first_stream, UINT count, ID3D12Resource *accumulator) = 0;
};
#ifdef __CRT_UUID_DECL
__CRT_UUID_DECL(ID12MTFESOOverflow, 0xd12f5005, 0x0c5c, 0x4b11,
        0x9a,0x11,0xd1,0x2f,0xe0,0xce,0x11,0x5e)
#endif
#else
typedef struct ID12MTFESOOverflow ID12MTFESOOverflow;
typedef struct ID12MTFESOOverflowVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTFESOOverflow *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTFESOOverflow *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTFESOOverflow *);
    HRESULT (STDMETHODCALLTYPE *Reset)(ID12MTFESOOverflow *, ID3D12Resource *);
    HRESULT (STDMETHODCALLTYPE *Accumulate)(ID12MTFESOOverflow *, ID3D12QueryHeap *, UINT, UINT, ID3D12Resource *);
} ID12MTFESOOverflowVtbl;
struct ID12MTFESOOverflow { const ID12MTFESOOverflowVtbl *lpVtbl; };
#endif
#endif
