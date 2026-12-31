#define COBJMACROS

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "d3d11.h"
#include "d3d11_1.h"
#include "d3d11_4.h"
#include "dxgi1_3.h"
#include "d3d12.h"
#include "d3d11on12.h"
#include "dxgi.h"

#include "wine/debug.h"
#include "fe11_video.h"
#include "wine/server.h"

#include "fe11_unixlib.h"
#include "fe11_proxy.h"
#include "d3d10on11.h"
#include "fe11_interop.h"
#include "fe11_viewdesc.h"
#include "igxmt_bridge.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d11);
WINE_DECLARE_DEBUG_CHANNEL(winediag);

const GUID IID_D12MT_FEQueueAccess = { 0xd12f5001, 0x0c5c, 0x4b11, { 0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0xce, 0x11, 0x5e } };
const GUID IID_D12MT_FEWrapDevice  = { 0xd12f5002, 0x0c5c, 0x4b11, { 0x9a, 0x11, 0xd1, 0x2f, 0xe0, 0xce, 0x11, 0x5e } };
const GUID IID_ID3D11On12Device  = { 0x85611e73, 0x70a9, 0x490e, { 0x96, 0x14, 0xa9, 0xe3, 0x02, 0x77, 0x79, 0x04 } };
const GUID IID_ID3D11On12Device1 = { 0xbdb64df4, 0xea2f, 0x4c70, { 0xb8, 0x61, 0xaa, 0xab, 0x12, 0x58, 0xbb, 0x5d } };

typedef HRESULT (WINAPI *PFN_igamecx_d12mt_get_proxy_bridge)( UINT abi_version, void *out );
static struct igamecx_d12mt_proxy_bridge_v3 d11thin_bridge;
static LONG d11thin_bridge_state;

static BOOL WINAPI d11thin_bridge_init_once( INIT_ONCE *once, void *param, void **context )
{
    HMODULE mod = LoadLibraryW( L"d3d12.dll" );
    PFN_igamecx_d12mt_get_proxy_bridge get;
    HRESULT hr;

    if (!mod) { ERR( "d11thin: LoadLibrary(d3d12.dll) failed.\n" ); d11thin_bridge_state = -1; return TRUE; }
    get = (void *)GetProcAddress( mod, "igamecx_d12mt_get_proxy_bridge" );
    if (!get) { ERR( "d11thin: d3d12.dll has no igamecx_d12mt_get_proxy_bridge.\n" ); d11thin_bridge_state = -1; return TRUE; }
    hr = get( IGAMECX_D12MT_BRIDGE_ABI_V3, &d11thin_bridge );
    if (FAILED(hr) || !d11thin_bridge.v1.box_queue || !d11thin_bridge.v1.unbox_resource)
    {
        ERR( "d11thin: get_proxy_bridge failed hr %#lx.\n", (long)hr );
        d11thin_bridge_state = -1;
        return TRUE;
    }
    TRACE( "d11thin: d3d12 present bridge resolved.\n" );
    d11thin_bridge_state = 1;
    return TRUE;
}

static BOOL d11thin_bridge_ready(void)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    void *ctx = NULL;
    InitOnceExecuteOnce( &once, d11thin_bridge_init_once, NULL, &ctx );
    return d11thin_bridge_state == 1;
}

static BOOL d11thin_backend_requested(void)
{
    static int cached = -1;
    if (cached < 0)
    {
        const char *env = getenv( "IGAMECX_D3D11_BACKEND" );

        if (!env || !*env)
        {
            cached = 1;
            ERR_(winediag)( "iGameCX: IGAMECX_D3D11_BACKEND unset -> d12mt (DEFAULT) for D3D11. "
                            "Set IGAMECX_D3D11_BACKEND=dxvk for the legacy stack.\n" );
        }
        else if (!strcmp( env, "d12mt-thin" ) || !strcmp( env, "d12mt" ))
        {
            cached = 1;
            ERR_(winediag)( "iGameCX: IGAMECX_D3D11_BACKEND=%s -> d12mt (explicit) for D3D11.\n", env );
        }
        else if (!strcmp( env, "dxvk" ) || !strcmp( env, "wined3d" ) || !strcmp( env, "legacy" ))
        {
            cached = 0;
            ERR_(winediag)( "iGameCX: IGAMECX_D3D11_BACKEND=%s -> LEGACY stack (explicit opt-out, "
                            "debug/control only).\n", env );
        }
        else
        {
            cached = 0;
            ERR_(winediag)( "iGameCX: IGAMECX_D3D11_BACKEND=\"%s\" is not a known value (d12mt, d12mt-thin, dxvk, wined3d, legacy) "
                            "-- using the LEGACY stack. Fix the value.\n", env );
        }
    }
    return cached > 0;
}

static LONG d11thin_unixlib_state;

static BOOL WINAPI d11thin_unixlib_init_once( INIT_ONCE *once, void *param, void **context )
{
    struct fe11_init_params params;
    NTSTATUS status;

    if ((status = __wine_init_unix_call()))
    {
        ERR( "d11thin: __wine_init_unix_call failed, status %#lx.\n", (long)status );
        d11thin_unixlib_state = -1;
        return TRUE;
    }

    memset( &params, 0, sizeof(params) );
    params.magic = FE11_ABI_MAGIC;
    params.abi_version = FE11_ABI_VERSION;
    params.table_count = unix_fe11_funcs_count;

    if ((status = FE11_CALL( init, &params )))
    {
        ERR( "d11thin: unix init dispatch failed, status %#lx.\n", (long)status );
        d11thin_unixlib_state = -1;
        return TRUE;
    }
    if (FAILED( (HRESULT)params.hr ))
    {
        ERR( "d11thin: native load failed hr %#x: %s\n", params.hr, params.err );
        d11thin_unixlib_state = -1;
        return TRUE;
    }

    TRACE( "d11thin unixlib attached (ABI v%u, %u entries).\n",
           (unsigned int)FE11_ABI_VERSION, (unsigned int)unix_fe11_funcs_count );
    d11thin_unixlib_state = 1;
    return TRUE;
}

static BOOL d11thin_unixlib_ready(void)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    void *ctx = NULL;

    InitOnceExecuteOnce( &once, d11thin_unixlib_init_once, NULL, &ctx );
    return d11thin_unixlib_state == 1;
}

static void d11thin_release_handle( UINT64 handle )
{
    struct fe11_release_params params;
    NTSTATUS status;

    if (!handle) return;
    params.object = handle;
    params.refcount = 0xdeadbeef;
    params.pad = 0;
    if ((status = FE11_CALL( release, &params )))
        ERR( "release dispatch failed, status %#lx.\n", (long)status );
    else
        TRACE( "released native %#I64x, refcount now %u.\n", handle, params.refcount );
}

struct d11thin_private_data
{
    struct d11thin_private_data *next;
    GUID guid;
    UINT size;
    IUnknown *object;
    BYTE bytes[1];
};

struct d11thin_context
{
    ID3D11DeviceContext ID3D11DeviceContext_iface;
    ID3D11Multithread ID3D11Multithread_iface;
    ID3DUserDefinedAnnotation ID3DUserDefinedAnnotation_iface;
    LONG refcount;
    UINT64 handle;
    struct d11thin_device *device;
    struct d11thin_private_data *private_data;
    CRITICAL_SECTION lock;
    BOOL locked;
    BOOL deferred;
    UINT context_flags;
};

struct d11thin_device
{
    ID3D11Device ID3D11Device_iface;
    ID3D11FEWrapDevice ID3D11FEWrapDevice_iface;
    ID3D11On12Device1 ID3D11On12Device1_iface;
    ID3D12Device *device12;
    IDXGIDevice3 IDXGIDevice_iface;
    ID3D11Multithread ID3D11Multithread_iface;
    struct d3d10on11_device d3d10;
    void *video, *video_context;
    LONG refcount;
    UINT64 handle;
    LONG64 shared_device_id;
    D3D_FEATURE_LEVEL feature_level;
    UINT creation_flags;
    struct d11thin_private_data *private_data;
    struct d11thin_context *immediate_context;
    IDXGIAdapter *adapter;
    ID3D12CommandQueue *fe_queue;
    UINT64 wrapdev_handle;
    LONG64 flush_fence;
    LONG64 flush_value;
};

struct d11thin_child
{
    IUnknown IUnknown_iface;
    const void *d3d10_vtbl;
    LONG refcount;
    UINT64 handle;
    struct d11thin_device *device;
    struct d11thin_child *parent;
    struct d11thin_private_data *private_data;
    UINT eviction_priority;
    void (*destroy)( struct d11thin_child *child );
};

static SRWLOCK d11thin_lifetime = SRWLOCK_INIT;

static void d11thin_device_addref( struct d11thin_device *device )
{
    InterlockedIncrement( &device->refcount );
}

static ULONG d11thin_device_release( struct d11thin_device *device );
static void d11thin_private_clear( struct d11thin_private_data **list );

static UINT64 d11thin_handle( const void *object )
{
    return object ? ((const struct d11thin_child *)object)->handle : 0;
}

static void d11thin_native_release( UINT64 handle )
{
    struct fe11_child_release_params params;
    UINT i;

    params.object = handle;
    params.pad = 0;
    do
    {
        params.dead_count = 0;
        if (FE11_CALL( child_release, &params ))
        {
            ERR( "child_release dispatch failed.\n" );
            return;
        }
        for (i = 0; i < params.dead_count; i++)
        {
            struct d11thin_child *child = (struct d11thin_child *)(UINT_PTR)params.dead[i];
            d11thin_private_clear( &child->private_data );
            if (child->destroy) child->destroy( child );
            free( child );
        }
        params.object = 0;
    } while (params.dead_count == FE11_DEAD_MAX);
}

static ULONG d11thin_child_wake( struct d11thin_child *child, BOOL native )
{
    struct d11thin_child *object;
    ULONG count = 0;

    AcquireSRWLockExclusive( &d11thin_lifetime );
    for (object = child; object; object = object->parent)
    {
        ULONG refcount = InterlockedIncrement( &object->refcount );
        if (object == child) count = refcount;
        if (refcount != 1) break;
        if (object == child && native) native = FALSE;
        else if (object->handle)
        {
            struct fe11_child_addref_params params = { object->handle };
            FE11_CALL( child_addref, &params );
        }
        d11thin_device_addref( object->device );
    }
    ReleaseSRWLockExclusive( &d11thin_lifetime );
    if (native) d11thin_native_release( child->handle );
    return count;
}

static ULONG d11thin_child_addref( struct d11thin_child *child )
{
    LONG seen, count = ReadNoFence( &child->refcount );

    for (; count > 0; count = seen)
        if ((seen = InterlockedCompareExchange( &child->refcount, count + 1, count )) == count) return count + 1;
    return d11thin_child_wake( child, FALSE );
}

static ULONG d11thin_child_release( struct d11thin_child *child )
{
    LONG seen, count = ReadNoFence( &child->refcount );
    struct d11thin_child *parent;
    struct d11thin_device *device;
    UINT64 handle;

    for (; count > 1; count = seen)
        if ((seen = InterlockedCompareExchange( &child->refcount, count - 1, count )) == count) return count - 1;

    AcquireSRWLockExclusive( &d11thin_lifetime );
    handle = child->handle;
    parent = child->parent;
    device = child->device;
    if ((count = InterlockedDecrement( &child->refcount )) < 0) InterlockedIncrement( &child->refcount );
    ReleaseSRWLockExclusive( &d11thin_lifetime );
    if (count < 0)
    {
        WARN( "%p is released more often than it was referenced.\n", child );
        return 0;
    }
    if (count) return count;

    if (handle) d11thin_native_release( handle );
    else
    {
        d11thin_private_clear( &child->private_data );
        if (child->destroy) child->destroy( child );
        free( child );
    }
    if (parent) d11thin_child_release( parent );
    d11thin_device_release( device );
    return 0;
}

static void *d11thin_child_new( SIZE_T size, const void *vtbl, UINT64 handle, struct d11thin_device *device, void *parent )
{
    struct fe11_child_attach_params params;
    struct d11thin_child *child;

    if (!(child = calloc( 1, size )))
    {
        d11thin_release_handle( handle );
        return NULL;
    }
    child->IUnknown_iface.lpVtbl = vtbl;
    child->handle = handle;
    child->device = device;
    child->parent = parent;
    child->eviction_priority = DXGI_RESOURCE_PRIORITY_NORMAL;
    if (handle)
    {
        params.object = handle;
        params.proxy = (UINT_PTR)child;
        params.hr = (UINT32)E_FAIL;
        params.pad = 0;
        if (FE11_CALL( child_attach, &params ) || FAILED( (HRESULT)params.hr ))
        {
            ERR( "child_attach failed, hr %#x.\n", params.hr );
            free( child );
            d11thin_release_handle( handle );
            return NULL;
        }
        if (params.proxy != (UINT_PTR)child)
        {
            free( child );
            child = (struct d11thin_child *)(UINT_PTR)params.proxy;
        }
    }
    d11thin_child_wake( child, TRUE );
    return child;
}

static HRESULT d11thin_child_return( SIZE_T size, const void *vtbl, UINT64 handle, struct d11thin_device *device, void **out )
{
    if (!out)
    {
        d11thin_release_handle( handle );
        return S_FALSE;
    }
    *out = d11thin_child_new( size, vtbl, handle, device, NULL );
    return *out ? S_OK : E_OUTOFMEMORY;
}

static CRITICAL_SECTION d11thin_private_cs;
static CRITICAL_SECTION_DEBUG d11thin_private_cs_debug =
{
    0, 0, &d11thin_private_cs,
    { &d11thin_private_cs_debug.ProcessLocksList, &d11thin_private_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": d11thin_private_cs") }
};
static CRITICAL_SECTION d11thin_private_cs = { &d11thin_private_cs_debug, -1, 0, 0, 0, 0 };

static void d11thin_private_clear( struct d11thin_private_data **list )
{
    struct d11thin_private_data *entry;

    while ((entry = *list))
    {
        *list = entry->next;
        if (entry->object) IUnknown_Release( entry->object );
        free( entry );
    }
}

static HRESULT d11thin_private_set( struct d11thin_private_data **list, REFGUID guid, UINT size, const void *data,
        IUnknown *object )
{
    struct d11thin_private_data *entry = NULL, *old = NULL, **link;

    if (!guid) return E_INVALIDARG;
    if (data)
    {
        if (!(entry = malloc( offsetof( struct d11thin_private_data, bytes[size] ) ))) return E_OUTOFMEMORY;
        entry->guid = *guid;
        entry->size = size;
        memcpy( entry->bytes, data, size );
        if ((entry->object = object)) IUnknown_AddRef( object );
    }
    EnterCriticalSection( &d11thin_private_cs );
    for (link = list; *link; link = &(*link)->next)
        if (IsEqualGUID( &(*link)->guid, guid ))
        {
            old = *link;
            *link = old->next;
            break;
        }
    if (entry)
    {
        entry->next = *list;
        *list = entry;
    }
    LeaveCriticalSection( &d11thin_private_cs );
    if (old)
    {
        old->next = NULL;
        d11thin_private_clear( &old );
        return S_OK;
    }
    return entry ? S_OK : S_FALSE;
}

static HRESULT d11thin_private_set_interface( struct d11thin_private_data **list, REFGUID guid, const IUnknown *object )
{
    return d11thin_private_set( list, guid, sizeof(object), &object, (IUnknown *)object );
}

static HRESULT d11thin_private_get( struct d11thin_private_data **list, REFGUID guid, UINT *size, void *data )
{
    struct d11thin_private_data *entry;
    HRESULT hr = S_OK;
    UINT room;

    if (!guid || !size) return E_INVALIDARG;
    room = *size;
    EnterCriticalSection( &d11thin_private_cs );
    for (entry = *list; entry; entry = entry->next)
        if (IsEqualGUID( &entry->guid, guid )) break;
    *size = entry ? entry->size : 0;
    if (!entry) hr = DXGI_ERROR_NOT_FOUND;
    else if (data && room < entry->size) hr = DXGI_ERROR_MORE_DATA;
    else if (data)
    {
        if (entry->object) IUnknown_AddRef( entry->object );
        memcpy( data, entry->bytes, entry->size );
    }
    LeaveCriticalSection( &d11thin_private_cs );
    return hr;
}

