// SPDX-License-Identifier: MIT
#ifndef D12MT_META_DISPATCH_INTERNAL_H
#define D12MT_META_DISPATCH_INTERNAL_H
static const GUID kD12MT_IID_FEMetaDispatchV1 = {
    0xd12f5009, 0x0c5c, 0x4b11, {0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0x4d, 0xe7, 0x5e}
};
#if defined(__cplusplus) && !defined(CINTERFACE)
MIDL_INTERFACE("d12f5009-0c5c-4b11-9a11-d12fe04de75e")
ID12MTFEMetaDispatchV1 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE DispatchUnpredicated(UINT x, UINT y, UINT z) = 0;
};
#ifdef __CRT_UUID_DECL
__CRT_UUID_DECL(ID12MTFEMetaDispatchV1, 0xd12f5009, 0x0c5c, 0x4b11,
        0x9a,0x11,0xd1,0x2f,0xe0,0x4d,0xe7,0x5e)
#endif
#else
typedef struct ID12MTFEMetaDispatchV1 ID12MTFEMetaDispatchV1;
typedef struct ID12MTFEMetaDispatchV1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTFEMetaDispatchV1 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTFEMetaDispatchV1 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTFEMetaDispatchV1 *);
    HRESULT (STDMETHODCALLTYPE *DispatchUnpredicated)(ID12MTFEMetaDispatchV1 *, UINT, UINT, UINT);
} ID12MTFEMetaDispatchV1Vtbl;
struct ID12MTFEMetaDispatchV1 { const ID12MTFEMetaDispatchV1Vtbl *lpVtbl; };
#endif
#endif
