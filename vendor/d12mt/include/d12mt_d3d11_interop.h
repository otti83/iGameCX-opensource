// SPDX-License-Identifier: MIT
#ifndef D12MT_D3D11_INTEROP_H
#define D12MT_D3D11_INTEROP_H

static const GUID kD12MT_IID_FEQueueAccess = {
    0xd12f5001, 0x0c5c, 0x4b11, { 0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0xce, 0x11, 0x5e }
};

static const GUID kD12MT_IID_FEWrapDevice = {
    0xd12f5002, 0x0c5c, 0x4b11, { 0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0xce, 0x11, 0x5e }
};

#ifndef __d3d11on12_h__
#ifndef D12MT_D3D11_RESOURCE_FLAGS_DEFINED
#define D12MT_D3D11_RESOURCE_FLAGS_DEFINED
typedef struct D3D11_RESOURCE_FLAGS {
    UINT BindFlags;
    UINT MiscFlags;
    UINT CPUAccessFlags;
    UINT StructureByteStride;
} D3D11_RESOURCE_FLAGS;
#endif
#endif

typedef interface ID3D11FEWrapDevice ID3D11FEWrapDevice;

#if defined(__cplusplus) && !defined(CINTERFACE)
MIDL_INTERFACE("d12f5002-0c5c-4b11-9a11-d12fe0ce115e")
ID3D11FEWrapDevice : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE CreateWrappedResource(
        ID3D12Resource *resource12,
        const D3D11_RESOURCE_FLAGS *flags11,
        D3D12_RESOURCE_STATES in_state,
        D3D12_RESOURCE_STATES out_state,
        REFIID riid,
        void **wrapped11) = 0;

    virtual HRESULT STDMETHODCALLTYPE AcquireWrappedResources(
        ID3D11Resource *const *resources,
        UINT count) = 0;

    virtual HRESULT STDMETHODCALLTYPE ReleaseWrappedResources(
        ID3D11Resource *const *resources,
        UINT count) = 0;

    virtual HRESULT STDMETHODCALLTYPE RetargetWrappedResource(
        ID3D11Resource *wrapped,
        ID3D12Resource *new_resource12) = 0;
};
#ifdef __CRT_UUID_DECL
__CRT_UUID_DECL(ID3D11FEWrapDevice, 0xd12f5002, 0x0c5c, 0x4b11, 0x9a,0x11, 0xd1,0x2f,0xe0,0xce,0x11,0x5e)
#endif
#else
typedef struct ID3D11FEWrapDeviceVtbl {
    BEGIN_INTERFACE

    HRESULT (STDMETHODCALLTYPE *QueryInterface)(
        ID3D11FEWrapDevice *This, REFIID riid, void **object);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID3D11FEWrapDevice *This);
    ULONG (STDMETHODCALLTYPE *Release)(ID3D11FEWrapDevice *This);

    HRESULT (STDMETHODCALLTYPE *CreateWrappedResource)(
        ID3D11FEWrapDevice *This, ID3D12Resource *resource12,
        const D3D11_RESOURCE_FLAGS *flags11, D3D12_RESOURCE_STATES in_state,
        D3D12_RESOURCE_STATES out_state, REFIID riid, void **wrapped11);
    HRESULT (STDMETHODCALLTYPE *AcquireWrappedResources)(
        ID3D11FEWrapDevice *This, ID3D11Resource *const *resources, UINT count);
    HRESULT (STDMETHODCALLTYPE *ReleaseWrappedResources)(
        ID3D11FEWrapDevice *This, ID3D11Resource *const *resources, UINT count);
    HRESULT (STDMETHODCALLTYPE *RetargetWrappedResource)(
        ID3D11FEWrapDevice *This, ID3D11Resource *wrapped,
        ID3D12Resource *new_resource12);

    END_INTERFACE
} ID3D11FEWrapDeviceVtbl;

interface ID3D11FEWrapDevice {
    CONST_VTBL ID3D11FEWrapDeviceVtbl *lpVtbl;
};

#ifdef COBJMACROS
#define ID3D11FEWrapDevice_QueryInterface(This,riid,object) (This)->lpVtbl->QueryInterface(This,riid,object)
#define ID3D11FEWrapDevice_AddRef(This) (This)->lpVtbl->AddRef(This)
#define ID3D11FEWrapDevice_Release(This) (This)->lpVtbl->Release(This)
#define ID3D11FEWrapDevice_CreateWrappedResource(This,resource12,flags11,in_state,out_state,riid,wrapped11) (This)->lpVtbl->CreateWrappedResource(This,resource12,flags11,in_state,out_state,riid,wrapped11)
#define ID3D11FEWrapDevice_AcquireWrappedResources(This,resources,count) (This)->lpVtbl->AcquireWrappedResources(This,resources,count)
#define ID3D11FEWrapDevice_ReleaseWrappedResources(This,resources,count) (This)->lpVtbl->ReleaseWrappedResources(This,resources,count)
#define ID3D11FEWrapDevice_RetargetWrappedResource(This,wrapped,new_resource12) (This)->lpVtbl->RetargetWrappedResource(This,wrapped,new_resource12)
#endif
#endif

#endif