#define D11THIN_CHILD( tag, IFACE, ... )                                                    \
struct d11thin_##tag                                                                       \
{                                                                                          \
    union { struct d11thin_child child; IFACE IFACE##_iface; };                             \
    __VA_ARGS__                                                                            \
};                                                                                         \
C_ASSERT( !offsetof( struct d11thin_##tag, IFACE##_iface ) );                               \
static inline struct d11thin_##tag *impl_from_##IFACE( IFACE *iface )                      \
{ return CONTAINING_RECORD( iface, struct d11thin_##tag, IFACE##_iface ); }

struct igx_texrec;
static void igx_texcensus_forget( struct igx_texrec * );

D11THIN_CHILD( texture, ID3D11Texture2D,
    struct igx_texrec *census;
    IDXGIResource IDXGIResource_iface;
    IDXGIKeyedMutex IDXGIKeyedMutex_iface;
    IDXGISurface1 IDXGISurface_iface;
    BOOL gdi_compatible;
    BOOL gdi_in_use;
    HDC gdi_dc;
    void *gdi_bits;
    UINT shared_token;
    UINT shared_misc_flags;
    BOOL shared_nt;
    obj_handle_t shared_view_handle; )
D11THIN_CHILD( buffer, ID3D11Buffer )
D11THIN_CHILD( tex1d, ID3D11Texture1D )
D11THIN_CHILD( tex3d, ID3D11Texture3D )

D11THIN_CHILD( rtv, ID3D11RenderTargetView, D3D11_RENDER_TARGET_VIEW_DESC desc; )
D11THIN_CHILD( srv, ID3D11ShaderResourceView, D3D11_SHADER_RESOURCE_VIEW_DESC desc; )
D11THIN_CHILD( dsv, ID3D11DepthStencilView, D3D11_DEPTH_STENCIL_VIEW_DESC desc; )
D11THIN_CHILD( uav, ID3D11UnorderedAccessView, D3D11_UNORDERED_ACCESS_VIEW_DESC desc; )

D11THIN_CHILD( vs, ID3D11VertexShader )
D11THIN_CHILD( ps, ID3D11PixelShader )
D11THIN_CHILD( gs, ID3D11GeometryShader )
D11THIN_CHILD( hs, ID3D11HullShader )
D11THIN_CHILD( ds, ID3D11DomainShader )
D11THIN_CHILD( cs, ID3D11ComputeShader )
D11THIN_CHILD( il, ID3D11InputLayout )
D11THIN_CHILD( sampler, ID3D11SamplerState )
D11THIN_CHILD( rs, ID3D11RasterizerState )
D11THIN_CHILD( dss, ID3D11DepthStencilState )
D11THIN_CHILD( bs, ID3D11BlendState )
D11THIN_CHILD( query, ID3D11Query, D3D11_QUERY_DESC desc; D3D11_CONTEXT_TYPE context_type; )
D11THIN_CHILD( predicate, ID3D11Predicate, D3D11_QUERY_DESC desc; )
D11THIN_CHILD( cmdlist, ID3D11CommandList, UINT context_flags; )
D11THIN_CHILD( ctxstate, ID3DDeviceContextState )
D11THIN_CHILD( fence, ID3D11Fence, BOOL shared; )
D11THIN_CHILD( linkage, ID3D11ClassLinkage )

static inline struct d11thin_device *impl_from_ID3D11Device( ID3D11Device *iface )
{
    return CONTAINING_RECORD( iface, struct d11thin_device, ID3D11Device_iface );
}

static inline struct d11thin_device *impl_from_ID3D11FEWrapDevice( ID3D11FEWrapDevice *iface )
{
    return CONTAINING_RECORD( iface, struct d11thin_device, ID3D11FEWrapDevice_iface );
}

static inline struct d11thin_device *impl_from_IDXGIDevice( IDXGIDevice3 *iface )
{
    return CONTAINING_RECORD( iface, struct d11thin_device, IDXGIDevice_iface );
}

static const ID3D11FEWrapDeviceVtbl d11thin_wrapdev_vtbl;
static const IDXGIDevice3Vtbl d11thin_dxgidev_vtbl;

static inline struct d11thin_context *impl_from_ID3D11DeviceContext( ID3D11DeviceContext *iface )
{
    return CONTAINING_RECORD( iface, struct d11thin_context, ID3D11DeviceContext_iface );
}

static inline struct d11thin_texture *impl_from_IDXGIResource( IDXGIResource *iface )
{
    return CONTAINING_RECORD( iface, struct d11thin_texture, IDXGIResource_iface );
}

static inline struct d11thin_texture *impl_from_IDXGIKeyedMutex( IDXGIKeyedMutex *iface )
{
    return CONTAINING_RECORD( iface, struct d11thin_texture, IDXGIKeyedMutex_iface );
}

static inline struct d11thin_texture *impl_from_IDXGISurface( IDXGISurface1 *iface )
{
    return CONTAINING_RECORD( iface, struct d11thin_texture, IDXGISurface_iface );
}

static void d11thin_fill_srvs( struct fe11_set_shader_resources_params *params, UINT64 ctx,
        UINT start, UINT num, ID3D11ShaderResourceView *const *srvs );
static void d11thin_fill_samplers( struct fe11_set_samplers_params *params, UINT64 ctx,
        UINT start, UINT num, ID3D11SamplerState *const *samplers );

struct d11thin_wire_site
{
    const char  *name;
    unsigned int cap;
    unsigned int calls;
    unsigned int max_asked;
    unsigned int clamped;
};

enum { D11W_SRV, D11W_SAMP, D11W_CB, D11W_VB, D11W_VP, D11W_SCISSOR, D11W_RTV,
       D11W_UAV, D11W_WRAP, D11W_COUNT };

static unsigned int d11thin_srv_tail_real, d11thin_srv_tail_null;

static struct d11thin_wire_site d11thin_wire[D11W_COUNT] =
{
    { "SRV",     FE11_MAX_SRV },     { "SAMP", FE11_MAX_SAMP }, { "CB",   FE11_MAX_CB },
    { "VB",      FE11_MAX_VB },      { "VP",   FE11_MAX_VP },   { "SCIS", FE11_MAX_SCISSOR },
    { "RTV",     FE11_MAX_RTV },     { "UAV",  FE11_MAX_UAV },  { "WRAP", FE11_MAX_WRAP },
};

static void d11thin_visibility_note( void )
{
    static int said;
    if (said++ || FIXME_ON( d3d11 )) return;
    ERR( "iGameCX d3d11 thin proxy: FIXME is DISABLED for this channel (WINEDEBUG has "
         "fixme-all), so the fail-loud sites here and the generated 'unimplemented' stubs in "
         "fe11_proxy_gen.h produce NO OUTPUT in this run. Absence of those lines is not "
         "evidence that they did not fire. The P6-156 counters below use ERR for that reason.\n" );
}

static void d11thin_p6156_report( const char *why )
{
    char line[512];
    size_t at = 0;
    unsigned int i;

    d11thin_visibility_note();

    for (i = 0; i < D11W_COUNT && at < sizeof(line) - 48; i++)
        at += snprintf( line + at, sizeof(line) - at, "%s %u/max%u/cap%u/drop%u  ",
                        d11thin_wire[i].name, d11thin_wire[i].calls,
                        d11thin_wire[i].max_asked, d11thin_wire[i].cap,
                        d11thin_wire[i].clamped );
    ERR_( winediag )( "iGameCX d3d11 thin proxy P6-156 wire census (%s): %s| SRV-tail lost-real %u "
                      "lost-null %u\n",
                      why, line, d11thin_srv_tail_real, d11thin_srv_tail_null );
}

static UINT d11thin_wire_note( unsigned int site, UINT asked )
{
    struct d11thin_wire_site *w = &d11thin_wire[site];
    static unsigned int total;

    w->calls++;
    if (asked != ~0u && asked > w->max_asked) w->max_asked = asked;
    if (asked != ~0u && asked > w->cap)
    {
        if (!w->clamped++)
            ERR( "iGameCX d3d11 thin proxy: %s binding asked for %u, the wire carries %u -- "
                 "the tail is DROPPED silently; this had never been counted before\n",
                 w->name, asked, w->cap );
        asked = w->cap;
    }
    if (++total == 1 || (total >= 65536 && !(total & (total - 1)))) d11thin_p6156_report( total == 1 ? "first" : "periodic" );
    return asked;
}

static const ID3D11DeviceVtbl d11thin_device_vtbl;
static const ID3D11DeviceContextVtbl d11thin_context_vtbl;
static const ID3D11Device5Vtbl d11thin_device5_vtbl;
static const ID3D11DeviceContext4Vtbl d11thin_context4_vtbl;
static const ID3D11DeviceContext4Vtbl d11thin_locked_vtbl;
static const ID3D11BlendState1Vtbl d11thin_bs1_vtbl;
static const ID3D11RasterizerState2Vtbl d11thin_rs2_vtbl;
static const ID3D11Texture2DVtbl d11thin_texture_vtbl;
static const ID3D11Texture2D1Vtbl d11thin_texture1_vtbl;
static const ID3D11Texture3D1Vtbl d11thin_tex3d1_vtbl;
static const ID3D11RenderTargetView1Vtbl d11thin_rtv1_vtbl;
static const ID3D11ShaderResourceView1Vtbl d11thin_srv1_vtbl;
static const ID3D11UnorderedAccessView1Vtbl d11thin_uav1_vtbl;
static const ID3D11Query1Vtbl d11thin_query1_vtbl;
static const ID3DDeviceContextStateVtbl d11thin_ctxstate_vtbl;
static const ID3D11FenceVtbl d11thin_fence_vtbl;
static const ID3D11ClassLinkageVtbl d11thin_linkage_vtbl;
static const IDXGIResource1Vtbl d11thin_dxgi_resource_vtbl;
static const IDXGIKeyedMutexVtbl d11thin_keyed_vtbl;
static const IDXGISurface1Vtbl d11thin_surface_vtbl;
static HRESULT d11thin_create_shared_texture( ID3D11Device *iface, UINT token,
        UINT format, UINT width, UINT height, UINT misc_flags,
        const D3D11_SUBRESOURCE_DATA *initial_data,
        UINT *created_token, ID3D11Texture2D **texture );
#define D11THIN_NT_SHARED_MAGIC ((UINT64)0x4e584749u << 32)
static BOOL d11thin_shared_format( UINT format )
{
    switch (format)
    {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R8_UNORM:
        return TRUE;
    default: return FALSE;
    }
}
static const ID3D11RenderTargetViewVtbl d11thin_rtv_vtbl;
static const ID3D11BufferVtbl d11thin_buffer_vtbl;
static const ID3D11VertexShaderVtbl d11thin_vs_vtbl;
static const ID3D11PixelShaderVtbl d11thin_ps_vtbl;
static const ID3D11InputLayoutVtbl d11thin_il_vtbl;
static const ID3D11ShaderResourceViewVtbl d11thin_srv_vtbl;
static const ID3D11SamplerStateVtbl d11thin_sampler_vtbl;
static const ID3D11RasterizerStateVtbl d11thin_rs_vtbl;
static const ID3D11DepthStencilStateVtbl d11thin_dss_vtbl;
static const ID3D11BlendStateVtbl d11thin_bs_vtbl;
static const ID3D11DepthStencilViewVtbl d11thin_dsv_vtbl;
static const ID3D11QueryVtbl d11thin_query_vtbl;
static const ID3D11PredicateVtbl d11thin_predicate_vtbl;
static const ID3D11CommandListVtbl d11thin_cmdlist_vtbl;
static const ID3D11Texture3DVtbl d11thin_tex3d_vtbl;
static const ID3D11ComputeShaderVtbl d11thin_cs_vtbl;
static const ID3D11GeometryShaderVtbl d11thin_gs_vtbl;
static const ID3D11HullShaderVtbl d11thin_hs_vtbl;
static const ID3D11DomainShaderVtbl d11thin_ds_vtbl;
static const ID3D11UnorderedAccessViewVtbl d11thin_uav_vtbl;
static const ID3D11Texture1DVtbl d11thin_tex1d_vtbl;

static HRESULT STDMETHODCALLTYPE d11thin_context_QueryInterface( ID3D11DeviceContext *iface,
        REFIID riid, void **object )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );

    TRACE( "iface %p, riid %s, object %p.\n", iface, debugstr_guid(riid), object );

    if (!object) return E_POINTER;
    if (IsEqualGUID( riid, &IID_ID3D11DeviceContext )
            || IsEqualGUID( riid, &IID_ID3D11DeviceContext1 )
            || IsEqualGUID( riid, &IID_ID3D11DeviceContext2 )
            || IsEqualGUID( riid, &IID_ID3D11DeviceContext3 )
            || IsEqualGUID( riid, &IID_ID3D11DeviceContext4 )
            || IsEqualGUID( riid, &IID_ID3D11DeviceChild )
            || IsEqualGUID( riid, &IID_IUnknown ))
        *object = iface;
    else if ((IsEqualGUID( riid, &IID_ID3D11VideoContext ) || IsEqualGUID( riid, &IID_ID3D11VideoContext1 ))
            && !ctx->deferred)
        return d3d11_video_context_query( &ctx->device->video_context, (ID3D11DeviceContext *)iface, riid, object );
    else if (IsEqualGUID( riid, &IID_ID3D11Multithread ) && !ctx->deferred)
        *object = &ctx->ID3D11Multithread_iface;
    else if (IsEqualGUID( riid, &IID_ID3DUserDefinedAnnotation ))
        *object = &ctx->ID3DUserDefinedAnnotation_iface;
    else
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        *object = NULL;
        return E_NOINTERFACE;
    }
    ID3D11DeviceContext_AddRef( iface );
    return S_OK;
}

static ULONG STDMETHODCALLTYPE d11thin_context_AddRef( ID3D11DeviceContext *iface )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    ULONG refcount = InterlockedIncrement( &ctx->refcount );
    TRACE( "%p increasing refcount to %lu.\n", ctx, (unsigned long)refcount );
    if (refcount == 1) d11thin_device_addref( ctx->device );
    return refcount;
}

static void d11thin_context_destroy( struct d11thin_context *ctx )
{
    d11thin_release_handle( ctx->handle );
    d11thin_private_clear( &ctx->private_data );
    DeleteCriticalSection( &ctx->lock );
    free( ctx );
}

static ULONG STDMETHODCALLTYPE d11thin_context_Release( ID3D11DeviceContext *iface )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    ULONG refcount = InterlockedDecrement( &ctx->refcount );
    TRACE( "%p decreasing refcount to %lu.\n", ctx, (unsigned long)refcount );
    if (!refcount)
    {
        struct d11thin_device *device = ctx->device;
        if (ctx->deferred)
        {
            d11thin_context_destroy( ctx );
            d11thin_native_release( 0 );
        }
        d11thin_device_release( device );
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE d11thin_context_GetPrivateData( ID3D11DeviceContext *iface,
        REFGUID guid, UINT *size, void *data )
{
    return d11thin_private_get( &impl_from_ID3D11DeviceContext( iface )->private_data, guid, size, data );
}

static HRESULT STDMETHODCALLTYPE d11thin_context_SetPrivateData( ID3D11DeviceContext *iface,
        REFGUID guid, UINT size, const void *data )
{
    return d11thin_private_set( &impl_from_ID3D11DeviceContext( iface )->private_data, guid, size, data, NULL );
}

static HRESULT STDMETHODCALLTYPE d11thin_context_SetPrivateDataInterface( ID3D11DeviceContext *iface,
        REFGUID guid, const IUnknown *object )
{
    return d11thin_private_set_interface( &impl_from_ID3D11DeviceContext( iface )->private_data, guid, object );
}

static struct d11thin_context *d11thin_multithread_context( ID3D11Multithread *iface );

static HRESULT STDMETHODCALLTYPE d11thin_multithread_QueryInterface( ID3D11Multithread *iface, REFIID riid, void **object )
{
    struct d11thin_context *ctx = CONTAINING_RECORD( iface, struct d11thin_context, ID3D11Multithread_iface );
    return ID3D11DeviceContext_QueryInterface( &ctx->ID3D11DeviceContext_iface, riid, object );
}

static ULONG STDMETHODCALLTYPE d11thin_multithread_AddRef( ID3D11Multithread *iface )
{
    struct d11thin_context *ctx = CONTAINING_RECORD( iface, struct d11thin_context, ID3D11Multithread_iface );
    return ID3D11DeviceContext_AddRef( &ctx->ID3D11DeviceContext_iface );
}

static ULONG STDMETHODCALLTYPE d11thin_multithread_Release( ID3D11Multithread *iface )
{
    struct d11thin_context *ctx = CONTAINING_RECORD( iface, struct d11thin_context, ID3D11Multithread_iface );
    return ID3D11DeviceContext_Release( &ctx->ID3D11DeviceContext_iface );
}

static HRESULT STDMETHODCALLTYPE d11thin_device_multithread_QueryInterface( ID3D11Multithread *iface, REFIID riid, void **object )
{
    struct d11thin_device *device = CONTAINING_RECORD( iface, struct d11thin_device, ID3D11Multithread_iface );
    return ID3D11Device_QueryInterface( &device->ID3D11Device_iface, riid, object );
}

static ULONG STDMETHODCALLTYPE d11thin_device_multithread_AddRef( ID3D11Multithread *iface )
{
    struct d11thin_device *device = CONTAINING_RECORD( iface, struct d11thin_device, ID3D11Multithread_iface );
    return ID3D11Device_AddRef( &device->ID3D11Device_iface );
}

static ULONG STDMETHODCALLTYPE d11thin_device_multithread_Release( ID3D11Multithread *iface )
{
    struct d11thin_device *device = CONTAINING_RECORD( iface, struct d11thin_device, ID3D11Multithread_iface );
    return ID3D11Device_Release( &device->ID3D11Device_iface );
}

static void STDMETHODCALLTYPE d11thin_multithread_Enter( ID3D11Multithread *iface )
{
    struct d11thin_context *ctx = d11thin_multithread_context( iface );
    if (ctx->locked) EnterCriticalSection( &ctx->lock );
}

static void STDMETHODCALLTYPE d11thin_multithread_Leave( ID3D11Multithread *iface )
{
    struct d11thin_context *ctx = d11thin_multithread_context( iface );
    if (ctx->locked) LeaveCriticalSection( &ctx->lock );
}

static BOOL STDMETHODCALLTYPE d11thin_multithread_SetMultithreadProtected( ID3D11Multithread *iface, BOOL enable )
{
    struct d11thin_context *ctx = d11thin_multithread_context( iface );
    BOOL previous = ctx->locked;

    TRACE( "context %p, enable %d.\n", ctx, enable );
    ctx->locked = !!enable;
    ctx->ID3D11DeviceContext_iface.lpVtbl = enable ? (const ID3D11DeviceContextVtbl *)&d11thin_locked_vtbl
                                                   : (const ID3D11DeviceContextVtbl *)&d11thin_context4_vtbl;
    return previous;
}

static BOOL STDMETHODCALLTYPE d11thin_multithread_GetMultithreadProtected( ID3D11Multithread *iface )
{
    return d11thin_multithread_context( iface )->locked;
}

static const ID3D11MultithreadVtbl d11thin_multithread_vtbl =
{
    d11thin_multithread_QueryInterface,
    d11thin_multithread_AddRef,
    d11thin_multithread_Release,
    d11thin_multithread_Enter,
    d11thin_multithread_Leave,
    d11thin_multithread_SetMultithreadProtected,
    d11thin_multithread_GetMultithreadProtected,
};

static const ID3D11MultithreadVtbl d11thin_device_multithread_vtbl =
{
    d11thin_device_multithread_QueryInterface,
    d11thin_device_multithread_AddRef,
    d11thin_device_multithread_Release,
    d11thin_multithread_Enter,
    d11thin_multithread_Leave,
    d11thin_multithread_SetMultithreadProtected,
    d11thin_multithread_GetMultithreadProtected,
};

static struct d11thin_context *d11thin_multithread_context( ID3D11Multithread *iface )
{
    if (iface->lpVtbl == &d11thin_device_multithread_vtbl)
        return CONTAINING_RECORD( iface, struct d11thin_device, ID3D11Multithread_iface )->immediate_context;
    return CONTAINING_RECORD( iface, struct d11thin_context, ID3D11Multithread_iface );
}

static struct d11thin_context *impl_from_ID3DUserDefinedAnnotation( ID3DUserDefinedAnnotation *iface )
{
    return CONTAINING_RECORD( iface, struct d11thin_context, ID3DUserDefinedAnnotation_iface );
}
static HRESULT STDMETHODCALLTYPE d11thin_annotation_QueryInterface( ID3DUserDefinedAnnotation *iface, REFIID riid, void **object )
{ return ID3D11DeviceContext_QueryInterface( &impl_from_ID3DUserDefinedAnnotation( iface )->ID3D11DeviceContext_iface, riid, object ); }
static ULONG STDMETHODCALLTYPE d11thin_annotation_AddRef( ID3DUserDefinedAnnotation *iface )
{ return ID3D11DeviceContext_AddRef( &impl_from_ID3DUserDefinedAnnotation( iface )->ID3D11DeviceContext_iface ); }
static ULONG STDMETHODCALLTYPE d11thin_annotation_Release( ID3DUserDefinedAnnotation *iface )
{ return ID3D11DeviceContext_Release( &impl_from_ID3DUserDefinedAnnotation( iface )->ID3D11DeviceContext_iface ); }
static INT STDMETHODCALLTYPE d11thin_annotation_BeginEvent( ID3DUserDefinedAnnotation *iface, const WCHAR *name )
{ return -1; }
static INT STDMETHODCALLTYPE d11thin_annotation_EndEvent( ID3DUserDefinedAnnotation *iface )
{ return -1; }
static void STDMETHODCALLTYPE d11thin_annotation_SetMarker( ID3DUserDefinedAnnotation *iface, const WCHAR *name ) {}
static BOOL STDMETHODCALLTYPE d11thin_annotation_GetStatus( ID3DUserDefinedAnnotation *iface )
{ return FALSE; }

static const ID3DUserDefinedAnnotationVtbl d11thin_annotation_vtbl =
{
    d11thin_annotation_QueryInterface,
    d11thin_annotation_AddRef,
    d11thin_annotation_Release,
    d11thin_annotation_BeginEvent,
    d11thin_annotation_EndEvent,
    d11thin_annotation_SetMarker,
    d11thin_annotation_GetStatus,
};

static struct d11thin_context *d11thin_context_new( struct d11thin_device *device, UINT64 handle, BOOL deferred, UINT flags )
{
    struct d11thin_context *ctx = calloc( 1, sizeof(*ctx) );

    if (!ctx) return NULL;
    ctx->ID3D11DeviceContext_iface.lpVtbl = (const ID3D11DeviceContextVtbl *)&d11thin_context4_vtbl;
    ctx->ID3D11Multithread_iface.lpVtbl = &d11thin_multithread_vtbl;
    ctx->ID3DUserDefinedAnnotation_iface.lpVtbl = &d11thin_annotation_vtbl;
    ctx->handle = handle;
    ctx->device = device;
    ctx->deferred = deferred;
    ctx->context_flags = flags;
    InitializeCriticalSection( &ctx->lock );
    return ctx;
}

static HRESULT d11thin_device_ensure_fe_queue( struct d11thin_device *device )
{
    struct fe11_get_fe_queue_params params;
    D3D12_COMMAND_QUEUE_DESC desc;
    ID3D12CommandQueue *queue = NULL;
    NTSTATUS status;
    HRESULT hr;

    if (device->fe_queue) return S_OK;
    if (!d11thin_bridge_ready()) return E_FAIL;

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.hr = (UINT32)E_FAIL;
    if ((status = FE11_CALL( device_get_fe_queue, &params )))
    {
        ERR( "get_fe_queue dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.queue) return (HRESULT)params.hr;

    desc.Type = params.queue_type;
    desc.Priority = params.queue_priority;
    desc.Flags = params.queue_flags;
    desc.NodeMask = params.queue_node_mask;
    if (FAILED( hr = d11thin_bridge.v1.box_queue( params.queue, &desc, &queue ) ) || !queue)
    {
        ERR( "box_queue failed hr %#lx.\n", (long)hr );
        return FAILED(hr) ? hr : E_FAIL;
    }
    device->fe_queue = queue;
    return S_OK;
}

static HRESULT d11thin_device_ensure_wrapdev( struct d11thin_device *device )
{
    struct fe11_get_wrap_device_params params;
    NTSTATUS status;

    if (device->wrapdev_handle) return S_OK;

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.hr = (UINT32)E_FAIL;
    if ((status = FE11_CALL( device_get_wrap_device, &params )))
    {
        ERR( "get_wrap_device dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.wrapdev) return (HRESULT)params.hr;
    device->wrapdev_handle = params.wrapdev;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_device_QueryInterface( ID3D11Device *iface,
        REFIID riid, void **object )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );

    TRACE( "iface %p, riid %s, object %p.\n", iface, debugstr_guid(riid), object );

    if (!object) return E_POINTER;
    if (IsEqualGUID( riid, &IID_ID3D11Device )
            || IsEqualGUID( riid, &IID_ID3D11Device1 )
            || IsEqualGUID( riid, &IID_ID3D11Device2 )
            || IsEqualGUID( riid, &IID_ID3D11Device3 )
            || IsEqualGUID( riid, &IID_ID3D11Device4 )
            || IsEqualGUID( riid, &IID_ID3D11Device5 )
            || IsEqualGUID( riid, &IID_IUnknown ))
    {
        ID3D11Device_AddRef( iface );
        *object = iface;
        return S_OK;
    }
    if (IsEqualGUID( riid, &IID_ID3D11VideoDevice ) || IsEqualGUID( riid, &IID_ID3D11VideoDevice1 ))
        return d3d11_video_device_query( &device->video, iface, riid, object );
    if (IsEqualGUID( riid, &IID_ID3D11DeviceContext ))
    {
        ID3D11DeviceContext_AddRef( &device->immediate_context->ID3D11DeviceContext_iface );
        *object = &device->immediate_context->ID3D11DeviceContext_iface;
        return S_OK;
    }
    if (device->d3d10.vtbl && (IsEqualGUID( riid, &IID_ID3D10Device ) || IsEqualGUID( riid, &IID_ID3D10Device1 )))
    {
        ID3D11Device_AddRef( iface );
        *object = &device->d3d10.vtbl;
        return S_OK;
    }
    if (IsEqualGUID( riid, &IID_D12MT_FEQueueAccess ))
    {
        HRESULT hr = d11thin_device_ensure_fe_queue( device );
        if (FAILED(hr)) { *object = NULL; return hr; }
        ID3D12CommandQueue_AddRef( device->fe_queue );
        *object = device->fe_queue;
        return S_OK;
    }
    if (device->device12 && (IsEqualGUID( riid, &IID_ID3D11On12Device ) || IsEqualGUID( riid, &IID_ID3D11On12Device1 )))
    {
        HRESULT hr = d11thin_device_ensure_wrapdev( device );
        if (FAILED(hr)) { *object = NULL; return hr; }
        ID3D11Device_AddRef( iface );
        *object = &device->ID3D11On12Device1_iface;
        return S_OK;
    }
    if (IsEqualGUID( riid, &IID_D12MT_FEWrapDevice ))
    {
        HRESULT hr = d11thin_device_ensure_wrapdev( device );
        if (FAILED(hr)) { *object = NULL; return hr; }
        ID3D11Device_AddRef( iface );
        *object = &device->ID3D11FEWrapDevice_iface;
        return S_OK;
    }
    if (IsEqualGUID( riid, &IID_IDXGIDevice ) || IsEqualGUID( riid, &IID_IDXGIObject )
            || IsEqualGUID( riid, &IID_IDXGIDevice1 ) || IsEqualGUID( riid, &IID_IDXGIDevice2 )
            || IsEqualGUID( riid, &IID_IDXGIDevice3 ))
    {
        ID3D11Device_AddRef( iface );
        *object = &device->IDXGIDevice_iface;
        return S_OK;
    }
    if (IsEqualGUID( riid, &IID_ID3D11Multithread ))
    {
        ID3D11Device_AddRef( iface );
        *object = &device->ID3D11Multithread_iface;
        return S_OK;
    }
    FIXME( "unsupported riid %s (thin proxy exposes ID3D11Device + FE/DXGI facets).\n", debugstr_guid(riid) );
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d11thin_device_AddRef( ID3D11Device *iface )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    ULONG refcount = InterlockedIncrement( &device->refcount );
    TRACE( "%p increasing refcount to %lu.\n", device, (unsigned long)refcount );
    return refcount;
}

static ULONG STDMETHODCALLTYPE d11thin_device_Release( ID3D11Device *iface )
{
    return d11thin_device_release( impl_from_ID3D11Device( iface ) );
}

static ULONG d11thin_device_release( struct d11thin_device *device )
{
    ULONG refcount = InterlockedDecrement( &device->refcount );
    TRACE( "%p decreasing refcount to %lu.\n", device, (unsigned long)refcount );
    if (!refcount)
    {
        UINT64 shared_device_id = (UINT64)device->shared_device_id;
        if (shared_device_id)
        {
            SERVER_START_REQ( igamecx_shared_device_unregister )
            {
                req->device_id = shared_device_id;
                wine_server_call( req );
            }
            SERVER_END_REQ;
        }
        d11thin_private_clear( &device->private_data );
        d11thin_context_destroy( device->immediate_context );
        free( device->video );
        free( device->video_context );
        if (device->fe_queue)
            ID3D12CommandQueue_Release( device->fe_queue );
        if (device->wrapdev_handle)
            d11thin_release_handle( device->wrapdev_handle );
        if (device->flush_fence)
            d11thin_release_handle( device->flush_fence );
        if (device->adapter)
            IDXGIAdapter_Release( device->adapter );
        d11thin_release_handle( device->handle );
        if (device->device12) ID3D12Device_Release( device->device12 );
        free( device );
        d11thin_native_release( 0 );
        d11thin_p6156_report( "device released" );
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE d11thin_device_GetPrivateData( ID3D11Device *iface, REFGUID guid, UINT *size, void *data )
{
    return d11thin_private_get( &impl_from_ID3D11Device( iface )->private_data, guid, size, data );
}

static HRESULT STDMETHODCALLTYPE d11thin_device_SetPrivateData( ID3D11Device *iface, REFGUID guid, UINT size, const void *data )
{
    return d11thin_private_set( &impl_from_ID3D11Device( iface )->private_data, guid, size, data, NULL );
}

static HRESULT STDMETHODCALLTYPE d11thin_device_SetPrivateDataInterface( ID3D11Device *iface, REFGUID guid, const IUnknown *object )
{
    return d11thin_private_set_interface( &impl_from_ID3D11Device( iface )->private_data, guid, object );
}

static UINT STDMETHODCALLTYPE d11thin_device_GetCreationFlags( ID3D11Device *iface )
{
    return impl_from_ID3D11Device( iface )->creation_flags;
}

static HRESULT STDMETHODCALLTYPE d11thin_device_SetExceptionMode( ID3D11Device *iface, UINT flags )
{
    return flags ? E_INVALIDARG : S_OK;
}

static UINT STDMETHODCALLTYPE d11thin_device_GetExceptionMode( ID3D11Device *iface )
{
    return 0;
}

static HRESULT STDMETHODCALLTYPE d11thin_device_CreateCounter( ID3D11Device *iface, const D3D11_COUNTER_DESC *desc,
        ID3D11Counter **counter )
{
    if (counter) *counter = NULL;
    return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE d11thin_device_CreateClassLinkage( ID3D11Device *iface, ID3D11ClassLinkage **linkage )
{
    if (!linkage) return E_INVALIDARG;
    return d11thin_child_return( sizeof(struct d11thin_linkage), &d11thin_linkage_vtbl, 0,
            impl_from_ID3D11Device( iface ), (void **)linkage );
}

static HRESULT STDMETHODCALLTYPE d11thin_linkage_GetClassInstance( ID3D11ClassLinkage *iface, const char *name,
        UINT index, ID3D11ClassInstance **instance )
{
    WARN( "no shader with an instance %s.\n", debugstr_a(name) );
    if (instance) *instance = NULL;
    return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE d11thin_linkage_CreateClassInstance( ID3D11ClassLinkage *iface, const char *type,
        UINT cb_offset, UINT cv_offset, UINT texture_offset, UINT sampler_offset, ID3D11ClassInstance **instance )
{
    WARN( "no shader with a class %s.\n", debugstr_a(type) );
    if (instance) *instance = NULL;
    return E_INVALIDARG;
}

static void STDMETHODCALLTYPE d11thin_device_GetImmediateContext( ID3D11Device *iface,
        ID3D11DeviceContext **immediate_context )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );

    TRACE( "iface %p, immediate_context %p.\n", iface, immediate_context );

    if (!immediate_context) return;
    *immediate_context = &device->immediate_context->ID3D11DeviceContext_iface;
    ID3D11DeviceContext_AddRef( *immediate_context );
}

static void STDMETHODCALLTYPE d11thin_context_GetDevice( ID3D11DeviceContext *iface,
        ID3D11Device **device_out )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );

    TRACE( "iface %p, device %p.\n", iface, device_out );

    if (!device_out) return;
    *device_out = &ctx->device->ID3D11Device_iface;
    ID3D11Device_AddRef( *device_out );
}

static D3D_FEATURE_LEVEL STDMETHODCALLTYPE d11thin_device_GetFeatureLevel( ID3D11Device *iface )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    TRACE( "iface %p -> feature_level %#x.\n", iface, device->feature_level );
    return device->feature_level;
}

static HRESULT STDMETHODCALLTYPE d11thin_device_GetDeviceRemovedReason( ID3D11Device *iface )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_removed_reason_params params;

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.hr = (UINT32)DXGI_ERROR_DEVICE_REMOVED;
    if (FE11_CALL( device_get_removed_reason, &params )) return DXGI_ERROR_DEVICE_REMOVED;
    TRACE( "iface %p -> removed_reason %#x.\n", iface, (unsigned int)params.hr );
    return (HRESULT)params.hr;
}

#define D11THIN_CHILD_COMMON( tag, IFACE )                                                  \
static ULONG STDMETHODCALLTYPE d11thin_##tag##_AddRef( IFACE *iface )                      \
{ return d11thin_child_addref( &impl_from_##IFACE( iface )->child ); }                     \
static ULONG STDMETHODCALLTYPE d11thin_##tag##_Release( IFACE *iface )                     \
{ return d11thin_child_release( &impl_from_##IFACE( iface )->child ); }                    \
static void STDMETHODCALLTYPE d11thin_##tag##_GetDevice( IFACE *iface, ID3D11Device **device ) \
{                                                                                          \
    if (!device) return;                                                                   \
    *device = &impl_from_##IFACE( iface )->child.device->ID3D11Device_iface;                \
    ID3D11Device_AddRef( *device );                                                         \
}                                                                                          \
static HRESULT STDMETHODCALLTYPE d11thin_##tag##_GetPrivateData( IFACE *iface,              \
        REFGUID guid, UINT *size, void *data )                                             \
{ return d11thin_private_get( &impl_from_##IFACE( iface )->child.private_data, guid, size, data ); } \
static HRESULT STDMETHODCALLTYPE d11thin_##tag##_SetPrivateData( IFACE *iface,              \
        REFGUID guid, UINT size, const void *data )                                        \
{ return d11thin_private_set( &impl_from_##IFACE( iface )->child.private_data, guid, size, data, NULL ); } \
static HRESULT STDMETHODCALLTYPE d11thin_##tag##_SetPrivateDataInterface( IFACE *iface,     \
        REFGUID guid, const IUnknown *object )                                             \
{ return d11thin_private_set_interface( &impl_from_##IFACE( iface )->child.private_data, guid, object ); }

static BOOL d11thin_d3d10_query( struct d11thin_child *child, enum d3d10on11_kind kind, REFIID riid, void **object )
{
    const void *vtbl;

    if (!child->device->d3d10.vtbl || !(vtbl = d3d10on11_face( kind, riid ))) return FALSE;
    child->d3d10_vtbl = vtbl;
    d11thin_child_addref( child );
    *object = (void *)&child->d3d10_vtbl;
    return TRUE;
}

#define D11THIN_CHILD_METHODS( tag, IFACE, BASES )                                          \
D11THIN_CHILD_COMMON( tag, IFACE )                                                          \
static HRESULT STDMETHODCALLTYPE d11thin_##tag##_QueryInterface( IFACE *iface,             \
        REFIID riid, void **object )                                                       \
{                                                                                          \
    if (!object) return E_POINTER;                                                          \
    if (IsEqualGUID( riid, &IID_##IFACE ) BASES                                             \
            || IsEqualGUID( riid, &IID_ID3D11DeviceChild ) || IsEqualGUID( riid, &IID_IUnknown )) \
    {                                                                                      \
        d11thin_##tag##_AddRef( iface );                                                    \
        *object = iface;                                                                    \
        return S_OK;                                                                        \
    }                                                                                      \
    if (d11thin_d3d10_query( &impl_from_##IFACE( iface )->child, D3D10ON11_##tag, riid, object )) return S_OK;\
    FIXME( "%p unsupported riid %s.\n", iface, debugstr_guid(riid) );                       \
    *object = NULL;                                                                         \
    return E_NOINTERFACE;                                                                   \
}

#define D11THIN_RESOURCE_METHODS( tag, IFACE )                                              \
static void STDMETHODCALLTYPE d11thin_##tag##_SetEvictionPriority( IFACE *iface, UINT priority ) \
{ impl_from_##IFACE( iface )->child.eviction_priority = priority; }                         \
static UINT STDMETHODCALLTYPE d11thin_##tag##_GetEvictionPriority( IFACE *iface )           \
{ return impl_from_##IFACE( iface )->child.eviction_priority; }

#define OR_IID( IFACE ) || IsEqualGUID( riid, &IID_##IFACE )

D11THIN_CHILD_COMMON( texture, ID3D11Texture2D )
D11THIN_CHILD_METHODS( tex1d, ID3D11Texture1D, OR_IID( ID3D11Resource ) )
D11THIN_CHILD_METHODS( tex3d, ID3D11Texture3D, OR_IID( ID3D11Resource ) OR_IID( ID3D11Texture3D1 ) )
D11THIN_CHILD_METHODS( buffer, ID3D11Buffer, OR_IID( ID3D11Resource ) )
D11THIN_RESOURCE_METHODS( texture, ID3D11Texture2D )
D11THIN_RESOURCE_METHODS( tex1d, ID3D11Texture1D )
D11THIN_RESOURCE_METHODS( tex3d, ID3D11Texture3D )
D11THIN_RESOURCE_METHODS( buffer, ID3D11Buffer )
D11THIN_CHILD_METHODS( rtv, ID3D11RenderTargetView, OR_IID( ID3D11View ) OR_IID( ID3D11RenderTargetView1 ) )
D11THIN_CHILD_METHODS( srv, ID3D11ShaderResourceView, OR_IID( ID3D11View ) OR_IID( ID3D11ShaderResourceView1 ) )
D11THIN_CHILD_METHODS( dsv, ID3D11DepthStencilView, OR_IID( ID3D11View ) )
D11THIN_CHILD_METHODS( uav, ID3D11UnorderedAccessView, OR_IID( ID3D11View ) OR_IID( ID3D11UnorderedAccessView1 ) )
D11THIN_CHILD_METHODS( vs, ID3D11VertexShader, )
D11THIN_CHILD_METHODS( ps, ID3D11PixelShader, )
D11THIN_CHILD_METHODS( gs, ID3D11GeometryShader, )
D11THIN_CHILD_METHODS( hs, ID3D11HullShader, )
D11THIN_CHILD_METHODS( ds, ID3D11DomainShader, )
D11THIN_CHILD_METHODS( cs, ID3D11ComputeShader, )
D11THIN_CHILD_METHODS( il, ID3D11InputLayout, )
D11THIN_CHILD_METHODS( sampler, ID3D11SamplerState, )
D11THIN_CHILD_METHODS( rs, ID3D11RasterizerState, OR_IID( ID3D11RasterizerState1 ) OR_IID( ID3D11RasterizerState2 ) )
D11THIN_CHILD_METHODS( dss, ID3D11DepthStencilState, )
D11THIN_CHILD_METHODS( bs, ID3D11BlendState, OR_IID( ID3D11BlendState1 ) )
D11THIN_CHILD_METHODS( query, ID3D11Query, OR_IID( ID3D11Asynchronous ) OR_IID( ID3D11Query1 ) )
D11THIN_CHILD_METHODS( predicate, ID3D11Predicate, OR_IID( ID3D11Asynchronous ) OR_IID( ID3D11Query ) )
D11THIN_CHILD_METHODS( cmdlist, ID3D11CommandList, )
D11THIN_CHILD_METHODS( ctxstate, ID3DDeviceContextState, )
D11THIN_CHILD_METHODS( fence, ID3D11Fence, )
D11THIN_CHILD_METHODS( linkage, ID3D11ClassLinkage, )

static void d11thin_texture_destroy( struct d11thin_child *child )
{
    struct d11thin_texture *tex = (struct d11thin_texture *)child;
    igx_texcensus_forget( tex->census );
    free( tex->census );
    if (tex->gdi_dc)
    {
        HBITMAP bitmap = GetCurrentObject( tex->gdi_dc, OBJ_BITMAP );
        DeleteDC( tex->gdi_dc );
        DeleteObject( bitmap );
    }
}

static struct d11thin_texture *d11thin_texture_new( struct d11thin_device *device, UINT64 handle )
{
    struct d11thin_texture *tex;

    if (!(tex = d11thin_child_new( sizeof(*tex), &d11thin_texture1_vtbl, handle, device, NULL ))) return NULL;
    tex->IDXGIResource_iface.lpVtbl = (const IDXGIResourceVtbl *)&d11thin_dxgi_resource_vtbl;
    tex->IDXGIKeyedMutex_iface.lpVtbl = &d11thin_keyed_vtbl;
    tex->IDXGISurface_iface.lpVtbl = &d11thin_surface_vtbl;
    tex->child.destroy = d11thin_texture_destroy;
    return tex;
}

static HRESULT STDMETHODCALLTYPE d11thin_texture_QueryInterface( ID3D11Texture2D *iface,
        REFIID riid, void **object )
{
    struct d11thin_texture *tex = impl_from_ID3D11Texture2D( iface );

    TRACE( "iface %p, riid %s, object %p.\n", iface, debugstr_guid(riid), object );
    if (!object) return E_POINTER;
    *object = NULL;
    if (d11thin_d3d10_query( &tex->child, D3D10ON11_texture, riid, object )) return S_OK;
    if (IsEqualGUID( riid, &IID_ID3D11Texture2D )
            || IsEqualGUID( riid, &IID_ID3D11Texture2D1 )
            || IsEqualGUID( riid, &IID_ID3D11Resource )
            || IsEqualGUID( riid, &IID_ID3D11DeviceChild )
            || IsEqualGUID( riid, &IID_IUnknown ))
        *object = iface;
    else if (IsEqualGUID( riid, &IID_IDXGIResource ) || IsEqualGUID( riid, &IID_IDXGIResource1 )
            || IsEqualGUID( riid, &IID_IDXGIDeviceSubObject )
            || IsEqualGUID( riid, &IID_IDXGIObject ))
        *object = &tex->IDXGIResource_iface;
    else if (IsEqualGUID( riid, &IID_IDXGIKeyedMutex ))
    {
        if (tex->shared_misc_flags == D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) *object = &tex->IDXGIKeyedMutex_iface;
    }
    else if (IsEqualGUID( riid, &IID_IDXGISurface ) || IsEqualGUID( riid, &IID_IDXGISurface1 ))
    {
        D3D11_TEXTURE2D_DESC desc = {0};
        ID3D11Texture2D_GetDesc( iface, &desc );
        if (desc.MipLevels == 1 && desc.ArraySize == 1) *object = &tex->IDXGISurface_iface;
    }
    if (!*object)
    {
        FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
        return E_NOINTERFACE;
    }
    ID3D11Texture2D_AddRef( iface );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_QueryInterface( IDXGIResource *iface,
        REFIID riid, void **object )
{
    struct d11thin_texture *tex = impl_from_IDXGIResource( iface );
    return d11thin_texture_QueryInterface( &tex->ID3D11Texture2D_iface, riid, object );
}

static ULONG STDMETHODCALLTYPE d11thin_dxgi_resource_AddRef( IDXGIResource *iface )
{
    struct d11thin_texture *tex = impl_from_IDXGIResource( iface );
    return d11thin_texture_AddRef( &tex->ID3D11Texture2D_iface );
}

static ULONG STDMETHODCALLTYPE d11thin_dxgi_resource_Release( IDXGIResource *iface )
{
    struct d11thin_texture *tex = impl_from_IDXGIResource( iface );
    return d11thin_texture_Release( &tex->ID3D11Texture2D_iface );
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_SetPrivateData( IDXGIResource *iface,
        REFGUID guid, UINT size, const void *data )
{
    return d11thin_private_set( &impl_from_IDXGIResource( iface )->child.private_data, guid, size, data, NULL );
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_SetPrivateDataInterface( IDXGIResource *iface,
        REFGUID guid, const IUnknown *object )
{
    return d11thin_private_set_interface( &impl_from_IDXGIResource( iface )->child.private_data, guid, object );
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_GetPrivateData( IDXGIResource *iface,
        REFGUID guid, UINT *size, void *data )
{
    return d11thin_private_get( &impl_from_IDXGIResource( iface )->child.private_data, guid, size, data );
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_GetDevice( IDXGIResource *iface,
        REFIID riid, void **object )
{
    struct d11thin_texture *tex = impl_from_IDXGIResource( iface );
    if (!object) return E_POINTER;
    return ID3D11Device_QueryInterface( &tex->child.device->ID3D11Device_iface, riid, object );
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_GetParent( IDXGIResource *iface,
        REFIID riid, void **object )
{
    return d11thin_dxgi_resource_GetDevice( iface, riid, object );
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_GetSharedHandle( IDXGIResource *iface,
        HANDLE *handle )
{
    struct d11thin_texture *tex = impl_from_IDXGIResource( iface );
    if (!handle) return E_INVALIDARG;
    *handle = NULL;
    if (tex->shared_nt) return E_INVALIDARG;
    if (!tex->shared_token) return S_OK;
    *handle = (HANDLE)(ULONG_PTR)tex->shared_token;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_GetUsage( IDXGIResource *iface,
        DXGI_USAGE *usage )
{
    struct d11thin_texture *tex = impl_from_IDXGIResource( iface );
    struct fe11_get_desc_params params;
    D3D11_TEXTURE2D_DESC desc;
    if (!usage) return E_INVALIDARG;
    memset( &desc, 0, sizeof(desc) );
    params.resource = tex->child.handle;
    params.desc_ptr = (UINT64)(UINT_PTR)&desc;
    if (FE11_CALL( texture2d_get_desc, &params )) return E_FAIL;
    *usage = 0;
    if (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) *usage |= DXGI_USAGE_SHADER_INPUT;
    if (desc.BindFlags & D3D11_BIND_RENDER_TARGET) *usage |= DXGI_USAGE_RENDER_TARGET_OUTPUT;
    if (desc.BindFlags & D3D11_BIND_UNORDERED_ACCESS) *usage |= DXGI_USAGE_UNORDERED_ACCESS;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_SetEvictionPriority( IDXGIResource *iface,
        UINT priority )
{
    struct d11thin_texture *tex = impl_from_IDXGIResource( iface );
    d11thin_texture_SetEvictionPriority( &tex->ID3D11Texture2D_iface, priority );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_GetEvictionPriority( IDXGIResource *iface,
        UINT *priority )
{
    struct d11thin_texture *tex = impl_from_IDXGIResource( iface );
    if (!priority) return E_INVALIDARG;
    *priority = d11thin_texture_GetEvictionPriority( &tex->ID3D11Texture2D_iface );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_CreateSubresourceSurface( IDXGIResource1 *iface,
        UINT index, IDXGISurface2 **surface )
{
    FIXME( "iface %p, index %u: not supported.\n", iface, index );
    if (surface) *surface = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgi_resource_CreateSharedHandle( IDXGIResource1 *iface,
        const SECURITY_ATTRIBUTES *attributes, DWORD access, const WCHAR *name, HANDLE *handle )
{
    struct d11thin_texture *tex = impl_from_IDXGIResource( (IDXGIResource *)iface );
    UINT64 *data;
    HANDLE section;

    if (!handle) return E_INVALIDARG;
    *handle = NULL;
    if (!tex->shared_token || !tex->shared_nt) return E_INVALIDARG;
    if (!(section = CreateFileMappingW( INVALID_HANDLE_VALUE, (SECURITY_ATTRIBUTES *)attributes,
                                        PAGE_READWRITE, 0, sizeof(*data), name )))
        return HRESULT_FROM_WIN32( GetLastError() );
    if (name && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle( section );
        return DXGI_ERROR_NAME_ALREADY_EXISTS;
    }
    if (!(data = MapViewOfFile( section, FILE_MAP_WRITE, 0, 0, sizeof(*data) )))
    {
        CloseHandle( section );
        return E_OUTOFMEMORY;
    }
    *data = D11THIN_NT_SHARED_MAGIC | tex->shared_token;
    UnmapViewOfFile( data );
    *handle = section;
    return S_OK;
}

static const IDXGIResource1Vtbl d11thin_dxgi_resource_vtbl =
{
    (void *)d11thin_dxgi_resource_QueryInterface,
    (void *)d11thin_dxgi_resource_AddRef,
    (void *)d11thin_dxgi_resource_Release,
    (void *)d11thin_dxgi_resource_SetPrivateData,
    (void *)d11thin_dxgi_resource_SetPrivateDataInterface,
    (void *)d11thin_dxgi_resource_GetPrivateData,
    (void *)d11thin_dxgi_resource_GetParent,
    (void *)d11thin_dxgi_resource_GetDevice,
    (void *)d11thin_dxgi_resource_GetSharedHandle,
    (void *)d11thin_dxgi_resource_GetUsage,
    (void *)d11thin_dxgi_resource_SetEvictionPriority,
    (void *)d11thin_dxgi_resource_GetEvictionPriority,
    d11thin_dxgi_resource_CreateSubresourceSurface,
    d11thin_dxgi_resource_CreateSharedHandle,
};

static HRESULT STDMETHODCALLTYPE d11thin_keyed_QueryInterface( IDXGIKeyedMutex *iface,
        REFIID riid, void **object )
{
    struct d11thin_texture *tex = impl_from_IDXGIKeyedMutex( iface );
    return d11thin_texture_QueryInterface( &tex->ID3D11Texture2D_iface, riid, object );
}

static ULONG STDMETHODCALLTYPE d11thin_keyed_AddRef( IDXGIKeyedMutex *iface )
{
    struct d11thin_texture *tex = impl_from_IDXGIKeyedMutex( iface );
    return d11thin_texture_AddRef( &tex->ID3D11Texture2D_iface );
}

static ULONG STDMETHODCALLTYPE d11thin_keyed_Release( IDXGIKeyedMutex *iface )
{
    struct d11thin_texture *tex = impl_from_IDXGIKeyedMutex( iface );
    return d11thin_texture_Release( &tex->ID3D11Texture2D_iface );
}

static HRESULT STDMETHODCALLTYPE d11thin_keyed_SetPrivateData( IDXGIKeyedMutex *iface,
        REFGUID guid, UINT size, const void *data )
{
    struct d11thin_texture *tex = impl_from_IDXGIKeyedMutex( iface );
    return d11thin_dxgi_resource_SetPrivateData( &tex->IDXGIResource_iface, guid, size, data );
}

static HRESULT STDMETHODCALLTYPE d11thin_keyed_SetPrivateDataInterface( IDXGIKeyedMutex *iface,
        REFGUID guid, const IUnknown *object )
{
    struct d11thin_texture *tex = impl_from_IDXGIKeyedMutex( iface );
    return d11thin_dxgi_resource_SetPrivateDataInterface( &tex->IDXGIResource_iface, guid, object );
}

static HRESULT STDMETHODCALLTYPE d11thin_keyed_GetPrivateData( IDXGIKeyedMutex *iface,
        REFGUID guid, UINT *size, void *data )
{
    struct d11thin_texture *tex = impl_from_IDXGIKeyedMutex( iface );
    return d11thin_dxgi_resource_GetPrivateData( &tex->IDXGIResource_iface, guid, size, data );
}

static HRESULT STDMETHODCALLTYPE d11thin_keyed_GetParent( IDXGIKeyedMutex *iface,
        REFIID riid, void **object )
{
    struct d11thin_texture *tex = impl_from_IDXGIKeyedMutex( iface );
    return d11thin_dxgi_resource_GetParent( &tex->IDXGIResource_iface, riid, object );
}

static HRESULT STDMETHODCALLTYPE d11thin_keyed_GetDevice( IDXGIKeyedMutex *iface,
        REFIID riid, void **object )
{
    struct d11thin_texture *tex = impl_from_IDXGIKeyedMutex( iface );
    return d11thin_dxgi_resource_GetDevice( &tex->IDXGIResource_iface, riid, object );
}

static HRESULT STDMETHODCALLTYPE d11thin_keyed_AcquireSync( IDXGIKeyedMutex *iface,
        UINT64 key, DWORD milliseconds )
{
    struct d11thin_texture *tex = impl_from_IDXGIKeyedMutex( iface );
    obj_handle_t wait_handle = 0;
    unsigned int status;
    DWORD result;
    if (!tex->shared_view_handle) return E_FAIL;
    SERVER_START_REQ( igamecx_shared_keyed_wait )
    {
        req->view = tex->shared_view_handle;
        req->key = key;
        status = wine_server_call( req );
        if (!status) wait_handle = reply->wait_handle;
    }
    SERVER_END_REQ;
    if (status || !wait_handle) return E_FAIL;
    result = WaitForSingleObject( (HANDLE)(ULONG_PTR)wait_handle, milliseconds );
    CloseHandle( (HANDLE)(ULONG_PTR)wait_handle );
    if (result == WAIT_OBJECT_0) return S_OK;
    if (result == WAIT_TIMEOUT || result == WAIT_ABANDONED_0) return (HRESULT)result;
    return E_FAIL;
}

static HRESULT STDMETHODCALLTYPE d11thin_keyed_ReleaseSync( IDXGIKeyedMutex *iface, UINT64 key )
{
    struct d11thin_texture *tex = impl_from_IDXGIKeyedMutex( iface );
    struct fe11_shared_surface_release_keyed_params native = {0};
    UINT64 nonce = 0;
    unsigned int status;
    NTSTATUS call_status;
    HRESULT hr;
    if (!tex->shared_view_handle) return E_FAIL;
    SERVER_START_REQ( igamecx_shared_keyed_release_begin )
    {
        req->view = tex->shared_view_handle;
        req->key = key;
        status = wine_server_call( req );
        if (!status) nonce = reply->nonce;
    }
    SERVER_END_REQ;
    if (status || !nonce) return E_FAIL;

    native.device = tex->child.device->handle;
    native.texture = tex->child.handle;
    native.shared_token = tex->shared_token;
    native.hr = (UINT)E_FAIL;
    call_status = FE11_CALL( shared_surface_release_keyed, &native );
    hr = call_status ? E_FAIL : (HRESULT)native.hr;
    if (FAILED(hr))
    {
        goto abort;
    }
    SERVER_START_REQ( igamecx_shared_keyed_release_commit )
    {
        req->view = tex->shared_view_handle;
        req->nonce = nonce;
        status = wine_server_call( req );
    }
    SERVER_END_REQ;
    if (!status) return S_OK;
    hr = E_FAIL;
abort:
    SERVER_START_REQ( igamecx_shared_keyed_release_abort )
    {
        req->view = tex->shared_view_handle;
        req->nonce = nonce;
        wine_server_call( req );
    }
    SERVER_END_REQ;
    return hr;
}

static const IDXGIKeyedMutexVtbl d11thin_keyed_vtbl =
{
    d11thin_keyed_QueryInterface,
    d11thin_keyed_AddRef,
    d11thin_keyed_Release,
    d11thin_keyed_SetPrivateData,
    d11thin_keyed_SetPrivateDataInterface,
    d11thin_keyed_GetPrivateData,
    d11thin_keyed_GetParent,
    d11thin_keyed_GetDevice,
    d11thin_keyed_AcquireSync,
    d11thin_keyed_ReleaseSync,
};

static HRESULT STDMETHODCALLTYPE d11thin_surface_QueryInterface( IDXGISurface1 *iface, REFIID riid, void **object )
{ return ID3D11Texture2D_QueryInterface( &impl_from_IDXGISurface( iface )->ID3D11Texture2D_iface, riid, object ); }
static ULONG STDMETHODCALLTYPE d11thin_surface_AddRef( IDXGISurface1 *iface )
{ return d11thin_child_addref( &impl_from_IDXGISurface( iface )->child ); }
static ULONG STDMETHODCALLTYPE d11thin_surface_Release( IDXGISurface1 *iface )
{ return d11thin_child_release( &impl_from_IDXGISurface( iface )->child ); }
static HRESULT STDMETHODCALLTYPE d11thin_surface_SetPrivateData( IDXGISurface1 *iface, REFGUID guid, UINT size, const void *data )
{ return d11thin_private_set( &impl_from_IDXGISurface( iface )->child.private_data, guid, size, data, NULL ); }
static HRESULT STDMETHODCALLTYPE d11thin_surface_SetPrivateDataInterface( IDXGISurface1 *iface, REFGUID guid, const IUnknown *object )
{ return d11thin_private_set_interface( &impl_from_IDXGISurface( iface )->child.private_data, guid, object ); }
static HRESULT STDMETHODCALLTYPE d11thin_surface_GetPrivateData( IDXGISurface1 *iface, REFGUID guid, UINT *size, void *data )
{ return d11thin_private_get( &impl_from_IDXGISurface( iface )->child.private_data, guid, size, data ); }
static HRESULT STDMETHODCALLTYPE d11thin_surface_GetParent( IDXGISurface1 *iface, REFIID riid, void **object )
{ return d11thin_dxgi_resource_GetParent( &impl_from_IDXGISurface( iface )->IDXGIResource_iface, riid, object ); }
static HRESULT STDMETHODCALLTYPE d11thin_surface_GetDevice( IDXGISurface1 *iface, REFIID riid, void **object )
{ return d11thin_dxgi_resource_GetDevice( &impl_from_IDXGISurface( iface )->IDXGIResource_iface, riid, object ); }

static HRESULT STDMETHODCALLTYPE d11thin_surface_GetDesc( IDXGISurface1 *iface, DXGI_SURFACE_DESC *surface_desc )
{
    D3D11_TEXTURE2D_DESC desc = {0};

    if (!surface_desc) return E_INVALIDARG;
    ID3D11Texture2D_GetDesc( &impl_from_IDXGISurface( iface )->ID3D11Texture2D_iface, &desc );
    surface_desc->Width = desc.Width;
    surface_desc->Height = desc.Height;
    surface_desc->Format = desc.Format;
    surface_desc->SampleDesc = desc.SampleDesc;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_surface_Map( IDXGISurface1 *iface, DXGI_MAPPED_RECT *rect, UINT flags )
{
    struct d11thin_texture *tex = impl_from_IDXGISurface( iface );
    D3D11_MAPPED_SUBRESOURCE mapped = {0};
    D3D11_MAP type;
    HRESULT hr;

    if (!rect) return E_INVALIDARG;
    rect->pBits = NULL;
    rect->Pitch = 0;
    switch (flags)
    {
    case DXGI_MAP_READ:                     type = D3D11_MAP_READ; break;
    case DXGI_MAP_WRITE:                    type = D3D11_MAP_WRITE; break;
    case DXGI_MAP_READ | DXGI_MAP_WRITE:    type = D3D11_MAP_READ_WRITE; break;
    case DXGI_MAP_DISCARD:
    case DXGI_MAP_WRITE | DXGI_MAP_DISCARD: type = D3D11_MAP_WRITE_DISCARD; break;
    default:                                return E_INVALIDARG;
    }
    if (FAILED( hr = ID3D11DeviceContext_Map( &tex->child.device->immediate_context->ID3D11DeviceContext_iface,
            (ID3D11Resource *)&tex->ID3D11Texture2D_iface, 0, type, 0, &mapped ) )) return hr;
    rect->pBits = mapped.pData;
    rect->Pitch = mapped.RowPitch;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_surface_Unmap( IDXGISurface1 *iface )
{
    struct d11thin_texture *tex = impl_from_IDXGISurface( iface );
    ID3D11DeviceContext_Unmap( &tex->child.device->immediate_context->ID3D11DeviceContext_iface,
            (ID3D11Resource *)&tex->ID3D11Texture2D_iface, 0 );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_surface_GetDC( IDXGISurface1 *iface, BOOL discard, HDC *hdc )
{
    struct d11thin_texture *tex = impl_from_IDXGISurface( iface );
    ID3D11DeviceContext *context = &tex->child.device->immediate_context->ID3D11DeviceContext_iface;
    D3D11_TEXTURE2D_DESC desc = {0};
    HRESULT hr;
    UINT y;

    if (!hdc) return E_INVALIDARG;
    *hdc = NULL;
    if (!tex->gdi_compatible || tex->gdi_in_use) return DXGI_ERROR_INVALID_CALL;
    ID3D11Texture2D_GetDesc( &tex->ID3D11Texture2D_iface, &desc );
    if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
            && desc.Format != DXGI_FORMAT_B8G8R8A8_TYPELESS) return DXGI_ERROR_INVALID_CALL;
    if (!tex->gdi_dc)
    {
        BITMAPINFO info = { { sizeof(info.bmiHeader), desc.Width, -(LONG)desc.Height, 1, 32, BI_RGB } };
        HDC dc = CreateCompatibleDC( NULL );
        HBITMAP bitmap = dc ? CreateDIBSection( dc, &info, DIB_RGB_COLORS, &tex->gdi_bits, NULL, 0 ) : NULL;
        if (!bitmap)
        {
            if (dc) DeleteDC( dc );
            return E_OUTOFMEMORY;
        }
        DeleteObject( SelectObject( dc, bitmap ) );
        tex->gdi_dc = dc;
    }
    if (!discard)
    {
        D3D11_MAPPED_SUBRESOURCE mapped;
        ID3D11Texture2D *staging;

        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED( hr = ID3D11Device_CreateTexture2D( &tex->child.device->ID3D11Device_iface, &desc, NULL, &staging ) )) return hr;
        ID3D11DeviceContext_CopyResource( context, (ID3D11Resource *)staging, (ID3D11Resource *)&tex->ID3D11Texture2D_iface );
        if (SUCCEEDED( hr = ID3D11DeviceContext_Map( context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped ) ))
        {
            for (y = 0; y < desc.Height; y++)
                memcpy( (char *)tex->gdi_bits + y * desc.Width * 4, (char *)mapped.pData + y * mapped.RowPitch, desc.Width * 4 );
            ID3D11DeviceContext_Unmap( context, (ID3D11Resource *)staging, 0 );
        }
        ID3D11Texture2D_Release( staging );
        if (FAILED(hr)) return hr;
    }
    tex->gdi_in_use = TRUE;
    *hdc = tex->gdi_dc;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_surface_ReleaseDC( IDXGISurface1 *iface, RECT *dirty )
{
    struct d11thin_texture *tex = impl_from_IDXGISurface( iface );
    ID3D11DeviceContext *context = &tex->child.device->immediate_context->ID3D11DeviceContext_iface;
    D3D11_TEXTURE2D_DESC desc = {0};
    RECT rect;

    if (!tex->gdi_in_use) return DXGI_ERROR_INVALID_CALL;
    tex->gdi_in_use = FALSE;
    GdiFlush();
    ID3D11Texture2D_GetDesc( &tex->ID3D11Texture2D_iface, &desc );
    rect.left   = dirty ? max( dirty->left, 0 ) : 0;
    rect.top    = dirty ? max( dirty->top, 0 ) : 0;
    rect.right  = dirty ? min( dirty->right, (LONG)desc.Width ) : desc.Width;
    rect.bottom = dirty ? min( dirty->bottom, (LONG)desc.Height ) : desc.Height;
    if (rect.left < rect.right && rect.top < rect.bottom)
    {
        D3D11_BOX box = { rect.left, rect.top, 0, rect.right, rect.bottom, 1 };
        ID3D11DeviceContext_UpdateSubresource( context, (ID3D11Resource *)&tex->ID3D11Texture2D_iface, 0, &box,
                (char *)tex->gdi_bits + (rect.top * desc.Width + rect.left) * 4, desc.Width * 4, 0 );
    }
    return S_OK;
}

static const IDXGISurface1Vtbl d11thin_surface_vtbl =
{
    d11thin_surface_QueryInterface,
    d11thin_surface_AddRef,
    d11thin_surface_Release,
    d11thin_surface_SetPrivateData,
    d11thin_surface_SetPrivateDataInterface,
    d11thin_surface_GetPrivateData,
    d11thin_surface_GetParent,
    d11thin_surface_GetDevice,
    d11thin_surface_GetDesc,
    d11thin_surface_Map,
    d11thin_surface_Unmap,
    d11thin_surface_GetDC,
    d11thin_surface_ReleaseDC,
};

static HRESULT d11thin_created( NTSTATUS status, UINT hr, UINT64 handle, const char *what )
{
    if (status)
    {
        ERR( "%s dispatch failed, status %#lx.\n", what, (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)hr )) return (HRESULT)hr;
    return handle ? S_OK : E_FAIL;
}

#define D11THIN_VIEW_RETURN( tag, vtbl_tag, IFACE, resolve )                                \
{                                                                                          \
    struct d11thin_##tag *object;                                                           \
    if (!view)                                                                              \
    {                                                                                      \
        d11thin_release_handle( handle );                                                   \
        return S_FALSE;                                                                     \
    }                                                                                      \
    if (!(object = d11thin_child_new( sizeof(*object), &d11thin_##vtbl_tag##_vtbl, handle, device, resource ))) \
        return E_OUTOFMEMORY;                                                               \
    if (FAILED( hr = resolve( &object->desc, desc, resource ) ))                            \
    {                                                                                      \
        ERR( #IFACE ": the front end accepted a view that Wine's own view rules reject, "   \
             "hr %#lx (resource %p, desc %p).\n", (long)hr, resource, desc );               \
        d11thin_child_release( &object->child );                                            \
        return hr;                                                                          \
    }                                                                                      \
    *view = &object->IFACE##_iface;                                                         \
    return S_OK;                                                                            \
}

static void igx_texdump_note( const D3D11_TEXTURE2D_DESC *desc,
        const D3D11_SUBRESOURCE_DATA *initial_data )
{
    static const char *dir = NULL;
    static int enabled = -1, dumped = 0, cap = 0;
    static FILE *index = NULL;
    unsigned block_bytes = 0, blocks_x, blocks_y, row_bytes;
    char path[1024];
    const char *fmt_name;
    FILE *f;
    unsigned y;

    if (enabled < 0)
    {
        const char *n;
        dir = getenv( "IGAMECX_D3D11_TEXDUMP" );
        enabled = (dir && dir[0]) ? 1 : 0;
        n = getenv( "IGAMECX_D3D11_TEXDUMP_N" );
        cap = n ? atoi( n ) : 64;
        if (cap <= 0) cap = 64;
        if (enabled)
        {
            snprintf( path, sizeof(path), "%s/index.txt", dir );
            index = fopen( path, "w" );
            if (!index)
            {
                ERR_(winediag)( "iGameCX P6-190 TEXDUMP: cannot write %s -- dumping disabled\n", path );
                enabled = 0;
            }
        }
    }
    if (!enabled || !desc || !initial_data || dumped >= cap) return;

    switch (desc->Format)
    {
    case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB:
        block_bytes = 8; fmt_name = "BC1"; break;
    case DXGI_FORMAT_BC4_UNORM: block_bytes = 8; fmt_name = "BC4U"; break;
    case DXGI_FORMAT_BC4_SNORM: block_bytes = 8; fmt_name = "BC4S"; break;
    case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB:
        block_bytes = 16; fmt_name = "BC2"; break;
    case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB:
        block_bytes = 16; fmt_name = "BC3"; break;
    case DXGI_FORMAT_BC5_UNORM: block_bytes = 16; fmt_name = "BC5U"; break;
    case DXGI_FORMAT_BC5_SNORM: block_bytes = 16; fmt_name = "BC5S"; break;
    case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB:
        block_bytes = 16; fmt_name = "BC7"; break;
    default: return;
    }
    {
        static const char *want = NULL;
        static int want_read = 0;
        if (!want_read) { want = getenv( "IGAMECX_D3D11_TEXDUMP_FMT" ); want_read = 1; }
        if (want && want[0] && strcmp( want, fmt_name )) return;
    }
    if (!initial_data[0].pSysMem) return;
    if (desc->Width < 64 || desc->Height < 64) return;

    blocks_x = (desc->Width + 3) / 4;
    blocks_y = (desc->Height + 3) / 4;
    row_bytes = blocks_x * block_bytes;

    snprintf( path, sizeof(path), "%s/tex-%04d-%s-%ux%u.bcraw", dir, dumped,
              fmt_name, (unsigned)desc->Width, (unsigned)desc->Height );
    if (!(f = fopen( path, "wb" ))) return;
    for (y = 0; y < blocks_y; ++y)
        fwrite( (const char *)initial_data[0].pSysMem + (size_t)y * initial_data[0].SysMemPitch,
                1, row_bytes, f );
    fclose( f );
    fprintf( index, "%s %s %u %u %u\n", path + strlen( dir ) + 1, fmt_name,
             (unsigned)desc->Width, (unsigned)desc->Height, row_bytes );
    fflush( index );
    ++dumped;
    if (dumped == cap)
        ERR_(winediag)( "iGameCX P6-190 TEXDUMP: cap %d reached in %s\n", cap, dir );
}

enum igx_bcf
{
    IGX_BCF_BC1, IGX_BCF_BC2, IGX_BCF_BC3, IGX_BCF_BC7,
    IGX_BCF_BC4U, IGX_BCF_BC4S,
    IGX_BCF_BC5U, IGX_BCF_BC5S,
    IGX_BCF_BC6HU, IGX_BCF_BC6HS,
    IGX_BCF_BC4T, IGX_BCF_BC5T, IGX_BCF_BC6HT,
    IGX_BCF_COUNT
};

enum igx_backing { IGX_BACK_COLOUR = 0, IGX_BACK_R8, IGX_BACK_RG8, IGX_BACK_RGBA16F, IGX_BACK_REJECT };

static const struct { const char *name; unsigned block_bytes; int backing; } igx_bcf_traits[IGX_BCF_COUNT] =
{
    [IGX_BCF_BC1]   = { "BC1",   8,  IGX_BACK_COLOUR },
    [IGX_BCF_BC2]   = { "BC2",   16, IGX_BACK_COLOUR },
    [IGX_BCF_BC3]   = { "BC3",   16, IGX_BACK_COLOUR },
    [IGX_BCF_BC7]   = { "BC7",   16, IGX_BACK_COLOUR },
    [IGX_BCF_BC4U]  = { "BC4U",  8,  IGX_BACK_R8 },
    [IGX_BCF_BC4S]  = { "BC4S",  8,  IGX_BACK_R8 },
    [IGX_BCF_BC5U]  = { "BC5U",  16, IGX_BACK_RG8 },
    [IGX_BCF_BC5S]  = { "BC5S",  16, IGX_BACK_RG8 },
    [IGX_BCF_BC6HU] = { "BC6HU", 16, IGX_BACK_RGBA16F },
    [IGX_BCF_BC6HS] = { "BC6HS", 16, IGX_BACK_RGBA16F },
    [IGX_BCF_BC4T]  = { "BC4T",  8,  IGX_BACK_REJECT },
    [IGX_BCF_BC5T]  = { "BC5T",  16, IGX_BACK_REJECT },
    [IGX_BCF_BC6HT] = { "BC6HT", 16, IGX_BACK_REJECT },
};

static int igx_bcf_of( DXGI_FORMAT f )
{
    switch (f)
    {
    case DXGI_FORMAT_BC1_TYPELESS: case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB:
        return IGX_BCF_BC1;
    case DXGI_FORMAT_BC2_TYPELESS: case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB:
        return IGX_BCF_BC2;
    case DXGI_FORMAT_BC3_TYPELESS: case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB:
        return IGX_BCF_BC3;
    case DXGI_FORMAT_BC7_TYPELESS: case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB:
        return IGX_BCF_BC7;
    case DXGI_FORMAT_BC4_UNORM:   return IGX_BCF_BC4U;
    case DXGI_FORMAT_BC4_SNORM:   return IGX_BCF_BC4S;
    case DXGI_FORMAT_BC4_TYPELESS:return IGX_BCF_BC4T;
    case DXGI_FORMAT_BC5_UNORM:   return IGX_BCF_BC5U;
    case DXGI_FORMAT_BC5_SNORM:   return IGX_BCF_BC5S;
    case DXGI_FORMAT_BC5_TYPELESS:return IGX_BCF_BC5T;
    case DXGI_FORMAT_BC6H_UF16:   return IGX_BCF_BC6HU;
    case DXGI_FORMAT_BC6H_SF16:   return IGX_BCF_BC6HS;
    case DXGI_FORMAT_BC6H_TYPELESS:return IGX_BCF_BC6HT;
    default: return -1;
    }
}

static unsigned igx_bpp_of( DXGI_FORMAT f )
{
    switch (f)
    {
    case DXGI_FORMAT_R8_TYPELESS: case DXGI_FORMAT_R8_UNORM: case DXGI_FORMAT_R8_UINT:
    case DXGI_FORMAT_R8_SNORM: case DXGI_FORMAT_R8_SINT: case DXGI_FORMAT_A8_UNORM:
        return 8;
    case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_D16_UNORM:
    case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_R16_UINT: case DXGI_FORMAT_R16_SNORM:
    case DXGI_FORMAT_R16_SINT: case DXGI_FORMAT_R8G8_TYPELESS: case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R8G8_UINT: case DXGI_FORMAT_R8G8_SNORM: case DXGI_FORMAT_R8G8_SINT:
    case DXGI_FORMAT_B5G6R5_UNORM: case DXGI_FORMAT_B5G5R5A1_UNORM:
        return 16;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R16G16B16A16_UINT:
    case DXGI_FORMAT_R16G16B16A16_SNORM: case DXGI_FORMAT_R16G16B16A16_SINT:
    case DXGI_FORMAT_R32G32_TYPELESS: case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32G32_UINT: case DXGI_FORMAT_R32G32_SINT:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: case DXGI_FORMAT_R32G8X24_TYPELESS:
        return 64;
    case DXGI_FORMAT_R32G32B32A32_TYPELESS: case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_UINT: case DXGI_FORMAT_R32G32B32A32_SINT:
        return 128;
    case DXGI_FORMAT_R32G32B32_TYPELESS: case DXGI_FORMAT_R32G32B32_FLOAT:
    case DXGI_FORMAT_R32G32B32_UINT: case DXGI_FORMAT_R32G32B32_SINT:
        return 96;
    default: return 32;
    }
}

static unsigned igx_effective_mips( const D3D11_TEXTURE2D_DESC *desc )
{
    unsigned long long m;
    unsigned mips;
    if (desc->MipLevels) return desc->MipLevels;
    m = (desc->Width > desc->Height) ? desc->Width : desc->Height;
    mips = 1;
    while (m > 1) { m >>= 1; mips++; }
    return mips;
}

static unsigned long long igx_astc_chain_bytes( const D3D11_TEXTURE2D_DESC *desc,
        unsigned mips, unsigned bx, unsigned by )
{
    unsigned long long bytes = 0;
    unsigned i;
    for (i = 0; i < mips; i++)
    {
        unsigned long long w = desc->Width >> i, h = desc->Height >> i;
        if (!w) w = 1;
        if (!h) h = 1;
        bytes += ((w + bx - 1) / bx) * ((h + by - 1) / by) * 16ull;
    }
    return bytes * (desc->ArraySize ? desc->ArraySize : 1);
}

struct igx_texrec
{
    int fam;
    int bucket;
    unsigned counted;
    unsigned immutable;
    unsigned long long req;
    unsigned long long back;
    unsigned long long cf_astc4;
    unsigned long long cf_astc6;
};

static volatile LONG64 igx_cen_req[IGX_BCF_COUNT], igx_cen_back[IGX_BCF_COUNT];
static volatile LONG64 igx_cen_n[IGX_BCF_COUNT];
static volatile LONG64 igx_cen_cum_n[IGX_BCF_COUNT];
static volatile LONG64 igx_cen_imm_back[IGX_BCF_COUNT], igx_cen_imm_n[IGX_BCF_COUNT];
static volatile LONG64 igx_cen_cf4[IGX_BCF_COUNT], igx_cen_cf6[IGX_BCF_COUNT];
static volatile LONG64 igx_nonbc_req[4], igx_nonbc_n[4];
static volatile LONG64 igx_cen_live_total, igx_cen_peak_total, igx_cen_total_n;
static volatile LONG64 igx_blind_tex3d_n, igx_blind_tex3d_bytes;
static volatile LONG64 igx_blind_tex1d_n, igx_blind_tex1d_bytes;
static volatile LONG64 igx_blind_wrap_n;
void igx_census_blind_tex3d( unsigned w, unsigned h, unsigned d, unsigned mips, DXGI_FORMAT f );
void igx_census_blind_tex1d( unsigned w, unsigned mips, DXGI_FORMAT f );
void igx_census_blind_wrap( void );

static void igx_census_print(void)
{
#define IGX_MB(x) ((long long)((x) / (1024 * 1024)))
    LONG64 bc_req = 0, bc_back = 0, nonbc = 0, imm_back = 0, reject_req = 0;
    LONG64 cf4_bc5 = 0, cf6_bc5 = 0, bc5_back = 0, bc5_imm_back = 0;
    int f;
    char line[1024];
    size_t off = 0;

    for (f = 0; f < IGX_BCF_COUNT; f++)
    {
        bc_req += igx_cen_req[f];
        bc_back += igx_cen_back[f];
        imm_back += igx_cen_imm_back[f];
        if (igx_bcf_traits[f].backing == IGX_BACK_REJECT) reject_req += igx_cen_req[f];
        if (f == IGX_BCF_BC5U || f == IGX_BCF_BC5S)
        {
            cf4_bc5 += igx_cen_cf4[f];
            cf6_bc5 += igx_cen_cf6[f];
            bc5_back += igx_cen_back[f];
            bc5_imm_back += igx_cen_imm_back[f];
        }
    }
    for (f = 0; f < 4; f++) nonbc += igx_nonbc_req[f];

    for (f = 0; f < IGX_BCF_COUNT && off < sizeof(line) - 64; f++)
    {
        if (!igx_cen_n[f] && !igx_cen_cum_n[f]) continue;
        off += snprintf( line + off, sizeof(line) - off, "%s req=%lldMB back=%lldMB n=%lld(imm %lld) | ",
                         igx_bcf_traits[f].name, IGX_MB(igx_cen_req[f]), IGX_MB(igx_cen_back[f]),
                         (long long)igx_cen_n[f], (long long)igx_cen_imm_n[f] );
    }

    ERR( "iGameCX P6-190 TEXCENSUS2 live n=%lld  BC req=%lldMB -> backed=%lldMB  nonBC=%lldMB  "
         "LIVE-TOTAL=%lldMB PEAK=%lldMB\n",
         (long long)igx_cen_total_n, IGX_MB(bc_req), IGX_MB(bc_back), IGX_MB(nonbc),
         IGX_MB(igx_cen_live_total), IGX_MB(igx_cen_peak_total) );
    ERR( "iGameCX P6-190 TEXCENSUS2-BYFORMAT %s\n", line );
    ERR( "iGameCX P6-190 TEXCENSUS2-NONBC depth=%lldMB/%lld rt=%lldMB/%lld rgba=%lldMB/%lld other=%lldMB/%lld\n",
         IGX_MB(igx_nonbc_req[0]), (long long)igx_nonbc_n[0], IGX_MB(igx_nonbc_req[1]), (long long)igx_nonbc_n[1],
         IGX_MB(igx_nonbc_req[2]), (long long)igx_nonbc_n[2], IGX_MB(igx_nonbc_req[3]), (long long)igx_nonbc_n[3] );
    ERR( "iGameCX P6-190 TEXCENSUS2-BC5-COUNTERFACTUAL rg8_now=%lldMB (immutable %lldMB) "
         "astc4=%lldMB astc6_policy=%lldMB  D4=%lldMB D6=%lldMB D6inc=%lldMB  "
         "immutable_coverage=%lld%%\n",
         IGX_MB(bc5_back), IGX_MB(bc5_imm_back), IGX_MB(cf4_bc5), IGX_MB(cf6_bc5),
         IGX_MB(bc5_back - cf4_bc5), IGX_MB(bc5_back - cf6_bc5),
         IGX_MB(cf4_bc5 - cf6_bc5),
         (long long)(bc5_back ? bc5_imm_back * 100 / bc5_back : 0) );
    ERR( "iGameCX P6-190 TEXCENSUS2-BLIND (cumulative creates this census never counts) "
         "tex3d=%lldMB/%lld tex1d=%lldMB/%lld wrapped_swapchain_or_shared=%lld  "
         "(subtracting the FE live total from the backend's committed_texture is only "
         "meaningful once these are known to be small)\n",
         IGX_MB(igx_blind_tex3d_bytes), (long long)igx_blind_tex3d_n,
         IGX_MB(igx_blind_tex1d_bytes), (long long)igx_blind_tex1d_n,
         (long long)igx_blind_wrap_n );
    ERR( "iGameCX P6-190 TEXCENSUS2-CLOSURE bc_backed+nonbc=%lldMB  rejected_by_backend=%lldMB  "
         "immutable_share_of_backed=%lld%%  (compare LIVE-TOTAL against metalAlloc at the SAME "
         "checkpoint; the cumulative counters are NOT comparable to it)\n",
         IGX_MB(bc_back + nonbc), IGX_MB(reject_req),
         (long long)(bc_back ? imm_back * 100 / bc_back : 0) );
#undef IGX_MB
}

static void igx_texcensus_note( const D3D11_TEXTURE2D_DESC *desc, struct igx_texrec *rec )
{
    static int enabled = -1;
    static int astc6_pref = -1;
    unsigned long long arr, texels = 0, req = 0, back = 0;
    unsigned mips, i;
    int fam;

    if (enabled < 0)
    {
        const char *e = getenv( "IGAMECX_D3D11_TEXCENSUS" );
        enabled = (e && e[0] && e[0] != '0') ? 1 : 0;
    }
    if (astc6_pref < 0)
    {
        const char *e = getenv( "D12MT_ASTC_BLOCK" );
        astc6_pref = (e && !strcmp( e, "6x6" )) ? 1 : 0;
    }
    if (!enabled || !desc || !rec) return;

    mips = igx_effective_mips( desc );
    arr = desc->ArraySize ? desc->ArraySize : 1;
    fam = igx_bcf_of( desc->Format );

    for (i = 0; i < mips; i++)
    {
        unsigned long long w = desc->Width >> i, h = desc->Height >> i;
        if (!w) w = 1;
        if (!h) h = 1;
        texels += w * h;
        if (fam >= 0)
            req += ((w + 3) / 4) * ((h + 3) / 4) * igx_bcf_traits[fam].block_bytes;
        else
            req += w * h * igx_bpp_of( desc->Format ) / 8;
    }
    req *= arr;
    texels *= arr;
    if (desc->SampleDesc.Count > 1) { req *= desc->SampleDesc.Count; texels *= desc->SampleDesc.Count; }

    rec->fam = fam;
    rec->bucket = -1;
    rec->req = req;
    rec->cf_astc4 = rec->cf_astc6 = 0;

    if (fam < 0)
    {
        rec->back = req;
        if (desc->BindFlags & D3D11_BIND_DEPTH_STENCIL) rec->bucket = 0;
        else if (desc->BindFlags & D3D11_BIND_RENDER_TARGET) rec->bucket = 1;
        else if (igx_bpp_of( desc->Format ) == 32) rec->bucket = 2;
        else rec->bucket = 3;
        InterlockedExchangeAdd64( &igx_nonbc_req[rec->bucket], (LONG64)req );
        InterlockedExchangeAdd64( &igx_nonbc_n[rec->bucket], 1 );
    }
    else
    {
        switch (igx_bcf_traits[fam].backing)
        {
        case IGX_BACK_COLOUR:
            if (texels * 3ull >= 4096ull)
            {
                unsigned use6 = astc6_pref && desc->Usage == D3D11_USAGE_IMMUTABLE
                        && desc->Width >= 256 && desc->Height >= 256;
                back = igx_astc_chain_bytes( desc, mips, use6 ? 6 : 4, use6 ? 6 : 4 );
            }
            else back = texels * 4ull;
            break;
        case IGX_BACK_R8:      back = texels * 1ull; break;
        case IGX_BACK_RG8:     back = texels * 2ull; break;
        case IGX_BACK_RGBA16F: back = texels * 8ull; break;
        case IGX_BACK_REJECT:  back = 0; break;
        }
        rec->back = back;
        if (fam == IGX_BCF_BC5U || fam == IGX_BCF_BC5S)
        {
            rec->cf_astc4 = igx_astc_chain_bytes( desc, mips, 4, 4 );
            if (desc->Usage == D3D11_USAGE_IMMUTABLE && desc->Width >= 256 && desc->Height >= 256)
                rec->cf_astc6 = igx_astc_chain_bytes( desc, mips, 6, 6 );
            else
                rec->cf_astc6 = rec->cf_astc4;
            InterlockedExchangeAdd64( &igx_cen_cf4[fam], (LONG64)rec->cf_astc4 );
            InterlockedExchangeAdd64( &igx_cen_cf6[fam], (LONG64)rec->cf_astc6 );
        }
        InterlockedExchangeAdd64( &igx_cen_req[fam], (LONG64)req );
        InterlockedExchangeAdd64( &igx_cen_back[fam], (LONG64)back );
        InterlockedExchangeAdd64( &igx_cen_n[fam], 1 );
        InterlockedExchangeAdd64( &igx_cen_cum_n[fam], 1 );
        if (desc->Usage == D3D11_USAGE_IMMUTABLE)
        {
            rec->immutable = 1;
            InterlockedExchangeAdd64( &igx_cen_imm_back[fam], (LONG64)back );
            InterlockedExchangeAdd64( &igx_cen_imm_n[fam], 1 );
        }
    }
    rec->counted = 1;

    {
        LONG64 live = InterlockedExchangeAdd64( &igx_cen_live_total, (LONG64)rec->back ) + (LONG64)rec->back;
        LONG64 peak = igx_cen_peak_total;
        while (live > peak)
        {
            LONG64 seen = InterlockedCompareExchange64( &igx_cen_peak_total, live, peak );
            if (seen == peak) break;
            peak = seen;
        }
    }
    if (InterlockedExchangeAdd64( &igx_cen_total_n, 1 ) % 256 == 0)
        igx_census_print();
}

static void igx_texcensus_forget( struct igx_texrec *rec )
{
    int fam;
    if (!rec || !rec->counted) return;
    rec->counted = 0;
    fam = rec->fam;
    if (fam < 0)
    {
        if (rec->bucket >= 0)
        {
            InterlockedExchangeAdd64( &igx_nonbc_req[rec->bucket], -(LONG64)rec->req );
            InterlockedExchangeAdd64( &igx_nonbc_n[rec->bucket], -1 );
        }
    }
    else
    {
        InterlockedExchangeAdd64( &igx_cen_req[fam], -(LONG64)rec->req );
        InterlockedExchangeAdd64( &igx_cen_back[fam], -(LONG64)rec->back );
        InterlockedExchangeAdd64( &igx_cen_n[fam], -1 );
        if (rec->cf_astc4) InterlockedExchangeAdd64( &igx_cen_cf4[fam], -(LONG64)rec->cf_astc4 );
        if (rec->cf_astc6) InterlockedExchangeAdd64( &igx_cen_cf6[fam], -(LONG64)rec->cf_astc6 );
        if (rec->immutable)
        {
            InterlockedExchangeAdd64( &igx_cen_imm_back[fam], -(LONG64)rec->back );
            InterlockedExchangeAdd64( &igx_cen_imm_n[fam], -1 );
        }
    }
    InterlockedExchangeAdd64( &igx_cen_live_total, -(LONG64)rec->back );
    InterlockedExchangeAdd64( &igx_cen_total_n, -1 );
}

void igx_census_blind_tex3d( unsigned w, unsigned h, unsigned d, unsigned mips, DXGI_FORMAT f )
{
    unsigned long long bytes = 0;
    unsigned i;
    if (!mips) { unsigned long long m = w > h ? w : h; if (d > m) m = d; mips = 1; while (m > 1) { m >>= 1; mips++; } }
    for (i = 0; i < mips; i++)
    {
        unsigned long long mw = w >> i, mh = h >> i, md = d >> i;
        if (!mw) mw = 1;
        if (!mh) mh = 1;
        if (!md) md = 1;
        bytes += mw * mh * md * igx_bpp_of( f ) / 8;
    }
    InterlockedExchangeAdd64( &igx_blind_tex3d_bytes, (LONG64)bytes );
    InterlockedExchangeAdd64( &igx_blind_tex3d_n, 1 );
}

void igx_census_blind_tex1d( unsigned w, unsigned mips, DXGI_FORMAT f )
{
    unsigned long long bytes = 0;
    unsigned i;
    if (!mips) { unsigned long long m = w; mips = 1; while (m > 1) { m >>= 1; mips++; } }
    for (i = 0; i < mips; i++)
    {
        unsigned long long mw = w >> i;
        if (!mw) mw = 1;
        bytes += mw * igx_bpp_of( f ) / 8;
    }
    InterlockedExchangeAdd64( &igx_blind_tex1d_bytes, (LONG64)bytes );
    InterlockedExchangeAdd64( &igx_blind_tex1d_n, 1 );
}

void igx_census_blind_wrap( void ) { InterlockedExchangeAdd64( &igx_blind_wrap_n, 1 ); }


static HRESULT STDMETHODCALLTYPE d11thin_device_CreateTexture2D( ID3D11Device *iface,
        const D3D11_TEXTURE2D_DESC *desc, const D3D11_SUBRESOURCE_DATA *initial_data,
        ID3D11Texture2D **texture )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_create_texture2d_params params;
    struct d11thin_texture *object;
    NTSTATUS status;
    HRESULT hr;

    TRACE( "iface %p, desc %p, initial_data %p, texture %p.\n", iface, desc, initial_data, texture );

    if (texture) *texture = NULL;
    if (!desc) return E_INVALIDARG;

    if (desc->MiscFlags & (D3D11_RESOURCE_MISC_SHARED
            | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX))
    {
        UINT token;
        if (!desc->Width || desc->Width > 16384
                || !desc->Height || desc->Height > 16384
                || desc->MipLevels != 1 || desc->ArraySize != 1
                || !d11thin_shared_format( desc->Format )
                || desc->SampleDesc.Count != 1 || desc->SampleDesc.Quality
                || desc->Usage != D3D11_USAGE_DEFAULT
                || !(desc->BindFlags & (D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET))
                || (desc->BindFlags & ~(D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET))
                || desc->CPUAccessFlags
                || ((desc->MiscFlags & ~D3D11_RESOURCE_MISC_SHARED_NTHANDLE) != D3D11_RESOURCE_MISC_SHARED
                    && (desc->MiscFlags & ~D3D11_RESOURCE_MISC_SHARED_NTHANDLE) != D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX))
        {
            return E_NOTIMPL;
        }
        if (initial_data && (!initial_data->pSysMem
                || initial_data->SysMemPitch < desc->Width
                        * (desc->Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8u : 4u)))
        {
            return E_INVALIDARG;
        }
        if (!texture) return S_FALSE;
        {
            HRESULT hr = d11thin_create_shared_texture( iface, 0, desc->Format, desc->Width, desc->Height,
                                              desc->MiscFlags & ~D3D11_RESOURCE_MISC_SHARED_NTHANDLE, initial_data, &token, texture );
            if (SUCCEEDED(hr) && (desc->MiscFlags & D3D11_RESOURCE_MISC_SHARED_NTHANDLE))
                impl_from_ID3D11Texture2D( *texture )->shared_nt = TRUE;
            return hr;
        }
    }

    if ((desc->MiscFlags & D3D11_RESOURCE_MISC_GDI_COMPATIBLE)
            && ((desc->Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc->Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
                && desc->Format != DXGI_FORMAT_B8G8R8A8_TYPELESS) || desc->MipLevels != 1 || desc->ArraySize != 1
                || desc->SampleDesc.Count != 1 || desc->Usage != D3D11_USAGE_DEFAULT || desc->CPUAccessFlags
                || !(desc->BindFlags & D3D11_BIND_RENDER_TARGET))) return E_INVALIDARG;

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.width = desc->Width;
    params.height = desc->Height;
    params.mip_levels = desc->MipLevels;
    params.array_size = desc->ArraySize;
    params.format = desc->Format;
    params.sample_count = desc->SampleDesc.Count;
    params.sample_quality = desc->SampleDesc.Quality;
    params.usage = desc->Usage;
    params.bind_flags = desc->BindFlags;
    params.cpu_access_flags = desc->CPUAccessFlags;
    params.misc_flags = desc->MiscFlags & ~D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
    if (initial_data)
    {
        UINT mips = desc->MipLevels ? desc->MipLevels : 1;
        params.subresource_count = mips * (desc->ArraySize ? desc->ArraySize : 1);
        params.initial_data_ptr = (UINT64)(UINT_PTR)initial_data;
    }
    params.hr = (UINT32)E_FAIL;

    status = FE11_CALL( device_create_texture2d, &params );
    if (FAILED( hr = d11thin_created( status, params.hr, params.texture, "CreateTexture2D" ) )) return hr;
    if (!texture) { d11thin_release_handle( params.texture ); return S_FALSE; }
    if (!(object = d11thin_texture_new( device, params.texture ))) return E_OUTOFMEMORY;
    object->gdi_compatible = !!(desc->MiscFlags & D3D11_RESOURCE_MISC_GDI_COMPATIBLE);
    *texture = &object->ID3D11Texture2D_iface;
    if ((object->census = calloc( 1, sizeof(*object->census) )))
        igx_texcensus_note( desc, object->census );
    igx_texdump_note( desc, initial_data );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_device_OpenSharedResource( ID3D11Device *iface,
        HANDLE handle, REFIID riid, void **resource )
{
    ID3D11Texture2D *texture;
    UINT token, returned_token;
    HRESULT hr;

    if (!resource) return E_INVALIDARG;
    *resource = NULL;
    if (!riid) return E_INVALIDARG;
    if ((UINT64)(UINT_PTR)handle > 0xffffffffu) return E_INVALIDARG;
    token = (UINT)(UINT_PTR)handle;
    if (!token) return E_INVALIDARG;
    if (!IsEqualGUID( riid, &IID_IUnknown ) && !IsEqualGUID( riid, &IID_ID3D11DeviceChild )
            && !IsEqualGUID( riid, &IID_ID3D11Resource )
            && !IsEqualGUID( riid, &IID_ID3D11Texture2D )
            && !IsEqualGUID( riid, &IID_IDXGIObject )
            && !IsEqualGUID( riid, &IID_IDXGIDeviceSubObject )
            && !IsEqualGUID( riid, &IID_IDXGIResource )
            && !IsEqualGUID( riid, &IID_IDXGIResource1 )
            && !IsEqualGUID( riid, &IID_IDXGIKeyedMutex )
            && !(impl_from_ID3D11Device( iface )->d3d10.vtbl
                 && d3d10on11_face( D3D10ON11_texture, riid ))) return E_NOINTERFACE;

    hr = d11thin_create_shared_texture( iface, token, 0, 0, 0, 0, NULL,
                                        &returned_token, &texture );
    if (FAILED(hr)) return hr;
    if (returned_token != token)
    {
        ID3D11Texture2D_Release( texture );
        return E_FAIL;
    }
    hr = ID3D11Texture2D_QueryInterface( texture, riid, resource );
    ID3D11Texture2D_Release( texture );
    return hr;
}

static HRESULT d11thin_open_nt_section( ID3D11Device *iface, HANDLE section, REFIID riid, void **resource )
{
    UINT64 *data, value;

    if (!(data = MapViewOfFile( section, FILE_MAP_READ, 0, 0, sizeof(*data) ))) return E_INVALIDARG;
    value = *data;
    UnmapViewOfFile( data );
    if ((value & ~(UINT64)0xffffffffu) != D11THIN_NT_SHARED_MAGIC) return E_INVALIDARG;
    return d11thin_device_OpenSharedResource( iface, (HANDLE)(ULONG_PTR)(value & 0xffffffffu), riid, resource );
}

static HRESULT STDMETHODCALLTYPE d11thin_device5_OpenSharedResource1( ID3D11Device5 *iface,
        HANDLE handle, REFIID riid, void **resource )
{
    if (!resource) return E_INVALIDARG;
    *resource = NULL;
    if (!handle || handle == INVALID_HANDLE_VALUE) return E_INVALIDARG;
    return d11thin_open_nt_section( (ID3D11Device *)iface, handle, riid, resource );
}

static HRESULT STDMETHODCALLTYPE d11thin_device5_OpenSharedResourceByName( ID3D11Device5 *iface,
        const WCHAR *name, DWORD access, REFIID riid, void **resource )
{
    HANDLE section;
    HRESULT hr;

    if (!resource) return E_INVALIDARG;
    *resource = NULL;
    if (!name) return E_INVALIDARG;
    if (!(section = OpenFileMappingW( FILE_MAP_READ, FALSE, name ))) return DXGI_ERROR_NOT_FOUND;
    hr = d11thin_open_nt_section( (ID3D11Device *)iface, section, riid, resource );
    CloseHandle( section );
    return hr;
}

static HRESULT STDMETHODCALLTYPE d11thin_device_CreateRenderTargetView( ID3D11Device *iface,
        ID3D11Resource *resource, const D3D11_RENDER_TARGET_VIEW_DESC *desc,
        ID3D11RenderTargetView **view )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_create_rtv_params params = {0};
    NTSTATUS status;
    UINT64 handle;
    HRESULT hr;

    TRACE( "iface %p, resource %p, desc %p, view %p.\n", iface, resource, desc, view );

    if (view) *view = NULL;
    if (!resource) return E_INVALIDARG;
    params.device = device->handle;
    params.resource = d11thin_handle( resource );
    params.has_desc = !!desc;
    params.desc_ptr = (UINT64)(UINT_PTR)desc;
    params.hr = (UINT32)E_FAIL;
    status = FE11_CALL( device_create_rtv, &params );
    handle = params.rtv;
    if (FAILED( hr = d11thin_created( status, params.hr, handle, "CreateRenderTargetView" ) )) return hr;
    D11THIN_VIEW_RETURN( rtv, rtv1, ID3D11RenderTargetView, d3d11_resolve_rtv_desc )
}

static void STDMETHODCALLTYPE d11thin_context_ClearRenderTargetView( ID3D11DeviceContext *iface,
        ID3D11RenderTargetView *view, const FLOAT color[4] )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_context_clear_rtv_params params;

    TRACE( "iface %p, view %p, color %p.\n", iface, view, color );

    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.rtv = d11thin_handle( view );
    if (color) memcpy( params.color, color, sizeof(params.color) );
    FE11_CALL( context_clear_rtv, &params );
}

static void STDMETHODCALLTYPE d11thin_context_CopyResource( ID3D11DeviceContext *iface,
        ID3D11Resource *dst, ID3D11Resource *src )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_context_copy_resource_params params;

    TRACE( "iface %p, dst %p, src %p.\n", iface, dst, src );

    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.dst = d11thin_handle( dst );
    params.src = d11thin_handle( src );
    FE11_CALL( context_copy_resource, &params );
}

static void STDMETHODCALLTYPE d11thin_context_Flush( ID3D11DeviceContext *iface )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_context_flush_params params;

    TRACE( "iface %p.\n", iface );

    params.context = ctx->handle;
    FE11_CALL( context_flush, &params );
}

static HRESULT STDMETHODCALLTYPE d11thin_context_Map( ID3D11DeviceContext *iface,
        ID3D11Resource *resource, UINT subresource, D3D11_MAP map_type, UINT map_flags,
        D3D11_MAPPED_SUBRESOURCE *mapped )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_context_map_params params;
    NTSTATUS status;

    TRACE( "iface %p, resource %p, subresource %u, map_type %u, map_flags %#x, mapped %p.\n",
           iface, resource, subresource, map_type, map_flags, mapped );

    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.resource = d11thin_handle( resource );
    params.subresource = subresource;
    params.map_type = map_type;
    params.map_flags = map_flags;
    params.hr = (UINT32)E_FAIL;

    if ((status = FE11_CALL( context_map, &params )))
    {
        ERR( "map dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (mapped)
    {
        mapped->pData = (void *)(UINT_PTR)params.data_ptr;
        mapped->RowPitch = params.row_pitch;
        mapped->DepthPitch = params.depth_pitch;
    }
    return (HRESULT)params.hr;
}

static void STDMETHODCALLTYPE d11thin_context_Unmap( ID3D11DeviceContext *iface,
        ID3D11Resource *resource, UINT subresource )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_context_unmap_params params;

    TRACE( "iface %p, resource %p, subresource %u.\n", iface, resource, subresource );

    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.resource = d11thin_handle( resource );
    params.subresource = subresource;
    FE11_CALL( context_unmap, &params );
}

static UINT d11thin_query_size( D3D11_QUERY query )
{
    switch (query)
    {
    case D3D11_QUERY_EVENT:
    case D3D11_QUERY_OCCLUSION_PREDICATE:
    case D3D11_QUERY_SO_OVERFLOW_PREDICATE:
    case D3D11_QUERY_SO_OVERFLOW_PREDICATE_STREAM0:
    case D3D11_QUERY_SO_OVERFLOW_PREDICATE_STREAM1:
    case D3D11_QUERY_SO_OVERFLOW_PREDICATE_STREAM2:
    case D3D11_QUERY_SO_OVERFLOW_PREDICATE_STREAM3: return sizeof(BOOL);
    case D3D11_QUERY_OCCLUSION:
    case D3D11_QUERY_TIMESTAMP:                return sizeof(UINT64);
    case D3D11_QUERY_TIMESTAMP_DISJOINT:       return sizeof(D3D11_QUERY_DATA_TIMESTAMP_DISJOINT);
    case D3D11_QUERY_PIPELINE_STATISTICS:      return sizeof(D3D11_QUERY_DATA_PIPELINE_STATISTICS);
    case D3D11_QUERY_SO_STATISTICS:
    case D3D11_QUERY_SO_STATISTICS_STREAM0:
    case D3D11_QUERY_SO_STATISTICS_STREAM1:
    case D3D11_QUERY_SO_STATISTICS_STREAM2:
    case D3D11_QUERY_SO_STATISTICS_STREAM3:     return sizeof(D3D11_QUERY_DATA_SO_STATISTICS);
    default:                                   return 0;
    }
}

#define D11THIN_QUERY( tag, vtbl_tag, IFACE, Method, op )                                   \
static UINT STDMETHODCALLTYPE d11thin_##tag##_GetDataSize( IFACE *iface )                   \
{ return d11thin_query_size( impl_from_##IFACE( iface )->desc.Query ); }                    \
static void STDMETHODCALLTYPE d11thin_##tag##_GetDesc( IFACE *iface, D3D11_QUERY_DESC *desc ) \
{ if (desc) *desc = impl_from_##IFACE( iface )->desc; }                                     \
static HRESULT STDMETHODCALLTYPE d11thin_device_##Method( ID3D11Device *iface,              \
        const D3D11_QUERY_DESC *desc, IFACE **out )                                         \
{                                                                                          \
    struct d11thin_device *device = impl_from_ID3D11Device( iface );                        \
    struct fe11_create_query_params params = {0};                                           \
    NTSTATUS status;                                                                        \
    HRESULT hr;                                                                             \
    if (out) *out = NULL;                                                                   \
    if (!desc) return E_INVALIDARG;                                                         \
    params.device = device->handle;                                                         \
    params.query_type = desc->Query;                                                        \
    params.misc_flags = desc->MiscFlags;                                                    \
    params.hr = (UINT32)E_FAIL;                                                             \
    status = FE11_CALL( op, &params );                                                      \
    if (FAILED( hr = d11thin_created( status, params.hr, params.query, #Method ) )) return hr; \
    hr = d11thin_child_return( sizeof(struct d11thin_##tag), &d11thin_##vtbl_tag##_vtbl, params.query, \
            device, (void **)out );                                                         \
    if (hr == S_OK) impl_from_##IFACE( *out )->desc = *desc;                                \
    return hr;                                                                              \
}
D11THIN_QUERY( query, query1, ID3D11Query, CreateQuery, device_create_query )
D11THIN_QUERY( predicate, predicate, ID3D11Predicate, CreatePredicate, device_create_predicate )

static void STDMETHODCALLTYPE d11thin_context_SetPredication( ID3D11DeviceContext *iface,
        ID3D11Predicate *predicate, BOOL value )
{
    struct fe11_set_predication_params params = {0};
    NTSTATUS status;
    if (predicate && predicate->lpVtbl != &d11thin_predicate_vtbl)
    { ERR( "SetPredication with foreign predicate %p.\n", predicate ); return; }
    params.context = impl_from_ID3D11DeviceContext( iface )->handle;
    params.predicate = d11thin_handle( predicate );
    params.value = value;
    if ((status = FE11_CALL( context_set_predication, &params )))
        ERR( "set_predication dispatch failed, status %#lx.\n", (long)status );
}

static void STDMETHODCALLTYPE d11thin_context_Begin( ID3D11DeviceContext *iface,
        ID3D11Asynchronous *async )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_context_async_params params;

    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.async = d11thin_handle( async );
    FE11_CALL( context_begin, &params );
}

static void STDMETHODCALLTYPE d11thin_context_End( ID3D11DeviceContext *iface,
        ID3D11Asynchronous *async )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_context_async_params params;

    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.async = d11thin_handle( async );
    FE11_CALL( context_end, &params );
}

static HRESULT STDMETHODCALLTYPE d11thin_context_GetData( ID3D11DeviceContext *iface,
        ID3D11Asynchronous *async, void *data, UINT data_size, UINT flags )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_context_get_data_params params;
    NTSTATUS status;

    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.async = d11thin_handle( async );
    params.data_ptr = (UINT64)(UINT_PTR)data;
    params.data_size = data_size;
    params.flags = flags;
    params.hr = (UINT32)E_FAIL;

    if ((status = FE11_CALL( context_get_data, &params )))
    {
        ERR( "get_data dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params.hr;
}

static void STDMETHODCALLTYPE d11thin_context_CopySubresourceRegion( ID3D11DeviceContext *iface,
        ID3D11Resource *dst, UINT dst_sub, UINT dst_x, UINT dst_y, UINT dst_z,
        ID3D11Resource *src, UINT src_sub, const D3D11_BOX *src_box )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_context_copy_subresource_params params;

    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.dst = d11thin_handle( dst );
    params.src = d11thin_handle( src );
    params.dst_subresource = dst_sub;
    params.dst_x = dst_x;
    params.dst_y = dst_y;
    params.dst_z = dst_z;
    params.src_subresource = src_sub;
    if (src_box)
    {
        params.has_box = 1;
        params.box_[0] = src_box->left;   params.box_[1] = src_box->top;    params.box_[2] = src_box->front;
        params.box_[3] = src_box->right;  params.box_[4] = src_box->bottom; params.box_[5] = src_box->back;
    }
    FE11_CALL( context_copy_subresource, &params );
}

static HRESULT STDMETHODCALLTYPE d11thin_device_CreateTexture3D( ID3D11Device *iface,
        const D3D11_TEXTURE3D_DESC *desc, const D3D11_SUBRESOURCE_DATA *initial_data,
        ID3D11Texture3D **texture )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_create_texture3d_params params;
    NTSTATUS status;
    HRESULT hr;

    if (texture) *texture = NULL;
    if (!desc) return E_INVALIDARG;

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.width = desc->Width;
    params.height = desc->Height;
    params.depth = desc->Depth;
    params.mip_levels = desc->MipLevels;
    params.format = desc->Format;
    params.usage = desc->Usage;
    params.bind_flags = desc->BindFlags;
    params.cpu_access_flags = desc->CPUAccessFlags;
    params.misc_flags = desc->MiscFlags;
    if (initial_data)
    {
        params.subresource_count = desc->MipLevels ? desc->MipLevels : 1;
        params.initial_data_ptr = (UINT64)(UINT_PTR)initial_data;
    }
    params.hr = (UINT32)E_FAIL;

    status = FE11_CALL( device_create_texture3d, &params );
    if (FAILED( hr = d11thin_created( status, params.hr, params.texture, "CreateTexture3D" ) )) return hr;
    hr = d11thin_child_return( sizeof(struct d11thin_tex3d), &d11thin_tex3d1_vtbl, params.texture, device, (void **)texture );
    if (hr == S_OK) igx_census_blind_tex3d( desc->Width, desc->Height, desc->Depth, desc->MipLevels, desc->Format );
    return hr;
}

#define FE11_CREATE_SHADER_PROXY(Method, IFACE, tag, wireop)                                \
static HRESULT STDMETHODCALLTYPE d11thin_device_##Method( ID3D11Device *iface,              \
        const void *bytecode, SIZE_T len, ID3D11ClassLinkage *linkage, IFACE **shader )     \
{                                                                                           \
    struct d11thin_device *device = impl_from_ID3D11Device( iface );                        \
    struct fe11_create_shader_params params = {0};                                          \
    NTSTATUS status;                                                                        \
    HRESULT hr;                                                                             \
    if (shader) *shader = NULL;                                                             \
    if (!bytecode) return E_INVALIDARG;                                                     \
    params.device = device->handle;                                                         \
    params.bytecode_ptr = (UINT64)(UINT_PTR)bytecode;                                       \
    params.bytecode_size = len;                                                             \
    params.hr = (UINT32)E_FAIL;                                                             \
    status = FE11_CALL( wireop, &params );                                                  \
    if (FAILED( hr = d11thin_created( status, params.hr, params.shader, #Method ) )) return hr; \
    return d11thin_child_return( sizeof(struct d11thin_##tag), &d11thin_##tag##_vtbl, params.shader, \
            device, (void **)shader );                                                      \
}
FE11_CREATE_SHADER_PROXY( CreateVertexShader, ID3D11VertexShader, vs, device_create_vertex_shader )
FE11_CREATE_SHADER_PROXY( CreatePixelShader, ID3D11PixelShader, ps, device_create_pixel_shader )
FE11_CREATE_SHADER_PROXY( CreateComputeShader, ID3D11ComputeShader, cs, device_create_compute_shader )
FE11_CREATE_SHADER_PROXY( CreateGeometryShader, ID3D11GeometryShader, gs, device_create_geometry_shader )
FE11_CREATE_SHADER_PROXY( CreateHullShader, ID3D11HullShader, hs, device_create_hull_shader )
FE11_CREATE_SHADER_PROXY( CreateDomainShader, ID3D11DomainShader, ds, device_create_domain_shader )

static HRESULT STDMETHODCALLTYPE d11thin_device_CreateGeometryShaderWithStreamOutput(
        ID3D11Device *iface, const void *bytecode, SIZE_T len,
        const D3D11_SO_DECLARATION_ENTRY *decl, UINT entry_count,
        const UINT *strides, UINT stride_count, UINT rasterized_stream,
        ID3D11ClassLinkage *class_linkage, ID3D11GeometryShader **shader )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_create_so_shader_params params;
    NTSTATUS status;
    HRESULT hr;
    UINT i;
    if (shader) *shader = NULL;
    if (!bytecode || !len || (entry_count && !decl) || (stride_count && !strides)
            || stride_count > 4) return E_INVALIDARG;
    if (entry_count > FE11_MAX_SO_ENTRIES) return E_NOTIMPL;
    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.bytecode_ptr = (UINT64)(UINT_PTR)bytecode;
    params.bytecode_size = len;
    params.entry_count = entry_count;
    params.stride_count = stride_count;
    params.rasterized_stream = rasterized_stream;
    params.wants_output = shader != NULL;
    for (i = 0; i < stride_count; ++i) params.strides[i] = strides[i];
    for (i = 0; i < entry_count; ++i)
    {
        struct fe11_so_decl_entry *entry = &params.entries[i];
        UINT j;
        entry->stream = decl[i].Stream;
        entry->semantic_index = decl[i].SemanticIndex;
        entry->start_component = decl[i].StartComponent;
        entry->component_count = decl[i].ComponentCount;
        entry->output_slot = decl[i].OutputSlot;
        entry->has_name = decl[i].SemanticName != NULL;
        if (!entry->has_name) continue;
        for (j = 0; j < sizeof(entry->semantic_name); ++j)
        {
            entry->semantic_name[j] = decl[i].SemanticName[j];
            if (!entry->semantic_name[j]) break;
        }
        if (j == sizeof(entry->semantic_name)) return E_NOTIMPL;
    }
    params.hr = (UINT32)E_FAIL;
    status = FE11_CALL( device_create_so_shader, &params );
    if (FAILED( hr = d11thin_created( status, params.hr, params.shader, "CreateGeometryShaderWithStreamOutput" ) )) return hr;
    return d11thin_child_return( sizeof(struct d11thin_gs), &d11thin_gs_vtbl, params.shader, device, (void **)shader );
}

static HRESULT STDMETHODCALLTYPE d11thin_device_CreateTexture1D( ID3D11Device *iface,
        const D3D11_TEXTURE1D_DESC *desc, const D3D11_SUBRESOURCE_DATA *initial_data,
        ID3D11Texture1D **texture )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_create_texture1d_params params;
    NTSTATUS status;
    HRESULT hr;
    if (texture) *texture = NULL;
    if (!desc) return E_INVALIDARG;
    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.width = desc->Width; params.mip_levels = desc->MipLevels; params.array_size = desc->ArraySize;
    params.format = desc->Format; params.usage = desc->Usage; params.bind_flags = desc->BindFlags;
    params.cpu_access_flags = desc->CPUAccessFlags; params.misc_flags = desc->MiscFlags;
    if (initial_data)
    {
        UINT mips = desc->MipLevels ? desc->MipLevels : 1;
        params.subresource_count = mips * (desc->ArraySize ? desc->ArraySize : 1);
        params.initial_data_ptr = (UINT64)(UINT_PTR)initial_data;
    }
    params.hr = (UINT32)E_FAIL;
    status = FE11_CALL( device_create_texture1d, &params );
    if (FAILED( hr = d11thin_created( status, params.hr, params.texture, "CreateTexture1D" ) )) return hr;
    hr = d11thin_child_return( sizeof(struct d11thin_tex1d), &d11thin_tex1d_vtbl, params.texture, device, (void **)texture );
    if (hr == S_OK) igx_census_blind_tex1d( desc->Width, desc->MipLevels, desc->Format );
    return hr;
}

#define FE11_SET_SHADER_PROXY(Method, IFACE, wireop)                                        \
static void STDMETHODCALLTYPE d11thin_context_##Method( ID3D11DeviceContext *iface,         \
        IFACE *shader, ID3D11ClassInstance *const *instances, UINT instance_count )         \
{ struct fe11_set_shader_params params;                                                     \
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;                          \
  params.shader = d11thin_handle( shader );                                                 \
  FE11_CALL( wireop, &params ); }
FE11_SET_SHADER_PROXY( VSSetShader, ID3D11VertexShader, context_vs_set_shader )
FE11_SET_SHADER_PROXY( PSSetShader, ID3D11PixelShader, context_ps_set_shader )
FE11_SET_SHADER_PROXY( GSSetShader, ID3D11GeometryShader, context_gs_set_shader )
FE11_SET_SHADER_PROXY( HSSetShader, ID3D11HullShader, context_hs_set_shader )
FE11_SET_SHADER_PROXY( DSSetShader, ID3D11DomainShader, context_ds_set_shader )
FE11_SET_SHADER_PROXY( CSSetShader, ID3D11ComputeShader, context_cs_set_shader )

static void STDMETHODCALLTYPE d11thin_context_SOSetTargets( ID3D11DeviceContext *iface,
        UINT count, ID3D11Buffer *const *targets, const UINT *offsets )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_so_set_targets_params params;
    NTSTATUS status;
    UINT i;
    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.count = count;
    params.has_targets = targets != NULL;
    params.has_offsets = offsets != NULL;
    for (i = 0; i < count && i < 4; ++i)
    {
        params.targets[i] = targets ? d11thin_handle( targets[i] ) : 0;
        params.offsets[i] = offsets ? offsets[i] : 0;
    }
    status = FE11_CALL( context_so_set_targets, &params );
    if (status) ERR( "SOSetTargets dispatch failed %#lx.\n", (long)status );
}

#define FE11_SET_SRV_PROXY(Method, wireop)                                                  \
static void STDMETHODCALLTYPE d11thin_context_##Method( ID3D11DeviceContext *iface,         \
        UINT start, UINT num, ID3D11ShaderResourceView *const *srvs )                       \
{ struct fe11_set_shader_resources_params params;                                           \
  d11thin_fill_srvs( &params, impl_from_ID3D11DeviceContext( iface )->handle, start, num, srvs ); \
  FE11_CALL( wireop, &params ); }
FE11_SET_SRV_PROXY( GSSetShaderResources, context_gs_set_shader_resources )
FE11_SET_SRV_PROXY( HSSetShaderResources, context_hs_set_shader_resources )
FE11_SET_SRV_PROXY( DSSetShaderResources, context_ds_set_shader_resources )
FE11_SET_SRV_PROXY( CSSetShaderResources, context_cs_set_shader_resources )

#define FE11_SET_SAMP_PROXY(Method, wireop)                                                 \
static void STDMETHODCALLTYPE d11thin_context_##Method( ID3D11DeviceContext *iface,         \
        UINT start, UINT num, ID3D11SamplerState *const *samplers )                         \
{ struct fe11_set_samplers_params params;                                                   \
  d11thin_fill_samplers( &params, impl_from_ID3D11DeviceContext( iface )->handle, start, num, samplers ); \
  FE11_CALL( wireop, &params ); }
FE11_SET_SAMP_PROXY( GSSetSamplers, context_gs_set_samplers )
FE11_SET_SAMP_PROXY( HSSetSamplers, context_hs_set_samplers )
FE11_SET_SAMP_PROXY( DSSetSamplers, context_ds_set_samplers )
FE11_SET_SAMP_PROXY( CSSetSamplers, context_cs_set_samplers )

#define FE11_SET_CB_PROXY(Method, wireop)                                                   \
static void STDMETHODCALLTYPE d11thin_context_##Method( ID3D11DeviceContext *iface,         \
        UINT start_slot, UINT num, ID3D11Buffer *const *buffers )                           \
{ struct fe11_set_constant_buffers_params params; UINT i, n = num;                          \
  n = d11thin_wire_note( D11W_CB, n ); \
  memset( &params, 0, sizeof(params) );                                                     \
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;                          \
  params.start_slot = start_slot; params.num = n;                                           \
  for (i = 0; i < n; i++) params.buffers[i] = buffers ? d11thin_handle( buffers[i] ) : 0; \
  FE11_CALL( wireop, &params ); }
FE11_SET_CB_PROXY( GSSetConstantBuffers, context_gs_set_constant_buffers )
FE11_SET_CB_PROXY( HSSetConstantBuffers, context_hs_set_constant_buffers )
FE11_SET_CB_PROXY( DSSetConstantBuffers, context_ds_set_constant_buffers )
FE11_SET_CB_PROXY( CSSetConstantBuffers, context_cs_set_constant_buffers )

static void STDMETHODCALLTYPE d11thin_context_CSSetUnorderedAccessViews( ID3D11DeviceContext *iface,
        UINT start, UINT num, ID3D11UnorderedAccessView *const *uavs, const UINT *counts )
{
    struct fe11_set_uavs_params params; UINT i, n = num;
    n = d11thin_wire_note( D11W_UAV, n );
    memset( &params, 0, sizeof(params) );
    params.context = impl_from_ID3D11DeviceContext( iface )->handle;
    params.start_slot = start; params.num = n;
    for (i = 0; i < n; i++)
    { params.uavs[i] = uavs ? d11thin_handle( uavs[i] ) : 0;
      params.initial_counts[i] = counts ? counts[i] : ~0u; }
    FE11_CALL( context_cs_set_uavs, &params );
}

static void STDMETHODCALLTYPE d11thin_context_OMSetRenderTargetsAndUnorderedAccessViews(
        ID3D11DeviceContext *iface, UINT num_rtvs, ID3D11RenderTargetView *const *rtvs,
        ID3D11DepthStencilView *dsv, UINT uav_start, UINT num_uavs,
        ID3D11UnorderedAccessView *const *uavs, const UINT *counts )
{
    struct fe11_om_set_rt_uav_params params; UINT i;

    if (num_rtvs != ~0u && num_rtvs > FE11_MAX_RTV)
    {
        FIXME( "OMSetRenderTargetsAndUnorderedAccessViews: %u RTVs exceeds %u -- "
               "dropping the call.\n", num_rtvs, FE11_MAX_RTV );
        return;
    }
    if (num_uavs != D3D11_KEEP_UNORDERED_ACCESS_VIEWS &&
        (num_uavs > FE11_MAX_UAV || uav_start > FE11_MAX_UAV - num_uavs))
    {
        FIXME( "OMSetRenderTargetsAndUnorderedAccessViews: UAV range [%u,%u) exceeds %u -- "
               "dropping the call.\n", uav_start, uav_start + num_uavs, FE11_MAX_UAV );
        return;
    }

    memset( &params, 0, sizeof(params) );
    params.context = impl_from_ID3D11DeviceContext( iface )->handle;
    params.num_rtvs = num_rtvs; params.uav_start = uav_start; params.num_uavs = num_uavs;
    if (num_rtvs != ~0u)
        for (i = 0; i < num_rtvs && i < FE11_MAX_RTV; i++) params.rtvs[i] = rtvs ? d11thin_handle( rtvs[i] ) : 0;
    params.dsv = d11thin_handle( dsv );
    if (num_uavs != D3D11_KEEP_UNORDERED_ACCESS_VIEWS)
        for (i = 0; i < num_uavs && i < FE11_MAX_UAV; i++)
        { params.uavs[i] = uavs ? d11thin_handle( uavs[i] ) : 0;
          params.initial_counts[i] = counts ? counts[i] : ~0u; }
    FE11_CALL( context_om_set_rt_uav, &params );
}

static void STDMETHODCALLTYPE d11thin_context_ClearUnorderedAccessViewUint( ID3D11DeviceContext *iface,
        ID3D11UnorderedAccessView *uav, const UINT values[4] )
{ struct fe11_clear_uav_params params; memset( &params, 0, sizeof(params) );
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  params.uav = d11thin_handle( uav );
  if (values) memcpy( params.values, values, sizeof(params.values) );
  FE11_CALL( context_clear_uav_uint, &params ); }
static void STDMETHODCALLTYPE d11thin_context_ClearUnorderedAccessViewFloat( ID3D11DeviceContext *iface,
        ID3D11UnorderedAccessView *uav, const FLOAT values[4] )
{ struct fe11_clear_uav_params params; memset( &params, 0, sizeof(params) );
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  params.uav = d11thin_handle( uav );
  if (values) memcpy( params.values, values, sizeof(params.values) );
  FE11_CALL( context_clear_uav_float, &params ); }

static void STDMETHODCALLTYPE d11thin_context_Dispatch( ID3D11DeviceContext *iface, UINT x, UINT y, UINT z )
{ struct fe11_dispatch_params params; memset( &params, 0, sizeof(params) );
  params.context = impl_from_ID3D11DeviceContext( iface )->handle; params.x = x; params.y = y; params.z = z;
  FE11_CALL( context_dispatch, &params ); }
static void STDMETHODCALLTYPE d11thin_context_DispatchIndirect( ID3D11DeviceContext *iface,
        ID3D11Buffer *buffer, UINT offset )
{ struct fe11_indirect_params params; memset( &params, 0, sizeof(params) );
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  params.buffer = d11thin_handle( buffer ); params.offset = offset;
  FE11_CALL( context_dispatch_indirect, &params ); }

static void STDMETHODCALLTYPE d11thin_context_DrawInstanced( ID3D11DeviceContext *iface,
        UINT vcpi, UINT ic, UINT sv, UINT si )
{ struct fe11_draw_instanced_params params;
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  params.vertex_count_per_instance = vcpi; params.instance_count = ic;
  params.start_vertex = sv; params.start_instance = si;
  FE11_CALL( context_draw_instanced, &params ); }
static void STDMETHODCALLTYPE d11thin_context_DrawIndexedInstanced( ID3D11DeviceContext *iface,
        UINT icpi, UINT ic, UINT si, INT bv, UINT sinst )
{ struct fe11_draw_indexed_instanced_params params; memset( &params, 0, sizeof(params) );
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  params.index_count_per_instance = icpi; params.instance_count = ic;
  params.start_index = si; params.base_vertex = bv; params.start_instance = sinst;
  FE11_CALL( context_draw_indexed_instanced, &params ); }
static void STDMETHODCALLTYPE d11thin_context_DrawAuto( ID3D11DeviceContext *iface )
{ struct fe11_context_flush_params params; params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  FE11_CALL( context_draw_auto, &params ); }
static void STDMETHODCALLTYPE d11thin_context_DrawInstancedIndirect( ID3D11DeviceContext *iface,
        ID3D11Buffer *buffer, UINT offset )
{ struct fe11_indirect_params params; memset( &params, 0, sizeof(params) );
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  params.buffer = d11thin_handle( buffer ); params.offset = offset;
  FE11_CALL( context_draw_instanced_indirect, &params ); }
static void STDMETHODCALLTYPE d11thin_context_DrawIndexedInstancedIndirect( ID3D11DeviceContext *iface,
        ID3D11Buffer *buffer, UINT offset )
{ struct fe11_indirect_params params; memset( &params, 0, sizeof(params) );
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  params.buffer = d11thin_handle( buffer ); params.offset = offset;
  FE11_CALL( context_draw_indexed_instanced_indirect, &params ); }

static void STDMETHODCALLTYPE d11thin_context_GenerateMips( ID3D11DeviceContext *iface,
        ID3D11ShaderResourceView *srv )
{ struct fe11_generate_mips_params params;
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  params.srv = d11thin_handle( srv );
  FE11_CALL( context_generate_mips, &params ); }
static void STDMETHODCALLTYPE d11thin_context_ResolveSubresource( ID3D11DeviceContext *iface,
        ID3D11Resource *dst, UINT dst_sub, ID3D11Resource *src, UINT src_sub, DXGI_FORMAT format )
{ struct fe11_resolve_params params; memset( &params, 0, sizeof(params) );
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  params.dst = d11thin_handle( dst ); params.dst_subresource = dst_sub;
  params.src = d11thin_handle( src ); params.src_subresource = src_sub; params.format = format;
  FE11_CALL( context_resolve_subresource, &params ); }
static void STDMETHODCALLTYPE d11thin_context_CopyStructureCount( ID3D11DeviceContext *iface,
        ID3D11Buffer *dst, UINT dst_offset, ID3D11UnorderedAccessView *uav )
{ struct fe11_copy_structure_count_params params; memset( &params, 0, sizeof(params) );
  params.context = impl_from_ID3D11DeviceContext( iface )->handle;
  params.dst_buffer = d11thin_handle( dst ); params.dst_offset = dst_offset;
  params.uav = d11thin_handle( uav );
  FE11_CALL( context_copy_structure_count, &params ); }

static void STDMETHODCALLTYPE d11thin_texture_GetDesc( ID3D11Texture2D *iface, D3D11_TEXTURE2D_DESC *desc )
{ struct fe11_get_desc_params params; if (!desc) return;
  params.resource = d11thin_handle( iface );
  params.desc_ptr = (UINT64)(UINT_PTR)desc; FE11_CALL( texture2d_get_desc, &params );
  if (impl_from_ID3D11Texture2D( iface )->gdi_compatible) desc->MiscFlags |= D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
  if (impl_from_ID3D11Texture2D( iface )->shared_nt) desc->MiscFlags |= D3D11_RESOURCE_MISC_SHARED_NTHANDLE; }
static void STDMETHODCALLTYPE d11thin_tex3d_GetDesc( ID3D11Texture3D *iface, D3D11_TEXTURE3D_DESC *desc )
{ struct fe11_get_desc_params params; if (!desc) return;
  params.resource = d11thin_handle( iface );
  params.desc_ptr = (UINT64)(UINT_PTR)desc; FE11_CALL( texture3d_get_desc, &params ); }
static void STDMETHODCALLTYPE d11thin_tex1d_GetDesc( ID3D11Texture1D *iface, D3D11_TEXTURE1D_DESC *desc )
{ struct fe11_get_desc_params params; if (!desc) return;
  params.resource = d11thin_handle( iface );
  params.desc_ptr = (UINT64)(UINT_PTR)desc; FE11_CALL( texture1d_get_desc, &params ); }
static void STDMETHODCALLTYPE d11thin_buffer_GetDesc( ID3D11Buffer *iface, D3D11_BUFFER_DESC *desc )
{ struct fe11_get_desc_params params; if (!desc) return;
  params.resource = d11thin_handle( iface );
  params.desc_ptr = (UINT64)(UINT_PTR)desc; FE11_CALL( buffer_get_desc, &params ); }

#define FE11_RESOURCE_GETTYPE( tag, IFACE, DIMENSION )                                  \
static void STDMETHODCALLTYPE d11thin_##tag##_GetType( IFACE *iface,                    \
        D3D11_RESOURCE_DIMENSION *dimension )                                           \
{                                                                                       \
    TRACE( "iface %p, dimension %p.\n", iface, dimension );                             \
    if (!dimension) return;                                                             \
    *dimension = DIMENSION;                                                             \
}
FE11_RESOURCE_GETTYPE( texture, ID3D11Texture2D, D3D11_RESOURCE_DIMENSION_TEXTURE2D )
FE11_RESOURCE_GETTYPE( tex3d,   ID3D11Texture3D, D3D11_RESOURCE_DIMENSION_TEXTURE3D )
FE11_RESOURCE_GETTYPE( tex1d,   ID3D11Texture1D, D3D11_RESOURCE_DIMENSION_TEXTURE1D )
FE11_RESOURCE_GETTYPE( buffer,  ID3D11Buffer,    D3D11_RESOURCE_DIMENSION_BUFFER )

#define FE11_VIEW_CONTRACT( tag, IFACE, DESC )                                          \
static void STDMETHODCALLTYPE d11thin_##tag##_GetResource( IFACE *iface,                \
        ID3D11Resource **resource )                                                     \
{                                                                                       \
    struct d11thin_##tag *view = impl_from_##IFACE( iface );                            \
    TRACE( "iface %p, resource %p.\n", iface, resource );                               \
    if (!resource) return;                                                              \
    d11thin_child_addref( view->child.parent );                                         \
    *resource = (ID3D11Resource *)view->child.parent;                                   \
}                                                                                       \
static void STDMETHODCALLTYPE d11thin_##tag##_GetDesc( IFACE *iface, DESC *desc )        \
{                                                                                       \
    struct d11thin_##tag *view = impl_from_##IFACE( iface );                            \
    TRACE( "iface %p, desc %p.\n", iface, desc );                                        \
    if (!desc) return;                                                                   \
    *desc = view->desc;                                                                  \
}
FE11_VIEW_CONTRACT( rtv, ID3D11RenderTargetView,      D3D11_RENDER_TARGET_VIEW_DESC )
FE11_VIEW_CONTRACT( srv, ID3D11ShaderResourceView,    D3D11_SHADER_RESOURCE_VIEW_DESC )
FE11_VIEW_CONTRACT( dsv, ID3D11DepthStencilView,      D3D11_DEPTH_STENCIL_VIEW_DESC )
FE11_VIEW_CONTRACT( uav, ID3D11UnorderedAccessView,   D3D11_UNORDERED_ACCESS_VIEW_DESC )

static void d11thin_state_desc( const void *state, UINT kind, struct fe11_state_get_desc_params *params )
{
    memset( params, 0, sizeof(*params) );
    params->object = d11thin_handle( state );
    params->kind = kind;
    if (FE11_CALL( state_get_desc, params )) ERR( "state_get_desc dispatch failed.\n" );
}

#define D11THIN_STATE_DESC( tag, IFACE, Method, DESC, KIND )                                \
static void STDMETHODCALLTYPE d11thin_##tag##_##Method( IFACE *iface, DESC *desc )          \
{                                                                                          \
    struct fe11_state_get_desc_params params;                                              \
    if (!desc) return;                                                                      \
    d11thin_state_desc( iface, KIND, &params );                                             \
    memcpy( desc, params.data, sizeof(*desc) );                                             \
}
D11THIN_STATE_DESC( sampler, ID3D11SamplerState, GetDesc, D3D11_SAMPLER_DESC, FE11_STATE_SAMPLER )
D11THIN_STATE_DESC( dss, ID3D11DepthStencilState, GetDesc, D3D11_DEPTH_STENCIL_DESC, FE11_STATE_DEPTH_STENCIL )
D11THIN_STATE_DESC( rs, ID3D11RasterizerState, GetDesc, D3D11_RASTERIZER_DESC, FE11_STATE_RASTERIZER )
D11THIN_STATE_DESC( rs2, ID3D11RasterizerState2, GetDesc1, D3D11_RASTERIZER_DESC1, FE11_STATE_RASTERIZER )
D11THIN_STATE_DESC( rs2, ID3D11RasterizerState2, GetDesc2, D3D11_RASTERIZER_DESC2, FE11_STATE_RASTERIZER )
D11THIN_STATE_DESC( bs1, ID3D11BlendState1, GetDesc1, D3D11_BLEND_DESC1, FE11_STATE_BLEND )

static void STDMETHODCALLTYPE d11thin_bs_GetDesc( ID3D11BlendState *iface, D3D11_BLEND_DESC *desc )
{
    D3D11_BLEND_DESC1 desc1;
    UINT i;

    if (!desc) return;
    d11thin_bs1_GetDesc1( (ID3D11BlendState1 *)iface, &desc1 );
    memset( desc, 0, sizeof(*desc) );
    desc->AlphaToCoverageEnable = desc1.AlphaToCoverageEnable;
    desc->IndependentBlendEnable = desc1.IndependentBlendEnable;
    for (i = 0; i < ARRAY_SIZE(desc->RenderTarget); i++)
    {
        const D3D11_RENDER_TARGET_BLEND_DESC1 *s = &desc1.RenderTarget[i];
        D3D11_RENDER_TARGET_BLEND_DESC *d = &desc->RenderTarget[i];
        d->BlendEnable = s->BlendEnable;
        d->SrcBlend = s->SrcBlend; d->DestBlend = s->DestBlend; d->BlendOp = s->BlendOp;
        d->SrcBlendAlpha = s->SrcBlendAlpha; d->DestBlendAlpha = s->DestBlendAlpha;
        d->BlendOpAlpha = s->BlendOpAlpha;
        d->RenderTargetWriteMask = s->RenderTargetWriteMask;
    }
}

#define D11THIN_NO_PLANES( desc )                                                           \
    if ((UINT)desc->ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D) desc->Texture2D.PlaneSlice = 0; \
    else if ((UINT)desc->ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY) desc->Texture2DArray.PlaneSlice = 0;
#define D11THIN_DESC1( tag1, IFACE1, DESC1, tag, IFACE, DESC, last )                        \
static void STDMETHODCALLTYPE d11thin_##tag1##_GetDesc1( IFACE1 *iface, DESC1 *desc )       \
{                                                                                          \
    if (!desc) return;                                                                      \
    memset( desc, 0, sizeof(*desc) );                                                       \
    d11thin_##tag##_GetDesc( (IFACE *)iface, (DESC *)desc );                                \
    last                                                                                    \
}
D11THIN_DESC1( texture1, ID3D11Texture2D1, D3D11_TEXTURE2D_DESC1, texture, ID3D11Texture2D, D3D11_TEXTURE2D_DESC, )
D11THIN_DESC1( tex3d1, ID3D11Texture3D1, D3D11_TEXTURE3D_DESC1, tex3d, ID3D11Texture3D, D3D11_TEXTURE3D_DESC, )
D11THIN_DESC1( srv1, ID3D11ShaderResourceView1, D3D11_SHADER_RESOURCE_VIEW_DESC1, srv, ID3D11ShaderResourceView, D3D11_SHADER_RESOURCE_VIEW_DESC, D11THIN_NO_PLANES( desc ) )
D11THIN_DESC1( rtv1, ID3D11RenderTargetView1, D3D11_RENDER_TARGET_VIEW_DESC1, rtv, ID3D11RenderTargetView, D3D11_RENDER_TARGET_VIEW_DESC, D11THIN_NO_PLANES( desc ) )
D11THIN_DESC1( uav1, ID3D11UnorderedAccessView1, D3D11_UNORDERED_ACCESS_VIEW_DESC1, uav, ID3D11UnorderedAccessView, D3D11_UNORDERED_ACCESS_VIEW_DESC, D11THIN_NO_PLANES( desc ) )
D11THIN_DESC1( query1, ID3D11Query1, D3D11_QUERY_DESC1, query, ID3D11Query, D3D11_QUERY_DESC, desc->ContextType = impl_from_ID3D11Query( (ID3D11Query *)iface )->context_type; )

static HRESULT STDMETHODCALLTYPE d11thin_device_CreateBuffer( ID3D11Device *iface,
        const D3D11_BUFFER_DESC *desc, const D3D11_SUBRESOURCE_DATA *initial_data,
        ID3D11Buffer **buffer )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_create_buffer_params params;
    NTSTATUS status;
    HRESULT hr;

    if (buffer) *buffer = NULL;
    if (!desc) return E_INVALIDARG;

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.byte_width = desc->ByteWidth;
    params.usage = desc->Usage;
    params.bind_flags = desc->BindFlags;
    params.cpu_access_flags = desc->CPUAccessFlags;
    params.misc_flags = desc->MiscFlags;
    params.struct_byte_stride = desc->StructureByteStride;
    if (initial_data && initial_data->pSysMem)
    {
        params.has_initial_data = 1;
        params.initial_data_ptr = (UINT64)(UINT_PTR)initial_data->pSysMem;
        params.initial_data_size = desc->ByteWidth;
    }
    params.hr = (UINT32)E_FAIL;

    status = FE11_CALL( device_create_buffer, &params );
    if (FAILED( hr = d11thin_created( status, params.hr, params.buffer, "CreateBuffer" ) )) return hr;
    return d11thin_child_return( sizeof(struct d11thin_buffer), &d11thin_buffer_vtbl, params.buffer, device, (void **)buffer );
}

static HRESULT STDMETHODCALLTYPE d11thin_device_CreateInputLayout( ID3D11Device *iface,
        const D3D11_INPUT_ELEMENT_DESC *elements, UINT num_elements,
        const void *bytecode, SIZE_T bytecode_len, ID3D11InputLayout **layout )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_create_input_layout_params params;
    NTSTATUS status;
    HRESULT hr;

    if (layout) *layout = NULL;
    if (!elements || !bytecode) return E_INVALIDARG;

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.elements_ptr = (UINT64)(UINT_PTR)elements;
    params.num_elements = num_elements;
    params.bytecode_ptr = (UINT64)(UINT_PTR)bytecode;
    params.bytecode_size = bytecode_len;
    params.hr = (UINT32)E_FAIL;

    status = FE11_CALL( device_create_input_layout, &params );
    if (FAILED( hr = d11thin_created( status, params.hr, params.layout, "CreateInputLayout" ) )) return hr;
    return d11thin_child_return( sizeof(struct d11thin_il), &d11thin_il_vtbl, params.layout, device, (void **)layout );
}

static void STDMETHODCALLTYPE d11thin_context_OMSetRenderTargets( ID3D11DeviceContext *iface,
        UINT num_views, ID3D11RenderTargetView *const *rtvs, ID3D11DepthStencilView *dsv )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_om_set_render_targets_params params;
    UINT i, n = num_views;

    n = d11thin_wire_note( D11W_RTV, n );
    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.num_views = n;
    for (i = 0; i < n; i++) params.rtvs[i] = rtvs ? d11thin_handle( rtvs[i] ) : 0;
    params.dsv = d11thin_handle( dsv );
    FE11_CALL( context_om_set_render_targets, &params );
}

static void STDMETHODCALLTYPE d11thin_context_RSSetViewports( ID3D11DeviceContext *iface,
        UINT num, const D3D11_VIEWPORT *vps )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_rs_set_viewports_params params;
    UINT i, n = num;

    n = d11thin_wire_note( D11W_VP, n );
    if (!vps) memset( params.viewports, 0, sizeof(params.viewports) );
    params.pad = 0;
    params.context = ctx->handle;
    params.num = n;
    for (i = 0; i < n && vps; i++)
    {
        params.viewports[i * 6 + 0] = vps[i].TopLeftX;
        params.viewports[i * 6 + 1] = vps[i].TopLeftY;
        params.viewports[i * 6 + 2] = vps[i].Width;
        params.viewports[i * 6 + 3] = vps[i].Height;
        params.viewports[i * 6 + 4] = vps[i].MinDepth;
        params.viewports[i * 6 + 5] = vps[i].MaxDepth;
    }
    FE11_CALL( context_rs_set_viewports, &params );
}

static void STDMETHODCALLTYPE d11thin_context_IASetInputLayout( ID3D11DeviceContext *iface,
        ID3D11InputLayout *layout )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_ia_set_input_layout_params params;
    params.context = ctx->handle;
    params.layout = d11thin_handle( layout );
    FE11_CALL( context_ia_set_input_layout, &params );
}

static void STDMETHODCALLTYPE d11thin_context_IASetVertexBuffers( ID3D11DeviceContext *iface,
        UINT start_slot, UINT num, ID3D11Buffer *const *buffers,
        const UINT *strides, const UINT *offsets )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_ia_set_vertex_buffers_params params;
    UINT i, n = num;

    n = d11thin_wire_note( D11W_VB, n );
    params.context = ctx->handle;
    params.start_slot = start_slot;
    params.num = n;
    for (i = 0; i < n; i++)
    {
        params.buffers[i] = buffers ? d11thin_handle( buffers[i] ) : 0;
        params.strides[i] = strides ? strides[i] : 0;
        params.offsets[i] = offsets ? offsets[i] : 0;
    }
    FE11_CALL( context_ia_set_vertex_buffers, &params );
}

static void STDMETHODCALLTYPE d11thin_context_IASetPrimitiveTopology( ID3D11DeviceContext *iface,
        D3D11_PRIMITIVE_TOPOLOGY topology )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_ia_set_primitive_topology_params params;
    params.context = ctx->handle;
    params.topology = topology;
    params.pad = 0;
    FE11_CALL( context_ia_set_primitive_topology, &params );
}

static void STDMETHODCALLTYPE d11thin_context_VSSetConstantBuffers( ID3D11DeviceContext *iface,
        UINT start_slot, UINT num, ID3D11Buffer *const *buffers )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_set_constant_buffers_params params;
    UINT i, n = num;

    n = d11thin_wire_note( D11W_CB, n );
    params.context = ctx->handle;
    params.start_slot = start_slot;
    params.num = n;
    for (i = 0; i < n; i++) params.buffers[i] = buffers ? d11thin_handle( buffers[i] ) : 0;
    FE11_CALL( context_vs_set_constant_buffers, &params );
}

static void STDMETHODCALLTYPE d11thin_context_PSSetConstantBuffers( ID3D11DeviceContext *iface,
        UINT start_slot, UINT num, ID3D11Buffer *const *buffers )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_set_constant_buffers_params params;
    UINT i, n = num;

    n = d11thin_wire_note( D11W_CB, n );
    params.context = ctx->handle;
    params.start_slot = start_slot;
    params.num = n;
    for (i = 0; i < n; i++) params.buffers[i] = buffers ? d11thin_handle( buffers[i] ) : 0;
    FE11_CALL( context_ps_set_constant_buffers, &params );
}

static void STDMETHODCALLTYPE d11thin_context_Draw( ID3D11DeviceContext *iface,
        UINT vertex_count, UINT start_vertex )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_draw_params params;
    params.context = ctx->handle;
    params.vertex_count = vertex_count;
    params.start_vertex = start_vertex;
    FE11_CALL( context_draw, &params );
}

static HRESULT STDMETHODCALLTYPE d11thin_wrapdev_QueryInterface( ID3D11FEWrapDevice *iface,
        REFIID riid, void **object )
{
    struct d11thin_device *device = impl_from_ID3D11FEWrapDevice( iface );
    if (!object) return E_POINTER;
    if (IsEqualGUID( riid, &IID_D12MT_FEWrapDevice ))
    {
        ID3D11Device_AddRef( &device->ID3D11Device_iface );
        *object = iface;
        return S_OK;
    }
    return d11thin_device_QueryInterface( &device->ID3D11Device_iface, riid, object );
}

static ULONG STDMETHODCALLTYPE d11thin_wrapdev_AddRef( ID3D11FEWrapDevice *iface )
{
    return ID3D11Device_AddRef( &impl_from_ID3D11FEWrapDevice( iface )->ID3D11Device_iface );
}

static ULONG STDMETHODCALLTYPE d11thin_wrapdev_Release( ID3D11FEWrapDevice *iface )
{
    return ID3D11Device_Release( &impl_from_ID3D11FEWrapDevice( iface )->ID3D11Device_iface );
}

static HRESULT STDMETHODCALLTYPE d11thin_wrapdev_CreateWrappedResource( ID3D11FEWrapDevice *iface,
        ID3D12Resource *resource12, const D3D11_RESOURCE_FLAGS *flags11,
        D3D12_RESOURCE_STATES in_state, D3D12_RESOURCE_STATES out_state,
        REFIID riid, void **wrapped11 )
{
    struct d11thin_device *device = impl_from_ID3D11FEWrapDevice( iface );
    struct fe11_wrap_create_params params;
    struct d11thin_texture *object;
    UINT64 native_res12 = 0;
    NTSTATUS status;
    HRESULT hr;

    if (!resource12 || !wrapped11) return E_INVALIDARG;
    *wrapped11 = NULL;
    if (!IsEqualGUID( riid, &IID_ID3D11Texture2D ))
    {
        FIXME( "CreateWrappedResource: only IID_ID3D11Texture2D supported (U2a-3).\n" );
        return E_NOINTERFACE;
    }
    if (!d11thin_bridge_ready()) return E_FAIL;
    if (FAILED( hr = d11thin_bridge.v1.unbox_resource( resource12, &native_res12 ) ) || !native_res12)
    {
        ERR( "CreateWrappedResource: unbox failed hr %#lx.\n", (long)hr );
        return FAILED(hr) ? hr : E_INVALIDARG;
    }

    memset( &params, 0, sizeof(params) );
    params.wrapdev = device->wrapdev_handle;
    params.resource12 = native_res12;
    if (flags11)
    {
        params.bind_flags = flags11->BindFlags;
        params.misc_flags = flags11->MiscFlags & ~D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
        params.cpu_access_flags = flags11->CPUAccessFlags;
        params.struct_byte_stride = flags11->StructureByteStride;
    }
    params.in_state = in_state;
    params.out_state = out_state;
    params.hr = (UINT32)E_FAIL;

    if ((status = FE11_CALL( wrap_create, &params )))
    {
        ERR( "wrap_create dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.wrapped11) return (HRESULT)params.hr;

    if (!(object = d11thin_texture_new( device, params.wrapped11 ))) return E_OUTOFMEMORY;
    object->gdi_compatible = flags11 && (flags11->MiscFlags & D3D11_RESOURCE_MISC_GDI_COMPATIBLE);
    *wrapped11 = &object->ID3D11Texture2D_iface;
    igx_census_blind_wrap();
    return S_OK;
}

static HRESULT d11thin_wrap_acquire_release( struct d11thin_device *device,
        ID3D11Resource *const *resources, UINT count, BOOL acquire )
{
    struct fe11_wrap_acquire_release_params params;
    NTSTATUS status;
    UINT i;

    count = d11thin_wire_note( D11W_WRAP, count );
    memset( &params, 0, sizeof(params) );
    params.wrapdev = device->wrapdev_handle;
    params.count = count;
    for (i = 0; i < count; i++) params.resources[i] = resources ? d11thin_handle( resources[i] ) : 0;
    params.hr = (UINT32)E_FAIL;
    status = acquire ? FE11_CALL( wrap_acquire, &params ) : FE11_CALL( wrap_release, &params );
    if (status)
    {
        ERR( "wrap acquire/release dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d11thin_wrapdev_AcquireWrappedResources( ID3D11FEWrapDevice *iface,
        ID3D11Resource *const *resources, UINT count )
{
    return d11thin_wrap_acquire_release( impl_from_ID3D11FEWrapDevice( iface ), resources, count, TRUE );
}

static HRESULT STDMETHODCALLTYPE d11thin_wrapdev_ReleaseWrappedResources( ID3D11FEWrapDevice *iface,
        ID3D11Resource *const *resources, UINT count )
{
    return d11thin_wrap_acquire_release( impl_from_ID3D11FEWrapDevice( iface ), resources, count, FALSE );
}

static HRESULT STDMETHODCALLTYPE d11thin_wrapdev_RetargetWrappedResource( ID3D11FEWrapDevice *iface,
        ID3D11Resource *wrapped, ID3D12Resource *new_resource12 )
{
    struct d11thin_device *device = impl_from_ID3D11FEWrapDevice( iface );
    struct fe11_wrap_retarget_params params;
    UINT64 native_new12 = 0;
    NTSTATUS status;
    HRESULT hr;

    if (!wrapped || !new_resource12) return E_INVALIDARG;
    if (!d11thin_bridge_ready()) return E_FAIL;
    if (FAILED( hr = d11thin_bridge.v1.unbox_resource( new_resource12, &native_new12 ) ) || !native_new12)
    {
        ERR( "RetargetWrappedResource: unbox failed hr %#lx.\n", (long)hr );
        return FAILED(hr) ? hr : E_INVALIDARG;
    }

    memset( &params, 0, sizeof(params) );
    params.wrapdev = device->wrapdev_handle;
    params.wrapped11 = d11thin_handle( wrapped );
    params.new_resource12 = native_new12;
    params.hr = (UINT32)E_FAIL;
    if ((status = FE11_CALL( wrap_retarget, &params )))
    {
        ERR( "wrap_retarget dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params.hr;
}

static const ID3D11FEWrapDeviceVtbl d11thin_wrapdev_vtbl =
{
    d11thin_wrapdev_QueryInterface,
    d11thin_wrapdev_AddRef,
    d11thin_wrapdev_Release,
    d11thin_wrapdev_CreateWrappedResource,
    d11thin_wrapdev_AcquireWrappedResources,
    d11thin_wrapdev_ReleaseWrappedResources,
    d11thin_wrapdev_RetargetWrappedResource,
};

static inline struct d11thin_device *impl_from_ID3D11On12Device1( ID3D11On12Device1 *iface )
{
    return CONTAINING_RECORD( iface, struct d11thin_device, ID3D11On12Device1_iface );
}

static HRESULT STDMETHODCALLTYPE d11thin_on12_QueryInterface( ID3D11On12Device1 *iface, REFIID riid, void **object )
{
    return ID3D11Device_QueryInterface( &impl_from_ID3D11On12Device1( iface )->ID3D11Device_iface, riid, object );
}

static ULONG STDMETHODCALLTYPE d11thin_on12_AddRef( ID3D11On12Device1 *iface )
{
    return ID3D11Device_AddRef( &impl_from_ID3D11On12Device1( iface )->ID3D11Device_iface );
}

static ULONG STDMETHODCALLTYPE d11thin_on12_Release( ID3D11On12Device1 *iface )
{
    return ID3D11Device_Release( &impl_from_ID3D11On12Device1( iface )->ID3D11Device_iface );
}

static HRESULT STDMETHODCALLTYPE d11thin_on12_CreateWrappedResource( ID3D11On12Device1 *iface,
        IUnknown *resource, const D3D11_RESOURCE_FLAGS *flags, D3D12_RESOURCE_STATES in_state,
        D3D12_RESOURCE_STATES out_state, REFIID riid, void **wrapped )
{
    struct d11thin_device *device = impl_from_ID3D11On12Device1( iface );
    ID3D12Resource *resource12;
    ID3D11Texture2D *texture;
    HRESULT hr;

    if (wrapped) *wrapped = NULL;
    if (!resource || !wrapped) return E_INVALIDARG;
    if (FAILED( hr = IUnknown_QueryInterface( resource, &IID_ID3D12Resource, (void **)&resource12 ) )) return hr;
    hr = d11thin_wrapdev_CreateWrappedResource( &device->ID3D11FEWrapDevice_iface, resource12, flags,
                                                in_state, out_state, &IID_ID3D11Texture2D, (void **)&texture );
    ID3D12Resource_Release( resource12 );
    if (FAILED( hr ))
    {
        ERR( "D3D11On12: only plain 2D render target or shader resource textures are wrapped, hr %#lx.\n", (long)hr );
        return hr;
    }
    hr = ID3D11Texture2D_QueryInterface( texture, riid, wrapped );
    ID3D11Texture2D_Release( texture );
    return hr;
}

static void STDMETHODCALLTYPE d11thin_on12_ReleaseWrappedResources( ID3D11On12Device1 *iface,
        ID3D11Resource *const *resources, UINT count )
{
    d11thin_wrap_acquire_release( impl_from_ID3D11On12Device1( iface ), resources, count, FALSE );
}

static void STDMETHODCALLTYPE d11thin_on12_AcquireWrappedResources( ID3D11On12Device1 *iface,
        ID3D11Resource *const *resources, UINT count )
{
    d11thin_wrap_acquire_release( impl_from_ID3D11On12Device1( iface ), resources, count, TRUE );
}

static HRESULT STDMETHODCALLTYPE d11thin_on12_GetD3D12Device( ID3D11On12Device1 *iface, REFIID riid, ID3D12Device **out )
{
    return ID3D12Device_QueryInterface( impl_from_ID3D11On12Device1( iface )->device12, riid, (void **)out );
}

static const ID3D11On12Device1Vtbl d11thin_on12_vtbl =
{
    d11thin_on12_QueryInterface,
    d11thin_on12_AddRef,
    d11thin_on12_Release,
    d11thin_on12_CreateWrappedResource,
    d11thin_on12_ReleaseWrappedResources,
    d11thin_on12_AcquireWrappedResources,
    d11thin_on12_GetD3D12Device,
};

#define FE11_CREATE_STATE( Method, tag, vtbl_tag, IFACE, DESC, op )                         \
static HRESULT STDMETHODCALLTYPE d11thin_device_##Method( ID3D11Device *iface,             \
        const DESC *desc, IFACE **out )                                                    \
{                                                                                          \
    struct d11thin_device *device = impl_from_ID3D11Device( iface );                       \
    struct fe11_create_state_params params = {0};                                          \
    NTSTATUS status;                                                                        \
    HRESULT hr;                                                                             \
    if (out) *out = NULL;                                                                   \
    params.device = device->handle;                                                        \
    params.desc_ptr = (UINT64)(UINT_PTR)desc; \
    params.hr = (UINT32)E_FAIL;                                                            \
    status = FE11_CALL( op, &params );                                                      \
    if (FAILED( hr = d11thin_created( status, params.hr, params.state, #Method ) )) return hr; \
    return d11thin_child_return( sizeof(struct d11thin_##tag), &d11thin_##vtbl_tag##_vtbl, params.state, \
            device, (void **)out );                                                         \
}
FE11_CREATE_STATE( CreateSamplerState, sampler, sampler, ID3D11SamplerState, D3D11_SAMPLER_DESC, device_create_sampler )
FE11_CREATE_STATE( CreateRasterizerState, rs, rs2, ID3D11RasterizerState, D3D11_RASTERIZER_DESC, device_create_rasterizer )
FE11_CREATE_STATE( CreateDepthStencilState, dss, dss, ID3D11DepthStencilState, D3D11_DEPTH_STENCIL_DESC, device_create_depth_stencil_state )
FE11_CREATE_STATE( CreateBlendState, bs, bs1, ID3D11BlendState, D3D11_BLEND_DESC, device_create_blend_state )

#define FE11_CREATE_VIEW( Method, tag, vtbl_tag, IFACE, DESC, op, resolve )                 \
static HRESULT STDMETHODCALLTYPE d11thin_device_##Method( ID3D11Device *iface,             \
        ID3D11Resource *resource, const DESC *desc, IFACE **view )                          \
{                                                                                          \
    struct d11thin_device *device = impl_from_ID3D11Device( iface );                       \
    struct fe11_create_view_params params = {0};                                           \
    NTSTATUS status;                                                                        \
    UINT64 handle;                                                                          \
    HRESULT hr;                                                                             \
    if (view) *view = NULL;                                                                 \
    if (!resource) return E_INVALIDARG;                                                     \
    params.device = device->handle;                                                        \
    params.resource = d11thin_handle( resource );                                          \
    params.has_desc = !!desc;                                                               \
    params.desc_ptr = (UINT64)(UINT_PTR)desc;                                              \
    params.hr = (UINT32)E_FAIL;                                                            \
    status = FE11_CALL( op, &params );                                                      \
    handle = params.view;                                                                   \
    if (FAILED( hr = d11thin_created( status, params.hr, handle, #Method ) )) return hr;    \
    D11THIN_VIEW_RETURN( tag, vtbl_tag, IFACE, resolve )                                    \
}
FE11_CREATE_VIEW( CreateShaderResourceView, srv, srv1, ID3D11ShaderResourceView, D3D11_SHADER_RESOURCE_VIEW_DESC, device_create_srv, d3d11_resolve_srv_desc )
FE11_CREATE_VIEW( CreateDepthStencilView, dsv, dsv, ID3D11DepthStencilView, D3D11_DEPTH_STENCIL_VIEW_DESC, device_create_dsv, d3d11_resolve_dsv_desc )
FE11_CREATE_VIEW( CreateUnorderedAccessView, uav, uav1, ID3D11UnorderedAccessView, D3D11_UNORDERED_ACCESS_VIEW_DESC, device_create_uav, d3d11_resolve_uav_desc )

static HRESULT STDMETHODCALLTYPE d11thin_device_CheckFeatureSupport( ID3D11Device *iface,
        D3D11_FEATURE feature, void *data, UINT data_size )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_check_feature_support_params params;
    NTSTATUS status;

    if (!data || data_size > FE11_FEATURE_DATA_MAX) return E_INVALIDARG;
    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.feature = feature;
    params.size = data_size;
    memcpy( params.data, data, data_size );
    params.hr = (UINT32)E_FAIL;
    if ((status = FE11_CALL( device_check_feature_support, &params )))
    { ERR( "CheckFeatureSupport dispatch failed %#lx.\n", (long)status ); return E_FAIL; }
    memcpy( data, params.data, data_size );
    return (HRESULT)params.hr;
}

static int d11thin_fmt_stub(void)
{
    static int cached = -1;
    if (cached < 0)
    {
        const char *e = getenv( "IGAMECX_D3D11_THIN_FMT_STUB" );
        cached = e && !strcmp( e, "1" );
        if (cached) ERR_(winediag)( "iGameCX d11thin: IGAMECX_D3D11_THIN_FMT_STUB=1 — proxy-side CheckFormatSupport (FIXREQ-U2a4-001 interim).\n" );
    }
    return cached > 0;
}

static HRESULT STDMETHODCALLTYPE d11thin_device_CheckFormatSupport( ID3D11Device *iface,
        DXGI_FORMAT format, UINT *support )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_check_format_support_params params;
    NTSTATUS status;

    if (support) *support = 0;

    if (d11thin_fmt_stub())
    {
        UINT mask;
        switch (format)
        {
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: case DXGI_FORMAT_D32_FLOAT:
        case DXGI_FORMAT_D24_UNORM_S8_UINT:    case DXGI_FORMAT_D16_UNORM:
            mask = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_DEPTH_STENCIL
                 | D3D11_FORMAT_SUPPORT_MIP;
            break;
        default:
            mask = D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER
                 | D3D11_FORMAT_SUPPORT_IA_INDEX_BUFFER | D3D11_FORMAT_SUPPORT_TEXTURE1D
                 | D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_TEXTURE3D
                 | D3D11_FORMAT_SUPPORT_TEXTURECUBE | D3D11_FORMAT_SUPPORT_SHADER_LOAD
                 | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE | D3D11_FORMAT_SUPPORT_MIP
                 | D3D11_FORMAT_SUPPORT_MIP_AUTOGEN | D3D11_FORMAT_SUPPORT_RENDER_TARGET
                 | D3D11_FORMAT_SUPPORT_BLENDABLE | D3D11_FORMAT_SUPPORT_DISPLAY
                 | D3D11_FORMAT_SUPPORT_CPU_LOCKABLE | D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE
                 | D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET | D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
            break;
        }
        if (support) *support = mask;
        return S_OK;
    }
    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.format = format;
    params.hr = (UINT32)E_FAIL;
    if ((status = FE11_CALL( device_check_format_support, &params )))
    { ERR( "CheckFormatSupport dispatch failed %#lx.\n", (long)status ); return E_FAIL; }
    if (support)
    {
        BOOL output;

        *support = params.support;
        if (SUCCEEDED( (HRESULT)params.hr ) && d3d11_video_format( format, &output ))
            *support |= D3D11_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT
                    | (output ? D3D11_FORMAT_SUPPORT_VIDEO_PROCESSOR_OUTPUT : 0);
    }
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d11thin_device_CheckMultisampleQualityLevels( ID3D11Device *iface,
        DXGI_FORMAT format, UINT sample_count, UINT *num_quality_levels )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_check_msaa_params params;
    NTSTATUS status;

    if (num_quality_levels) *num_quality_levels = 0;
    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.format = format;
    params.sample_count = sample_count;
    params.hr = (UINT32)E_FAIL;
    if ((status = FE11_CALL( device_check_msaa, &params )))
    { ERR( "CheckMultisampleQualityLevels dispatch failed %#lx.\n", (long)status ); return E_FAIL; }
    if (num_quality_levels) *num_quality_levels = params.quality_levels;
    return (HRESULT)params.hr;
}

static void STDMETHODCALLTYPE d11thin_context_IASetIndexBuffer( ID3D11DeviceContext *iface,
        ID3D11Buffer *buffer, DXGI_FORMAT format, UINT offset )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_ia_set_index_buffer_params params;
    params.context = ctx->handle;
    params.buffer = d11thin_handle( buffer );
    params.format = format;
    params.offset = offset;
    FE11_CALL( context_ia_set_index_buffer, &params );
}

static void STDMETHODCALLTYPE d11thin_context_DrawIndexed( ID3D11DeviceContext *iface,
        UINT index_count, UINT start_index, INT base_vertex )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_draw_indexed_params params;
    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.index_count = index_count;
    params.start_index = start_index;
    params.base_vertex = base_vertex;
    FE11_CALL( context_draw_indexed, &params );
}

static void d11thin_fill_srvs( struct fe11_set_shader_resources_params *p, UINT64 ctx_handle,
        UINT start, UINT num, ID3D11ShaderResourceView *const *srvs )
{
    UINT i;
    if (num > FE11_MAX_SRV)
    {
        static unsigned int said;
        UINT lost_real = 0, t;
        for (t = FE11_MAX_SRV; t < num; t++)
            if (srvs && srvs[t]) lost_real++;
        d11thin_srv_tail_real += lost_real;
        d11thin_srv_tail_null += (num - FE11_MAX_SRV) - lost_real;
        if (said++ < 8)
            ERR( "iGameCX d3d11 thin proxy: SetShaderResources NumViews=%u > %u -- the tail is "
                   "DROPPED (start=%u); %u of the %u dropped entries carried a REAL view; "
                   "the front end accepts 128 per stage\n",
                   num, FE11_MAX_SRV, start, lost_real, num - FE11_MAX_SRV );
    }
    num = d11thin_wire_note( D11W_SRV, num );
    p->context = ctx_handle;
    p->start_slot = start;
    p->num = num;
    for (i = 0; i < num; i++) p->srvs[i] = srvs ? d11thin_handle( srvs[i] ) : 0;
}
static void STDMETHODCALLTYPE d11thin_context_VSSetShaderResources( ID3D11DeviceContext *iface,
        UINT start, UINT num, ID3D11ShaderResourceView *const *srvs )
{
    struct fe11_set_shader_resources_params params;
    d11thin_fill_srvs( &params, impl_from_ID3D11DeviceContext( iface )->handle, start, num, srvs );
    FE11_CALL( context_vs_set_shader_resources, &params );
}
static void STDMETHODCALLTYPE d11thin_context_PSSetShaderResources( ID3D11DeviceContext *iface,
        UINT start, UINT num, ID3D11ShaderResourceView *const *srvs )
{
    struct fe11_set_shader_resources_params params;
    d11thin_fill_srvs( &params, impl_from_ID3D11DeviceContext( iface )->handle, start, num, srvs );
    FE11_CALL( context_ps_set_shader_resources, &params );
}

static void d11thin_fill_samplers( struct fe11_set_samplers_params *p, UINT64 ctx_handle,
        UINT start, UINT num, ID3D11SamplerState *const *samplers )
{
    UINT i;
    num = d11thin_wire_note( D11W_SAMP, num );
    memset( p, 0, sizeof(*p) );
    p->context = ctx_handle;
    p->start_slot = start;
    p->num = num;
    for (i = 0; i < num; i++) p->samplers[i] = samplers ? d11thin_handle( samplers[i] ) : 0;
}
static void STDMETHODCALLTYPE d11thin_context_VSSetSamplers( ID3D11DeviceContext *iface,
        UINT start, UINT num, ID3D11SamplerState *const *samplers )
{
    struct fe11_set_samplers_params params;
    d11thin_fill_samplers( &params, impl_from_ID3D11DeviceContext( iface )->handle, start, num, samplers );
    FE11_CALL( context_vs_set_samplers, &params );
}
static void STDMETHODCALLTYPE d11thin_context_PSSetSamplers( ID3D11DeviceContext *iface,
        UINT start, UINT num, ID3D11SamplerState *const *samplers )
{
    struct fe11_set_samplers_params params;
    d11thin_fill_samplers( &params, impl_from_ID3D11DeviceContext( iface )->handle, start, num, samplers );
    FE11_CALL( context_ps_set_samplers, &params );
}

static void STDMETHODCALLTYPE d11thin_context_OMSetBlendState( ID3D11DeviceContext *iface,
        ID3D11BlendState *blend, const FLOAT blend_factor[4], UINT sample_mask )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_om_set_blend_state_params params;
    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.blend = d11thin_handle( blend );
    if (blend_factor) memcpy( params.blend_factor, blend_factor, sizeof(params.blend_factor) );
    params.sample_mask = sample_mask;
    FE11_CALL( context_om_set_blend_state, &params );
}

static void STDMETHODCALLTYPE d11thin_context_OMSetDepthStencilState( ID3D11DeviceContext *iface,
        ID3D11DepthStencilState *dss, UINT stencil_ref )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_om_set_depth_stencil_state_params params;
    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.dss = d11thin_handle( dss );
    params.stencil_ref = stencil_ref;
    FE11_CALL( context_om_set_depth_stencil_state, &params );
}

static void STDMETHODCALLTYPE d11thin_context_RSSetState( ID3D11DeviceContext *iface,
        ID3D11RasterizerState *rs )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_rs_set_state_params params;
    params.context = ctx->handle;
    params.rs = d11thin_handle( rs );
    FE11_CALL( context_rs_set_state, &params );
}

static void STDMETHODCALLTYPE d11thin_context_RSSetScissorRects( ID3D11DeviceContext *iface,
        UINT num, const D3D11_RECT *rects )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_rs_set_scissor_rects_params params;
    UINT i;
    num = d11thin_wire_note( D11W_SCISSOR, num );
    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.num = num;
    for (i = 0; i < num && rects; i++)
    {
        params.rects[i * 4 + 0] = rects[i].left;
        params.rects[i * 4 + 1] = rects[i].top;
        params.rects[i * 4 + 2] = rects[i].right;
        params.rects[i * 4 + 3] = rects[i].bottom;
    }
    FE11_CALL( context_rs_set_scissor_rects, &params );
}

static void STDMETHODCALLTYPE d11thin_context_UpdateSubresource( ID3D11DeviceContext *iface,
        ID3D11Resource *resource, UINT subresource, const D3D11_BOX *box,
        const void *data, UINT row_pitch, UINT depth_pitch )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_update_subresource_params params;
    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.resource = d11thin_handle( resource );
    params.subresource = subresource;
    if (box)
    {
        params.has_box = 1;
        params.box[0] = box->left;  params.box[1] = box->top;    params.box[2] = box->front;
        params.box[3] = box->right; params.box[4] = box->bottom; params.box[5] = box->back;
    }
    params.data_ptr = (UINT64)(UINT_PTR)data;
    params.row_pitch = row_pitch;
    params.depth_pitch = depth_pitch;
    FE11_CALL( context_update_subresource, &params );
}

static void STDMETHODCALLTYPE d11thin_context_ClearDepthStencilView( ID3D11DeviceContext *iface,
        ID3D11DepthStencilView *dsv, UINT clear_flags, FLOAT depth, UINT8 stencil )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_clear_dsv_params params;
    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.dsv = d11thin_handle( dsv );
    params.clear_flags = clear_flags;
    params.depth = depth;
    params.stencil = stencil;
    FE11_CALL( context_clear_dsv, &params );
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_GetAdapter( IDXGIDevice3 *iface, IDXGIAdapter **adapter )
{
    struct d11thin_device *device = impl_from_IDXGIDevice( iface );
    if (!adapter) return E_POINTER;
    *adapter = NULL;
    if (!device->adapter)
    {
        ERR( "iGameCX d3d11 thin proxy: device %p has no adapter (resolution failed at creation; "
             "see the winediag line there) -- P6-190 WORK-RECORD-09.\n", device );
        return E_FAIL;
    }
    *adapter = device->adapter;
    IDXGIAdapter_AddRef( *adapter );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_QueryInterface( IDXGIDevice3 *iface, REFIID riid, void **object )
{
    struct d11thin_device *device = impl_from_IDXGIDevice( iface );
    if (!object) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IDXGIDevice ) || IsEqualGUID( riid, &IID_IDXGIObject )
            || IsEqualGUID( riid, &IID_IDXGIDevice1 ) || IsEqualGUID( riid, &IID_IDXGIDevice2 )
            || IsEqualGUID( riid, &IID_IDXGIDevice3 ))
    {
        ID3D11Device_AddRef( &device->ID3D11Device_iface );
        *object = iface;
        return S_OK;
    }
    return d11thin_device_QueryInterface( &device->ID3D11Device_iface, riid, object );
}
static ULONG STDMETHODCALLTYPE d11thin_dxgidev_AddRef( IDXGIDevice3 *iface )
{ return ID3D11Device_AddRef( &impl_from_IDXGIDevice( iface )->ID3D11Device_iface ); }
static ULONG STDMETHODCALLTYPE d11thin_dxgidev_Release( IDXGIDevice3 *iface )
{ return ID3D11Device_Release( &impl_from_IDXGIDevice( iface )->ID3D11Device_iface ); }
static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_SetPrivateData( IDXGIDevice3 *iface, REFGUID guid, UINT size, const void *data )
{ return d11thin_private_set( &impl_from_IDXGIDevice( iface )->private_data, guid, size, data, NULL ); }
static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_SetPrivateDataInterface( IDXGIDevice3 *iface, REFGUID guid, const IUnknown *object )
{ return d11thin_private_set_interface( &impl_from_IDXGIDevice( iface )->private_data, guid, object ); }
static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_GetPrivateData( IDXGIDevice3 *iface, REFGUID guid, UINT *size, void *data )
{ return d11thin_private_get( &impl_from_IDXGIDevice( iface )->private_data, guid, size, data ); }
static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_GetParent( IDXGIDevice3 *iface, REFIID riid, void **parent )
{
    IDXGIAdapter *adapter = NULL;
    HRESULT hr;
    if (!parent) return E_POINTER;
    *parent = NULL;
    if (IsEqualGUID( riid, &IID_IDXGIFactory ) || IsEqualGUID( riid, &IID_IDXGIFactory1 ))
    {
        if (FAILED( hr = d11thin_dxgidev_GetAdapter( iface, &adapter ) )) return hr;
        hr = IDXGIAdapter_GetParent( adapter, riid, parent );
        IDXGIAdapter_Release( adapter );
        return hr;
    }
    if (FAILED( hr = d11thin_dxgidev_GetAdapter( iface, &adapter ) )) return hr;
    hr = IDXGIAdapter_QueryInterface( adapter, riid, parent );
    IDXGIAdapter_Release( adapter );
    return hr;
}
static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_CreateSurface( IDXGIDevice3 *iface,
        const DXGI_SURFACE_DESC *desc, UINT count, DXGI_USAGE usage,
        const DXGI_SHARED_RESOURCE *shared, IDXGISurface **surface )
{ FIXME( "IDXGIDevice::CreateSurface stub.\n" ); return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_QueryResourceResidency( IDXGIDevice3 *iface,
        IUnknown *const *resources, DXGI_RESIDENCY *residency, UINT count )
{ UINT i; for (i = 0; i < count; i++) if (residency) residency[i] = DXGI_RESIDENCY_FULLY_RESIDENT; return S_OK; }
static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_SetGPUThreadPriority( IDXGIDevice3 *iface, INT priority )
{ return S_OK; }
static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_GetGPUThreadPriority( IDXGIDevice3 *iface, INT *priority )
{ if (priority) *priority = 0; return S_OK; }

static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_SetMaximumFrameLatency( IDXGIDevice3 *iface,
        UINT max_latency )
{
    struct d11thin_device *device = impl_from_IDXGIDevice( iface );
    struct fe11_max_frame_latency_params params;
    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.latency = max_latency;
    params.hr = (UINT32)E_FAIL;
    if (FE11_CALL( device_set_max_frame_latency, &params )) return E_FAIL;
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_GetMaximumFrameLatency( IDXGIDevice3 *iface,
        UINT *max_latency )
{
    struct d11thin_device *device = impl_from_IDXGIDevice( iface );
    struct fe11_max_frame_latency_params params;
    if (!max_latency) return DXGI_ERROR_INVALID_CALL;
    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.hr = (UINT32)E_FAIL;
    if (FE11_CALL( device_get_max_frame_latency, &params )) return E_FAIL;
    if (SUCCEEDED((HRESULT)params.hr)) *max_latency = params.latency;
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_EnqueueSetEvent( IDXGIDevice3 *iface, HANDLE event );
static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_OfferResources( IDXGIDevice3 *iface, UINT count,
        IDXGIResource *const *resources, DXGI_OFFER_RESOURCE_PRIORITY priority )
{
    if (!count || !resources) return E_INVALIDARG;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_ReclaimResources( IDXGIDevice3 *iface, UINT count,
        IDXGIResource *const *resources, BOOL *discarded )
{
    UINT i;
    if (!count || !resources) return E_INVALIDARG;
    if (discarded) for (i = 0; i < count; i++) discarded[i] = FALSE;
    return S_OK;
}
static void STDMETHODCALLTYPE d11thin_dxgidev_Trim( IDXGIDevice3 *iface )
{
    TRACE( "%p IDXGIDevice3::Trim (no proxy-held temporary memory).\n", iface );
}

static const IDXGIDevice3Vtbl d11thin_dxgidev_vtbl =
{
    d11thin_dxgidev_QueryInterface,
    d11thin_dxgidev_AddRef,
    d11thin_dxgidev_Release,
    d11thin_dxgidev_SetPrivateData,
    d11thin_dxgidev_SetPrivateDataInterface,
    d11thin_dxgidev_GetPrivateData,
    d11thin_dxgidev_GetParent,
    d11thin_dxgidev_GetAdapter,
    d11thin_dxgidev_CreateSurface,
    d11thin_dxgidev_QueryResourceResidency,
    d11thin_dxgidev_SetGPUThreadPriority,
    d11thin_dxgidev_GetGPUThreadPriority,
    d11thin_dxgidev_SetMaximumFrameLatency,
    d11thin_dxgidev_GetMaximumFrameLatency,
    d11thin_dxgidev_OfferResources,
    d11thin_dxgidev_ReclaimResources,
    d11thin_dxgidev_EnqueueSetEvent,
    d11thin_dxgidev_Trim,
};

static void STDMETHODCALLTYPE d11thin_context_ClearState( ID3D11DeviceContext *iface )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_context_flush_params params;
    params.context = ctx->handle;
    if (FE11_CALL( context_clear_state, &params )) ERR( "clear_state dispatch failed.\n" );
}

static void d11thin_get( ID3D11DeviceContext *iface, struct fe11_context_get_params *params )
{
    params->context = impl_from_ID3D11DeviceContext( iface )->handle;
    if (FE11_CALL( context_get, params )) ERR( "context_get %u dispatch failed.\n", params->what );
}

static void *d11thin_got( UINT64 proxy )
{
    struct d11thin_child *child = (struct d11thin_child *)(UINT_PTR)proxy;
    if (child) d11thin_child_wake( child, TRUE );
    return child;
}

static void d11thin_get_array( ID3D11DeviceContext *iface, enum fe11_get_what what, enum fe11_stage stage,
        UINT start, UINT num, UINT limit, void **out )
{
    struct fe11_context_get_params params = { .what = what, .stage = stage, .start = start };
    UINT i;

    if (!out || !num) return;
    memset( out, 0, num * sizeof(*out) );
    if (start >= limit) return;
    params.num = min( num, limit - start );
    d11thin_get( iface, &params );
    for (i = 0; i < params.num; i++) out[i] = d11thin_got( params.proxy[i] );
}

static void d11thin_get_constant_buffers( ID3D11DeviceContext *iface, enum fe11_stage stage, UINT start, UINT num,
        ID3D11Buffer **buffers, UINT *first_constant, UINT *num_constants )
{
    struct fe11_context_get_params params = { .what = FE11_GET_CONSTANT_BUFFERS, .stage = stage, .start = start };
    UINT i;

    if (!num) return;
    if (buffers) memset( buffers, 0, num * sizeof(*buffers) );
    if (first_constant) memset( first_constant, 0, num * sizeof(*first_constant) );
    if (num_constants) memset( num_constants, 0, num * sizeof(*num_constants) );
    if (start >= FE11_MAX_CB) return;
    params.num = min( num, FE11_MAX_CB - start );
    d11thin_get( iface, &params );
    for (i = 0; i < params.num; i++)
    {
        ID3D11Buffer *buffer = d11thin_got( params.proxy[i] );
        if (first_constant) first_constant[i] = params.data[i];
        if (num_constants) num_constants[i] = params.data[params.num + i];
        if (buffers) buffers[i] = buffer;
        else if (buffer) ID3D11Buffer_Release( buffer );
    }
}

static void *d11thin_get_one( ID3D11DeviceContext *iface, enum fe11_get_what what, enum fe11_stage stage,
        struct fe11_context_get_params *params )
{
    memset( params, 0, sizeof(*params) );
    params->what = what;
    params->stage = stage;
    d11thin_get( iface, params );
    return d11thin_got( params->proxy[0] );
}

static void d11thin_give( void *object, void *out )
{
    if (out) *(void **)out = object;
    else if (object) d11thin_child_release( object );
}

#define D11THIN_STAGE_GETTERS( Stage, IFACE )                                               \
static void STDMETHODCALLTYPE d11thin_context_##Stage##GetShaderResources( ID3D11DeviceContext *iface, \
        UINT start, UINT num, ID3D11ShaderResourceView **views )                           \
{ d11thin_get_array( iface, FE11_GET_SHADER_RESOURCES, FE11_STAGE_##Stage, start, num, FE11_MAX_SRV, (void **)views ); } \
static void STDMETHODCALLTYPE d11thin_context_##Stage##GetSamplers( ID3D11DeviceContext *iface, \
        UINT start, UINT num, ID3D11SamplerState **samplers )                              \
{ d11thin_get_array( iface, FE11_GET_SAMPLERS, FE11_STAGE_##Stage, start, num, FE11_MAX_SAMP, (void **)samplers ); } \
static void STDMETHODCALLTYPE d11thin_context_##Stage##GetConstantBuffers( ID3D11DeviceContext *iface, \
        UINT start, UINT num, ID3D11Buffer **buffers )                                     \
{ d11thin_get_constant_buffers( iface, FE11_STAGE_##Stage, start, num, buffers, NULL, NULL ); } \
static void STDMETHODCALLTYPE d11thin_context4_##Stage##GetConstantBuffers1( ID3D11DeviceContext4 *iface, \
        UINT start, UINT num, ID3D11Buffer **buffers, UINT *first_constant, UINT *num_constants ) \
{ d11thin_get_constant_buffers( (ID3D11DeviceContext *)iface, FE11_STAGE_##Stage, start, num, buffers, \
        first_constant, num_constants ); }                                                 \
static void STDMETHODCALLTYPE d11thin_context_##Stage##GetShader( ID3D11DeviceContext *iface, \
        IFACE **shader, ID3D11ClassInstance **instances, UINT *num_instances )             \
{                                                                                          \
    struct fe11_context_get_params params;                                                 \
    d11thin_give( d11thin_get_one( iface, FE11_GET_SHADER, FE11_STAGE_##Stage, &params ), shader ); \
    if (num_instances) *num_instances = 0; \
}
D11THIN_STAGE_GETTERS( VS, ID3D11VertexShader )
D11THIN_STAGE_GETTERS( PS, ID3D11PixelShader )
D11THIN_STAGE_GETTERS( GS, ID3D11GeometryShader )
D11THIN_STAGE_GETTERS( HS, ID3D11HullShader )
D11THIN_STAGE_GETTERS( DS, ID3D11DomainShader )
D11THIN_STAGE_GETTERS( CS, ID3D11ComputeShader )

static void STDMETHODCALLTYPE d11thin_context_CSGetUnorderedAccessViews( ID3D11DeviceContext *iface,
        UINT start, UINT num, ID3D11UnorderedAccessView **views )
{
    d11thin_get_array( iface, FE11_GET_CS_UAVS, 0, start, num, FE11_MAX_UAV, (void **)views );
}

static void STDMETHODCALLTYPE d11thin_context_IAGetInputLayout( ID3D11DeviceContext *iface, ID3D11InputLayout **layout )
{
    struct fe11_context_get_params params;
    d11thin_give( d11thin_get_one( iface, FE11_GET_INPUT_LAYOUT, 0, &params ), layout );
}

static void STDMETHODCALLTYPE d11thin_context_IAGetVertexBuffers( ID3D11DeviceContext *iface, UINT start, UINT num,
        ID3D11Buffer **buffers, UINT *strides, UINT *offsets )
{
    struct fe11_context_get_params params = { .what = FE11_GET_VERTEX_BUFFERS, .start = start };
    UINT i;

    if (!num) return;
    if (buffers) memset( buffers, 0, num * sizeof(*buffers) );
    if (strides) memset( strides, 0, num * sizeof(*strides) );
    if (offsets) memset( offsets, 0, num * sizeof(*offsets) );
    if (start >= FE11_MAX_VB) return;
    params.num = min( num, FE11_MAX_VB - start );
    d11thin_get( iface, &params );
    for (i = 0; i < params.num; i++)
    {
        if (strides) strides[i] = params.data[i];
        if (offsets) offsets[i] = params.data[params.num + i];
        d11thin_give( d11thin_got( params.proxy[i] ), buffers ? &buffers[i] : NULL );
    }
}

static void STDMETHODCALLTYPE d11thin_context_IAGetIndexBuffer( ID3D11DeviceContext *iface, ID3D11Buffer **buffer,
        DXGI_FORMAT *format, UINT *offset )
{
    struct fe11_context_get_params params;
    d11thin_give( d11thin_get_one( iface, FE11_GET_INDEX_BUFFER, 0, &params ), buffer );
    if (format) *format = params.data[0];
    if (offset) *offset = params.data[1];
}

static void STDMETHODCALLTYPE d11thin_context_IAGetPrimitiveTopology( ID3D11DeviceContext *iface,
        D3D11_PRIMITIVE_TOPOLOGY *topology )
{
    struct fe11_context_get_params params;
    if (!topology) return;
    d11thin_get_one( iface, FE11_GET_TOPOLOGY, 0, &params );
    *topology = params.data[0];
}

static void STDMETHODCALLTYPE d11thin_context_OMGetRenderTargetsAndUnorderedAccessViews( ID3D11DeviceContext *iface,
        UINT num_rtvs, ID3D11RenderTargetView **rtvs, ID3D11DepthStencilView **dsv,
        UINT uav_start, UINT num_uavs, ID3D11UnorderedAccessView **uavs )
{
    struct fe11_context_get_params params = { .what = FE11_GET_RENDER_TARGETS, .start = uav_start, .want_dsv = !!dsv };
    UINT i;

    TRACE( "iface %p, num_rtvs %u, rtvs %p, dsv %p, uav_start %u, num_uavs %u, uavs %p.\n",
           iface, num_rtvs, rtvs, dsv, uav_start, num_uavs, uavs );

    if (rtvs)
    {
        memset( rtvs, 0, num_rtvs * sizeof(*rtvs) );
        params.num = min( num_rtvs, FE11_MAX_RTV );
    }
    if (uavs)
    {
        memset( uavs, 0, num_uavs * sizeof(*uavs) );
        if (uav_start < FE11_MAX_UAV) params.num_uavs = min( num_uavs, FE11_MAX_UAV - uav_start );
    }
    d11thin_get( iface, &params );
    for (i = 0; i < params.num; i++) rtvs[i] = d11thin_got( params.proxy[i] );
    if (dsv) *dsv = d11thin_got( params.proxy[params.num] );
    for (i = 0; i < params.num_uavs; i++) uavs[i] = d11thin_got( params.proxy[params.num + 1 + i] );
}

static void STDMETHODCALLTYPE d11thin_context_OMGetRenderTargets( ID3D11DeviceContext *iface,
        UINT num_views, ID3D11RenderTargetView **rtvs, ID3D11DepthStencilView **dsv )
{
    d11thin_context_OMGetRenderTargetsAndUnorderedAccessViews( iface, num_views, rtvs, dsv, 0, 0, NULL );
}

static void STDMETHODCALLTYPE d11thin_context_OMGetBlendState( ID3D11DeviceContext *iface, ID3D11BlendState **state,
        FLOAT blend_factor[4], UINT *sample_mask )
{
    struct fe11_context_get_params params;
    d11thin_give( d11thin_get_one( iface, FE11_GET_BLEND_STATE, 0, &params ), state );
    if (blend_factor) memcpy( blend_factor, params.data, 4 * sizeof(*blend_factor) );
    if (sample_mask) *sample_mask = params.data[4];
}

static void STDMETHODCALLTYPE d11thin_context_OMGetDepthStencilState( ID3D11DeviceContext *iface,
        ID3D11DepthStencilState **state, UINT *stencil_ref )
{
    struct fe11_context_get_params params;
    d11thin_give( d11thin_get_one( iface, FE11_GET_DEPTH_STENCIL_STATE, 0, &params ), state );
    if (stencil_ref) *stencil_ref = params.data[0];
}

static void STDMETHODCALLTYPE d11thin_context_RSGetState( ID3D11DeviceContext *iface, ID3D11RasterizerState **state )
{
    struct fe11_context_get_params params;
    d11thin_give( d11thin_get_one( iface, FE11_GET_RASTERIZER_STATE, 0, &params ), state );
}

static void d11thin_get_rects( ID3D11DeviceContext *iface, enum fe11_get_what what, UINT *count, void *items, SIZE_T size )
{
    struct fe11_context_get_params params = { .what = what, .num = FE11_MAX_VP };

    C_ASSERT( FE11_MAX_SCISSOR == FE11_MAX_VP );
    if (!count) return;
    d11thin_get( iface, &params );
    if (items)
    {
        params.num = min( params.num, *count );
        memset( items, 0, *count * size );
        memcpy( items, params.data, params.num * size );
    }
    *count = params.num;
}

static void STDMETHODCALLTYPE d11thin_context_RSGetViewports( ID3D11DeviceContext *iface, UINT *count,
        D3D11_VIEWPORT *viewports )
{
    d11thin_get_rects( iface, FE11_GET_VIEWPORTS, count, viewports, sizeof(*viewports) );
}

static void STDMETHODCALLTYPE d11thin_context_RSGetScissorRects( ID3D11DeviceContext *iface, UINT *count, D3D11_RECT *rects )
{
    d11thin_get_rects( iface, FE11_GET_SCISSOR_RECTS, count, rects, sizeof(*rects) );
}

static void STDMETHODCALLTYPE d11thin_context_SOGetTargets( ID3D11DeviceContext *iface, UINT count, ID3D11Buffer **targets )
{
    d11thin_get_array( iface, FE11_GET_SO_TARGETS, 0, 0, count, 4, (void **)targets );
}

static void STDMETHODCALLTYPE d11thin_context_GetPredication( ID3D11DeviceContext *iface,
        ID3D11Predicate **predicate, BOOL *value )
{
    struct fe11_context_get_params params;
    d11thin_give( d11thin_get_one( iface, FE11_GET_PREDICATION, 0, &params ), predicate );
    if (value) *value = params.data[0];
}

static UINT STDMETHODCALLTYPE d11thin_cmdlist_GetContextFlags( ID3D11CommandList *iface )
{ return impl_from_ID3D11CommandList( iface )->context_flags; }

static D3D11_DEVICE_CONTEXT_TYPE STDMETHODCALLTYPE d11thin_context_GetType( ID3D11DeviceContext *iface )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    return ctx->deferred ? D3D11_DEVICE_CONTEXT_DEFERRED : D3D11_DEVICE_CONTEXT_IMMEDIATE;
}

static UINT STDMETHODCALLTYPE d11thin_context_GetContextFlags( ID3D11DeviceContext *iface )
{ return impl_from_ID3D11DeviceContext( iface )->context_flags; }

static HRESULT STDMETHODCALLTYPE d11thin_device_CreateDeferredContext( ID3D11Device *iface,
        UINT flags, ID3D11DeviceContext **deferred_out )
{
    struct d11thin_device *device = impl_from_ID3D11Device( iface );
    struct fe11_create_deferred_context_params params;
    struct d11thin_context *ctx;
    NTSTATUS status;

    if (deferred_out) *deferred_out = NULL;

    memset( &params, 0, sizeof(params) );
    params.device = device->handle;
    params.flags = flags;
    params.hr = (UINT32)E_FAIL;

    if ((status = FE11_CALL( device_create_deferred_context, &params )))
    {
        ERR( "create_deferred_context dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.context)
        return (HRESULT)params.hr;

    if (!deferred_out) { d11thin_release_handle( params.context ); return S_FALSE; }

    if (!(ctx = d11thin_context_new( device, params.context, TRUE, flags )))
    { d11thin_release_handle( params.context ); return E_OUTOFMEMORY; }

    *deferred_out = &ctx->ID3D11DeviceContext_iface;
    ID3D11DeviceContext_AddRef( *deferred_out );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d11thin_context_FinishCommandList( ID3D11DeviceContext *iface,
        BOOL restore, ID3D11CommandList **list_out )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_finish_command_list_params params;
    NTSTATUS status;
    HRESULT hr;

    if (list_out) *list_out = NULL;

    if (!ctx->deferred)
    {
        WARN( "FinishCommandList on the immediate context is invalid.\n" );
        return DXGI_ERROR_INVALID_CALL;
    }

    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    params.restore = restore ? 1 : 0;
    params.hr = (UINT32)E_FAIL;

    if ((status = FE11_CALL( context_finish_command_list, &params )))
    {
        ERR( "finish_command_list dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.list)
        return (HRESULT)params.hr;

    hr = d11thin_child_return( sizeof(struct d11thin_cmdlist), &d11thin_cmdlist_vtbl, params.list, ctx->device,
            (void **)list_out );
    if (hr == S_OK) impl_from_ID3D11CommandList( *list_out )->context_flags = ctx->context_flags;
    return hr;
}

static void STDMETHODCALLTYPE d11thin_context_ExecuteCommandList( ID3D11DeviceContext *iface,
        ID3D11CommandList *list, BOOL restore )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( iface );
    struct fe11_execute_command_list_params params;

    if (!list) { WARN( "ExecuteCommandList(NULL).\n" ); return; }

    memset( &params, 0, sizeof(params) );
    params.context = ctx->handle;
    if (list->lpVtbl != &d11thin_cmdlist_vtbl)
    {
        FIXME( "ExecuteCommandList with a foreign ID3D11CommandList %p — refusing.\n", list );
        return;
    }
    params.list = d11thin_handle( list );
    params.restore = restore ? 1 : 0;
    if (FE11_CALL( context_execute_command_list, &params ))
        ERR( "execute_command_list dispatch failed.\n" );

}

static void STDMETHODCALLTYPE d11thin_device5_GetImmediateContext1( ID3D11Device5 *iface,
        ID3D11DeviceContext1 **context )
{
    d11thin_device_GetImmediateContext( (ID3D11Device *)iface, (ID3D11DeviceContext **)context );
}

static HRESULT STDMETHODCALLTYPE d11thin_device5_CreateDeferredContext1( ID3D11Device5 *iface,
        UINT flags, ID3D11DeviceContext1 **context )
{
    return d11thin_device_CreateDeferredContext( (ID3D11Device *)iface, flags, (ID3D11DeviceContext **)context );
}

static HRESULT STDMETHODCALLTYPE d11thin_device5_CreateBlendState1( ID3D11Device5 *iface,
        const D3D11_BLEND_DESC1 *desc1, ID3D11BlendState1 **state )
{
    D3D11_BLEND_DESC desc;
    UINT i;

    if (state) *state = NULL;
    if (!desc1) return E_INVALIDARG;
    if (desc1->RenderTarget[0].LogicOpEnable)
    {
        struct d11thin_device *device = impl_from_ID3D11Device( (ID3D11Device *)iface );
        struct fe11_create_state_params params = {0};
        NTSTATUS status;
        HRESULT hr;

        params.device = device->handle;
        params.desc_ptr = (UINT64)(UINT_PTR)desc1;
        params.pad = 1;
        params.hr = (UINT32)E_FAIL;
        status = FE11_CALL( device_create_blend_state, &params );
        if (FAILED( hr = d11thin_created( status, params.hr, params.state, "CreateBlendState1" ) )) return hr;
        return d11thin_child_return( sizeof(struct d11thin_bs), &d11thin_bs1_vtbl, params.state, device, (void **)state );
    }
    memset( &desc, 0, sizeof(desc) );
    desc.AlphaToCoverageEnable = desc1->AlphaToCoverageEnable;
    desc.IndependentBlendEnable = desc1->IndependentBlendEnable;
    for (i = 0; i < 8; i++)
    {
        const D3D11_RENDER_TARGET_BLEND_DESC1 *s = &desc1->RenderTarget[i];
        D3D11_RENDER_TARGET_BLEND_DESC *d = &desc.RenderTarget[i];
        d->BlendEnable = s->BlendEnable;
        d->SrcBlend = s->SrcBlend; d->DestBlend = s->DestBlend; d->BlendOp = s->BlendOp;
        d->SrcBlendAlpha = s->SrcBlendAlpha; d->DestBlendAlpha = s->DestBlendAlpha;
        d->BlendOpAlpha = s->BlendOpAlpha;
        d->RenderTargetWriteMask = s->RenderTargetWriteMask;
    }
    return d11thin_device_CreateBlendState( (ID3D11Device *)iface, &desc, (ID3D11BlendState **)state );
}

static HRESULT STDMETHODCALLTYPE d11thin_device5_CreateRasterizerState1( ID3D11Device5 *iface,
        const D3D11_RASTERIZER_DESC1 *desc1, ID3D11RasterizerState1 **state )
{
    D3D11_RASTERIZER_DESC desc;

    if (state) *state = NULL;
    if (!desc1) return E_INVALIDARG;
    if (desc1->ForcedSampleCount)
    {
        struct d11thin_device *device = impl_from_ID3D11Device( (ID3D11Device *)iface );
        struct fe11_create_state_params params = {0};
        NTSTATUS status;
        HRESULT hr;

        params.device = device->handle;
        params.desc_ptr = (UINT64)(UINT_PTR)desc1;
        params.pad = 1;
        params.hr = (UINT32)E_FAIL;
        status = FE11_CALL( device_create_rasterizer, &params );
        if (FAILED( hr = d11thin_created( status, params.hr, params.state, "CreateRasterizerState1" ) )) return hr;
        return d11thin_child_return( sizeof(struct d11thin_rs), &d11thin_rs2_vtbl, params.state, device,
                (void **)state );
    }
    desc.FillMode = desc1->FillMode;
    desc.CullMode = desc1->CullMode;
    desc.FrontCounterClockwise = desc1->FrontCounterClockwise;
    desc.DepthBias = desc1->DepthBias;
    desc.DepthBiasClamp = desc1->DepthBiasClamp;
    desc.SlopeScaledDepthBias = desc1->SlopeScaledDepthBias;
    desc.DepthClipEnable = desc1->DepthClipEnable;
    desc.ScissorEnable = desc1->ScissorEnable;
    desc.MultisampleEnable = desc1->MultisampleEnable;
    desc.AntialiasedLineEnable = desc1->AntialiasedLineEnable;
    return d11thin_device_CreateRasterizerState( (ID3D11Device *)iface, &desc, (ID3D11RasterizerState **)state );
}
static HRESULT STDMETHODCALLTYPE d11thin_device5_CreateRasterizerState2( ID3D11Device5 *iface,
        const D3D11_RASTERIZER_DESC2 *desc2, ID3D11RasterizerState2 **state )
{
    D3D11_RASTERIZER_DESC1 desc1;
    if (state) *state = NULL;
    if (!desc2) return E_INVALIDARG;
    if (desc2->ConservativeRaster != D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF)
    {
        FIXME( "%p CreateRasterizerState2: conservative rasterization is not supported.\n", iface );
        return E_NOTIMPL;
    }
    memcpy( &desc1, desc2, sizeof(desc1) );
    return d11thin_device5_CreateRasterizerState1( iface, &desc1, (ID3D11RasterizerState1 **)state );
}
static void STDMETHODCALLTYPE d11thin_device5_GetImmediateContext2( ID3D11Device5 *iface,
        ID3D11DeviceContext2 **context )
{
    d11thin_device_GetImmediateContext( (ID3D11Device *)iface, (ID3D11DeviceContext **)context );
}
static void STDMETHODCALLTYPE d11thin_device5_GetImmediateContext3( ID3D11Device5 *iface,
        ID3D11DeviceContext3 **context )
{
    d11thin_device_GetImmediateContext( (ID3D11Device *)iface, (ID3D11DeviceContext **)context );
}

static void STDMETHODCALLTYPE d11thin_context4_CopySubresourceRegion1( ID3D11DeviceContext4 *iface,
        ID3D11Resource *dst, UINT dst_sub, UINT x, UINT y, UINT z,
        ID3D11Resource *src, UINT src_sub, const D3D11_BOX *box, UINT flags )
{
    d11thin_context_CopySubresourceRegion( (ID3D11DeviceContext *)iface, dst, dst_sub, x, y, z, src, src_sub, box );
}

static void STDMETHODCALLTYPE d11thin_context4_UpdateSubresource1( ID3D11DeviceContext4 *iface,
        ID3D11Resource *dst, UINT sub, const D3D11_BOX *box, const void *data,
        UINT row_pitch, UINT depth_pitch, UINT flags )
{
    d11thin_context_UpdateSubresource( (ID3D11DeviceContext *)iface, dst, sub, box, data, row_pitch, depth_pitch );
}

#define FE11_SET_CB1_PROXY(Stage)                                                           \
static void STDMETHODCALLTYPE d11thin_context4_##Stage##SetConstantBuffers1(                \
        ID3D11DeviceContext4 *iface, UINT start, UINT num, ID3D11Buffer *const *buffers,    \
        const UINT *first_constant, const UINT *num_constants )                             \
{                                                                                          \
    if (first_constant || num_constants)                                                   \
    {                                                                                      \
        FIXME( "%p " #Stage "SetConstantBuffers1: constant buffer offsets are not supported " \
               "(ConstantBufferOffsetting = FALSE); nothing bound.\n", iface );            \
        return;                                                                            \
    }                                                                                      \
    d11thin_context_##Stage##SetConstantBuffers( (ID3D11DeviceContext *)iface, start, num, buffers ); \
}
FE11_SET_CB1_PROXY( VS )
FE11_SET_CB1_PROXY( HS )
FE11_SET_CB1_PROXY( DS )
FE11_SET_CB1_PROXY( GS )
FE11_SET_CB1_PROXY( PS )
FE11_SET_CB1_PROXY( CS )

static void STDMETHODCALLTYPE d11thin_context4_DiscardResource( ID3D11DeviceContext4 *iface, ID3D11Resource *resource ) {}
static void STDMETHODCALLTYPE d11thin_context4_DiscardView( ID3D11DeviceContext4 *iface, ID3D11View *view ) {}
static void STDMETHODCALLTYPE d11thin_context4_DiscardView1( ID3D11DeviceContext4 *iface, ID3D11View *view,
        const D3D11_RECT *rects, UINT rect_count ) {}

static void STDMETHODCALLTYPE d11thin_context4_ClearView( ID3D11DeviceContext4 *iface,
        ID3D11View *view, const FLOAT color[4], const D3D11_RECT *rects, UINT rect_count )
{
    struct fe11_clear_view_rects_params params = {0};

    if (!view || !color || (rects && !rect_count)) return;
    params.context = impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)iface )->handle;
    params.view = d11thin_handle( view );
    memcpy( params.color, color, sizeof(params.color) );
    params.rects_ptr = (UINT64)(UINT_PTR)rects;
    params.num_rects = rects ? rect_count : 0;
    FE11_CALL( context_clear_view_rects, &params );
}

static HRESULT STDMETHODCALLTYPE d11thin_device5_CreateDeviceContextState( ID3D11Device5 *iface, UINT flags,
        const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk_version, REFIID emulated,
        D3D_FEATURE_LEVEL *chosen, ID3DDeviceContextState **state )
{
    struct d11thin_device *device = impl_from_ID3D11Device( (ID3D11Device *)iface );
    struct fe11_create_context_state_params params = {0};
    NTSTATUS status;
    HRESULT hr;
    UINT i;

    TRACE( "iface %p, flags %#x, level_count %u, emulated %s, state %p.\n", iface, flags, level_count,
           debugstr_guid(emulated), state );
    if (state) *state = NULL;
    if (chosen) *chosen = 0;
    if (!emulated || !levels || !level_count || level_count > FE11_MAX_FEATURE_LEVELS) return E_INVALIDARG;
    params.device = device->handle;
    params.flags = flags;
    params.sdk_version = sdk_version;
    params.level_count = level_count;
    params.want_state = !!state;
    for (i = 0; i < level_count; i++) params.levels[i] = levels[i];
    memcpy( params.iid, emulated, sizeof(params.iid) );
    params.hr = (UINT32)E_FAIL;
    if ((status = FE11_CALL( device_create_context_state, &params )))
    {
        ERR( "CreateDeviceContextState dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    hr = (HRESULT)params.hr;
    if (chosen) *chosen = params.chosen;
    if (FAILED( hr ) || !params.state) return hr;
    return d11thin_child_return( sizeof(struct d11thin_ctxstate), &d11thin_ctxstate_vtbl, params.state, device,
            (void **)state );
}

static void STDMETHODCALLTYPE d11thin_context4_SwapDeviceContextState( ID3D11DeviceContext4 *iface,
        ID3DDeviceContextState *state, ID3DDeviceContextState **previous )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)iface );
    struct fe11_context_swap_state_params params = {0};

    if (previous) *previous = NULL;
    if (!state) return;
    params.context = ctx->handle;
    params.state = d11thin_handle( state );
    if (FE11_CALL( context_swap_state, &params ))
    {
        ERR( "SwapDeviceContextState dispatch failed.\n" );
        return;
    }
    if (!previous) d11thin_native_release( params.previous );
    else if (params.previous_proxy) *previous = d11thin_got( params.previous_proxy );
    else if (params.previous)
        *previous = d11thin_child_new( sizeof(struct d11thin_ctxstate), &d11thin_ctxstate_vtbl, params.previous,
                ctx->device, NULL );
}

static HRESULT STDMETHODCALLTYPE d11thin_device5_CreateDeferredContext2( ID3D11Device5 *iface,
        UINT flags, ID3D11DeviceContext2 **context )
{ return d11thin_device_CreateDeferredContext( (ID3D11Device *)iface, flags, (ID3D11DeviceContext **)context ); }

static HRESULT STDMETHODCALLTYPE d11thin_device5_CreateDeferredContext3( ID3D11Device5 *iface,
        UINT flags, ID3D11DeviceContext3 **context )
{ return d11thin_device_CreateDeferredContext( (ID3D11Device *)iface, flags, (ID3D11DeviceContext **)context ); }

static HRESULT STDMETHODCALLTYPE d11thin_device5_CheckMultisampleQualityLevels1( ID3D11Device5 *iface,
        DXGI_FORMAT format, UINT sample_count, UINT flags, UINT *levels )
{
    if (!flags) return d11thin_device_CheckMultisampleQualityLevels( (ID3D11Device *)iface, format, sample_count, levels );
    if (levels) *levels = 0;
    return flags == D3D11_CHECK_MULTISAMPLE_QUALITY_LEVELS_TILED_RESOURCE ? S_OK : E_INVALIDARG;
}

static void STDMETHODCALLTYPE d11thin_device5_GetResourceTiling( ID3D11Device5 *iface, ID3D11Resource *resource,
        UINT *tile_count, D3D11_PACKED_MIP_DESC *mip_desc, D3D11_TILE_SHAPE *tile_shape,
        UINT *subresource_tiling_count, UINT first_subresource_tiling, D3D11_SUBRESOURCE_TILING *subresource_tiling )
{
    if (tile_count) *tile_count = 0;
    if (mip_desc) memset( mip_desc, 0, sizeof(*mip_desc) );
    if (tile_shape) memset( tile_shape, 0, sizeof(*tile_shape) );
    if (subresource_tiling_count) *subresource_tiling_count = 0;
}

#define D11THIN_CREATE_TEXTURE1( Method, DESC1, DESC, IFACE1, IFACE )                       \
static HRESULT STDMETHODCALLTYPE d11thin_device5_##Method##1( ID3D11Device5 *iface,         \
        const DESC1 *desc, const D3D11_SUBRESOURCE_DATA *data, IFACE1 **texture )           \
{                                                                                          \
    if (texture) *texture = NULL;                                                           \
    if (!desc) return E_INVALIDARG;                                                         \
    if (desc->TextureLayout != D3D11_TEXTURE_LAYOUT_UNDEFINED)                              \
    {                                                                                      \
        FIXME( "%p " #Method "1: texture layout %u is not supported.\n", iface, desc->TextureLayout ); \
        return E_INVALIDARG;                                                                \
    }                                                                                      \
    return d11thin_device_##Method( (ID3D11Device *)iface, (const DESC *)desc, data, (IFACE **)texture ); \
}
D11THIN_CREATE_TEXTURE1( CreateTexture2D, D3D11_TEXTURE2D_DESC1, D3D11_TEXTURE2D_DESC, ID3D11Texture2D1, ID3D11Texture2D )
D11THIN_CREATE_TEXTURE1( CreateTexture3D, D3D11_TEXTURE3D_DESC1, D3D11_TEXTURE3D_DESC, ID3D11Texture3D1, ID3D11Texture3D )

#define D11THIN_CREATE_VIEW1( Method, DESC1, DESC, IFACE1, IFACE )                          \
static HRESULT STDMETHODCALLTYPE d11thin_device5_##Method##1( ID3D11Device5 *iface,         \
        ID3D11Resource *resource, const DESC1 *desc, IFACE1 **view )                        \
{                                                                                          \
    if (view) *view = NULL;                                                                 \
    if (desc && (((UINT)desc->ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D && desc->Texture2D.PlaneSlice) \
            || ((UINT)desc->ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY && desc->Texture2DArray.PlaneSlice))) \
    {                                                                                      \
        FIXME( "%p " #Method "1: planes are not supported.\n", iface );                     \
        return E_INVALIDARG;                                                                \
    }                                                                                      \
    return d11thin_device_##Method( (ID3D11Device *)iface, resource, (const DESC *)desc, (IFACE **)view ); \
}
D11THIN_CREATE_VIEW1( CreateShaderResourceView, D3D11_SHADER_RESOURCE_VIEW_DESC1, D3D11_SHADER_RESOURCE_VIEW_DESC, ID3D11ShaderResourceView1, ID3D11ShaderResourceView )
D11THIN_CREATE_VIEW1( CreateRenderTargetView, D3D11_RENDER_TARGET_VIEW_DESC1, D3D11_RENDER_TARGET_VIEW_DESC, ID3D11RenderTargetView1, ID3D11RenderTargetView )
D11THIN_CREATE_VIEW1( CreateUnorderedAccessView, D3D11_UNORDERED_ACCESS_VIEW_DESC1, D3D11_UNORDERED_ACCESS_VIEW_DESC, ID3D11UnorderedAccessView1, ID3D11UnorderedAccessView )

static HRESULT STDMETHODCALLTYPE d11thin_device5_CreateQuery1( ID3D11Device5 *iface, const D3D11_QUERY_DESC1 *desc,
        ID3D11Query1 **query )
{
    HRESULT hr;

    if (query) *query = NULL;
    if (!desc || (desc->ContextType != D3D11_CONTEXT_TYPE_ALL && desc->ContextType != D3D11_CONTEXT_TYPE_3D))
        return E_INVALIDARG;
    hr = d11thin_device_CreateQuery( (ID3D11Device *)iface, (const D3D11_QUERY_DESC *)desc, (ID3D11Query **)query );
    if (hr == S_OK) impl_from_ID3D11Query( (ID3D11Query *)*query )->context_type = desc->ContextType;
    return hr;
}

static BOOL STDMETHODCALLTYPE d11thin_context4_IsAnnotationEnabled( ID3D11DeviceContext4 *iface ) { return FALSE; }
static void STDMETHODCALLTYPE d11thin_context4_SetMarkerInt( ID3D11DeviceContext4 *iface, const WCHAR *label, int data ) {}
static void STDMETHODCALLTYPE d11thin_context4_BeginEventInt( ID3D11DeviceContext4 *iface, const WCHAR *label, int data ) {}
static void STDMETHODCALLTYPE d11thin_context4_EndEvent( ID3D11DeviceContext4 *iface ) {}

static void STDMETHODCALLTYPE d11thin_context4_SetHardwareProtectionState( ID3D11DeviceContext4 *iface, BOOL enable )
{
    if (enable) FIXME( "%p: there is no hardware protection.\n", iface );
}
static void STDMETHODCALLTYPE d11thin_context4_GetHardwareProtectionState( ID3D11DeviceContext4 *iface, BOOL *enable )
{
    if (enable) *enable = FALSE;
}

struct d11thin_event_wait
{
    struct d11thin_event_wait *next;
    UINT64 fence;
    UINT64 value;
    HANDLE event;
};

static SRWLOCK d11thin_event_lock = SRWLOCK_INIT;
static struct d11thin_event_wait *d11thin_event_waits;
static BOOL d11thin_event_thread_running;

static UINT64 d11thin_fence_completed( UINT64 fence )
{
    struct fe11_fence_get_completed_params params = { fence, 0 };
    if (FE11_CALL( fence_get_completed, &params )) return 0;
    return params.value;
}

static DWORD WINAPI d11thin_event_thread( void *arg )
{
    struct d11thin_event_wait *wait, **link, *done;
    UINT idle = 0;
    BOOL last;

    SetThreadDescription( GetCurrentThread(), L"igx_d3d11_events" );
    for (;;)
    {
        done = NULL;
        AcquireSRWLockExclusive( &d11thin_event_lock );
        for (link = &d11thin_event_waits; (wait = *link);)
        {
            if (d11thin_fence_completed( wait->fence ) < wait->value)
            {
                link = &wait->next;
                continue;
            }
            *link = wait->next;
            wait->next = done;
            done = wait;
        }
        if ((last = !d11thin_event_waits)) d11thin_event_thread_running = FALSE;
        idle = done ? 0 : idle + 1;
        ReleaseSRWLockExclusive( &d11thin_event_lock );
        while ((wait = done))
        {
            done = wait->next;
            SetEvent( wait->event );
            CloseHandle( wait->event );
            d11thin_native_release( wait->fence );
            free( wait );
        }
        if (last) return 0;
        Sleep( idle < 2000 ? 1 : 20 );
    }
}

static HRESULT d11thin_event_on_completion( UINT64 fence, UINT64 value, HANDLE event )
{
    struct fe11_child_addref_params params = { fence };
    struct d11thin_event_wait *wait;
    HANDLE thread;
    HRESULT hr = S_OK;

    if (d11thin_fence_completed( fence ) >= value) return SetEvent( event ) ? S_OK : E_INVALIDARG;
    if (!(wait = malloc( sizeof(*wait) ))) return E_OUTOFMEMORY;
    if (!DuplicateHandle( GetCurrentProcess(), event, GetCurrentProcess(), &wait->event, EVENT_MODIFY_STATE, FALSE, 0 ))
    {
        free( wait );
        return E_INVALIDARG;
    }
    wait->fence = fence;
    wait->value = value;
    FE11_CALL( child_addref, &params );
    AcquireSRWLockExclusive( &d11thin_event_lock );
    if (!d11thin_event_thread_running)
    {
        if ((thread = CreateThread( NULL, 0, d11thin_event_thread, NULL, 0, NULL )))
        {
            CloseHandle( thread );
            d11thin_event_thread_running = TRUE;
        }
        else hr = E_OUTOFMEMORY;
    }
    if (hr == S_OK)
    {
        wait->next = d11thin_event_waits;
        d11thin_event_waits = wait;
    }
    ReleaseSRWLockExclusive( &d11thin_event_lock );
    if (hr != S_OK)
    {
        CloseHandle( wait->event );
        d11thin_native_release( fence );
        free( wait );
    }
    return hr;
}

static HRESULT d11thin_fence_op( ID3D11DeviceContext4 *iface, UINT64 fence, UINT64 value, BOOL wait )
{
    struct fe11_context_fence_params params = {0};

    params.context = impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)iface )->handle;
    params.fence = fence;
    params.value = value;
    params.wait = wait;
    params.hr = (UINT32)E_FAIL;
    if (FE11_CALL( context_fence, &params )) return E_FAIL;
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d11thin_context4_Signal( ID3D11DeviceContext4 *iface, ID3D11Fence *fence, UINT64 value )
{
    return fence ? d11thin_fence_op( iface, d11thin_handle( fence ), value, FALSE ) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE d11thin_context4_Wait( ID3D11DeviceContext4 *iface, ID3D11Fence *fence, UINT64 value )
{
    return fence ? d11thin_fence_op( iface, d11thin_handle( fence ), value, TRUE ) : E_INVALIDARG;
}

static UINT64 d11thin_create_fence( struct d11thin_device *device, UINT64 value, UINT flags, HRESULT *hr )
{
    struct fe11_create_fence_params params = {0};
    NTSTATUS status;

    params.device = device->handle;
    params.initial_value = value;
    params.flags = flags;
    params.hr = (UINT32)E_FAIL;
    status = FE11_CALL( device_create_fence, &params );
    *hr = d11thin_created( status, params.hr, params.fence, "CreateFence" );
    return SUCCEEDED( *hr ) ? params.fence : 0;
}

static HRESULT d11thin_flush_event( struct d11thin_device *device, HANDLE event )
{
    ID3D11DeviceContext4 *context = (ID3D11DeviceContext4 *)&device->immediate_context->ID3D11DeviceContext_iface;
    UINT64 fence = (UINT64)InterlockedCompareExchange64( &device->flush_fence, 0, 0 ), value;
    HRESULT hr;

    if (!fence)
    {
        if (!(fence = d11thin_create_fence( device, 0, D3D11_FENCE_FLAG_NONE, &hr ))) return hr;
        if (InterlockedCompareExchange64( &device->flush_fence, (LONG64)fence, 0 ))
        {
            d11thin_release_handle( fence );
            fence = (UINT64)InterlockedCompareExchange64( &device->flush_fence, 0, 0 );
        }
    }
    EnterCriticalSection( &device->immediate_context->lock );
    value = (UINT64)++device->flush_value;
    if (SUCCEEDED( hr = d11thin_fence_op( context, fence, value, FALSE ) )) ID3D11DeviceContext4_Flush( context );
    LeaveCriticalSection( &device->immediate_context->lock );
    if (SUCCEEDED( hr )) hr = d11thin_event_on_completion( fence, value, event );
    return hr;
}

static void STDMETHODCALLTYPE d11thin_context4_Flush1( ID3D11DeviceContext4 *iface, D3D11_CONTEXT_TYPE type, HANDLE event )
{
    struct d11thin_context *ctx = impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)iface );
    HRESULT hr;

    if (ctx->deferred) return;
    if (!event) d11thin_context_Flush( (ID3D11DeviceContext *)iface );
    else if (FAILED( hr = d11thin_flush_event( ctx->device, event ) ))
        ERR( "%p Flush1: event %p will not be set, hr %#lx.\n", iface, event, (long)hr );
}

static HRESULT STDMETHODCALLTYPE d11thin_dxgidev_EnqueueSetEvent( IDXGIDevice3 *iface, HANDLE event )
{
    return event ? d11thin_flush_event( impl_from_IDXGIDevice( iface ), event ) : DXGI_ERROR_INVALID_CALL;
}

#define D11THIN_FENCE_SHARED (D3D11_FENCE_FLAG_SHARED | D3D11_FENCE_FLAG_SHARED_CROSS_ADAPTER)
#define D11THIN_FENCE_KNOWN (D11THIN_FENCE_SHARED | D3D11_FENCE_FLAG_NONE | D3D11_FENCE_FLAG_NON_MONITORED)

static HRESULT STDMETHODCALLTYPE d11thin_device5_CreateFence( ID3D11Device5 *iface, UINT64 value,
        D3D11_FENCE_FLAG flags, REFIID riid, void **out )
{
    struct d11thin_device *device = impl_from_ID3D11Device( (ID3D11Device *)iface );
    struct d11thin_fence *object;
    UINT64 handle;
    HRESULT hr;

    if (out) *out = NULL;
    if (!out || !riid) return E_INVALIDARG;
    if (flags & ~D11THIN_FENCE_KNOWN) return E_INVALIDARG;
    if (!(handle = d11thin_create_fence( device, value, D3D11_FENCE_FLAG_NONE, &hr ))) return hr;
    if (!(object = d11thin_child_new( sizeof(*object), &d11thin_fence_vtbl, handle, device, NULL ))) return E_OUTOFMEMORY;
    object->shared = !!(flags & D11THIN_FENCE_SHARED);
    hr = ID3D11Fence_QueryInterface( &object->ID3D11Fence_iface, riid, out );
    d11thin_child_release( &object->child );
    return hr;
}

static HRESULT STDMETHODCALLTYPE d11thin_fence_CreateSharedHandle( ID3D11Fence *iface,
        const SECURITY_ATTRIBUTES *attributes, DWORD access, const WCHAR *name, HANDLE *handle )
{
    struct fe11_shared_fence_params params = {0};

    if (!handle) return E_INVALIDARG;
    *handle = NULL;
    if (!CONTAINING_RECORD( iface, struct d11thin_fence, ID3D11Fence_iface )->shared) return E_INVALIDARG;
    if (!d11thin_bridge_ready()) return E_FAIL;
    params.fence = d11thin_handle( iface );
    params.hr = (UINT32)E_FAIL;
    if (FE11_CALL( shared_fence, &params )) return E_FAIL;
    if (FAILED( (HRESULT)params.hr )) return (HRESULT)params.hr;
    return d11thin_bridge.share_fence( params.backend, attributes, name, handle );
}

static HRESULT STDMETHODCALLTYPE d11thin_device5_OpenSharedFence( ID3D11Device5 *iface, HANDLE handle, REFIID riid, void **out )
{
    struct d11thin_device *device = impl_from_ID3D11Device( (ID3D11Device *)iface );
    struct fe11_shared_fence_params params = {0};
    struct d11thin_fence *object;
    ID3D12Fence *source;
    NTSTATUS status;
    HRESULT hr;

    if (out) *out = NULL;
    if (!out || !riid || !handle) return E_INVALIDARG;
    if (!d11thin_bridge_ready()) return E_FAIL;
    if (FAILED( hr = d11thin_bridge.open_fence( handle, &source, &params.backend ) )) return hr;
    params.device = device->handle;
    params.hr = (UINT32)E_FAIL;
    status = FE11_CALL( shared_fence, &params );
    ID3D12Fence_Release( source );
    if (FAILED( hr = d11thin_created( status, params.hr, params.fence, "OpenSharedFence" ) )) return hr;
    if (!(object = d11thin_child_new( sizeof(*object), &d11thin_fence_vtbl, params.fence, device, NULL ))) return E_OUTOFMEMORY;
    object->shared = TRUE;
    hr = ID3D11Fence_QueryInterface( &object->ID3D11Fence_iface, riid, out );
    d11thin_child_release( &object->child );
    return hr;
}

static UINT64 STDMETHODCALLTYPE d11thin_fence_GetCompletedValue( ID3D11Fence *iface )
{
    return d11thin_fence_completed( d11thin_handle( iface ) );
}

static HRESULT STDMETHODCALLTYPE d11thin_fence_SetEventOnCompletion( ID3D11Fence *iface, UINT64 value, HANDLE event )
{
    UINT64 fence = d11thin_handle( iface );
    HRESULT hr;

    if (event) return d11thin_event_on_completion( fence, value, event );
    if (d11thin_fence_completed( fence ) >= value) return S_OK;
    if (!(event = CreateEventW( NULL, TRUE, FALSE, NULL ))) return E_OUTOFMEMORY;
    if (SUCCEEDED( hr = d11thin_event_on_completion( fence, value, event ) )) WaitForSingleObject( event, INFINITE );
    CloseHandle( event );
    return hr;
}

#include "fe11_proxy_gen.h"

HRESULT WINAPI igamecx_d11_shared_surface_transfer_probe( ID3D11Device *iface,
        UINT64 lease, UINT64 broker_id, UINT width, UINT height, UINT operation,
        UINT *broker_status )
{
    struct fe11_shared_surface_transfer_params params;
    NTSTATUS status;

    if (broker_status) *broker_status = 0xc0000001u;
    if (!iface || iface->lpVtbl != (const ID3D11DeviceVtbl *)&d11thin_device5_vtbl || !broker_status)
        return E_INVALIDARG;
    memset( &params, 0, sizeof(params) );
    params.device = impl_from_ID3D11Device( iface )->handle;
    params.lease = lease;
    params.broker_id = broker_id;
    params.width = width;
    params.height = height;
    params.operation = operation;
    params.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    params.hr = (UINT)E_FAIL;
    status = FE11_CALL( shared_surface_transfer, &params );
    *broker_status = params.broker_status;
    if (status)
    {
        ERR( "shared-surface transfer dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    if (params.resource) d11thin_release_handle( params.resource );
    return (HRESULT)params.hr;
}

static UINT64 d11thin_get_shared_device_id( struct d11thin_device *device )
{
    UINT64 id = (UINT64)InterlockedCompareExchange64( &device->shared_device_id, 0, 0 );
    unsigned int status = STATUS_SUCCESS;

    if (id) return id;
    SERVER_START_REQ( igamecx_shared_device_register )
    {
        status = wine_server_call( req );
        if (!status) id = reply->device_id;
    }
    SERVER_END_REQ;
    if (status || !id) return 0;
    if (InterlockedCompareExchange64( &device->shared_device_id, (LONG64)id, 0 ))
    {
        SERVER_START_REQ( igamecx_shared_device_unregister )
        {
            req->device_id = id;
            wine_server_call( req );
        }
        SERVER_END_REQ;
        return (UINT64)InterlockedCompareExchange64( &device->shared_device_id, 0, 0 );
    }
    return id;
}

static HRESULT d11thin_create_shared_texture_port( ID3D11Device *iface,
        UINT token, UINT format, UINT width, UINT height, UINT misc_flags,
        const D3D11_SUBRESOURCE_DATA *initial_data, UINT *created_token,
        ID3D11Texture2D **texture, UINT *port )
{
    struct fe11_shared_surface_transfer_params transfer = {0};
    struct fe11_shared_surface_make_texture_flags_params make = {0};
    struct fe11_shared_surface_bind_lifetime_params bind = {0};
    struct d11thin_texture *object;
    struct d11thin_device *device;
    UINT server_token = 0, server_width = 0, server_height = 0, server_format = 0, server_misc = 0;
    UINT64 lease = 0, broker_id = 0, generation = 0, shared_device_id;
    obj_handle_t server_handle = 0;
    unsigned int server_status = STATUS_SUCCESS;
    NTSTATUS call_status;
    HRESULT hr = E_FAIL;
    unsigned int retry;

    if (texture) *texture = NULL;
    if (created_token) *created_token = 0;
    if (!iface || iface->lpVtbl != (const ID3D11DeviceVtbl *)&d11thin_device5_vtbl || !texture || !created_token
            || (token && initial_data)
            || (!token && misc_flags != D3D11_RESOURCE_MISC_SHARED
                    && misc_flags != D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)
            || (!token && (!width || !height || !d11thin_shared_format( format )))
            || !d11thin_unixlib_ready()) return E_INVALIDARG;
    device = impl_from_ID3D11Device( iface );
    if (!(shared_device_id = d11thin_get_shared_device_id( device )))
    {
        hr = E_FAIL;
        goto fail;
    }

    SERVER_START_REQ( igamecx_shared_surface_prepare )
    {
        req->token = token;
        req->width = width;
        req->height = height;
        req->format = format;
        req->misc_flags = token ? 0 : misc_flags;
        req->device_id = shared_device_id;
        server_status = wine_server_call( req );
        if (!server_status)
        {
            server_token = reply->token;
            lease = reply->lease;
            server_width = reply->width;
            server_height = reply->height;
            server_format = reply->format;
            server_misc = reply->misc_flags;
            broker_id = reply->broker_id;
            generation = reply->generation;
        }
    }
    SERVER_END_REQ;
    if (server_status || !server_token || !lease || !broker_id || !generation
            || !server_width || !server_height || !d11thin_shared_format( server_format )
            || (server_misc != D3D11_RESOURCE_MISC_SHARED
                && server_misc != D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)
            || (!token && server_format != format))
    {
        ERR( "shared texture prepare failed status %#x.\n", server_status );
        if (server_status == STATUS_INVALID_HANDLE) hr = DXGI_ERROR_NOT_FOUND;
        else if (server_status == STATUS_ACCESS_DENIED) hr = E_ACCESSDENIED;
        goto fail;
    }

    transfer.device = impl_from_ID3D11Device( iface )->handle;
    transfer.lease = lease;
    transfer.broker_id = broker_id;
    transfer.width = server_width;
    transfer.height = server_height;
    transfer.format = server_format;
    transfer.operation = token ? FE11_SHARED_OPEN : FE11_SHARED_CREATE;
    transfer.keep_port = !!port;
    transfer.hr = (UINT)E_FAIL;
    call_status = FE11_CALL( shared_surface_transfer, &transfer );
    if (call_status || FAILED( (HRESULT)transfer.hr ) || !transfer.resource)
    {
        ERR( "shared texture transfer failed dispatch %#lx hr %#x broker %#x.\n",
             (long)call_status, transfer.hr, transfer.broker_status );
        if (!call_status && FAILED( (HRESULT)transfer.hr )) hr = (HRESULT)transfer.hr;
        goto fail;
    }

    make.device = transfer.device;
    make.resource = transfer.resource;
    make.misc_flags = server_misc;
    make.shared_token = server_token;
    transfer.resource = 0;
    if (initial_data)
    {
        make.initial_data_ptr = (UINT64)(UINT_PTR)initial_data->pSysMem;
        make.initial_row_pitch = initial_data->SysMemPitch;
        make.initial_slice_pitch = initial_data->SysMemSlicePitch;
    }
    make.hr = (UINT)E_FAIL;
    call_status = FE11_CALL( shared_surface_make_texture_flags, &make );
    if (call_status || FAILED( (HRESULT)make.hr ) || !make.texture || !make.ticket)
    {
        ERR( "shared texture FE creation failed dispatch %#lx hr %#x.\n",
             (long)call_status, make.hr );
        if (!call_status && FAILED( (HRESULT)make.hr )) hr = (HRESULT)make.hr;
        goto fail;
    }

    for (retry = 0; retry < 100; ++retry)
    {
        SERVER_START_REQ( igamecx_shared_surface_commit )
        {
            req->lease = lease;
            server_status = wine_server_call( req );
            if (!server_status) server_handle = reply->handle;
        }
        SERVER_END_REQ;
        if (server_status != STATUS_RETRY) break;
        Sleep( 10 );
    }
    if (server_status || !server_handle)
    {
        ERR( "shared texture commit failed status %#x.\n", server_status );
        goto fail;
    }
    lease = 0;
    bind.ticket = make.ticket;
    bind.server_cookie = broker_id;
    bind.generation = generation;
    bind.server_handle = server_handle;
    bind.hr = (UINT)E_FAIL;
    call_status = FE11_CALL( shared_surface_bind_lifetime, &bind );
    if (call_status || FAILED( (HRESULT)bind.hr ))
    {
        ERR( "shared texture lifetime bind failed dispatch %#lx hr %#x.\n",
             (long)call_status, bind.hr );
        if (!call_status && FAILED( (HRESULT)bind.hr )) hr = (HRESULT)bind.hr;
        goto fail;
    }
    server_handle = 0;

    object = d11thin_texture_new( device, make.texture );
    make.texture = 0;
    if (!object)
    {
        hr = E_OUTOFMEMORY;
        goto fail;
    }
    object->shared_token = server_token;
    object->shared_misc_flags = server_misc;
    object->shared_view_handle = bind.server_handle;
    *created_token = server_token;
    *texture = &object->ID3D11Texture2D_iface;
    if (port) *port = transfer.port;
    return S_OK;

fail:
    if (server_handle) CloseHandle( (HANDLE)(ULONG_PTR)server_handle );
    if (make.texture) d11thin_release_handle( make.texture );
    if (make.resource) d11thin_release_handle( make.resource );
    if (transfer.resource) d11thin_release_handle( transfer.resource );
    if (lease)
    {
        SERVER_START_REQ( igamecx_shared_surface_abort )
        {
            req->lease = lease;
            server_status = wine_server_call( req );
        }
        SERVER_END_REQ;
    }
    return hr;
}

static HRESULT d11thin_create_shared_texture( ID3D11Device *iface,
        UINT token, UINT format, UINT width, UINT height, UINT misc_flags,
        const D3D11_SUBRESOURCE_DATA *initial_data, UINT *created_token,
        ID3D11Texture2D **texture )
{
    return d11thin_create_shared_texture_port( iface, token, format, width, height, misc_flags, initial_data,
            created_token, texture, NULL );
}

HRESULT WINAPI igamecx_d11_share_surface( ID3D11Device *iface, UINT token, UINT format, UINT width, UINT height,
        UINT *created_token, ID3D11Texture2D **texture, UINT *port )
{
    D3D11_TEXTURE2D_DESC desc;
    HRESULT hr;

    *port = 0;
    hr = d11thin_create_shared_texture_port( iface, token, token ? 0 : format, token ? 0 : width,
            token ? 0 : height, token ? 0 : D3D11_RESOURCE_MISC_SHARED, NULL, created_token, texture, port );
    if (FAILED(hr)) return hr;
    ID3D11Texture2D_GetDesc( *texture, &desc );
    if (!*port || (format && (desc.Format != format || desc.Width != width || desc.Height != height)))
    {
        ID3D11Texture2D_Release( *texture );
        *texture = NULL;
        return E_INVALIDARG;
    }
    return S_OK;
}

HRESULT WINAPI igamecx_d11_shared_surface_texture_probe( ID3D11Device *iface,
        UINT token, UINT width, UINT height, UINT *created_token, ID3D11Texture2D **texture )
{
    return d11thin_create_shared_texture( iface, token, DXGI_FORMAT_B8G8R8A8_UNORM,
                                          width, height, D3D11_RESOURCE_MISC_SHARED,
                                          NULL, created_token, texture );
}

static BOOL d11thin_create_device( IDXGIAdapter *caller_adapter, D3D_DRIVER_TYPE driver_type, UINT flags,
        const D3D_FEATURE_LEVEL *feature_levels, UINT levels,
        ID3D11Device **device_out, D3D_FEATURE_LEVEL *obtained_fl,
        ID3D11DeviceContext **immediate_context, HRESULT *hr,
        ID3D12Device *device12, UINT64 native_device12, UINT64 native_queue12 )
{
    struct fe11_create_device_on12_params on12;
    struct fe11_create_device_params params;
    struct d11thin_device *device;
    struct d11thin_context *ctx;
    NTSTATUS status;

    if (!d11thin_backend_requested()) return FALSE;

    if (driver_type != D3D_DRIVER_TYPE_HARDWARE && driver_type != D3D_DRIVER_TYPE_UNKNOWN)
        FIXME( "driver_type %#x — d12mt always uses the system default Metal device.\n", driver_type );

    if (!d11thin_unixlib_ready())
    {
        ERR( "d11thin backend selected but unixlib unavailable (see errors above).\n" );
        *hr = E_FAIL;
        return TRUE;
    }

    if (feature_levels && levels > FE11_MAX_FEATURE_LEVELS)
    {
        ERR_(winediag)( "iGameCX d11thin: D3D11CreateDevice asked for %u feature levels, the "
                        "wire carries %u -- REFUSED (truncating would let the buffer size "
                        "decide the negotiation).\n", levels, (UINT)FE11_MAX_FEATURE_LEVELS );
        *hr = E_INVALIDARG;
        return TRUE;
    }

    memset( &params, 0, sizeof(params) );
    params.flags = flags;
    params.hr = (UINT32)E_FAIL;

    params.requested_count = levels;
    if (feature_levels)
    {
        UINT i;
        params.requested_flags |= FE11_FL_HAVE_ARRAY;
        for (i = 0; i < levels; i++)
            params.requested_fl[i] = (UINT32)feature_levels[i];
    }

    {
        static int calls;
        {
            ERR_(winediag)( "iGameCX d11thin: D3D11CreateDevice #%d flags=%#x%s%s%s%s driver_type=%#x\n",
                            ++calls, flags,
                            (flags & 0x800) ? " VIDEO_SUPPORT" : "",
                            (flags & 0x2)   ? " DEBUG" : "",
                            (flags & 0x20)  ? " BGRA_SUPPORT" : "",
                            (flags & 0x1)   ? " SINGLETHREADED" : "",
                            driver_type );
        }
    }

    if (device12)
    {
        on12.create = params;
        on12.device12 = native_device12;
        on12.queue12 = native_queue12;
        status = FE11_CALL( create_device_on12, &on12 );
        params = on12.create;
    }
    else status = FE11_CALL( create_device, &params );
    if (status)
    {
        ERR( "create_device dispatch failed, status %#lx.\n", (long)status );
        *hr = E_FAIL;
        return TRUE;
    }
    if (FAILED( (HRESULT)params.hr ) || !params.device || !params.immediate_context)
    {
        ERR_(winediag)( "iGameCX d11thin: native D3D11CreateDevice failed, hr %#x.\n", params.hr );
        if (params.device) d11thin_release_handle( params.device );
        if (params.immediate_context) d11thin_release_handle( params.immediate_context );
        *hr = (HRESULT)params.hr;
        return TRUE;
    }

    if (!(device = calloc( 1, sizeof(*device) ))
            || !(ctx = d11thin_context_new( device, params.immediate_context, FALSE, 0 )))
    {
        free( device );
        d11thin_release_handle( params.immediate_context );
        d11thin_release_handle( params.device );
        *hr = E_OUTOFMEMORY;
        return TRUE;
    }

    device->ID3D11Device_iface.lpVtbl = (const ID3D11DeviceVtbl *)&d11thin_device5_vtbl;
    device->ID3D11FEWrapDevice_iface.lpVtbl = &d11thin_wrapdev_vtbl;
    device->ID3D11On12Device1_iface.lpVtbl = &d11thin_on12_vtbl;
    device->device12 = device12;
    if (device12) ID3D12Device_AddRef( device12 );
    device->IDXGIDevice_iface.lpVtbl = &d11thin_dxgidev_vtbl;
    device->ID3D11Multithread_iface.lpVtbl = &d11thin_device_multithread_vtbl;
    device->refcount = 1;
    device->handle = params.device;
    device->creation_flags = flags;
    device->feature_level = (D3D_FEATURE_LEVEL)params.obtained_fl;
    device->immediate_context = ctx;

    if (caller_adapter)
    {
        device->adapter = caller_adapter;
        IDXGIAdapter_AddRef( device->adapter );
    }
    else
    {
        IDXGIFactory1 *factory = NULL;
        HRESULT adapter_hr;

        if (FAILED( adapter_hr = CreateDXGIFactory1( &IID_IDXGIFactory1, (void **)&factory ) ))
            ERR_(winediag)( "iGameCX d11thin: CreateDXGIFactory1 failed, hr %#lx -- this device has "
                            "no adapter and IDXGIDevice::GetAdapter will fail loud "
                            "(P6-190 WORK-RECORD-09).\n", (long)adapter_hr );
        else
        {
            if (FAILED( adapter_hr = IDXGIFactory1_EnumAdapters( factory, 0, &device->adapter ) ))
            {
                device->adapter = NULL;
                ERR_(winediag)( "iGameCX d11thin: EnumAdapters(0) failed, hr %#lx -- this device has "
                                "no adapter and IDXGIDevice::GetAdapter will fail loud "
                                "(P6-190 WORK-RECORD-09).\n", (long)adapter_hr );
            }
            IDXGIFactory1_Release( factory );
        }
    }

    ERR_(winediag)( "iGameCX d11thin: device created (proxy %p, native %#I64x, ctx native %#I64x, fl %#x).\n",
                    device, params.device, params.immediate_context, params.obtained_fl );

    if (obtained_fl) *obtained_fl = device->feature_level;

    if (immediate_context)
    {
        *immediate_context = &ctx->ID3D11DeviceContext_iface;
        ID3D11DeviceContext_AddRef( *immediate_context );
    }

    if (device_out)
    {
        *device_out = &device->ID3D11Device_iface;
    }
    else
    {
        ID3D11Device_Release( &device->ID3D11Device_iface );
    }

    *hr = S_OK;
    return TRUE;
}

BOOL igamecx_d11thin_try_create_device( IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, UINT flags,
        const D3D_FEATURE_LEVEL *feature_levels, UINT levels, ID3D11Device **device_out,
        D3D_FEATURE_LEVEL *obtained_fl, ID3D11DeviceContext **immediate_context, HRESULT *hr )
{
    return d11thin_create_device( adapter, driver_type, flags, feature_levels, levels, device_out, obtained_fl,
                                  immediate_context, hr, NULL, 0, 0 );
}

BOOL igamecx_d3d11on12_create_device( IUnknown *device, UINT flags, const D3D_FEATURE_LEVEL *feature_levels,
        UINT levels, IUnknown *const *queues, UINT queue_count, UINT node_mask, ID3D11Device **device_out,
        ID3D11DeviceContext **immediate_context, D3D_FEATURE_LEVEL *obtained_fl, HRESULT *hr )
{
    UINT64 native_device = 0, native_queue = 0;
    ID3D12CommandQueue *queue = NULL;
    ID3D12Device *device12 = NULL;

    if (!d11thin_backend_requested()) return FALSE;

    if (device_out) *device_out = NULL;
    if (immediate_context) *immediate_context = NULL;
    if (!device || !queues || queue_count != 1 || !queues[0] || node_mask > 1)
    {
        *hr = E_INVALIDARG;
        return TRUE;
    }
    if (!d11thin_bridge_ready())
    {
        *hr = E_FAIL;
        return TRUE;
    }
    if (SUCCEEDED( *hr = IUnknown_QueryInterface( device, &IID_ID3D12Device, (void **)&device12 ) )
            && SUCCEEDED( *hr = IUnknown_QueryInterface( queues[0], &IID_ID3D12CommandQueue, (void **)&queue ) )
            && SUCCEEDED( *hr = d11thin_bridge.unbox_device( device12, &native_device ) )
            && SUCCEEDED( *hr = d11thin_bridge.unbox_queue( queue, device12, &native_queue ) ))
    {
        d11thin_create_device( NULL, D3D_DRIVER_TYPE_HARDWARE, flags, feature_levels, levels, device_out,
                               obtained_fl, immediate_context, hr, device12, native_device, native_queue );
    }
    if (queue) ID3D12CommandQueue_Release( queue );
    if (device12) ID3D12Device_Release( device12 );
    return TRUE;
}

BOOL WINAPI igamecx_d3d10_create_device( IDXGIAdapter *adapter, UINT flags, D3D_FEATURE_LEVEL level,
        ID3D10Device1 **device_out, HRESULT *hr )
{
    static const UINT known = D3D10_CREATE_DEVICE_SINGLETHREADED | D3D10_CREATE_DEVICE_DEBUG
            | D3D10_CREATE_DEVICE_SWITCH_TO_REF | D3D10_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS
            | D3D10_CREATE_DEVICE_ALLOW_NULL_FROM_MAP | D3D10_CREATE_DEVICE_BGRA_SUPPORT
            | D3D10_CREATE_DEVICE_PREVENT_ALTERING_LAYER_SETTINGS_FROM_REGISTRY
            | D3D10_CREATE_DEVICE_STRICT_VALIDATION | D3D10_CREATE_DEVICE_DEBUGGABLE;
    static const UINT shared = D3D10_CREATE_DEVICE_SINGLETHREADED | D3D10_CREATE_DEVICE_DEBUG
            | D3D10_CREATE_DEVICE_SWITCH_TO_REF | D3D10_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS
            | D3D10_CREATE_DEVICE_BGRA_SUPPORT;
    struct d11thin_device *device;
    ID3D11Device *d3d11 = NULL;

    if (!d11thin_backend_requested()) return FALSE;

    *device_out = NULL;
    if ((flags & ~known) || (level > D3D_FEATURE_LEVEL_10_1))
    {
        *hr = E_INVALIDARG;
        return TRUE;
    }
    igamecx_d11thin_try_create_device( adapter, D3D_DRIVER_TYPE_UNKNOWN, flags & shared, &level, 1,
            &d3d11, NULL, NULL, hr );
    if (FAILED(*hr)) return TRUE;

    device = impl_from_ID3D11Device( d3d11 );
    d3d10on11_device_init( &device->d3d10, d3d11, &device->immediate_context->ID3D11DeviceContext_iface,
            &device->ID3D11Multithread_iface, flags, (D3D10_FEATURE_LEVEL1)level );
    if (!(flags & D3D10_CREATE_DEVICE_SINGLETHREADED))
        ID3D11Multithread_SetMultithreadProtected( &device->ID3D11Multithread_iface, TRUE );
    *device_out = (ID3D10Device1 *)&device->d3d10.vtbl;
    return TRUE;
}
