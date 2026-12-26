// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include "vkd3d/vkd3d_windows.h"
#include "vkd3d/vkd3d_d3dcommon.h"
#include "vkd3d/vkd3d_d3d12.h"

static const GUID IID_ID12MTSharedSurfaceV1 = {
    0x50ce58c8, 0x1fa9, 0x45db, {0xb2, 0x90, 0x49, 0x27, 0x03, 0x06, 0xd7, 0x96}};

#if defined(__cplusplus) && !defined(CINTERFACE)
struct ID12MTSharedSurfaceV1 : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateBGRA8(const D3D12_RESOURCE_DESC *desc,
            ID3D12Resource **resource, uint32_t *send_right) = 0;
    virtual HRESULT STDMETHODCALLTYPE OpenBGRA8(const D3D12_RESOURCE_DESC *desc,
            uint32_t send_right, ID3D12Resource **resource) = 0;
};
#else
typedef interface ID12MTSharedSurfaceV1 ID12MTSharedSurfaceV1;
typedef struct ID12MTSharedSurfaceV1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTSharedSurfaceV1 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTSharedSurfaceV1 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTSharedSurfaceV1 *);
    HRESULT (STDMETHODCALLTYPE *CreateBGRA8)(ID12MTSharedSurfaceV1 *,
            const D3D12_RESOURCE_DESC *, ID3D12Resource **, uint32_t *);
    HRESULT (STDMETHODCALLTYPE *OpenBGRA8)(ID12MTSharedSurfaceV1 *,
            const D3D12_RESOURCE_DESC *, uint32_t, ID3D12Resource **);
} ID12MTSharedSurfaceV1Vtbl;
interface ID12MTSharedSurfaceV1 {
    const ID12MTSharedSurfaceV1Vtbl *lpVtbl;
};
#endif

static const GUID IID_ID12MTSharedSurfaceV2 = {
    0xc8fcd148, 0x0d52, 0x4c54, {0x99, 0xd1, 0x37, 0x48, 0x51, 0x8f, 0x47, 0x53}};

#if defined(__cplusplus) && !defined(CINTERFACE)
struct ID12MTSharedSurfaceV2 : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateSharedTexture2D(const D3D12_RESOURCE_DESC *desc,
            ID3D12Resource **resource, uint32_t *send_right) = 0;
    virtual HRESULT STDMETHODCALLTYPE OpenSharedTexture2D(const D3D12_RESOURCE_DESC *desc,
            uint32_t send_right, ID3D12Resource **resource) = 0;
};
#else
typedef interface ID12MTSharedSurfaceV2 ID12MTSharedSurfaceV2;
typedef struct ID12MTSharedSurfaceV2Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTSharedSurfaceV2 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTSharedSurfaceV2 *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTSharedSurfaceV2 *);
    HRESULT (STDMETHODCALLTYPE *CreateSharedTexture2D)(ID12MTSharedSurfaceV2 *,
            const D3D12_RESOURCE_DESC *, ID3D12Resource **, uint32_t *);
    HRESULT (STDMETHODCALLTYPE *OpenSharedTexture2D)(ID12MTSharedSurfaceV2 *,
            const D3D12_RESOURCE_DESC *, uint32_t, ID3D12Resource **);
} ID12MTSharedSurfaceV2Vtbl;
interface ID12MTSharedSurfaceV2 {
    const ID12MTSharedSurfaceV2Vtbl *lpVtbl;
};
#endif
