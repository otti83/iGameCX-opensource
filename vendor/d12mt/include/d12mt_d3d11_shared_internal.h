// SPDX-License-Identifier: MIT
#pragma once

static const GUID IID_ID12MTD3D11SharedSurfaceV1 = {
    0xc6b09b34, 0x2af9, 0x4f8c, {0xa8, 0x20, 0xe4, 0xf8, 0xc4, 0x08, 0x7f, 0x7c}};

typedef void (*D12MTSharedFinalizer)(void *ticket);

#if defined(__cplusplus) && !defined(CINTERFACE)
struct ID12MTD3D11SharedSurfaceV1 : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateSharedBGRA8(ID3D12Resource *backing,
            D12MTSharedFinalizer finalizer, void *ticket, ID3D11Texture2D **texture) = 0;
};
#else
typedef interface ID12MTD3D11SharedSurfaceV1 ID12MTD3D11SharedSurfaceV1;
typedef struct ID12MTD3D11SharedSurfaceV1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTD3D11SharedSurfaceV1 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTD3D11SharedSurfaceV1 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTD3D11SharedSurfaceV1 *);
    HRESULT (STDMETHODCALLTYPE *CreateSharedBGRA8)(ID12MTD3D11SharedSurfaceV1 *,
            ID3D12Resource *, D12MTSharedFinalizer, void *, ID3D11Texture2D **);
} ID12MTD3D11SharedSurfaceV1Vtbl;
interface ID12MTD3D11SharedSurfaceV1 {
    const ID12MTD3D11SharedSurfaceV1Vtbl *lpVtbl;
};
#endif

static const GUID IID_ID12MTD3D11SharedSurfaceV2 = {
    0xcf10641a, 0x2638, 0x43a7, {0xb8, 0xb5, 0x82, 0x44, 0xea, 0xff, 0xdb, 0x2e}};

#if defined(__cplusplus) && !defined(CINTERFACE)
struct ID12MTD3D11SharedSurfaceV2 : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateSharedTexture2D(ID3D12Resource *backing,
            D12MTSharedFinalizer finalizer, void *ticket, ID3D11Texture2D **texture) = 0;
};
#else
typedef interface ID12MTD3D11SharedSurfaceV2 ID12MTD3D11SharedSurfaceV2;
typedef struct ID12MTD3D11SharedSurfaceV2Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTD3D11SharedSurfaceV2 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTD3D11SharedSurfaceV2 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTD3D11SharedSurfaceV2 *);
    HRESULT (STDMETHODCALLTYPE *CreateSharedTexture2D)(ID12MTD3D11SharedSurfaceV2 *,
            ID3D12Resource *, D12MTSharedFinalizer, void *, ID3D11Texture2D **);
} ID12MTD3D11SharedSurfaceV2Vtbl;
interface ID12MTD3D11SharedSurfaceV2 {
    const ID12MTD3D11SharedSurfaceV2Vtbl *lpVtbl;
};
#endif

static const GUID IID_ID12MTD3D11SharedSurfaceV3 = {
    0x489c282e, 0xc453, 0x4bf9, {0x92, 0xfb, 0xaf, 0x30, 0x41, 0x14, 0xd4, 0x65}};

#if defined(__cplusplus) && !defined(CINTERFACE)
struct ID12MTD3D11SharedSurfaceV3 : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateSharedTexture2DInitial(ID3D12Resource *backing,
            const D3D11_SUBRESOURCE_DATA *initial, D12MTSharedFinalizer finalizer,
            void *ticket, ID3D11Texture2D **texture) = 0;
};
#else
typedef interface ID12MTD3D11SharedSurfaceV3 ID12MTD3D11SharedSurfaceV3;
typedef struct ID12MTD3D11SharedSurfaceV3Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTD3D11SharedSurfaceV3 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTD3D11SharedSurfaceV3 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTD3D11SharedSurfaceV3 *);
    HRESULT (STDMETHODCALLTYPE *CreateSharedTexture2DInitial)(ID12MTD3D11SharedSurfaceV3 *,
            ID3D12Resource *, const D3D11_SUBRESOURCE_DATA *, D12MTSharedFinalizer,
            void *, ID3D11Texture2D **);
} ID12MTD3D11SharedSurfaceV3Vtbl;
interface ID12MTD3D11SharedSurfaceV3 {
    const ID12MTD3D11SharedSurfaceV3Vtbl *lpVtbl;
};
#endif

static const GUID IID_ID12MTD3D11SharedSurfaceV4 = {
    0x49b673a2, 0x7772, 0x443c, {0xa1, 0x3a, 0x5c, 0x4e, 0xa7, 0xb9, 0x41, 0x1d}};

#if defined(__cplusplus) && !defined(CINTERFACE)
struct ID12MTD3D11SharedSurfaceV4 : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateSharedTexture2DFlags(ID3D12Resource *backing,
            const D3D11_SUBRESOURCE_DATA *initial, UINT misc_flags, UINT shared_token,
            D12MTSharedFinalizer finalizer, void *ticket, ID3D11Texture2D **texture) = 0;
    virtual HRESULT STDMETHODCALLTYPE ReleaseSharedTexture2D(ID3D11Texture2D *texture,
            UINT shared_token, UINT *rtv_mask) = 0;
};
#else
typedef interface ID12MTD3D11SharedSurfaceV4 ID12MTD3D11SharedSurfaceV4;
typedef struct ID12MTD3D11SharedSurfaceV4Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTD3D11SharedSurfaceV4 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTD3D11SharedSurfaceV4 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTD3D11SharedSurfaceV4 *);
    HRESULT (STDMETHODCALLTYPE *CreateSharedTexture2DFlags)(ID12MTD3D11SharedSurfaceV4 *,
            ID3D12Resource *, const D3D11_SUBRESOURCE_DATA *, UINT, UINT,
            D12MTSharedFinalizer, void *, ID3D11Texture2D **);
    HRESULT (STDMETHODCALLTYPE *ReleaseSharedTexture2D)(ID12MTD3D11SharedSurfaceV4 *,
            ID3D11Texture2D *, UINT, UINT *);
} ID12MTD3D11SharedSurfaceV4Vtbl;
interface ID12MTD3D11SharedSurfaceV4 {
    const ID12MTD3D11SharedSurfaceV4Vtbl *lpVtbl;
};
#endif
