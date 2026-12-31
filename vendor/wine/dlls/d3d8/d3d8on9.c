/*
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#define COBJMACROS
#include <stdarg.h>
#include <string.h>
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "initguid.h"
#include "d3d9.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d8);

DEFINE_GUID(IID_D8_IDirect3D8,          0x1dd9e8da,0x1c77,0x4d40,0xb0,0xcf,0x98,0xfe,0xfd,0xff,0x95,0x12);
DEFINE_GUID(IID_D8_Device,              0x7385e5df,0x8fe8,0x41d5,0x86,0xb6,0xd7,0xb4,0x85,0x47,0xb6,0xcf);
DEFINE_GUID(IID_D8_Resource,            0x1b36bb7b,0x09b7,0x410a,0xb4,0x45,0x7d,0x14,0x30,0xd7,0xb3,0x3f);
DEFINE_GUID(IID_D8_VertexBuffer,        0x8aeeeac7,0x05f9,0x44d4,0xb5,0x91,0x00,0x0b,0x0d,0xf1,0xcb,0x95);
DEFINE_GUID(IID_D8_Volume,              0xbd7349f5,0x14f1,0x42e4,0x9c,0x79,0x97,0x23,0x80,0xdb,0x40,0xc0);
DEFINE_GUID(IID_D8_Surface,             0xb96eebca,0xb326,0x4ea5,0x88,0x2f,0x2f,0xf5,0xba,0xe0,0x21,0xdd);
DEFINE_GUID(IID_D8_IndexBuffer,         0x0e689c9a,0x053d,0x44a0,0x9d,0x92,0xdb,0x0e,0x3d,0x75,0x0f,0x86);
DEFINE_GUID(IID_D8_BaseTexture,         0xb4211cfa,0x51b9,0x4a9f,0xab,0x78,0xdb,0x99,0xb2,0xbb,0x67,0x8e);
DEFINE_GUID(IID_D8_Texture,             0xe4cdd575,0x2866,0x4f01,0xb1,0x2e,0x7e,0xec,0xe1,0xec,0x93,0x58);
DEFINE_GUID(IID_D8_CubeTexture,         0x3ee5b968,0x2aca,0x4c34,0x8b,0xb5,0x7e,0x0c,0x3d,0x19,0xb7,0x50);
DEFINE_GUID(IID_D8_VolumeTexture,       0x4b8aaafa,0x140f,0x42ba,0x91,0x31,0x59,0x7e,0xaf,0xaa,0x2e,0xad);
DEFINE_GUID(IID_D8_SwapChain,           0x928c088b,0x76b9,0x4c6b,0xa5,0x36,0xa5,0x90,0x85,0x38,0x76,0xcd);
DEFINE_GUID(GUID_d8_wrapper,            0x9d1c5a7e,0x3b21,0x4a55,0x9a,0x10,0x6d,0x38,0xd8,0x0a,0x0b,0x01);

typedef struct
{
    UINT BackBufferWidth, BackBufferHeight;
    D3DFORMAT BackBufferFormat;
    UINT BackBufferCount;
    D3DMULTISAMPLE_TYPE MultiSampleType;
    D3DSWAPEFFECT SwapEffect;
    HWND hDeviceWindow;
    BOOL Windowed, EnableAutoDepthStencil;
    D3DFORMAT AutoDepthStencilFormat;
    DWORD Flags;
    UINT FullScreen_RefreshRateInHz, FullScreen_PresentationInterval;
} d8_present_parameters;

typedef struct
{
    D3DFORMAT Format;
    D3DRESOURCETYPE Type;
    DWORD Usage;
    D3DPOOL Pool;
    UINT Size;
    D3DMULTISAMPLE_TYPE MultiSampleType;
    UINT Width, Height;
} d8_surface_desc;

typedef struct
{
    D3DFORMAT Format;
    D3DRESOURCETYPE Type;
    DWORD Usage;
    D3DPOOL Pool;
    UINT Size, Width, Height, Depth;
} d8_volume_desc;

typedef struct
{
    char Driver[512], Description[512];
    LARGE_INTEGER DriverVersion;
    DWORD VendorId, DeviceId, SubSysId, Revision;
    GUID DeviceIdentifier;
    DWORD WHQLLevel;
} d8_adapter_identifier;

#define D8_CAPS_SIZE offsetof( D3DCAPS9, DevCaps2 )

#define D8_RS_LINEPATTERN              10
#define D8_RS_ZVISIBLE                 30
#define D8_RS_EDGEANTIALIAS            40
#define D8_RS_ZBIAS                    47
#define D8_RS_SOFTWAREVERTEXPROCESSING 153
#define D8_RS_PATCHSEGMENTS            164
#define D8_SWAPEFFECT_COPY_VSYNC       4
#define D8_VS_HANDLE_BASE              0xf0000000u
#define D8_MAX_DECL                    64

enum kind { KIND_SURFACE, KIND_VOLUME, KIND_TEXTURE, KIND_CUBE, KIND_VOLUMETEXTURE, KIND_VB, KIND_IB };

struct d3d8
{
    const void *const *vtbl;
    LONG ref;
    IDirect3D9 *d3d9;
};

struct vshader
{
    BOOL used;
    DWORD fvf;
    IDirect3DVertexShader9 *shader;
    IDirect3DVertexDeclaration9 *decl;
    DWORD *tokens, *code;
    UINT token_size, code_size;
    DWORD *constants;
    UINT constant_size;
};

struct stateblock
{
    IDirect3DStateBlock9 *block;
    UINT base_vertex;
    BOOL has_base_vertex;
    DWORD zbias;
    BOOL has_zbias;
};

struct device
{
    const void *const *vtbl;
    LONG ref;
    IDirect3DDevice9 *d9;
    struct d3d8 *parent;
    DWORD vs_handle, ps_handle;
    DWORD zbias;
    UINT base_vertex;
    BOOL recording, recorded_base_vertex, recorded_zbias;
    struct vshader *vs;
    UINT vs_count;
    IDirect3DPixelShader9 **ps;
    UINT ps_count;
    struct stateblock *blocks;
    UINT block_count;
};

struct object
{
    const void *const *vtbl;
    LONG ref;
    IUnknown *inner;
    struct device *device;
    enum kind kind;
    IUnknown holder;
    LONG holder_ref;
};

static CRITICAL_SECTION object_cs;
static CRITICAL_SECTION_DEBUG object_cs_debug =
{
    0, 0, &object_cs,
    { &object_cs_debug.ProcessLocksList, &object_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": object_cs") }
};
static CRITICAL_SECTION object_cs = { &object_cs_debug, -1, 0, 0, 0, 0 };

static const void *const surface_vtbl[];
static const void *const volume_vtbl[];
static const void *const texture_vtbl[];
static const void *const cube_vtbl[];
static const void *const volumetexture_vtbl[];
static const void *const vb_vtbl[];
static const void *const ib_vtbl[];
static const void *const device_vtbl[];
static const void *const d3d8_vtbl[];

static ULONG WINAPI device_AddRef( struct device *device );
static ULONG WINAPI device_Release( struct device *device );

static HRESULT WINAPI holder_QueryInterface( IUnknown *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown )) return E_NOINTERFACE;
    IUnknown_AddRef( iface );
    *out = iface;
    return S_OK;
}

static ULONG WINAPI holder_AddRef( IUnknown *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct object, holder )->holder_ref );
}

static ULONG WINAPI holder_Release( IUnknown *iface )
{
    struct object *object = CONTAINING_RECORD( iface, struct object, holder );
    ULONG ref = InterlockedDecrement( &object->holder_ref );

    if (!ref) free( object );
    return ref;
}

static const IUnknownVtbl holder_vtbl = { holder_QueryInterface, holder_AddRef, holder_Release };

static HRESULT inner_set_private( IUnknown *inner, enum kind kind, REFGUID guid, const void *data, DWORD size, DWORD flags )
{
    if (kind == KIND_VOLUME) return IDirect3DVolume9_SetPrivateData( (IDirect3DVolume9 *)inner, guid, data, size, flags );
    return IDirect3DResource9_SetPrivateData( (IDirect3DResource9 *)inner, guid, data, size, flags );
}

static HRESULT inner_get_private( IUnknown *inner, enum kind kind, REFGUID guid, void *data, DWORD *size )
{
    if (kind == KIND_VOLUME) return IDirect3DVolume9_GetPrivateData( (IDirect3DVolume9 *)inner, guid, data, size );
    return IDirect3DResource9_GetPrivateData( (IDirect3DResource9 *)inner, guid, data, size );
}

static struct object *wrap( struct device *device, void *inner9, enum kind kind )
{
    static const void *const *const vtbls[] =
            { surface_vtbl, volume_vtbl, texture_vtbl, cube_vtbl, volumetexture_vtbl, vb_vtbl, ib_vtbl };
    IUnknown *inner = inner9, *found = NULL;
    DWORD size = sizeof(found);
    struct object *object;

    EnterCriticalSection( &object_cs );
    if (SUCCEEDED(inner_get_private( inner, kind, &GUID_d8_wrapper, &found, &size )) && found)
    {
        object = CONTAINING_RECORD( found, struct object, holder );
        IUnknown_Release( found );
        if (!object->ref++) device_AddRef( object->device );
        else IUnknown_Release( inner );
    }
    else if ((object = calloc( 1, sizeof(*object) )))
    {
        object->vtbl = vtbls[kind];
        object->ref = 1;
        object->inner = inner;
        object->device = device;
        object->kind = kind;
        object->holder.lpVtbl = &holder_vtbl;
        object->holder_ref = 1;
        if (SUCCEEDED(inner_set_private( inner, kind, &GUID_d8_wrapper, &object->holder, sizeof(IUnknown *), D3DSPD_IUNKNOWN )))
        {
            IUnknown_Release( &object->holder );
            device_AddRef( device );
        }
        else
        {
            free( object );
            IUnknown_Release( inner );
            object = NULL;
        }
    }
    else IUnknown_Release( inner );
    LeaveCriticalSection( &object_cs );
    return object;
}

static HRESULT wrap_result( struct device *device, HRESULT hr, void *inner, enum kind kind, void *out )
{
    struct object **ret = out;

    *ret = NULL;
    if (FAILED(hr) || !inner) return hr;
    if (!(*ret = wrap( device, inner, kind ))) return E_OUTOFMEMORY;
    return hr;
}

static void *unwrap( void *iface )
{
    return iface ? ((struct object *)iface)->inner : NULL;
}

static ULONG WINAPI obj_AddRef( struct object *object )
{
    ULONG ref;

    EnterCriticalSection( &object_cs );
    if (!(ref = ++object->ref - 1))
    {
        IUnknown_AddRef( object->inner );
        device_AddRef( object->device );
    }
    LeaveCriticalSection( &object_cs );
    return ref + 1;
}

static ULONG WINAPI obj_Release( struct object *object )
{
    struct device *device = object->device;
    ULONG ref;

    EnterCriticalSection( &object_cs );
    if (!(ref = --object->ref))
    {
        IUnknown_Release( object->inner );
        LeaveCriticalSection( &object_cs );
        device_Release( device );
        return 0;
    }
    LeaveCriticalSection( &object_cs );
    return ref;
}

static HRESULT WINAPI obj_QueryInterface( struct object *object, REFIID iid, void **out )
{
    static const GUID *const iids[] = { &IID_D8_Surface, &IID_D8_Volume, &IID_D8_Texture, &IID_D8_CubeTexture,
            &IID_D8_VolumeTexture, &IID_D8_VertexBuffer, &IID_D8_IndexBuffer };
    BOOL texture = object->kind >= KIND_TEXTURE && object->kind <= KIND_VOLUMETEXTURE;

    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, iids[object->kind] )
            && !(texture && IsEqualGUID( iid, &IID_D8_BaseTexture ))
            && !(object->kind >= KIND_TEXTURE && IsEqualGUID( iid, &IID_D8_Resource )))
        return E_NOINTERFACE;
    obj_AddRef( object );
    *out = object;
    return S_OK;
}

static HRESULT WINAPI obj_GetDevice( struct object *object, void **out )
{
    if (!out) return D3DERR_INVALIDCALL;
    device_AddRef( object->device );
    *out = object->device;
    return D3D_OK;
}

static HRESULT WINAPI obj_SetPrivateData( struct object *o, REFGUID guid, const void *data, DWORD size, DWORD flags )
{
    return inner_set_private( o->inner, o->kind, guid, data, size, flags );
}

static HRESULT WINAPI obj_GetPrivateData( struct object *o, REFGUID guid, void *data, DWORD *size )
{
    return inner_get_private( o->inner, o->kind, guid, data, size );
}

static HRESULT WINAPI obj_FreePrivateData( struct object *o, REFGUID guid )
{
    if (o->kind == KIND_VOLUME) return IDirect3DVolume9_FreePrivateData( (IDirect3DVolume9 *)o->inner, guid );
    return IDirect3DResource9_FreePrivateData( (IDirect3DResource9 *)o->inner, guid );
}

static DWORD WINAPI res_SetPriority( struct object *o, DWORD priority )
{
    return IDirect3DResource9_SetPriority( (IDirect3DResource9 *)o->inner, priority );
}

static DWORD WINAPI res_GetPriority( struct object *o )
{
    return IDirect3DResource9_GetPriority( (IDirect3DResource9 *)o->inner );
}

static void WINAPI res_PreLoad( struct object *o )
{
    IDirect3DResource9_PreLoad( (IDirect3DResource9 *)o->inner );
}

static D3DRESOURCETYPE WINAPI res_GetType( struct object *o )
{
    return IDirect3DResource9_GetType( (IDirect3DResource9 *)o->inner );
}

static HRESULT container_of_inner( struct object *o, REFIID iid, void **out )
{
    IDirect3DBaseTexture9 *texture = NULL;
    HRESULT hr;

    if (o->kind == KIND_VOLUME)
        hr = IDirect3DVolume9_GetContainer( (IDirect3DVolume9 *)o->inner, &IID_IDirect3DBaseTexture9, (void **)&texture );
    else
        hr = IDirect3DSurface9_GetContainer( (IDirect3DSurface9 *)o->inner, &IID_IDirect3DBaseTexture9, (void **)&texture );
    if (SUCCEEDED(hr) && texture)
    {
        D3DRESOURCETYPE type = IDirect3DBaseTexture9_GetType( texture );
        struct object *container = wrap( o->device, texture, type == D3DRTYPE_CUBETEXTURE ? KIND_CUBE :
                type == D3DRTYPE_VOLUMETEXTURE ? KIND_VOLUMETEXTURE : KIND_TEXTURE );

        if (!container) return E_OUTOFMEMORY;
        hr = obj_QueryInterface( container, iid, out );
        obj_Release( container );
        return hr;
    }
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_D8_Device )) return E_NOINTERFACE;
    device_AddRef( o->device );
    *out = o->device;
    return S_OK;
}

static HRESULT WINAPI surface_GetContainer( struct object *o, REFIID iid, void **out )
{
    return container_of_inner( o, iid, out );
}

static UINT format_block( D3DFORMAT format, UINT *block )
{
    *block = 1;
    switch ((DWORD)format)
    {
        case D3DFMT_DXT1: *block = 4; return 8;
        case D3DFMT_DXT2: case D3DFMT_DXT3: case D3DFMT_DXT4: case D3DFMT_DXT5: *block = 4; return 16;
        case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A2B10G10R10: case D3DFMT_A2R10G10B10:
        case D3DFMT_G16R16: case D3DFMT_D32: case D3DFMT_D24S8: case D3DFMT_D24X8: case D3DFMT_D24X4S4:
        case D3DFMT_Q8W8V8U8: case D3DFMT_V16U16: case D3DFMT_X8L8V8U8:
            return 4;
        case D3DFMT_R8G8B8: return 3;
        case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_P8: case D3DFMT_A4L4: case D3DFMT_R3G3B2: return 1;
        default: return 2;
    }
}

static UINT surface_size( D3DFORMAT format, UINT width, UINT height )
{
    UINT block, bytes = format_block( format, &block );

    return (width + block - 1) / block * ((height + block - 1) / block) * bytes;
}

static void surface_desc_from_9( d8_surface_desc *out, const D3DSURFACE_DESC *in )
{
    out->Format = in->Format;
    out->Type = in->Type;
    out->Usage = in->Usage;
    out->Pool = in->Pool;
    out->Size = surface_size( in->Format, in->Width, in->Height );
    out->MultiSampleType = in->MultiSampleType;
    out->Width = in->Width;
    out->Height = in->Height;
}

static void volume_desc_from_9( d8_volume_desc *out, const D3DVOLUME_DESC *in )
{
    out->Format = in->Format;
    out->Type = in->Type;
    out->Usage = in->Usage;
    out->Pool = in->Pool;
    out->Size = surface_size( in->Format, in->Width, in->Height ) * in->Depth;
    out->Width = in->Width;
    out->Height = in->Height;
    out->Depth = in->Depth;
}

static HRESULT WINAPI surface_GetDesc( struct object *o, d8_surface_desc *desc )
{
    D3DSURFACE_DESC desc9;
    HRESULT hr = IDirect3DSurface9_GetDesc( (IDirect3DSurface9 *)o->inner, &desc9 );

    if (SUCCEEDED(hr)) surface_desc_from_9( desc, &desc9 );
    return hr;
}

static HRESULT WINAPI surface_LockRect( struct object *o, D3DLOCKED_RECT *locked, const RECT *rect, DWORD flags )
{
    return IDirect3DSurface9_LockRect( (IDirect3DSurface9 *)o->inner, locked, rect, flags );
}

static HRESULT WINAPI surface_UnlockRect( struct object *o )
{
    return IDirect3DSurface9_UnlockRect( (IDirect3DSurface9 *)o->inner );
}

static HRESULT WINAPI volume_GetDesc( struct object *o, d8_volume_desc *desc )
{
    D3DVOLUME_DESC desc9;
    HRESULT hr = IDirect3DVolume9_GetDesc( (IDirect3DVolume9 *)o->inner, &desc9 );

    if (SUCCEEDED(hr)) volume_desc_from_9( desc, &desc9 );
    return hr;
}

static HRESULT WINAPI volume_LockBox( struct object *o, D3DLOCKED_BOX *locked, const D3DBOX *box, DWORD flags )
{
    return IDirect3DVolume9_LockBox( (IDirect3DVolume9 *)o->inner, locked, box, flags );
}

static HRESULT WINAPI volume_UnlockBox( struct object *o )
{
    return IDirect3DVolume9_UnlockBox( (IDirect3DVolume9 *)o->inner );
}

static DWORD WINAPI basetex_SetLOD( struct object *o, DWORD lod )
{
    return IDirect3DBaseTexture9_SetLOD( (IDirect3DBaseTexture9 *)o->inner, lod );
}

static DWORD WINAPI basetex_GetLOD( struct object *o )
{
    return IDirect3DBaseTexture9_GetLOD( (IDirect3DBaseTexture9 *)o->inner );
}

static DWORD WINAPI basetex_GetLevelCount( struct object *o )
{
    return IDirect3DBaseTexture9_GetLevelCount( (IDirect3DBaseTexture9 *)o->inner );
}

static HRESULT WINAPI tex_GetLevelDesc( struct object *o, UINT level, d8_surface_desc *desc )
{
    D3DSURFACE_DESC desc9;
    HRESULT hr = IDirect3DTexture9_GetLevelDesc( (IDirect3DTexture9 *)o->inner, level, &desc9 );

    if (SUCCEEDED(hr)) surface_desc_from_9( desc, &desc9 );
    return hr;
}

static HRESULT WINAPI tex_GetSurfaceLevel( struct object *o, UINT level, void **out )
{
    IDirect3DSurface9 *surface = NULL;
    HRESULT hr = IDirect3DTexture9_GetSurfaceLevel( (IDirect3DTexture9 *)o->inner, level, &surface );

    return wrap_result( o->device, hr, surface, KIND_SURFACE, out );
}

static HRESULT WINAPI tex_LockRect( struct object *o, UINT level, D3DLOCKED_RECT *locked, const RECT *rect, DWORD flags )
{
    return IDirect3DTexture9_LockRect( (IDirect3DTexture9 *)o->inner, level, locked, rect, flags );
}

static HRESULT WINAPI tex_UnlockRect( struct object *o, UINT level )
{
    return IDirect3DTexture9_UnlockRect( (IDirect3DTexture9 *)o->inner, level );
}

static HRESULT WINAPI tex_AddDirtyRect( struct object *o, const RECT *rect )
{
    return IDirect3DTexture9_AddDirtyRect( (IDirect3DTexture9 *)o->inner, rect );
}

static HRESULT WINAPI cube_GetLevelDesc( struct object *o, UINT level, d8_surface_desc *desc )
{
    D3DSURFACE_DESC desc9;
    HRESULT hr = IDirect3DCubeTexture9_GetLevelDesc( (IDirect3DCubeTexture9 *)o->inner, level, &desc9 );

    if (SUCCEEDED(hr)) surface_desc_from_9( desc, &desc9 );
    return hr;
}

static HRESULT WINAPI cube_GetCubeMapSurface( struct object *o, D3DCUBEMAP_FACES face, UINT level, void **out )
{
    IDirect3DSurface9 *surface = NULL;
    HRESULT hr = IDirect3DCubeTexture9_GetCubeMapSurface( (IDirect3DCubeTexture9 *)o->inner, face, level, &surface );

    return wrap_result( o->device, hr, surface, KIND_SURFACE, out );
}

static HRESULT WINAPI cube_LockRect( struct object *o, D3DCUBEMAP_FACES face, UINT level, D3DLOCKED_RECT *locked,
                                     const RECT *rect, DWORD flags )
{
    return IDirect3DCubeTexture9_LockRect( (IDirect3DCubeTexture9 *)o->inner, face, level, locked, rect, flags );
}

static HRESULT WINAPI cube_UnlockRect( struct object *o, D3DCUBEMAP_FACES face, UINT level )
{
    return IDirect3DCubeTexture9_UnlockRect( (IDirect3DCubeTexture9 *)o->inner, face, level );
}

static HRESULT WINAPI cube_AddDirtyRect( struct object *o, D3DCUBEMAP_FACES face, const RECT *rect )
{
    return IDirect3DCubeTexture9_AddDirtyRect( (IDirect3DCubeTexture9 *)o->inner, face, rect );
}

static HRESULT WINAPI voltex_GetLevelDesc( struct object *o, UINT level, d8_volume_desc *desc )
{
    D3DVOLUME_DESC desc9;
    HRESULT hr = IDirect3DVolumeTexture9_GetLevelDesc( (IDirect3DVolumeTexture9 *)o->inner, level, &desc9 );

    if (SUCCEEDED(hr)) volume_desc_from_9( desc, &desc9 );
    return hr;
}

static HRESULT WINAPI voltex_GetVolumeLevel( struct object *o, UINT level, void **out )
{
    IDirect3DVolume9 *volume = NULL;
    HRESULT hr = IDirect3DVolumeTexture9_GetVolumeLevel( (IDirect3DVolumeTexture9 *)o->inner, level, &volume );

    return wrap_result( o->device, hr, volume, KIND_VOLUME, out );
}

static HRESULT WINAPI voltex_LockBox( struct object *o, UINT level, D3DLOCKED_BOX *locked, const D3DBOX *box, DWORD flags )
{
    return IDirect3DVolumeTexture9_LockBox( (IDirect3DVolumeTexture9 *)o->inner, level, locked, box, flags );
}

static HRESULT WINAPI voltex_UnlockBox( struct object *o, UINT level )
{
    return IDirect3DVolumeTexture9_UnlockBox( (IDirect3DVolumeTexture9 *)o->inner, level );
}

static HRESULT WINAPI voltex_AddDirtyBox( struct object *o, const D3DBOX *box )
{
    return IDirect3DVolumeTexture9_AddDirtyBox( (IDirect3DVolumeTexture9 *)o->inner, box );
}

static HRESULT WINAPI vb_Lock( struct object *o, UINT offset, UINT size, BYTE **data, DWORD flags )
{
    return IDirect3DVertexBuffer9_Lock( (IDirect3DVertexBuffer9 *)o->inner, offset, size, (void **)data, flags );
}

static HRESULT WINAPI vb_Unlock( struct object *o )
{
    return IDirect3DVertexBuffer9_Unlock( (IDirect3DVertexBuffer9 *)o->inner );
}

static HRESULT WINAPI vb_GetDesc( struct object *o, D3DVERTEXBUFFER_DESC *desc )
{
    return IDirect3DVertexBuffer9_GetDesc( (IDirect3DVertexBuffer9 *)o->inner, desc );
}

static HRESULT WINAPI ib_Lock( struct object *o, UINT offset, UINT size, BYTE **data, DWORD flags )
{
    return IDirect3DIndexBuffer9_Lock( (IDirect3DIndexBuffer9 *)o->inner, offset, size, (void **)data, flags );
}

static HRESULT WINAPI ib_Unlock( struct object *o )
{
    return IDirect3DIndexBuffer9_Unlock( (IDirect3DIndexBuffer9 *)o->inner );
}

static HRESULT WINAPI ib_GetDesc( struct object *o, D3DINDEXBUFFER_DESC *desc )
{
    return IDirect3DIndexBuffer9_GetDesc( (IDirect3DIndexBuffer9 *)o->inner, desc );
}

#define OBJECT_METHODS obj_QueryInterface, obj_AddRef, obj_Release, obj_GetDevice, obj_SetPrivateData, \
        obj_GetPrivateData, obj_FreePrivateData
#define RESOURCE_METHODS OBJECT_METHODS, res_SetPriority, res_GetPriority, res_PreLoad, res_GetType
#define TEXTURE_METHODS RESOURCE_METHODS, basetex_SetLOD, basetex_GetLOD, basetex_GetLevelCount

static const void *const surface_vtbl[] =
        { OBJECT_METHODS, surface_GetContainer, surface_GetDesc, surface_LockRect, surface_UnlockRect };
static const void *const volume_vtbl[] =
        { OBJECT_METHODS, surface_GetContainer, volume_GetDesc, volume_LockBox, volume_UnlockBox };
static const void *const texture_vtbl[] =
        { TEXTURE_METHODS, tex_GetLevelDesc, tex_GetSurfaceLevel, tex_LockRect, tex_UnlockRect, tex_AddDirtyRect };
static const void *const cube_vtbl[] =
        { TEXTURE_METHODS, cube_GetLevelDesc, cube_GetCubeMapSurface, cube_LockRect, cube_UnlockRect, cube_AddDirtyRect };
static const void *const volumetexture_vtbl[] =
        { TEXTURE_METHODS, voltex_GetLevelDesc, voltex_GetVolumeLevel, voltex_LockBox, voltex_UnlockBox, voltex_AddDirtyBox };
static const void *const vb_vtbl[] = { RESOURCE_METHODS, vb_Lock, vb_Unlock, vb_GetDesc };
static const void *const ib_vtbl[] = { RESOURCE_METHODS, ib_Lock, ib_Unlock, ib_GetDesc };

static UINT shader_length( const DWORD *code )
{
    UINT i = 1;

    while (code[i] != 0x0000ffff)
    {
        if ((code[i] & 0xffff) == D3DSIO_COMMENT) i += 1 + ((code[i] >> 16) & 0x7fff);
        else if (code[i] == D3DSIO_DEF) i += 6;
        else i++;
    }
    return i + 1;
}

static const struct { BYTE usage, index; } d8_registers[] =
{
    { D3DDECLUSAGE_POSITION, 0 }, { D3DDECLUSAGE_BLENDWEIGHT, 0 }, { D3DDECLUSAGE_BLENDINDICES, 0 },
    { D3DDECLUSAGE_NORMAL, 0 }, { D3DDECLUSAGE_PSIZE, 0 }, { D3DDECLUSAGE_COLOR, 0 }, { D3DDECLUSAGE_COLOR, 1 },
    { D3DDECLUSAGE_TEXCOORD, 0 }, { D3DDECLUSAGE_TEXCOORD, 1 }, { D3DDECLUSAGE_TEXCOORD, 2 }, { D3DDECLUSAGE_TEXCOORD, 3 },
    { D3DDECLUSAGE_TEXCOORD, 4 }, { D3DDECLUSAGE_TEXCOORD, 5 }, { D3DDECLUSAGE_TEXCOORD, 6 }, { D3DDECLUSAGE_TEXCOORD, 7 },
    { D3DDECLUSAGE_POSITION, 1 }, { D3DDECLUSAGE_NORMAL, 1 },
};

static HRESULT parse_declaration( const DWORD *tokens, D3DVERTEXELEMENT9 *elements, UINT *count, DWORD *registers,
                                  DWORD *constants, UINT *constant_size, UINT *token_size )
{
    static const UINT sizes[] = { 4, 8, 12, 16, 4, 4, 4, 8 };
    static const D3DVERTEXELEMENT9 end = D3DDECL_END();
    UINT i = 0, stream = 0, offset = 0, n = 0, c = 0;
    DWORD used = 0;

    while (tokens[i] != 0xffffffff)
    {
        DWORD token = tokens[i++];

        switch (token >> 29)
        {
            case 0: break;
            case 1:
                if (token & (1u << 28)) return D3DERR_INVALIDCALL;
                stream = token & 0xf;
                offset = 0;
                break;
            case 2:
                if (token & (1u << 28))
                {
                    offset += ((token >> 16) & 0xf) * sizeof(DWORD);
                    break;
                }
                else
                {
                    UINT reg = token & 0x1f, type = (token >> 16) & 0xf;

                    if (reg >= ARRAY_SIZE(d8_registers) || type > D3DDECLTYPE_SHORT4 || n >= D8_MAX_DECL - 1)
                        return D3DERR_INVALIDCALL;
                    elements[n].Stream = stream;
                    elements[n].Offset = offset;
                    elements[n].Type = type;
                    elements[n].Method = D3DDECLMETHOD_DEFAULT;
                    elements[n].Usage = d8_registers[reg].usage;
                    elements[n].UsageIndex = d8_registers[reg].index;
                    n++;
                    used |= 1u << reg;
                    offset += sizes[type];
                }
                break;
            case 4:
            {
                UINT values = ((token >> 25) & 0xf) * 4;

                if (constants)
                {
                    constants[c] = token & 0x7f;
                    constants[c + 1] = values / 4;
                    memcpy( constants + c + 2, tokens + i, values * sizeof(DWORD) );
                }
                c += 2 + values;
                i += values;
                break;
            }
            default:
                return D3DERR_INVALIDCALL;
        }
    }
    elements[n] = end;
    *count = n;
    *registers = used;
    *constant_size = c;
    *token_size = (i + 1) * sizeof(DWORD);
    return D3D_OK;
}

static DWORD *add_dcls( const DWORD *code, DWORD registers )
{
    UINT length = shader_length( code ), i, out = 1;
    DWORD *ret = malloc( (length + 3 * ARRAY_SIZE(d8_registers)) * sizeof(DWORD) );

    if (!ret) return NULL;
    ret[0] = code[0];
    for (i = 0; i < ARRAY_SIZE(d8_registers); i++)
    {
        if (!(registers & (1u << i))) continue;
        ret[out++] = D3DSIO_DCL;
        ret[out++] = 0x80000000 | d8_registers[i].usage | (d8_registers[i].index << 16);
        ret[out++] = 0x80000000 | (D3DSPR_INPUT << D3DSP_REGTYPE_SHIFT) | D3DSP_WRITEMASK_ALL | i;
    }
    memcpy( ret + out, code + 1, (length - 1) * sizeof(DWORD) );
    return ret;
}

static void vshader_clear( struct vshader *s )
{
    if (s->shader) IDirect3DVertexShader9_Release( s->shader );
    if (s->decl) IDirect3DVertexDeclaration9_Release( s->decl );
    free( s->tokens );
    free( s->code );
    free( s->constants );
    memset( s, 0, sizeof(*s) );
}

static HRESULT WINAPI device_QueryInterface( struct device *device, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_D8_Device )) return E_NOINTERFACE;
    device_AddRef( device );
    *out = device;
    return S_OK;
}

static ULONG WINAPI device_AddRef( struct device *device )
{
    return InterlockedIncrement( &device->ref );
}

static ULONG WINAPI d3d8_Release( struct d3d8 *d3d8 );

static ULONG WINAPI device_Release( struct device *device )
{
    ULONG ref = InterlockedDecrement( &device->ref );
    UINT i;

    if (!ref)
    {
        InterlockedIncrement( &device->ref );
        for (i = 0; i < device->vs_count; i++) vshader_clear( &device->vs[i] );
        for (i = 0; i < device->ps_count; i++) if (device->ps[i]) IDirect3DPixelShader9_Release( device->ps[i] );
        for (i = 0; i < device->block_count; i++)
            if (device->blocks[i].block) IDirect3DStateBlock9_Release( device->blocks[i].block );
        free( device->vs );
        free( device->ps );
        free( device->blocks );
        IDirect3DDevice9_Release( device->d9 );
        d3d8_Release( device->parent );
        free( device );
    }
    return ref;
}

#define D9 (device->d9)
#define FORWARD( name, params, args ) \
    static HRESULT WINAPI device_##name params { return IDirect3DDevice9_##name args; }

FORWARD( TestCooperativeLevel, (struct device *device), ( D9 ) )

static UINT WINAPI device_GetAvailableTextureMem( struct device *device )
{
    return IDirect3DDevice9_GetAvailableTextureMem( D9 );
}

static HRESULT WINAPI device_ResourceManagerDiscardBytes( struct device *device, DWORD bytes )
{
    return IDirect3DDevice9_EvictManagedResources( D9 );
}

static HRESULT WINAPI device_GetDirect3D( struct device *device, void **out )
{
    if (!out) return D3DERR_INVALIDCALL;
    InterlockedIncrement( &device->parent->ref );
    *out = device->parent;
    return D3D_OK;
}

static void caps_from_9( void *out, D3DCAPS9 *caps )
{
    caps->VertexShaderVersion = min( caps->VertexShaderVersion, D3DVS_VERSION(1, 1) );
    caps->PixelShaderVersion = min( caps->PixelShaderVersion, D3DPS_VERSION(1, 4) );
    caps->MaxVertexShaderConst = min( caps->MaxVertexShaderConst, 256 );
    caps->TextureFilterCaps &= ~(D3DPTFILTERCAPS_MINFPYRAMIDALQUAD | D3DPTFILTERCAPS_MINFGAUSSIANQUAD
            | D3DPTFILTERCAPS_MAGFPYRAMIDALQUAD | D3DPTFILTERCAPS_MAGFGAUSSIANQUAD);
    caps->StencilCaps &= ~D3DSTENCILCAPS_TWOSIDED;
    caps->RasterCaps |= 0x00004000;
    memcpy( out, caps, D8_CAPS_SIZE );
}

static HRESULT WINAPI device_GetDeviceCaps( struct device *device, void *out )
{
    D3DCAPS9 caps;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr = IDirect3DDevice9_GetDeviceCaps( D9, &caps ))) caps_from_9( out, &caps );
    return hr;
}

FORWARD( GetDisplayMode, (struct device *device, D3DDISPLAYMODE *mode), ( D9, 0, mode ) )
FORWARD( GetCreationParameters, (struct device *device, D3DDEVICE_CREATION_PARAMETERS *p), ( D9, p ) )

static HRESULT WINAPI device_SetCursorProperties( struct device *device, UINT x, UINT y, void *bitmap )
{
    if (!bitmap) return D3DERR_INVALIDCALL;
    return IDirect3DDevice9_SetCursorProperties( D9, x, y, unwrap( bitmap ) );
}

static void WINAPI device_SetCursorPosition( struct device *device, UINT x, UINT y, DWORD flags )
{
    IDirect3DDevice9_SetCursorPosition( D9, x, y, flags );
}

static BOOL WINAPI device_ShowCursor( struct device *device, BOOL show )
{
    return IDirect3DDevice9_ShowCursor( D9, show );
}

static void present_parameters_to_9( D3DPRESENT_PARAMETERS *out, const d8_present_parameters *in )
{
    memset( out, 0, sizeof(*out) );
    out->BackBufferWidth = in->BackBufferWidth;
    out->BackBufferHeight = in->BackBufferHeight;
    out->BackBufferFormat = in->BackBufferFormat;
    out->BackBufferCount = in->BackBufferCount;
    out->MultiSampleType = in->MultiSampleType;
    out->SwapEffect = (DWORD)in->SwapEffect == D8_SWAPEFFECT_COPY_VSYNC ? D3DSWAPEFFECT_COPY : in->SwapEffect;
    out->hDeviceWindow = in->hDeviceWindow;
    out->Windowed = in->Windowed;
    out->EnableAutoDepthStencil = in->EnableAutoDepthStencil;
    out->AutoDepthStencilFormat = in->AutoDepthStencilFormat;
    out->Flags = in->Flags;
    out->FullScreen_RefreshRateInHz = in->FullScreen_RefreshRateInHz;
    out->PresentationInterval = (DWORD)in->SwapEffect == D8_SWAPEFFECT_COPY_VSYNC ? D3DPRESENT_INTERVAL_ONE
            : in->FullScreen_PresentationInterval;
}

static void present_parameters_from_9( d8_present_parameters *out, const D3DPRESENT_PARAMETERS *in )
{
    out->BackBufferWidth = in->BackBufferWidth;
    out->BackBufferHeight = in->BackBufferHeight;
    out->BackBufferFormat = in->BackBufferFormat;
    out->BackBufferCount = in->BackBufferCount;
}

struct swapchain
{
    const void *const *vtbl;
    LONG ref;
    IDirect3DSwapChain9 *chain;
    struct device *device;
};

static HRESULT WINAPI swapchain_QueryInterface( struct swapchain *swapchain, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_D8_SwapChain )) return E_NOINTERFACE;
    InterlockedIncrement( &swapchain->ref );
    *out = swapchain;
    return S_OK;
}

static ULONG WINAPI swapchain_AddRef( struct swapchain *swapchain )
{
    return InterlockedIncrement( &swapchain->ref );
}

static ULONG WINAPI swapchain_Release( struct swapchain *swapchain )
{
    ULONG ref = InterlockedDecrement( &swapchain->ref );

    if (!ref)
    {
        struct device *device = swapchain->device;

        IDirect3DSwapChain9_Release( swapchain->chain );
        free( swapchain );
        device_Release( device );
    }
    return ref;
}

static HRESULT WINAPI swapchain_Present( struct swapchain *swapchain, const RECT *src, const RECT *dst, HWND window,
                                         const RGNDATA *dirty )
{
    return IDirect3DSwapChain9_Present( swapchain->chain, src, dst, window, dirty, 0 );
}

static HRESULT WINAPI swapchain_GetBackBuffer( struct swapchain *swapchain, UINT index, D3DBACKBUFFER_TYPE type, void **out )
{
    IDirect3DSurface9 *surface = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DSwapChain9_GetBackBuffer( swapchain->chain, index, type, &surface );
    return wrap_result( swapchain->device, hr, surface, KIND_SURFACE, out );
}

static const void *const swapchain_vtbl[] =
{
    swapchain_QueryInterface, swapchain_AddRef, swapchain_Release, swapchain_Present, swapchain_GetBackBuffer,
};

static HRESULT WINAPI device_CreateAdditionalSwapChain( struct device *device, d8_present_parameters *pp, void **out )
{
    D3DPRESENT_PARAMETERS pp9;
    struct swapchain *swapchain;
    HRESULT hr;

    if (!pp || !out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (!(swapchain = calloc( 1, sizeof(*swapchain) ))) return E_OUTOFMEMORY;
    present_parameters_to_9( &pp9, pp );
    if (FAILED(hr = IDirect3DDevice9_CreateAdditionalSwapChain( D9, &pp9, &swapchain->chain )))
    {
        free( swapchain );
        return hr;
    }
    present_parameters_from_9( pp, &pp9 );
    swapchain->vtbl = swapchain_vtbl;
    swapchain->ref = 1;
    swapchain->device = device;
    device_AddRef( device );
    *out = swapchain;
    return hr;
}

static void device_defaults( struct device *device )
{
    device->vs_handle = D3DFVF_XYZ;
    device->ps_handle = 0;
    device->base_vertex = 0;
    device->zbias = 0;
    device->recording = FALSE;
}

static HRESULT WINAPI device_Reset( struct device *device, d8_present_parameters *pp )
{
    D3DPRESENT_PARAMETERS pp9;
    HRESULT hr;

    if (!pp) return D3DERR_INVALIDCALL;
    present_parameters_to_9( &pp9, pp );
    hr = IDirect3DDevice9_Reset( D9, &pp9 );
    if (SUCCEEDED(hr))
    {
        present_parameters_from_9( pp, &pp9 );
        device_defaults( device );
    }
    return hr;
}

FORWARD( Present, (struct device *device, const RECT *src, const RECT *dst, HWND window, const RGNDATA *dirty),
         ( D9, src, dst, window, dirty ) )

static HRESULT WINAPI device_GetBackBuffer( struct device *device, UINT index, D3DBACKBUFFER_TYPE type, void **out )
{
    IDirect3DSurface9 *surface = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_GetBackBuffer( D9, 0, index, type, &surface );
    return wrap_result( device, hr, surface, KIND_SURFACE, out );
}

FORWARD( GetRasterStatus, (struct device *device, D3DRASTER_STATUS *status), ( D9, 0, status ) )

static void WINAPI device_SetGammaRamp( struct device *device, DWORD flags, const D3DGAMMARAMP *ramp )
{
    IDirect3DDevice9_SetGammaRamp( D9, 0, flags, ramp );
}

static void WINAPI device_GetGammaRamp( struct device *device, D3DGAMMARAMP *ramp )
{
    IDirect3DDevice9_GetGammaRamp( D9, 0, ramp );
}

static HRESULT WINAPI device_CreateTexture( struct device *device, UINT w, UINT h, UINT levels, DWORD usage,
                                            D3DFORMAT format, D3DPOOL pool, void **out )
{
    IDirect3DTexture9 *texture = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_CreateTexture( D9, w, h, levels, usage, format, pool, &texture, NULL );
    return wrap_result( device, hr, texture, KIND_TEXTURE, out );
}

static HRESULT WINAPI device_CreateVolumeTexture( struct device *device, UINT w, UINT h, UINT d, UINT levels, DWORD usage,
                                                  D3DFORMAT format, D3DPOOL pool, void **out )
{
    IDirect3DVolumeTexture9 *texture = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_CreateVolumeTexture( D9, w, h, d, levels, usage, format, pool, &texture, NULL );
    return wrap_result( device, hr, texture, KIND_VOLUMETEXTURE, out );
}

static HRESULT WINAPI device_CreateCubeTexture( struct device *device, UINT edge, UINT levels, DWORD usage,
                                                D3DFORMAT format, D3DPOOL pool, void **out )
{
    IDirect3DCubeTexture9 *texture = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_CreateCubeTexture( D9, edge, levels, usage, format, pool, &texture, NULL );
    return wrap_result( device, hr, texture, KIND_CUBE, out );
}

static HRESULT WINAPI device_CreateVertexBuffer( struct device *device, UINT size, DWORD usage, DWORD fvf, D3DPOOL pool,
                                                 void **out )
{
    IDirect3DVertexBuffer9 *buffer = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_CreateVertexBuffer( D9, size, usage, fvf, pool, &buffer, NULL );
    return wrap_result( device, hr, buffer, KIND_VB, out );
}

static HRESULT WINAPI device_CreateIndexBuffer( struct device *device, UINT size, DWORD usage, D3DFORMAT format,
                                                D3DPOOL pool, void **out )
{
    IDirect3DIndexBuffer9 *buffer = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_CreateIndexBuffer( D9, size, usage, format, pool, &buffer, NULL );
    return wrap_result( device, hr, buffer, KIND_IB, out );
}

static HRESULT WINAPI device_CreateRenderTarget( struct device *device, UINT w, UINT h, D3DFORMAT format,
                                                 D3DMULTISAMPLE_TYPE samples, BOOL lockable, void **out )
{
    IDirect3DSurface9 *surface = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_CreateRenderTarget( D9, w, h, format, samples, 0, lockable, &surface, NULL );
    return wrap_result( device, hr, surface, KIND_SURFACE, out );
}

static HRESULT WINAPI device_CreateDepthStencilSurface( struct device *device, UINT w, UINT h, D3DFORMAT format,
                                                        D3DMULTISAMPLE_TYPE samples, void **out )
{
    IDirect3DSurface9 *surface = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_CreateDepthStencilSurface( D9, w, h, format, samples, 0, FALSE, &surface, NULL );
    return wrap_result( device, hr, surface, KIND_SURFACE, out );
}

static HRESULT WINAPI device_CreateImageSurface( struct device *device, UINT w, UINT h, D3DFORMAT format, void **out )
{
    IDirect3DSurface9 *surface = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_CreateOffscreenPlainSurface( D9, w, h, format, D3DPOOL_SYSTEMMEM, &surface, NULL );
    return wrap_result( device, hr, surface, KIND_SURFACE, out );
}

static HRESULT copy_locked( IDirect3DSurface9 *src, const RECT *sr, IDirect3DSurface9 *dst, POINT point, D3DFORMAT format )
{
    UINT block, bytes = format_block( format, &block ), y, rows, size;
    RECT dr = { point.x, point.y, point.x + sr->right - sr->left, point.y + sr->bottom - sr->top };
    D3DLOCKED_RECT sl, dl;
    HRESULT hr;

    if (FAILED(hr = IDirect3DSurface9_LockRect( src, &sl, sr, D3DLOCK_READONLY ))) return hr;
    if (FAILED(hr = IDirect3DSurface9_LockRect( dst, &dl, &dr, 0 )))
    {
        IDirect3DSurface9_UnlockRect( src );
        return hr;
    }
    size = (sr->right - sr->left + block - 1) / block * bytes;
    rows = (sr->bottom - sr->top + block - 1) / block;
    for (y = 0; y < rows; y++)
        memcpy( (BYTE *)dl.pBits + y * dl.Pitch, (const BYTE *)sl.pBits + y * sl.Pitch, size );
    IDirect3DSurface9_UnlockRect( dst );
    IDirect3DSurface9_UnlockRect( src );
    return D3D_OK;
}

static HRESULT WINAPI device_CopyRects( struct device *device, void *source, const RECT *rects, UINT count,
                                        void *destination, const POINT *points )
{
    IDirect3DSurface9 *src = unwrap( source ), *dst = unwrap( destination ), *temp = NULL;
    D3DSURFACE_DESC sd, dd;
    RECT whole;
    HRESULT hr = D3D_OK;
    UINT i;

    if (!src || !dst) return D3DERR_INVALIDCALL;
    IDirect3DSurface9_GetDesc( src, &sd );
    IDirect3DSurface9_GetDesc( dst, &dd );
    if (sd.Format != dd.Format) return D3DERR_INVALIDCALL;
    SetRect( &whole, 0, 0, sd.Width, sd.Height );
    if (!rects || !count)
    {
        rects = &whole;
        points = NULL;
        count = 1;
    }

    if (sd.Pool == D3DPOOL_DEFAULT && dd.Pool != D3DPOOL_DEFAULT && (sd.Usage & D3DUSAGE_RENDERTARGET))
    {
        IDirect3DSurface9 *plain = src, *resolved = NULL;

        if (sd.MultiSampleType)
        {
            hr = IDirect3DDevice9_CreateRenderTarget( D9, sd.Width, sd.Height, sd.Format, D3DMULTISAMPLE_NONE, 0, FALSE,
                                                      &resolved, NULL );
            if (SUCCEEDED(hr))
                hr = IDirect3DDevice9_StretchRect( D9, src, NULL, resolved, NULL, D3DTEXF_NONE );
            plain = resolved;
        }
        if (SUCCEEDED(hr))
            hr = IDirect3DDevice9_CreateOffscreenPlainSurface( D9, sd.Width, sd.Height, sd.Format, D3DPOOL_SYSTEMMEM,
                                                               &temp, NULL );
        if (SUCCEEDED(hr)) hr = IDirect3DDevice9_GetRenderTargetData( D9, plain, temp );
        if (resolved) IDirect3DSurface9_Release( resolved );
        src = temp;
    }
    else if (dd.Pool == D3DPOOL_DEFAULT && (sd.Pool == D3DPOOL_MANAGED || sd.Pool == D3DPOOL_SCRATCH))
    {
        POINT origin = { 0, 0 };

        hr = IDirect3DDevice9_CreateOffscreenPlainSurface( D9, sd.Width, sd.Height, sd.Format, D3DPOOL_SYSTEMMEM,
                                                           &temp, NULL );
        if (SUCCEEDED(hr)) hr = copy_locked( src, &whole, temp, origin, sd.Format );
        src = temp;
        sd.Pool = D3DPOOL_SYSTEMMEM;
    }

    for (i = 0; SUCCEEDED(hr) && i < count; i++)
    {
        POINT point = { rects[i].left, rects[i].top };

        if (points) point = points[i];
        if (dd.Pool != D3DPOOL_DEFAULT) hr = copy_locked( src, &rects[i], dst, point, sd.Format );
        else if (sd.Pool == D3DPOOL_SYSTEMMEM) hr = IDirect3DDevice9_UpdateSurface( D9, src, &rects[i], dst, &point );
        else
        {
            RECT dr = { point.x, point.y, point.x + rects[i].right - rects[i].left,
                        point.y + rects[i].bottom - rects[i].top };
            hr = IDirect3DDevice9_StretchRect( D9, src, &rects[i], dst, &dr, D3DTEXF_NONE );
        }
    }
    if (temp) IDirect3DSurface9_Release( temp );
    if (FAILED(hr)) WARN( "copy failed, hr %#lx (pools %u -> %u).\n", hr, sd.Pool, dd.Pool );
    return hr;
}

static HRESULT WINAPI device_UpdateTexture( struct device *device, void *src, void *dst )
{
    return IDirect3DDevice9_UpdateTexture( D9, unwrap( src ), unwrap( dst ) );
}

static HRESULT WINAPI device_GetFrontBuffer( struct device *device, void *dst )
{
    return IDirect3DDevice9_GetFrontBufferData( D9, 0, unwrap( dst ) );
}

static HRESULT WINAPI device_SetRenderTarget( struct device *device, void *color, void *depth )
{
    HRESULT hr;

    if (color && FAILED(hr = IDirect3DDevice9_SetRenderTarget( D9, 0, unwrap( color ) ))) return hr;
    return IDirect3DDevice9_SetDepthStencilSurface( D9, unwrap( depth ) );
}

static HRESULT WINAPI device_GetRenderTarget( struct device *device, void **out )
{
    IDirect3DSurface9 *surface = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_GetRenderTarget( D9, 0, &surface );
    return wrap_result( device, hr, surface, KIND_SURFACE, out );
}

static HRESULT WINAPI device_GetDepthStencilSurface( struct device *device, void **out )
{
    IDirect3DSurface9 *surface = NULL;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_GetDepthStencilSurface( D9, &surface );
    return wrap_result( device, hr, surface, KIND_SURFACE, out );
}

FORWARD( BeginScene, (struct device *device), ( D9 ) )
FORWARD( EndScene, (struct device *device), ( D9 ) )
FORWARD( Clear, (struct device *device, DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z,
         DWORD stencil), ( D9, count, rects, flags, color, z, stencil ) )
FORWARD( SetTransform, (struct device *device, D3DTRANSFORMSTATETYPE state, const D3DMATRIX *m), ( D9, state, m ) )
FORWARD( GetTransform, (struct device *device, D3DTRANSFORMSTATETYPE state, D3DMATRIX *m), ( D9, state, m ) )
FORWARD( MultiplyTransform, (struct device *device, D3DTRANSFORMSTATETYPE state, const D3DMATRIX *m), ( D9, state, m ) )

static HRESULT WINAPI device_SetViewport( struct device *device, const D3DVIEWPORT9 *vp )
{
    IDirect3DSurface9 *target = NULL;
    D3DSURFACE_DESC desc;

    if (vp && SUCCEEDED(IDirect3DDevice9_GetRenderTarget( D9, 0, &target )))
    {
        HRESULT hr = IDirect3DSurface9_GetDesc( target, &desc );
        IDirect3DSurface9_Release( target );
        if (SUCCEEDED(hr) && ((ULONGLONG)vp->X + vp->Width > desc.Width || (ULONGLONG)vp->Y + vp->Height > desc.Height))
            return D3DERR_INVALIDCALL;
    }
    return IDirect3DDevice9_SetViewport( D9, vp );
}
FORWARD( GetViewport, (struct device *device, D3DVIEWPORT9 *vp), ( D9, vp ) )
FORWARD( SetMaterial, (struct device *device, const D3DMATERIAL9 *m), ( D9, m ) )
FORWARD( GetMaterial, (struct device *device, D3DMATERIAL9 *m), ( D9, m ) )
FORWARD( SetLight, (struct device *device, DWORD i, const D3DLIGHT9 *l), ( D9, i, l ) )
FORWARD( GetLight, (struct device *device, DWORD i, D3DLIGHT9 *l), ( D9, i, l ) )
FORWARD( LightEnable, (struct device *device, DWORD i, BOOL enable), ( D9, i, enable ) )
FORWARD( GetLightEnable, (struct device *device, DWORD i, BOOL *enable), ( D9, i, enable ) )
FORWARD( SetClipPlane, (struct device *device, DWORD i, const float *plane), ( D9, i, plane ) )
FORWARD( GetClipPlane, (struct device *device, DWORD i, float *plane), ( D9, i, plane ) )

static HRESULT WINAPI device_SetRenderState( struct device *device, D3DRENDERSTATETYPE state, DWORD value )
{
    switch ((DWORD)state)
    {
        case D8_RS_ZBIAS:
        {
            float bias = value * -0.000005f;

            device->zbias = value;
            if (device->recording) device->recorded_zbias = TRUE;
            return IDirect3DDevice9_SetRenderState( D9, D3DRS_DEPTHBIAS, *(DWORD *)&bias );
        }
        case D8_RS_LINEPATTERN:
        case D8_RS_ZVISIBLE:
        case D8_RS_EDGEANTIALIAS:
        case D8_RS_PATCHSEGMENTS:
        case D8_RS_SOFTWAREVERTEXPROCESSING:
            return D3D_OK;
        default:
            return IDirect3DDevice9_SetRenderState( D9, state, value );
    }
}

static HRESULT WINAPI device_GetRenderState( struct device *device, D3DRENDERSTATETYPE state, DWORD *value )
{
    if (!value) return D3DERR_INVALIDCALL;
    switch ((DWORD)state)
    {
        case D8_RS_ZBIAS: *value = device->zbias; return D3D_OK;
        case D8_RS_LINEPATTERN:
        case D8_RS_ZVISIBLE:
        case D8_RS_EDGEANTIALIAS:
        case D8_RS_PATCHSEGMENTS:
        case D8_RS_SOFTWAREVERTEXPROCESSING:
            *value = 0;
            return D3D_OK;
        default:
            return IDirect3DDevice9_GetRenderState( D9, state, value );
    }
}

static DWORD add_block( struct device *device, IDirect3DStateBlock9 *block )
{
    struct stateblock *blocks;
    UINT i;

    for (i = 0; i < device->block_count; i++) if (!device->blocks[i].block) break;
    if (i == device->block_count)
    {
        if (!(blocks = realloc( device->blocks, (i + 1) * sizeof(*blocks) ))) return 0;
        device->blocks = blocks;
        device->block_count++;
    }
    memset( &device->blocks[i], 0, sizeof(device->blocks[i]) );
    device->blocks[i].block = block;
    return i + 1;
}

static struct stateblock *get_block( struct device *device, DWORD token )
{
    if (!token || token > device->block_count || !device->blocks[token - 1].block) return NULL;
    return &device->blocks[token - 1];
}

static HRESULT WINAPI device_BeginStateBlock( struct device *device )
{
    HRESULT hr = IDirect3DDevice9_BeginStateBlock( D9 );

    if (SUCCEEDED(hr))
    {
        device->recording = TRUE;
        device->recorded_base_vertex = device->recorded_zbias = FALSE;
    }
    return hr;
}

static HRESULT WINAPI device_EndStateBlock( struct device *device, DWORD *token )
{
    IDirect3DStateBlock9 *block = NULL;
    struct stateblock *b;
    HRESULT hr;

    if (!token) return D3DERR_INVALIDCALL;
    if (FAILED(hr = IDirect3DDevice9_EndStateBlock( D9, &block ))) return hr;
    device->recording = FALSE;
    if (!(*token = add_block( device, block )))
    {
        IDirect3DStateBlock9_Release( block );
        return E_OUTOFMEMORY;
    }
    b = get_block( device, *token );
    b->base_vertex = device->base_vertex;
    b->has_base_vertex = device->recorded_base_vertex;
    b->zbias = device->zbias;
    b->has_zbias = device->recorded_zbias;
    return hr;
}

static void sync_shaders( struct device *device )
{
    IDirect3DVertexShader9 *vs = NULL;
    IDirect3DPixelShader9 *ps = NULL;
    DWORD fvf = 0;
    UINT i;

    IDirect3DDevice9_GetVertexShader( D9, &vs );
    if (vs)
    {
        for (i = 0; i < device->vs_count; i++)
            if (device->vs[i].used && device->vs[i].shader == vs) device->vs_handle = D8_VS_HANDLE_BASE + 1 + i;
        IDirect3DVertexShader9_Release( vs );
    }
    else if (SUCCEEDED(IDirect3DDevice9_GetFVF( D9, &fvf )) && fvf) device->vs_handle = fvf;
    IDirect3DDevice9_GetPixelShader( D9, &ps );
    device->ps_handle = 0;
    if (ps)
    {
        for (i = 0; i < device->ps_count; i++) if (device->ps[i] == ps) device->ps_handle = i + 1;
        IDirect3DPixelShader9_Release( ps );
    }
}

static HRESULT WINAPI device_ApplyStateBlock( struct device *device, DWORD token )
{
    struct stateblock *b = get_block( device, token );
    HRESULT hr;

    if (!b) return D3DERR_INVALIDCALL;
    if (FAILED(hr = IDirect3DStateBlock9_Apply( b->block ))) return hr;
    if (b->has_base_vertex) device->base_vertex = b->base_vertex;
    if (b->has_zbias) device->zbias = b->zbias;
    sync_shaders( device );
    return hr;
}

static HRESULT WINAPI device_CaptureStateBlock( struct device *device, DWORD token )
{
    struct stateblock *b = get_block( device, token );

    if (!b) return D3DERR_INVALIDCALL;
    b->base_vertex = device->base_vertex;
    b->zbias = device->zbias;
    return IDirect3DStateBlock9_Capture( b->block );
}

static HRESULT WINAPI device_DeleteStateBlock( struct device *device, DWORD token )
{
    struct stateblock *b = get_block( device, token );

    if (!b) return D3DERR_INVALIDCALL;
    IDirect3DStateBlock9_Release( b->block );
    b->block = NULL;
    return D3D_OK;
}

static HRESULT WINAPI device_CreateStateBlock( struct device *device, D3DSTATEBLOCKTYPE type, DWORD *token )
{
    IDirect3DStateBlock9 *block = NULL;
    struct stateblock *b;
    HRESULT hr;

    if (!token) return D3DERR_INVALIDCALL;
    if (FAILED(hr = IDirect3DDevice9_CreateStateBlock( D9, type, &block ))) return hr;
    if (!(*token = add_block( device, block )))
    {
        IDirect3DStateBlock9_Release( block );
        return E_OUTOFMEMORY;
    }
    b = get_block( device, *token );
    b->base_vertex = device->base_vertex;
    b->zbias = device->zbias;
    b->has_base_vertex = b->has_zbias = type == D3DSBT_ALL;
    return hr;
}

FORWARD( SetClipStatus, (struct device *device, const D3DCLIPSTATUS9 *s), ( D9, s ) )
FORWARD( GetClipStatus, (struct device *device, D3DCLIPSTATUS9 *s), ( D9, s ) )

static HRESULT WINAPI device_GetTexture( struct device *device, DWORD stage, void **out )
{
    IDirect3DBaseTexture9 *texture = NULL;
    D3DRESOURCETYPE type;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (FAILED(hr = IDirect3DDevice9_GetTexture( D9, stage, &texture )) || !texture) return hr;
    type = IDirect3DBaseTexture9_GetType( texture );
    return wrap_result( device, hr, texture, type == D3DRTYPE_CUBETEXTURE ? KIND_CUBE :
                        type == D3DRTYPE_VOLUMETEXTURE ? KIND_VOLUMETEXTURE : KIND_TEXTURE, out );
}

static HRESULT WINAPI device_SetTexture( struct device *device, DWORD stage, void *texture )
{
    return IDirect3DDevice9_SetTexture( D9, stage, unwrap( texture ) );
}

static D3DSAMPLERSTATETYPE sampler_state( DWORD type )
{
    switch (type)
    {
        case 13: return D3DSAMP_ADDRESSU;
        case 14: return D3DSAMP_ADDRESSV;
        case 15: return D3DSAMP_BORDERCOLOR;
        case 16: return D3DSAMP_MAGFILTER;
        case 17: return D3DSAMP_MINFILTER;
        case 18: return D3DSAMP_MIPFILTER;
        case 19: return D3DSAMP_MIPMAPLODBIAS;
        case 20: return D3DSAMP_MAXMIPLEVEL;
        case 21: return D3DSAMP_MAXANISOTROPY;
        case 25: return D3DSAMP_ADDRESSW;
        default: return 0;
    }
}

static HRESULT WINAPI device_GetTextureStageState( struct device *device, DWORD stage, DWORD type, DWORD *value )
{
    D3DSAMPLERSTATETYPE s = sampler_state( type );

    if (s) return IDirect3DDevice9_GetSamplerState( D9, stage, s, value );
    return IDirect3DDevice9_GetTextureStageState( D9, stage, type, value );
}

static HRESULT WINAPI device_SetTextureStageState( struct device *device, DWORD stage, DWORD type, DWORD value )
{
    D3DSAMPLERSTATETYPE s = sampler_state( type );

    if (s) return IDirect3DDevice9_SetSamplerState( D9, stage, s, value );
    return IDirect3DDevice9_SetTextureStageState( D9, stage, type, value );
}

FORWARD( ValidateDevice, (struct device *device, DWORD *passes), ( D9, passes ) )

static HRESULT WINAPI device_GetInfo( struct device *device, DWORD id, void *info, DWORD size )
{
    return S_FALSE;
}

FORWARD( SetPaletteEntries, (struct device *device, UINT n, const PALETTEENTRY *e), ( D9, n, e ) )
FORWARD( GetPaletteEntries, (struct device *device, UINT n, PALETTEENTRY *e), ( D9, n, e ) )
FORWARD( SetCurrentTexturePalette, (struct device *device, UINT n), ( D9, n ) )
FORWARD( GetCurrentTexturePalette, (struct device *device, UINT *n), ( D9, n ) )
FORWARD( DrawPrimitive, (struct device *device, D3DPRIMITIVETYPE type, UINT start, UINT count),
         ( D9, type, start, count ) )

static HRESULT WINAPI device_DrawIndexedPrimitive( struct device *device, D3DPRIMITIVETYPE type, UINT min_index,
                                                   UINT vertex_count, UINT start_index, UINT count )
{
    return IDirect3DDevice9_DrawIndexedPrimitive( D9, type, device->base_vertex, min_index, vertex_count,
                                                  start_index, count );
}

FORWARD( DrawPrimitiveUP, (struct device *device, D3DPRIMITIVETYPE type, UINT count, const void *data, UINT stride),
         ( D9, type, count, data, stride ) )

static HRESULT WINAPI device_DrawIndexedPrimitiveUP( struct device *device, D3DPRIMITIVETYPE type, UINT min_index,
        UINT vertex_count, UINT count, const void *index_data, D3DFORMAT format, const void *data, UINT stride )
{
    HRESULT hr = IDirect3DDevice9_DrawIndexedPrimitiveUP( D9, type, min_index, vertex_count, count, index_data, format,
                                                          data, stride );
    if (SUCCEEDED(hr)) device->base_vertex = 0;
    return hr;
}

static HRESULT WINAPI device_ProcessVertices( struct device *device, UINT src, UINT dst, UINT count, void *buffer,
                                              DWORD flags )
{
    return IDirect3DDevice9_ProcessVertices( D9, src, dst, count, unwrap( buffer ), NULL, flags );
}

static struct vshader *get_vshader( struct device *device, DWORD handle )
{
    DWORD i = handle - D8_VS_HANDLE_BASE - 1;

    if (handle <= D8_VS_HANDLE_BASE || i >= device->vs_count || !device->vs[i].used) return NULL;
    return &device->vs[i];
}

static HRESULT WINAPI device_CreateVertexShader( struct device *device, const DWORD *tokens, const DWORD *code,
                                                 DWORD *handle, DWORD usage )
{
    D3DVERTEXELEMENT9 elements[D8_MAX_DECL];
    UINT count, constant_size, token_size, i;
    struct vshader s = { 0 }, *list;
    DWORD registers;
    HRESULT hr;

    if (!tokens || !handle) return D3DERR_INVALIDCALL;
    if (FAILED(hr = parse_declaration( tokens, elements, &count, &registers, NULL, &constant_size, &token_size )))
        return hr;
    s.used = TRUE;
    if (!(s.tokens = malloc( token_size ))) return E_OUTOFMEMORY;
    memcpy( s.tokens, tokens, token_size );
    s.token_size = token_size;
    if (constant_size)
    {
        if (!(s.constants = malloc( constant_size * sizeof(DWORD) ))) goto oom;
        parse_declaration( tokens, elements, &count, &registers, s.constants, &s.constant_size, &token_size );
    }
    if (FAILED(hr = IDirect3DDevice9_CreateVertexDeclaration( D9, elements, &s.decl ))) goto fail;
    if (code)
    {
        DWORD *translated;

        s.code_size = shader_length( code ) * sizeof(DWORD);
        if (!(s.code = malloc( s.code_size )) || !(translated = add_dcls( code, registers ))) goto oom;
        memcpy( s.code, code, s.code_size );
        hr = IDirect3DDevice9_CreateVertexShader( D9, translated, &s.shader );
        free( translated );
        if (FAILED(hr)) goto fail;
    }

    for (i = 0; i < device->vs_count; i++) if (!device->vs[i].used) break;
    if (i == device->vs_count)
    {
        if (!(list = realloc( device->vs, (i + 1) * sizeof(*list) ))) goto oom;
        device->vs = list;
        device->vs_count++;
    }
    device->vs[i] = s;
    *handle = D8_VS_HANDLE_BASE + 1 + i;
    return D3D_OK;

oom:
    hr = E_OUTOFMEMORY;
fail:
    vshader_clear( &s );
    return hr;
}

static HRESULT WINAPI device_SetVertexShader( struct device *device, DWORD handle )
{
    struct vshader *s;
    HRESULT hr;
    UINT i;

    if (handle <= D8_VS_HANDLE_BASE)
    {
        IDirect3DDevice9_SetVertexShader( D9, NULL );
        if (!handle) return D3D_OK;
        if (FAILED(hr = IDirect3DDevice9_SetFVF( D9, handle ))) return hr;
        device->vs_handle = handle;
        return hr;
    }
    if (!(s = get_vshader( device, handle ))) return D3DERR_INVALIDCALL;
    if (FAILED(hr = IDirect3DDevice9_SetVertexDeclaration( D9, s->decl ))) return hr;
    if (FAILED(hr = IDirect3DDevice9_SetVertexShader( D9, s->shader ))) return hr;
    for (i = 0; i + 2 <= s->constant_size; i += 2 + 4 * s->constants[i + 1])
        IDirect3DDevice9_SetVertexShaderConstantF( D9, s->constants[i], (const float *)s->constants + i + 2,
                                                   s->constants[i + 1] );
    device->vs_handle = handle;
    return hr;
}

static HRESULT WINAPI device_GetVertexShader( struct device *device, DWORD *handle )
{
    if (!handle) return D3DERR_INVALIDCALL;
    *handle = device->vs_handle;
    return D3D_OK;
}

static HRESULT WINAPI device_DeleteVertexShader( struct device *device, DWORD handle )
{
    struct vshader *s = get_vshader( device, handle );

    if (!s) return D3DERR_INVALIDCALL;
    if (device->vs_handle == handle)
    {
        IDirect3DDevice9_SetVertexShader( D9, NULL );
        device->vs_handle = 0;
    }
    vshader_clear( s );
    return D3D_OK;
}

static HRESULT WINAPI device_SetVertexShaderConstant( struct device *device, DWORD reg, const float *data, DWORD count )
{
    return IDirect3DDevice9_SetVertexShaderConstantF( D9, reg, data, count );
}

static HRESULT WINAPI device_GetVertexShaderConstant( struct device *device, DWORD reg, float *data, DWORD count )
{
    return IDirect3DDevice9_GetVertexShaderConstantF( D9, reg, data, count );
}

static HRESULT copy_out( const void *src, UINT size, void *data, DWORD *data_size )
{
    if (!data_size) return D3DERR_INVALIDCALL;
    if (data)
    {
        if (*data_size < size) return D3DERR_MOREDATA;
        memcpy( data, src, size );
    }
    *data_size = size;
    return D3D_OK;
}

static HRESULT WINAPI device_GetVertexShaderDeclaration( struct device *device, DWORD handle, void *data, DWORD *size )
{
    struct vshader *s = get_vshader( device, handle );

    if (!s) return D3DERR_INVALIDCALL;
    return copy_out( s->tokens, s->token_size, data, size );
}

static HRESULT WINAPI device_GetVertexShaderFunction( struct device *device, DWORD handle, void *data, DWORD *size )
{
    struct vshader *s = get_vshader( device, handle );

    if (!s || !s->code) return D3DERR_INVALIDCALL;
    return copy_out( s->code, s->code_size, data, size );
}

static HRESULT WINAPI device_SetStreamSource( struct device *device, UINT stream, void *buffer, UINT stride )
{
    return IDirect3DDevice9_SetStreamSource( D9, stream, unwrap( buffer ), 0, stride );
}

static HRESULT WINAPI device_GetStreamSource( struct device *device, UINT stream, void **out, UINT *stride )
{
    IDirect3DVertexBuffer9 *buffer = NULL;
    UINT offset;
    HRESULT hr;

    if (!out || !stride) return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_GetStreamSource( D9, stream, &buffer, &offset, stride );
    return wrap_result( device, hr, buffer, KIND_VB, out );
}

static HRESULT WINAPI device_SetIndices( struct device *device, void *buffer, UINT base_vertex )
{
    HRESULT hr = IDirect3DDevice9_SetIndices( D9, unwrap( buffer ) );

    if (SUCCEEDED(hr))
    {
        device->base_vertex = base_vertex;
        if (device->recording) device->recorded_base_vertex = TRUE;
    }
    return hr;
}

static HRESULT WINAPI device_GetIndices( struct device *device, void **out, UINT *base_vertex )
{
    IDirect3DIndexBuffer9 *buffer = NULL;
    HRESULT hr;

    if (!out || !base_vertex) return D3DERR_INVALIDCALL;
    *base_vertex = device->base_vertex;
    hr = IDirect3DDevice9_GetIndices( D9, &buffer );
    return wrap_result( device, hr, buffer, KIND_IB, out );
}

static HRESULT WINAPI device_CreatePixelShader( struct device *device, const DWORD *code, DWORD *handle )
{
    IDirect3DPixelShader9 *shader = NULL, **list;
    HRESULT hr;
    UINT i;

    if (!code || !handle) return D3DERR_INVALIDCALL;
    if (FAILED(hr = IDirect3DDevice9_CreatePixelShader( D9, code, &shader ))) return hr;
    for (i = 0; i < device->ps_count; i++) if (!device->ps[i]) break;
    if (i == device->ps_count)
    {
        if (!(list = realloc( device->ps, (i + 1) * sizeof(*list) )))
        {
            IDirect3DPixelShader9_Release( shader );
            return E_OUTOFMEMORY;
        }
        device->ps = list;
        device->ps_count++;
    }
    device->ps[i] = shader;
    *handle = i + 1;
    return D3D_OK;
}

static IDirect3DPixelShader9 *get_pshader( struct device *device, DWORD handle )
{
    return handle && handle <= device->ps_count ? device->ps[handle - 1] : NULL;
}

static HRESULT WINAPI device_SetPixelShader( struct device *device, DWORD handle )
{
    IDirect3DPixelShader9 *shader = get_pshader( device, handle );
    HRESULT hr;

    if (handle && !shader) return D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr = IDirect3DDevice9_SetPixelShader( D9, shader ))) device->ps_handle = handle;
    return hr;
}

static HRESULT WINAPI device_GetPixelShader( struct device *device, DWORD *handle )
{
    if (!handle) return D3DERR_INVALIDCALL;
    *handle = device->ps_handle;
    return D3D_OK;
}

static HRESULT WINAPI device_DeletePixelShader( struct device *device, DWORD handle )
{
    IDirect3DPixelShader9 *shader = get_pshader( device, handle );

    if (!shader) return D3DERR_INVALIDCALL;
    if (device->ps_handle == handle)
    {
        IDirect3DDevice9_SetPixelShader( D9, NULL );
        device->ps_handle = 0;
    }
    IDirect3DPixelShader9_Release( shader );
    device->ps[handle - 1] = NULL;
    return D3D_OK;
}

FORWARD( SetPixelShaderConstantF, (struct device *device, DWORD reg, const float *data, DWORD count),
         ( D9, reg, data, count ) )
FORWARD( GetPixelShaderConstantF, (struct device *device, DWORD reg, float *data, DWORD count), ( D9, reg, data, count ) )

static HRESULT WINAPI device_GetPixelShaderFunction( struct device *device, DWORD handle, void *data, DWORD *size )
{
    IDirect3DPixelShader9 *shader = get_pshader( device, handle );
    UINT needed = 0;
    HRESULT hr;

    if (!shader || !size) return D3DERR_INVALIDCALL;
    if (FAILED(hr = IDirect3DPixelShader9_GetFunction( shader, NULL, &needed ))) return hr;
    if (data)
    {
        if (*size < needed) return D3DERR_MOREDATA;
        hr = IDirect3DPixelShader9_GetFunction( shader, data, &needed );
    }
    *size = needed;
    return hr;
}

FORWARD( DrawRectPatch, (struct device *device, UINT handle, const float *segments, const D3DRECTPATCH_INFO *info),
         ( D9, handle, segments, info ) )
FORWARD( DrawTriPatch, (struct device *device, UINT handle, const float *segments, const D3DTRIPATCH_INFO *info),
         ( D9, handle, segments, info ) )
FORWARD( DeletePatch, (struct device *device, UINT handle), ( D9, handle ) )

static const void *const device_vtbl[] =
{
    device_QueryInterface, device_AddRef, device_Release, device_TestCooperativeLevel, device_GetAvailableTextureMem,
    device_ResourceManagerDiscardBytes, device_GetDirect3D, device_GetDeviceCaps, device_GetDisplayMode,
    device_GetCreationParameters, device_SetCursorProperties, device_SetCursorPosition, device_ShowCursor,
    device_CreateAdditionalSwapChain, device_Reset, device_Present, device_GetBackBuffer, device_GetRasterStatus,
    device_SetGammaRamp, device_GetGammaRamp, device_CreateTexture, device_CreateVolumeTexture, device_CreateCubeTexture,
    device_CreateVertexBuffer, device_CreateIndexBuffer, device_CreateRenderTarget, device_CreateDepthStencilSurface,
    device_CreateImageSurface, device_CopyRects, device_UpdateTexture, device_GetFrontBuffer, device_SetRenderTarget,
    device_GetRenderTarget, device_GetDepthStencilSurface, device_BeginScene, device_EndScene, device_Clear,
    device_SetTransform, device_GetTransform, device_MultiplyTransform, device_SetViewport, device_GetViewport,
    device_SetMaterial, device_GetMaterial, device_SetLight, device_GetLight, device_LightEnable, device_GetLightEnable,
    device_SetClipPlane, device_GetClipPlane, device_SetRenderState, device_GetRenderState, device_BeginStateBlock,
    device_EndStateBlock, device_ApplyStateBlock, device_CaptureStateBlock, device_DeleteStateBlock,
    device_CreateStateBlock, device_SetClipStatus, device_GetClipStatus, device_GetTexture, device_SetTexture,
    device_GetTextureStageState, device_SetTextureStageState, device_ValidateDevice, device_GetInfo,
    device_SetPaletteEntries, device_GetPaletteEntries, device_SetCurrentTexturePalette, device_GetCurrentTexturePalette,
    device_DrawPrimitive, device_DrawIndexedPrimitive, device_DrawPrimitiveUP, device_DrawIndexedPrimitiveUP,
    device_ProcessVertices, device_CreateVertexShader, device_SetVertexShader, device_GetVertexShader,
    device_DeleteVertexShader, device_SetVertexShaderConstant, device_GetVertexShaderConstant,
    device_GetVertexShaderDeclaration, device_GetVertexShaderFunction, device_SetStreamSource, device_GetStreamSource,
    device_SetIndices, device_GetIndices, device_CreatePixelShader, device_SetPixelShader, device_GetPixelShader,
    device_DeletePixelShader, device_SetPixelShaderConstantF, device_GetPixelShaderConstantF,
    device_GetPixelShaderFunction, device_DrawRectPatch, device_DrawTriPatch, device_DeletePatch,
};

C_ASSERT( ARRAY_SIZE(device_vtbl) == 97 );

static HRESULT WINAPI d3d8_QueryInterface( struct d3d8 *d3d8, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_D8_IDirect3D8 )) return E_NOINTERFACE;
    InterlockedIncrement( &d3d8->ref );
    *out = d3d8;
    return S_OK;
}

static ULONG WINAPI d3d8_AddRef( struct d3d8 *d3d8 )
{
    return InterlockedIncrement( &d3d8->ref );
}

static ULONG WINAPI d3d8_Release( struct d3d8 *d3d8 )
{
    ULONG ref = InterlockedDecrement( &d3d8->ref );

    if (!ref)
    {
        IDirect3D9_Release( d3d8->d3d9 );
        free( d3d8 );
    }
    return ref;
}

static HRESULT WINAPI d3d8_RegisterSoftwareDevice( struct d3d8 *d3d8, void *init )
{
    return IDirect3D9_RegisterSoftwareDevice( d3d8->d3d9, init );
}

static UINT WINAPI d3d8_GetAdapterCount( struct d3d8 *d3d8 )
{
    return IDirect3D9_GetAdapterCount( d3d8->d3d9 );
}

static HRESULT WINAPI d3d8_GetAdapterIdentifier( struct d3d8 *d3d8, UINT adapter, DWORD flags, d8_adapter_identifier *out )
{
    D3DADAPTER_IDENTIFIER9 id;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    if (FAILED(hr = IDirect3D9_GetAdapterIdentifier( d3d8->d3d9, adapter, flags & 2 ? 0 : D3DENUM_WHQL_LEVEL, &id )))
        return hr;
    memcpy( out->Driver, id.Driver, sizeof(out->Driver) );
    memcpy( out->Description, id.Description, sizeof(out->Description) );
    out->DriverVersion = id.DriverVersion;
    out->VendorId = id.VendorId;
    out->DeviceId = id.DeviceId;
    out->SubSysId = id.SubSysId;
    out->Revision = id.Revision;
    out->DeviceIdentifier = id.DeviceIdentifier;
    out->WHQLLevel = id.WHQLLevel;
    return hr;
}

static const D3DFORMAT mode_formats[] = { D3DFMT_X8R8G8B8, D3DFMT_R5G6B5 };

static UINT WINAPI d3d8_GetAdapterModeCount( struct d3d8 *d3d8, UINT adapter )
{
    UINT i, count = 0;

    for (i = 0; i < ARRAY_SIZE(mode_formats); i++)
        count += IDirect3D9_GetAdapterModeCount( d3d8->d3d9, adapter, mode_formats[i] );
    return count;
}

static HRESULT WINAPI d3d8_EnumAdapterModes( struct d3d8 *d3d8, UINT adapter, UINT mode, D3DDISPLAYMODE *out )
{
    UINT i, count;

    for (i = 0; i < ARRAY_SIZE(mode_formats); i++)
    {
        count = IDirect3D9_GetAdapterModeCount( d3d8->d3d9, adapter, mode_formats[i] );
        if (mode < count) return IDirect3D9_EnumAdapterModes( d3d8->d3d9, adapter, mode_formats[i], mode, out );
        mode -= count;
    }
    return D3DERR_INVALIDCALL;
}

static HRESULT WINAPI d3d8_GetAdapterDisplayMode( struct d3d8 *d3d8, UINT adapter, D3DDISPLAYMODE *mode )
{
    return IDirect3D9_GetAdapterDisplayMode( d3d8->d3d9, adapter, mode );
}

static HRESULT WINAPI d3d8_CheckDeviceType( struct d3d8 *d3d8, UINT adapter, D3DDEVTYPE type, D3DFORMAT display,
                                            D3DFORMAT back, BOOL windowed )
{
    return IDirect3D9_CheckDeviceType( d3d8->d3d9, adapter, type, display, back, windowed );
}

static HRESULT WINAPI d3d8_CheckDeviceFormat( struct d3d8 *d3d8, UINT adapter, D3DDEVTYPE type, D3DFORMAT adapter_format,
                                              DWORD usage, D3DRESOURCETYPE rtype, D3DFORMAT format )
{
    return IDirect3D9_CheckDeviceFormat( d3d8->d3d9, adapter, type, adapter_format, usage, rtype, format );
}

static HRESULT WINAPI d3d8_CheckDeviceMultiSampleType( struct d3d8 *d3d8, UINT adapter, D3DDEVTYPE type, D3DFORMAT format,
                                                       BOOL windowed, D3DMULTISAMPLE_TYPE samples )
{
    return IDirect3D9_CheckDeviceMultiSampleType( d3d8->d3d9, adapter, type, format, windowed, samples, NULL );
}

static HRESULT WINAPI d3d8_CheckDepthStencilMatch( struct d3d8 *d3d8, UINT adapter, D3DDEVTYPE type,
        D3DFORMAT adapter_format, D3DFORMAT target, D3DFORMAT depth )
{
    return IDirect3D9_CheckDepthStencilMatch( d3d8->d3d9, adapter, type, adapter_format, target, depth );
}

static HRESULT WINAPI d3d8_GetDeviceCaps( struct d3d8 *d3d8, UINT adapter, D3DDEVTYPE type, void *out )
{
    D3DCAPS9 caps;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr = IDirect3D9_GetDeviceCaps( d3d8->d3d9, adapter, type, &caps ))) caps_from_9( out, &caps );
    return hr;
}

static HMONITOR WINAPI d3d8_GetAdapterMonitor( struct d3d8 *d3d8, UINT adapter )
{
    return IDirect3D9_GetAdapterMonitor( d3d8->d3d9, adapter );
}

static HRESULT WINAPI d3d8_CreateDevice( struct d3d8 *d3d8, UINT adapter, D3DDEVTYPE type, HWND window, DWORD behavior,
                                         d8_present_parameters *pp, void **out )
{
    D3DPRESENT_PARAMETERS pp9;
    struct device *device;
    HRESULT hr;

    if (!pp || !out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (!(device = calloc( 1, sizeof(*device) ))) return E_OUTOFMEMORY;
    present_parameters_to_9( &pp9, pp );
    if (FAILED(hr = IDirect3D9_CreateDevice( d3d8->d3d9, adapter, type, window, behavior, &pp9, &device->d9 )))
    {
        free( device );
        return hr;
    }
    present_parameters_from_9( pp, &pp9 );
    device->vtbl = device_vtbl;
    device->ref = 1;
    device->parent = d3d8;
    InterlockedIncrement( &d3d8->ref );
    device_defaults( device );
    *out = device;
    return hr;
}

static const void *const d3d8_vtbl[] =
{
    d3d8_QueryInterface, d3d8_AddRef, d3d8_Release, d3d8_RegisterSoftwareDevice, d3d8_GetAdapterCount,
    d3d8_GetAdapterIdentifier, d3d8_GetAdapterModeCount, d3d8_EnumAdapterModes, d3d8_GetAdapterDisplayMode,
    d3d8_CheckDeviceType, d3d8_CheckDeviceFormat, d3d8_CheckDeviceMultiSampleType, d3d8_CheckDepthStencilMatch,
    d3d8_GetDeviceCaps, d3d8_GetAdapterMonitor, d3d8_CreateDevice,
};

void * WINAPI Direct3DCreate8( UINT sdk_version )
{
    struct d3d8 *d3d8;

    TRACE( "sdk_version %u.\n", sdk_version );
    if (!(d3d8 = calloc( 1, sizeof(*d3d8) ))) return NULL;
    if (!(d3d8->d3d9 = Direct3DCreate9( D3D_SDK_VERSION )))
    {
        free( d3d8 );
        return NULL;
    }
    d3d8->vtbl = d3d8_vtbl;
    d3d8->ref = 1;
    return d3d8;
}

HRESULT WINAPI D3D8GetSWInfo(void)
{
    return S_OK;
}

void WINAPI DebugSetMute(void)
{
}

HRESULT WINAPI ValidateVertexShader( const DWORD *shader, const DWORD *declaration, const void *caps,
                                     BOOL want_errors, char **errors )
{
    if (errors) *errors = NULL;
    if (!shader || (shader[0] & 0xffff0000) != 0xfffe0000 || (shader[0] & 0xffff) > 0x0101) return E_FAIL;
    return S_OK;
}

HRESULT WINAPI ValidatePixelShader( const DWORD *shader, const void *caps, BOOL want_errors, char **errors )
{
    if (errors) *errors = NULL;
    if (!shader || (shader[0] & 0xffff0000) != 0xffff0000 || (shader[0] & 0xffff) > 0x0104) return E_FAIL;
    return S_OK;
}
