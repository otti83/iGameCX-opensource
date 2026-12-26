// SPDX-License-Identifier: MIT
#ifndef D12MT_META_COPY_INTERNAL_H
#define D12MT_META_COPY_INTERNAL_H
static const GUID kD12MT_IID_FEMetaCopyV1 = {
    0xd12f500a, 0x0c5c, 0x4b11, {0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0x4d, 0xe7, 0x5e}
};
static const GUID kD12MT_IID_FEMetaTextureCopyV1 = {
    0xd12f500b, 0x0c5c, 0x4b11, {0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0x4d, 0xe7, 0x5e}
};
static const GUID kD12MT_IID_FEDepthStencilCopyV1 = {
    0xd12f500c, 0x0c5c, 0x4b11, {0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0x4d, 0xe7, 0x5e}
};
#if defined(__cplusplus) && !defined(CINTERFACE)
MIDL_INTERFACE("d12f500c-0c5c-4b11-9a11-d12fe04de75e")
ID12MTFEDepthStencilCopyV1 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CopyPackedDepthStencil(ID3D12Resource *texture,
            UINT subresource, ID3D12Resource *buffer, UINT64 offset, UINT row_pitch,
            BOOL to_texture, BOOL predicated) = 0;
};
#ifdef __CRT_UUID_DECL
__CRT_UUID_DECL(ID12MTFEDepthStencilCopyV1, 0xd12f500c, 0x0c5c, 0x4b11,
        0x9a,0x11,0xd1,0x2f,0xe0,0x4d,0xe7,0x5e)
#endif
#endif
#if defined(__cplusplus) && !defined(CINTERFACE)
MIDL_INTERFACE("d12f500a-0c5c-4b11-9a11-d12fe04de75e")
ID12MTFEMetaCopyV1 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CopyBufferRegionUnpredicated(ID3D12Resource *dst,
            UINT64 dst_offset, ID3D12Resource *src, UINT64 src_offset, UINT64 bytes) = 0;
};
MIDL_INTERFACE("d12f500b-0c5c-4b11-9a11-d12fe04de75e")
ID12MTFEMetaTextureCopyV1 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CopyTextureRegionUnpredicated(
            const D3D12_TEXTURE_COPY_LOCATION *dst, UINT x, UINT y, UINT z,
            const D3D12_TEXTURE_COPY_LOCATION *src, const D3D12_BOX *box) = 0;
};
#ifdef __CRT_UUID_DECL
__CRT_UUID_DECL(ID12MTFEMetaTextureCopyV1, 0xd12f500b, 0x0c5c, 0x4b11,
        0x9a,0x11,0xd1,0x2f,0xe0,0x4d,0xe7,0x5e)
__CRT_UUID_DECL(ID12MTFEMetaCopyV1, 0xd12f500a, 0x0c5c, 0x4b11,
        0x9a,0x11,0xd1,0x2f,0xe0,0x4d,0xe7,0x5e)
#endif
#else
typedef struct ID12MTFEMetaCopyV1 ID12MTFEMetaCopyV1;
typedef struct ID12MTFEMetaCopyV1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTFEMetaCopyV1 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTFEMetaCopyV1 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTFEMetaCopyV1 *);
    HRESULT (STDMETHODCALLTYPE *CopyBufferRegionUnpredicated)(ID12MTFEMetaCopyV1 *, ID3D12Resource *, UINT64, ID3D12Resource *, UINT64, UINT64);
} ID12MTFEMetaCopyV1Vtbl;
struct ID12MTFEMetaCopyV1 { const ID12MTFEMetaCopyV1Vtbl *lpVtbl; };
typedef struct ID12MTFEMetaTextureCopyV1 ID12MTFEMetaTextureCopyV1;
typedef struct ID12MTFEMetaTextureCopyV1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTFEMetaTextureCopyV1 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTFEMetaTextureCopyV1 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTFEMetaTextureCopyV1 *);
    HRESULT (STDMETHODCALLTYPE *CopyTextureRegionUnpredicated)(ID12MTFEMetaTextureCopyV1 *, const D3D12_TEXTURE_COPY_LOCATION *, UINT, UINT, UINT, const D3D12_TEXTURE_COPY_LOCATION *, const D3D12_BOX *);
} ID12MTFEMetaTextureCopyV1Vtbl;
struct ID12MTFEMetaTextureCopyV1 { const ID12MTFEMetaTextureCopyV1Vtbl *lpVtbl; };
#endif
#endif
