// SPDX-License-Identifier: MIT
#pragma once
#include <TargetConditionals.h>

#ifdef __cplusplus
#include "vkd3d/vkd3d_windows.h"
#include "vkd3d/vkd3d_d3dcommon.h"
#include "vkd3d/vkd3d_d3d12.h"

extern "C" HRESULT WINAPI D3D12GetInterface(REFCLSID clsid, REFIID riid, void **object);

namespace d12mt {
#else
HRESULT WINAPI D3D12GetInterface(REFCLSID clsid, REFIID riid, void **object);
#endif

static const GUID CLSID_D12MTPartialNativeTier2 = {
    0x30d4ec09, 0x744a, 0x4c91, {0x98, 0xc4, 0xee, 0x71, 0x94, 0x26, 0xe1, 0x10}};
static const GUID CLSID_D12MTPartialSimClassic = {
    0xf8a2d70e, 0x6b84, 0x4fb9, {0x93, 0x50, 0x51, 0x08, 0x91, 0xd0, 0x51, 0x5c}};
static const GUID IID_ID12MTPartialDeviceFactoryV1 = {
    0x3d7b9942, 0xcf84, 0x445a, {0x94, 0x35, 0x43, 0x31, 0x2b, 0x0f, 0x7f, 0x33}};

#ifdef __cplusplus
struct ID12MTPartialDeviceFactoryV1 : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreatePartialDevice(REFIID riid, void **device) = 0;
};

inline HRESULT create_partial_device_for_host(REFIID riid, void **device)
{
    if (device) *device = nullptr;
    const GUID &clsid = TARGET_OS_SIMULATOR ? CLSID_D12MTPartialSimClassic
                                            : CLSID_D12MTPartialNativeTier2;
    ID12MTPartialDeviceFactoryV1 *factory = nullptr;
    HRESULT hr = D3D12GetInterface(clsid, IID_ID12MTPartialDeviceFactoryV1,
            reinterpret_cast<void **>(&factory));
    if (FAILED(hr)) return hr;
    hr = factory->CreatePartialDevice(riid, device);
    factory->Release();
    return hr;
}

}
#else
typedef struct ID12MTPartialDeviceFactoryV1 ID12MTPartialDeviceFactoryV1;
typedef struct ID12MTPartialDeviceFactoryV1Vtbl {
    HRESULT (WINAPI *QueryInterface)(ID12MTPartialDeviceFactoryV1 *, REFIID, void **);
    ULONG (WINAPI *AddRef)(ID12MTPartialDeviceFactoryV1 *);
    ULONG (WINAPI *Release)(ID12MTPartialDeviceFactoryV1 *);
    HRESULT (WINAPI *CreatePartialDevice)(ID12MTPartialDeviceFactoryV1 *, REFIID, void **);
} ID12MTPartialDeviceFactoryV1Vtbl;
struct ID12MTPartialDeviceFactoryV1 {
    const ID12MTPartialDeviceFactoryV1Vtbl *lpVtbl;
};

static inline HRESULT d12mt_create_partial_device_for_host(REFIID riid, void **device)
{
    const GUID *clsid = TARGET_OS_SIMULATOR ? &CLSID_D12MTPartialSimClassic
                                             : &CLSID_D12MTPartialNativeTier2;
    ID12MTPartialDeviceFactoryV1 *factory = NULL;
    HRESULT hr;
    if (device) *device = NULL;
    hr = D3D12GetInterface(clsid, &IID_ID12MTPartialDeviceFactoryV1,
                            (void **)&factory);
    if (FAILED(hr)) return hr;
    hr = factory->lpVtbl->CreatePartialDevice(factory, riid, device);
    factory->lpVtbl->Release(factory);
    return hr;
}
#endif
