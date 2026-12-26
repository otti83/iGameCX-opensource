#ifndef __IGX_D12MT_FE_INTEROP_H
#define __IGX_D12MT_FE_INTEROP_H

extern const GUID IID_D12MT_FEQueueAccess;

extern const GUID IID_D12MT_FEWrapDevice;

typedef struct ID3D11FEWrapDevice ID3D11FEWrapDevice;

typedef struct ID3D11FEWrapDeviceVtbl
{
    BEGIN_INTERFACE

    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID3D11FEWrapDevice *This, REFIID riid, void **object);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID3D11FEWrapDevice *This);
    ULONG (STDMETHODCALLTYPE *Release)(ID3D11FEWrapDevice *This);

    HRESULT (STDMETHODCALLTYPE *CreateWrappedResource)(ID3D11FEWrapDevice *This,
            ID3D12Resource *resource12, const D3D11_RESOURCE_FLAGS *flags11,
            D3D12_RESOURCE_STATES in_state, D3D12_RESOURCE_STATES out_state,
            REFIID riid, void **wrapped11);
    HRESULT (STDMETHODCALLTYPE *AcquireWrappedResources)(ID3D11FEWrapDevice *This,
            ID3D11Resource *const *resources, UINT count);
    HRESULT (STDMETHODCALLTYPE *ReleaseWrappedResources)(ID3D11FEWrapDevice *This,
            ID3D11Resource *const *resources, UINT count);
    HRESULT (STDMETHODCALLTYPE *RetargetWrappedResource)(ID3D11FEWrapDevice *This,
            ID3D11Resource *wrapped, ID3D12Resource *new_resource12);

    END_INTERFACE
} ID3D11FEWrapDeviceVtbl;

struct ID3D11FEWrapDevice
{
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
