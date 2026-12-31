#if 0
#pragma makedep unix
#endif

#define COBJMACROS
#define WIDL_C_INLINE_WRAPPERS
#define INITGUID
#include <vkd3d/vkd3d_windows.h>
#include <vkd3d/vkd3d_d3dcommon.h>
#include <vkd3d/vkd3d_dxgiformat.h>
#include <vkd3d/vkd3d_dxgibase.h>
#include <vkd3d/vkd3d_d3d12.h>
#include <d12mt_present.h>
#include <d12mt_present_latency_internal.h>
#include <d12mt_shared_fence_internal.h>
#include <d12mt_shared_surface_internal.h>
#include <d12mt_partial_factory.h>
#include <d12mt_sparse_buffer_internal.h>
#include <d12mt_sparse_texture_internal.h>
#include <d12mt_native.h>
#include <d12mt_occlusion_predicate_internal.h>
#include <d12mt_occlusion_count_internal.h>
#include <d12mt_so_statistics_internal.h>
#include <d12mt_so_overflow_internal.h>
#include <d12mt_meta_copy_internal.h>
#include <d12mt_meta_dispatch_internal.h>

#include <dlfcn.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define D12MT_WIRE_ONLY
#include "d12mt_unixlib.h"
#include "d12mt_unix_private.h"
#include "igxmt_backend.h"
#include "wine/igx_presentation.h"
#include "wine/igx_slot_heap.h"

typedef struct d12mt_event d12mt_event;

#define D12MT_E_FAIL ((uint32_t)0x80004005)
#define D12MT_E_NOTIMPL ((uint32_t)0x80004001)

D12MT_STATIC_ASSERT( sizeof(D3D12_RESOURCE_DESC) == D12MT_RESOURCE_DESC_SIZE );
D12MT_STATIC_ASSERT( sizeof(D3D12_RESOURCE_ALLOCATION_INFO1) == 24 );

static void *d12mt_lib;
static HRESULT (WINAPI *p_D3D12CreateDevice)( IUnknown *adapter,
        D3D_FEATURE_LEVEL minimum_feature_level, REFIID riid, void **device );
static HRESULT (WINAPI *p_D3D12GetInterface)( REFCLSID clsid, REFIID riid, void **object );
static HRESULT (WINAPI *p_D3D12SerializeRootSignature)( const D3D12_ROOT_SIGNATURE_DESC *desc,
        D3D_ROOT_SIGNATURE_VERSION version, ID3DBlob **blob, ID3DBlob **error_blob );
static d12mt_event *(*p_d12mt_event_create)(void);
static void (*p_d12mt_event_destroy)( d12mt_event *event );
static int (*p_d12mt_event_wait)( d12mt_event *event, uint32_t timeout_ms );

static uint32_t (*p_d12mt_abi_version)(void);
static HRESULT (*p_d12mt_swapchain_create)( ID3D12CommandQueue *queue, void *ca_metal_layer,
        const d12mt_swapchain_desc *desc, d12mt_swapchain **out );
static HRESULT (*p_d12mt_swapchain_get_buffer)( d12mt_swapchain *sc, uint32_t index,
        ID3D12Resource **out );
static uint32_t (*p_d12mt_swapchain_get_current_index)( d12mt_swapchain *sc );
static HRESULT (*p_d12mt_swapchain_present)( d12mt_swapchain *sc, const d12mt_present_desc *desc );
static HRESULT (*p_d12mt_swapchain_set_source_size)( d12mt_swapchain *sc, uint32_t width, uint32_t height );
static HRESULT (*p_d12mt_swapchain_resize)( d12mt_swapchain *sc, const d12mt_swapchain_desc *desc );
static void (*p_d12mt_swapchain_destroy)( d12mt_swapchain *sc );
static int d12mt_present_available;
static HRESULT (*p_d12mt_swapchain_set_color_space)( d12mt_swapchain *sc, uint32_t color_space );
static HRESULT (*p_d12mt_swapchain_set_hdr_metadata)( d12mt_swapchain *sc, float min_nits, float max_nits );
static HRESULT (*p_d12mt_swapchain_get_shown)( d12mt_swapchain *sc, uint32_t *behind, uint64_t *age_ns );
static float (*p_d12mt_display_headroom)(void);

uint32_t igx_d12mt_native_load( char *err, size_t errlen )
{
    if (d12mt_lib && p_D3D12CreateDevice) return 0;

    if (igxmt_backend_open( IGXMT_CORE_LEAF, "libd12mt.dylib", "IGAMECX_D12MT_PATH",
                            &d12mt_lib, err, errlen ))
        return D12MT_E_FAIL;

#define LOAD_SYM( var, name )                                          \
    do {                                                               \
        *(void **)&(var) = dlsym( d12mt_lib, name );                   \
        if (!(var))                                                    \
        {                                                              \
            snprintf( err, errlen, "dlsym %s failed", name );          \
            dlclose( d12mt_lib );                                      \
            d12mt_lib = NULL;                                          \
            return D12MT_E_FAIL;                                       \
        }                                                              \
    } while (0)
    LOAD_SYM( p_D3D12CreateDevice, "D3D12CreateDevice" );
    LOAD_SYM( p_D3D12GetInterface, "D3D12GetInterface" );
    LOAD_SYM( p_D3D12SerializeRootSignature, "D3D12SerializeRootSignature" );
    LOAD_SYM( p_d12mt_event_create, "d12mt_event_create" );
    LOAD_SYM( p_d12mt_event_destroy, "d12mt_event_destroy" );
    LOAD_SYM( p_d12mt_event_wait, "d12mt_event_wait" );
#undef LOAD_SYM

#define SOFT_SYM( var, name ) (*(void **)&(var) = dlsym( d12mt_lib, name ))
    SOFT_SYM( p_d12mt_abi_version, "d12mt_abi_version" );
    SOFT_SYM( p_d12mt_swapchain_create, "d12mt_swapchain_create" );
    SOFT_SYM( p_d12mt_swapchain_get_buffer, "d12mt_swapchain_get_buffer" );
    SOFT_SYM( p_d12mt_swapchain_get_current_index, "d12mt_swapchain_get_current_index" );
    SOFT_SYM( p_d12mt_swapchain_present, "d12mt_swapchain_present" );
    SOFT_SYM( p_d12mt_swapchain_set_source_size, "d12mt_swapchain_set_source_size" );
    SOFT_SYM( p_d12mt_swapchain_resize, "d12mt_swapchain_resize" );
    SOFT_SYM( p_d12mt_swapchain_destroy, "d12mt_swapchain_destroy" );
    SOFT_SYM( p_d12mt_swapchain_set_color_space, "d12mt_swapchain_set_color_space" );
    SOFT_SYM( p_d12mt_swapchain_set_hdr_metadata, "d12mt_swapchain_set_hdr_metadata" );
    SOFT_SYM( p_d12mt_swapchain_get_shown, "d12mt_swapchain_get_shown" );
    SOFT_SYM( p_d12mt_display_headroom, "d12mt_display_headroom" );
#undef SOFT_SYM
    d12mt_present_available = ( p_d12mt_swapchain_create && p_d12mt_swapchain_get_buffer
            && p_d12mt_swapchain_get_current_index && p_d12mt_swapchain_present
            && p_d12mt_swapchain_resize && p_d12mt_swapchain_destroy );
    fprintf( stderr, "[iGameCX d3d12.so] d12mt abi_version=%#x present_available=%d\n",
             p_d12mt_abi_version ? p_d12mt_abi_version() : 0, d12mt_present_available );
    return 0;
}

static ID3D12Device *dev( uint64_t h )   { return (ID3D12Device *)(uintptr_t)h; }
static ID3D12GraphicsCommandList *list( uint64_t h ) { return (ID3D12GraphicsCommandList *)(uintptr_t)h; }

static HRESULT sparse_bridge_gate(uint64_t device)
{
#if defined(IGAMECX_MACOS_NATIVE)
    d12mt_adapter_snapshot snapshot = {0};
    int (*get_snapshot)(d12mt_adapter_snapshot *);
    ID12MTSparseBufferProbeV1 *probe = NULL;
    LUID luid;
    const char *enabled = getenv("IGAMECX_D12MT_PRIVATE_SPARSE");
    HRESULT hr;
    if (!device || !enabled || strcmp(enabled, "1") || !d12mt_lib) return E_NOTIMPL;
    *(void **)&get_snapshot = dlsym(d12mt_lib, "d12mt_get_default_adapter_snapshot");
    snapshot.size = sizeof(snapshot); snapshot.version = D12MT_ADAPTER_SNAPSHOT_VERSION;
    if (!get_snapshot || get_snapshot(&snapshot) || strcmp(snapshot.name_utf8, "Apple M1")) return E_NOTIMPL;
    luid = ID3D12Device_GetAdapterLuid(dev(device));
    if (luid.LowPart != snapshot.luid_low || luid.HighPart != snapshot.luid_high) return E_NOTIMPL;
    hr = ID3D12Device_QueryInterface(dev(device), &IID_ID12MTSparseBufferProbeV1, (void **)&probe);
    if (probe) probe->lpVtbl->Release(probe);
    if (FAILED(hr)) return hr;
    return ID3D12Device_GetDeviceRemovedReason(dev(device));
#else
    (void)device;
    return E_NOTIMPL;
#endif
}

void igx_d12mt_op_sparse_available(struct d12mt_sparse_available_params *p)
{
    p->hr = (uint32_t)sparse_bridge_gate(p->device);
}

void igx_d12mt_op_sparse_create(struct d12mt_sparse_create_params *p)
{
    D3D12_RESOURCE_DESC desc;
    D3D12_HEAP_DESC heap_desc;
    HRESULT hr = sparse_bridge_gate(p->device);
    void *object = NULL;
    D12MT_STATIC_ASSERT(sizeof(desc) == sizeof(p->desc));
    D12MT_STATIC_ASSERT(sizeof(heap_desc) <= sizeof(p->desc));
    p->object = 0;
    if (FAILED(hr)) { p->hr = (uint32_t)hr; return; }
    if ((p->kind != 1 && p->kind != 2) || p->heap > 1) { p->hr = E_INVALIDARG; return; }
    memcpy(&desc, p->desc, sizeof(desc));
    memcpy(&heap_desc, p->desc, sizeof(heap_desc));
    if (!p->heap && desc.Flags != D3D12_RESOURCE_FLAG_NONE &&
            desc.Flags != D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) { p->hr = E_NOTIMPL; return; }
    if (p->kind == 1) {
        ID12MTSparseBufferProbeV1 *probe = NULL;
        hr = ID3D12Device_QueryInterface(dev(p->device), &IID_ID12MTSparseBufferProbeV1, (void **)&probe);
        if (SUCCEEDED(hr)) {
            hr = p->heap ? probe->lpVtbl->CreateTileHeap(probe, &heap_desc, &IID_ID3D12Heap, &object)
                    : probe->lpVtbl->CreateReservedBuffer(probe, &desc, &IID_ID3D12Resource, &object);
            probe->lpVtbl->Release(probe);
        }
    } else {
        ID12MTSparseTextureProbeV1 *probe = NULL;
        hr = ID3D12Device_QueryInterface(dev(p->device), &IID_ID12MTSparseTextureProbeV1, (void **)&probe);
        if (SUCCEEDED(hr)) {
            hr = p->heap ? probe->lpVtbl->CreateTextureTileHeap(probe, &heap_desc, &IID_ID3D12Heap, &object)
                    : probe->lpVtbl->CreateReservedTexture(probe, &desc, &IID_ID3D12Resource, &object);
            probe->lpVtbl->Release(probe);
        }
    }
    if (SUCCEEDED(hr) && !object) hr = E_FAIL;
    if (FAILED(hr) && object) { IUnknown_Release((IUnknown *)object); object = NULL; }
    p->object = igx_slot_own( object, IGX_SLOT_OBJECT, NULL ); p->hr = (uint32_t)hr;
}

static int sparse_child_owned(uint64_t child, uint64_t device)
{
    ID3D12Device *owner = NULL;
    HRESULT hr;
    int same;
    if (!child) return 0;
    hr = ID3D12DeviceChild_GetDevice((ID3D12DeviceChild *)(uintptr_t)child, &IID_ID3D12Device, (void **)&owner);
    same = SUCCEEDED(hr) && owner == dev(device);
    if (owner) ID3D12Device_Release(owner);
    return same;
}

static HRESULT sparse_mapping_input(struct d12mt_sparse_mapping_params *p,
        D3D12_TILED_RESOURCE_COORDINATE *coord, D3D12_TILED_RESOURCE_COORDINATE *other,
        D3D12_TILE_REGION_SIZE *region)
{
    HRESULT hr = sparse_bridge_gate(p->device);
    if (FAILED(hr)) return hr;
    if (!sparse_child_owned(p->queue, p->device) || !sparse_child_owned(p->resource, p->device)) return E_INVALIDARG;
    if (p->region[1] > 1 || p->region[3] > UINT16_MAX || p->region[4] > UINT16_MAX || !p->region[0]) return E_INVALIDARG;
    *coord = (D3D12_TILED_RESOURCE_COORDINATE){p->coord[0],p->coord[1],p->coord[2],p->coord[3]};
    *other = (D3D12_TILED_RESOURCE_COORDINATE){p->other_coord[0],p->other_coord[1],p->other_coord[2],p->other_coord[3]};
    *region = (D3D12_TILE_REGION_SIZE){p->region[0],(BOOL)p->region[1],p->region[2],(UINT16)p->region[3],(UINT16)p->region[4]};
    return S_OK;
}

void igx_d12mt_op_sparse_update(struct d12mt_sparse_mapping_params *p)
{
    D3D12_TILED_RESOURCE_COORDINATE coord, other;
    D3D12_TILE_REGION_SIZE region;
    D3D12_TILE_RANGE_FLAGS flag = p->range_flags;
    HRESULT hr = sparse_mapping_input(p, &coord, &other, &region);
    if (SUCCEEDED(hr) && (flag != D3D12_TILE_RANGE_FLAG_NONE && flag != D3D12_TILE_RANGE_FLAG_NULL)) hr = E_NOTIMPL;
    if (SUCCEEDED(hr) && (p->tile_count != region.NumTiles ||
            (flag == D3D12_TILE_RANGE_FLAG_NULL && (p->other || p->heap_offset)) ||
            (flag == D3D12_TILE_RANGE_FLAG_NONE && !sparse_child_owned(p->other, p->device)))) hr = E_INVALIDARG;
    if (SUCCEEDED(hr)) {
        ID3D12CommandQueue_UpdateTileMappings((ID3D12CommandQueue *)(uintptr_t)p->queue,
                (ID3D12Resource *)(uintptr_t)p->resource, 1, &coord, &region,
                (ID3D12Heap *)(uintptr_t)p->other, 1, &flag, &p->heap_offset, &p->tile_count, D3D12_TILE_MAPPING_FLAG_NONE);
        hr = ID3D12Device_GetDeviceRemovedReason(dev(p->device));
    }
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_sparse_copy(struct d12mt_sparse_mapping_params *p)
{
    D3D12_TILED_RESOURCE_COORDINATE coord, other;
    D3D12_TILE_REGION_SIZE region;
    HRESULT hr = sparse_mapping_input(p, &coord, &other, &region);
    if (SUCCEEDED(hr) && !sparse_child_owned(p->other, p->device)) hr = E_INVALIDARG;
    if (SUCCEEDED(hr)) {
        ID3D12CommandQueue_CopyTileMappings((ID3D12CommandQueue *)(uintptr_t)p->queue,
                (ID3D12Resource *)(uintptr_t)p->resource, &coord,
                (ID3D12Resource *)(uintptr_t)p->other, &other, &region, D3D12_TILE_MAPPING_FLAG_NONE);
        hr = ID3D12Device_GetDeviceRemovedReason(dev(p->device));
    }
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_sparse_tiling(struct d12mt_sparse_tiling_params *p)
{
    D3D12_PACKED_MIP_INFO packed = {0};
    D3D12_TILE_SHAPE shape = {0};
    D3D12_SUBRESOURCE_TILING tilings[9] = {{0}};
    UINT count = p->capacity, total = 0, i;
    HRESULT hr = sparse_bridge_gate(p->device);
    p->count = p->total = 0;
    memset(p->packed, 0, sizeof(p->packed)); memset(p->shape, 0, sizeof(p->shape));
    memset(p->tilings, 0, sizeof(p->tilings));
    if (SUCCEEDED(hr) && (count > 9 || !sparse_child_owned(p->resource, p->device))) hr = E_INVALIDARG;
    if (SUCCEEDED(hr)) {
        ID3D12Device_GetResourceTiling(dev(p->device), (ID3D12Resource *)(uintptr_t)p->resource,
                &total, &packed, &shape, &count, p->first, tilings);
        if (count > p->capacity) hr = E_FAIL;
        else {
            p->total = total; p->count = count;
            p->packed[0] = packed.NumStandardMips; p->packed[1] = packed.NumPackedMips;
            p->packed[2] = packed.NumTilesForPackedMips; p->packed[3] = packed.StartTileIndexInOverallResource;
            p->shape[0] = shape.WidthInTexels; p->shape[1] = shape.HeightInTexels; p->shape[2] = shape.DepthInTexels;
            for (i = 0; i < count; ++i) {
                p->tilings[i][0] = tilings[i].WidthInTiles; p->tilings[i][1] = tilings[i].HeightInTiles;
                p->tilings[i][2] = tilings[i].DepthInTiles; p->tilings[i][3] = tilings[i].StartTileIndexInOverallResource;
            }
        }
    }
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_create_device( struct d12mt_create_device_params *p )
{
    ID3D12Device *device = NULL;
    const char *partial_profile = getenv( "IGAMECX_D12MT_PARTIAL_PROFILE" );
    HRESULT hr;

    if (!p_D3D12CreateDevice) { p->hr = D12MT_E_FAIL; return; }

    if (partial_profile && *partial_profile)
    {
        const GUID *clsid = NULL;
        ID12MTPartialDeviceFactoryV1 *factory = NULL;
        if (!strcmp( partial_profile, "native-tier2" )) clsid = &CLSID_D12MTPartialNativeTier2;
        else if (!strcmp( partial_profile, "sim-classic-v1" )) clsid = &CLSID_D12MTPartialSimClassic;
        if (!clsid) hr = E_INVALIDARG;
        else if (p->minimum_feature_level != D3D_FEATURE_LEVEL_11_0
                 && p->minimum_feature_level != D3D_FEATURE_LEVEL_11_1
                 && p->minimum_feature_level != D3D_FEATURE_LEVEL_12_0
                 && p->minimum_feature_level != D3D_FEATURE_LEVEL_12_1)
            hr = E_INVALIDARG;
        else
        {
            hr = p_D3D12GetInterface( clsid, &IID_ID12MTPartialDeviceFactoryV1,
                                      (void **)&factory );
            if (SUCCEEDED(hr) && factory)
            {
                hr = factory->lpVtbl->CreatePartialDevice( factory, &IID_ID3D12Device,
                                                            (void **)&device );
            }
            else if (SUCCEEDED(hr)) hr = E_FAIL;
            if (factory) factory->lpVtbl->Release( factory );
        }
        fprintf( stderr, "[iGameCX d3d12.so] explicit partial profile=%s fl-request=%#x -> hr=%#x device=%p\n",
                 partial_profile, p->minimum_feature_level, (unsigned int)hr, device );
    }
    else
    {
        hr = p_D3D12CreateDevice( NULL, (D3D_FEATURE_LEVEL)p->minimum_feature_level,
                                  &IID_ID3D12Device, (void **)&device );
        fprintf( stderr, "[iGameCX d3d12.so] D3D12CreateDevice(fl=%#x) -> hr=%#x device=%p\n",
                 p->minimum_feature_level, (unsigned int)hr, device );
    }
    p->device = igx_slot_own( device, IGX_SLOT_DEVICE, NULL );
    p->hr = (uint32_t)hr;
    if (device)
    {
        uint32_t t;
        for (t = 0; t < 4; t++)
            p->descriptor_increments[t] = ID3D12Device_GetDescriptorHandleIncrementSize(
                    device, (D3D12_DESCRIPTOR_HEAP_TYPE)t );
    }
}

void igx_d12mt_op_check_feature_support( struct d12mt_check_feature_support_params *p )
{
    HRESULT hr;

    if (p->feature == D3D12_FEATURE_FEATURE_LEVELS && p->inline_array_offset
            && p->size == sizeof(D3D12_FEATURE_DATA_FEATURE_LEVELS)
            && p->inline_array_offset < sizeof(p->data))
    {
        D3D12_FEATURE_DATA_FEATURE_LEVELS levels;
        memcpy( &levels, p->data, sizeof(levels) );
        if (levels.NumFeatureLevels
                && levels.NumFeatureLevels <= (sizeof(p->data) - p->inline_array_offset) / sizeof(D3D_FEATURE_LEVEL))
        {
            levels.pFeatureLevelsRequested = (const D3D_FEATURE_LEVEL *)(p->data + p->inline_array_offset);
            hr = ID3D12Device_CheckFeatureSupport( dev(p->device), D3D12_FEATURE_FEATURE_LEVELS,
                                                   &levels, sizeof(levels) );
            memcpy( p->data, &levels, sizeof(levels) );
            fprintf( stderr, "[iGameCX d3d12.so] CheckFeatureSupport(FEATURE_LEVELS n=%u) -> hr=%#x max=%#x\n",
                     levels.NumFeatureLevels, (unsigned int)hr, (unsigned int)levels.MaxSupportedFeatureLevel );
            p->hr = (uint32_t)hr;
            return;
        }
    }
    hr = ID3D12Device_CheckFeatureSupport( dev(p->device),
                                           (D3D12_FEATURE)p->feature, p->data, p->size );
    fprintf( stderr, "[iGameCX d3d12.so] CheckFeatureSupport(feature=%u size=%u) -> hr=%#x\n",
             p->feature, p->size, (unsigned int)hr );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_create_command_queue( struct d12mt_create_command_queue_params *p )
{
    D3D12_COMMAND_QUEUE_DESC desc;
    ID3D12CommandQueue *queue = NULL;
    HRESULT hr;

    desc.Type = (D3D12_COMMAND_LIST_TYPE)p->type;
    desc.Priority = p->priority;
    desc.Flags = (D3D12_COMMAND_QUEUE_FLAGS)p->flags;
    desc.NodeMask = p->node_mask;

    hr = ID3D12Device_CreateCommandQueue( dev(p->device), &desc,
                                          &IID_ID3D12CommandQueue, (void **)&queue );
    fprintf( stderr, "[iGameCX d3d12.so] CreateCommandQueue(type=%u) -> hr=%#x queue=%p\n",
             p->type, (unsigned int)hr, queue );
    p->queue = igx_slot_own( queue, IGX_SLOT_QUEUE, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_release( struct d12mt_release_params *p )
{
    if (!p->object) { p->refcount = 0; return; }
    igx_slot_disown( p->object );
    p->refcount = (uint32_t)IUnknown_Release( (IUnknown *)(uintptr_t)p->object );
}

void igx_d12mt_op_create_command_allocator( struct d12mt_create_command_allocator_params *p )
{
    ID3D12CommandAllocator *alloc = NULL;
    HRESULT hr = ID3D12Device_CreateCommandAllocator( dev(p->device),
            (D3D12_COMMAND_LIST_TYPE)p->type, &IID_ID3D12CommandAllocator, (void **)&alloc );
    p->allocator = igx_slot_own( alloc, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_create_command_list( struct d12mt_create_command_list_params *p )
{
    ID3D12GraphicsCommandList *cl = NULL;
    HRESULT hr = ID3D12Device_CreateCommandList( dev(p->device), p->node_mask,
            (D3D12_COMMAND_LIST_TYPE)p->type,
            (ID3D12CommandAllocator *)(uintptr_t)p->allocator,
            (ID3D12PipelineState *)(uintptr_t)p->initial_pso,
            &IID_ID3D12GraphicsCommandList, (void **)&cl );
    p->list = igx_slot_own( cl, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_create_fence( struct d12mt_create_fence_params *p )
{
    ID3D12Fence *fence = NULL;
    HRESULT hr = ID3D12Device_CreateFence( dev(p->device), p->initial_value,
            (D3D12_FENCE_FLAGS)p->flags, &IID_ID3D12Fence, (void **)&fence );
    p->fence = igx_slot_own( fence, IGX_SLOT_FENCE, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_create_root_signature( struct d12mt_create_root_signature_params *p )
{
    ID3D12RootSignature *rs = NULL;
    HRESULT hr = ID3D12Device_CreateRootSignature( dev(p->device), p->node_mask,
            (const void *)(uintptr_t)p->blob_ptr, (SIZE_T)p->blob_size,
            &IID_ID3D12RootSignature, (void **)&rs );
    fprintf( stderr, "[iGameCX d3d12.so] CreateRootSignature(size=%llu) -> hr=%#x\n",
             (unsigned long long)p->blob_size, (unsigned int)hr );
    p->root_signature = igx_slot_own( rs, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_create_pipeline_state( struct d12mt_create_pipeline_state_params *p )
{
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC *desc =
            (const D3D12_GRAPHICS_PIPELINE_STATE_DESC *)(uintptr_t)p->desc_ptr;
    ID3D12PipelineState *pso = NULL;
    HRESULT hr = ID3D12Device_CreateGraphicsPipelineState( dev(p->device), desc,
            &IID_ID3D12PipelineState, (void **)&pso );
    fprintf( stderr, "[iGameCX d3d12.so] CreateGraphicsPipelineState(vs=%llu ps=%llu bytes) -> hr=%#x\n",
             desc ? (unsigned long long)desc->VS.BytecodeLength : 0,
             desc ? (unsigned long long)desc->PS.BytecodeLength : 0, (unsigned int)hr );
    p->pipeline_state = igx_slot_own( pso, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_pipeline_state_get_cached_blob( struct d12mt_pso_cached_blob_params *p )
{
    ID3D12PipelineState *pso = (ID3D12PipelineState *)(uintptr_t)p->pipeline_state;
    ID3DBlob *blob = NULL;
    HRESULT hr;

    if (!pso) { p->hr = D12MT_E_FAIL; p->blob = p->data = p->size = 0; return; }

    hr = ID3D12PipelineState_GetCachedBlob( pso, &blob );
    p->hr = (uint32_t)hr;
    p->blob = igx_slot_own( blob, IGX_SLOT_OBJECT, NULL );
    p->data = blob ? (uint64_t)(uintptr_t)ID3D10Blob_GetBufferPointer( blob ) : 0;
    p->size = blob ? (uint64_t)ID3D10Blob_GetBufferSize( blob ) : 0;
}

void igx_d12mt_op_device_get_removed_reason( struct d12mt_device_removed_reason_params *p )
{
    p->hr = p->device ? (uint32_t)ID3D12Device_GetDeviceRemovedReason( dev(p->device) )
            : D12MT_E_FAIL;
}

void igx_d12mt_op_create_committed_resource( struct d12mt_create_committed_resource_params *p )
{
    ID3D12Resource *res = NULL;
    HRESULT hr = ID3D12Device_CreateCommittedResource( dev(p->device),
            (const D3D12_HEAP_PROPERTIES *)(uintptr_t)p->heap_props_ptr,
            (D3D12_HEAP_FLAGS)p->heap_flags,
            (const D3D12_RESOURCE_DESC *)(uintptr_t)p->desc_ptr,
            (D3D12_RESOURCE_STATES)p->initial_state,
            (const D3D12_CLEAR_VALUE *)(uintptr_t)p->clear_value_ptr,
            &IID_ID3D12Resource, (void **)&res );
    p->resource = igx_slot_own( res, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_create_descriptor_heap( struct d12mt_create_descriptor_heap_params *p )
{
    D3D12_DESCRIPTOR_HEAP_DESC desc;
    ID3D12DescriptorHeap *heap = NULL;
    HRESULT hr;

    desc.Type = (D3D12_DESCRIPTOR_HEAP_TYPE)p->type;
    desc.NumDescriptors = p->num_descriptors;
    desc.Flags = (D3D12_DESCRIPTOR_HEAP_FLAGS)p->flags;
    desc.NodeMask = p->node_mask;

    hr = ID3D12Device_CreateDescriptorHeap( dev(p->device), &desc,
            &IID_ID3D12DescriptorHeap, (void **)&heap );
    p->heap = igx_slot_own( heap, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
    p->cpu_handle_start = 0;
    if (heap)
    {
        D3D12_CPU_DESCRIPTOR_HANDLE start = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart( heap );
        p->cpu_handle_start = (uint64_t)start.ptr;
    }
}

void igx_d12mt_op_create_rtv( struct d12mt_create_rtv_params *p )
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    h.ptr = (SIZE_T)p->cpu_handle;
    ID3D12Device_CreateRenderTargetView( dev(p->device),
            (ID3D12Resource *)(uintptr_t)p->resource,
            (const D3D12_RENDER_TARGET_VIEW_DESC *)(uintptr_t)p->desc_ptr, h );
}

void igx_d12mt_op_create_srv( struct d12mt_create_srv_params *p )
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    h.ptr = (SIZE_T)p->cpu_handle;
    ID3D12Device_CreateShaderResourceView( dev(p->device),
            (ID3D12Resource *)(uintptr_t)p->resource,
            (const D3D12_SHADER_RESOURCE_VIEW_DESC *)(uintptr_t)p->desc_ptr, h );
}

void igx_d12mt_op_create_uav( struct d12mt_create_uav_params *p )
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    h.ptr = (SIZE_T)p->cpu_handle;
    ID3D12Device_CreateUnorderedAccessView( dev(p->device),
            (ID3D12Resource *)(uintptr_t)p->resource,
            (ID3D12Resource *)(uintptr_t)p->counter_resource,
            (const D3D12_UNORDERED_ACCESS_VIEW_DESC *)(uintptr_t)p->desc_ptr, h );
}

void igx_d12mt_op_create_cbv( struct d12mt_create_cbv_params *p )
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    h.ptr = (SIZE_T)p->cpu_handle;
    ID3D12Device_CreateConstantBufferView( dev(p->device),
            (const D3D12_CONSTANT_BUFFER_VIEW_DESC *)(uintptr_t)p->desc_ptr, h );
}

void igx_d12mt_op_create_dsv( struct d12mt_create_dsv_params *p )
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    h.ptr = (SIZE_T)p->cpu_handle;
    ID3D12Device_CreateDepthStencilView( dev(p->device),
            (ID3D12Resource *)(uintptr_t)p->resource,
            (const D3D12_DEPTH_STENCIL_VIEW_DESC *)(uintptr_t)p->desc_ptr, h );
}

void igx_d12mt_op_create_sampler( struct d12mt_create_sampler_params *p )
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    h.ptr = (SIZE_T)p->cpu_handle;
    ID3D12Device_CreateSampler( dev(p->device),
            (const D3D12_SAMPLER_DESC *)(uintptr_t)p->desc_ptr, h );
}

void igx_d12mt_op_list_dispatch( struct d12mt_list_dispatch_params *p )
{
    ID3D12GraphicsCommandList_Dispatch( list(p->list), p->x, p->y, p->z );
}

void igx_d12mt_op_list_copy_resource( struct d12mt_list_copy_resource_params *p )
{
    ID3D12GraphicsCommandList_CopyResource( list(p->list),
            (ID3D12Resource *)(uintptr_t)p->dst, (ID3D12Resource *)(uintptr_t)p->src );
}

void igx_d12mt_op_list_copy_buffer_region( struct d12mt_list_copy_buffer_region_params *p )
{
    ID3D12GraphicsCommandList_CopyBufferRegion( list(p->list),
            (ID3D12Resource *)(uintptr_t)p->dst, p->dst_offset,
            (ID3D12Resource *)(uintptr_t)p->src, p->src_offset, p->byte_count );
}

void igx_d12mt_op_list_clear_depth_stencil_view( struct d12mt_list_clear_dsv_params *p )
{
    uint32_t n__ = p->rect_count < (uint32_t)D12MT_MAX_VIEWPORTS ? p->rect_count : (uint32_t)D12MT_MAX_VIEWPORTS;
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    D3D12_RECT rects[D12MT_MAX_VIEWPORTS];
    uint32_t i;
    h.ptr = (SIZE_T)p->dsv;
    for (i = 0; i < n__ && i < D12MT_MAX_VIEWPORTS; i++)
    {
        rects[i].left   = p->rects[i*4 + 0];
        rects[i].top    = p->rects[i*4 + 1];
        rects[i].right  = p->rects[i*4 + 2];
        rects[i].bottom = p->rects[i*4 + 3];
    }
    ID3D12GraphicsCommandList_ClearDepthStencilView( list(p->list), h,
            (D3D12_CLEAR_FLAGS)p->flags, p->depth, (UINT8)p->stencil,
            n__, n__ ? rects : NULL );
}

void igx_d12mt_op_list_set_descriptor_heaps( struct d12mt_list_set_descriptor_heaps_params *p )
{
    uint32_t n__ = p->count < (uint32_t)D12MT_MAX_HEAPS ? p->count : (uint32_t)D12MT_MAX_HEAPS;
    ID3D12DescriptorHeap *heaps[D12MT_MAX_HEAPS];
    uint32_t i;
    for (i = 0; i < n__ && i < D12MT_MAX_HEAPS; i++)
        heaps[i] = (ID3D12DescriptorHeap *)(uintptr_t)p->heaps[i];
    ID3D12GraphicsCommandList_SetDescriptorHeaps( list(p->list), n__,
            n__ ? heaps : NULL );
}

void igx_d12mt_op_list_set_graphics_root_descriptor_table( struct d12mt_list_root_descriptor_table_params *p )
{
    D3D12_GPU_DESCRIPTOR_HANDLE h;
    h.ptr = p->gpu_handle;
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable( list(p->list), p->param_index, h );
}

void igx_d12mt_op_list_set_compute_root_descriptor_table( struct d12mt_list_root_descriptor_table_params *p )
{
    D3D12_GPU_DESCRIPTOR_HANDLE h;
    h.ptr = p->gpu_handle;
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable( list(p->list), p->param_index, h );
}

void igx_d12mt_op_list_set_compute_root_signature( struct d12mt_list_handle_params *p )
{
    ID3D12GraphicsCommandList_SetComputeRootSignature( list(p->list),
            (ID3D12RootSignature *)(uintptr_t)p->object );
}

void igx_d12mt_op_list_set_compute_root_32bit_constants( struct d12mt_list_root_constants_params *p )
{
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstants( list(p->list),
            p->param_index, p->num32, p->data, p->dest_offset );
}

void igx_d12mt_op_list_om_set_stencil_ref( struct d12mt_list_stencil_ref_params *p )
{
    ID3D12GraphicsCommandList_OMSetStencilRef( list(p->list), p->ref );
}

void igx_d12mt_op_descriptor_heap_get_gpu_handle( struct d12mt_get_gpu_handle_params *p )
{
    D3D12_GPU_DESCRIPTOR_HANDLE h =
            ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(
                    (ID3D12DescriptorHeap *)(uintptr_t)p->heap );
    p->gpu_handle = h.ptr;
}

void igx_d12mt_op_device_create_compute_pipeline_state( struct d12mt_create_compute_pso_params *p )
{
    const D3D12_COMPUTE_PIPELINE_STATE_DESC *desc =
            (const D3D12_COMPUTE_PIPELINE_STATE_DESC *)(uintptr_t)p->desc_ptr;
    ID3D12PipelineState *pso = NULL;
    HRESULT hr = ID3D12Device_CreateComputePipelineState( dev(p->device), desc,
            &IID_ID3D12PipelineState, (void **)&pso );
    fprintf( stderr, "[iGameCX d3d12.so] CreateComputePipelineState(cs=%llu bytes) -> hr=%#x\n",
             desc ? (unsigned long long)desc->CS.BytecodeLength : 0, (unsigned int)hr );
    p->pipeline_state = igx_slot_own( pso, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_device_get_custom_heap_properties( struct d12mt_device_get_custom_heap_properties_params *p )
{
    D3D12_HEAP_PROPERTIES properties = ID3D12Device_GetCustomHeapProperties( dev(p->device), p->node_mask,
            (D3D12_HEAP_TYPE)p->heap_type );
    D12MT_STATIC_ASSERT( sizeof(properties) == sizeof(p->heap_properties) );
    memcpy( p->heap_properties, &properties, sizeof(properties) );
}

void igx_d12mt_op_device_get_resource_allocation_info( struct d12mt_get_alloc_info_params *p )
{
    D3D12_RESOURCE_ALLOCATION_INFO info = ID3D12Device_GetResourceAllocationInfo(
            dev(p->device), p->visible_mask, p->desc_count,
            (const D3D12_RESOURCE_DESC *)(uintptr_t)p->descs_ptr );
    p->size = info.SizeInBytes;
    p->alignment = info.Alignment;
}

void igx_d12mt_op_device_get_resource_allocation_info1( struct d12mt_get_alloc_info1_params *p )
{
    ID3D12Device4 *device = (ID3D12Device4 *)(uintptr_t)p->device;
    D3D12_RESOURCE_ALLOCATION_INFO info = ID3D12Device4_GetResourceAllocationInfo1(
            device, p->visible_mask, p->desc_count,
            (const D3D12_RESOURCE_DESC *)(uintptr_t)p->descs_ptr,
            (D3D12_RESOURCE_ALLOCATION_INFO1 *)(uintptr_t)p->infos_ptr );
    p->size = info.SizeInBytes;
    p->alignment = info.Alignment;
}

void igx_d12mt_op_device_create_heap( struct d12mt_create_heap_params *p )
{
    ID3D12Heap *heap = NULL;
    HRESULT hr = ID3D12Device_CreateHeap( dev(p->device),
            (const D3D12_HEAP_DESC *)(uintptr_t)p->desc_ptr,
            &IID_ID3D12Heap, (void **)&heap );
    p->heap = igx_slot_own( heap, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_device_create_placed_resource( struct d12mt_create_placed_resource_params *p )
{
    ID3D12Resource *res = NULL;
    HRESULT hr = ID3D12Device_CreatePlacedResource( dev(p->device),
            (ID3D12Heap *)(uintptr_t)p->heap, p->heap_offset,
            (const D3D12_RESOURCE_DESC *)(uintptr_t)p->desc_ptr,
            (D3D12_RESOURCE_STATES)p->initial_state,
            (const D3D12_CLEAR_VALUE *)(uintptr_t)p->clear_value_ptr,
            &IID_ID3D12Resource, (void **)&res );
    p->resource = igx_slot_own( res, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_device_create_reserved_resource( struct d12mt_create_reserved_resource_params *p )
{
    ID3D12Resource *res = NULL;
    HRESULT hr = ID3D12Device_CreateReservedResource( dev(p->device), (const D3D12_RESOURCE_DESC *)(uintptr_t)p->desc_ptr,
            (D3D12_RESOURCE_STATES)p->initial_state, (const D3D12_CLEAR_VALUE *)(uintptr_t)p->clear_value_ptr,
            &IID_ID3D12Resource, (void **)&res );
    p->resource = igx_slot_own( res, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_device_open_shared_surface( struct d12mt_open_shared_surface_params *p )
{
    D3D12_RESOURCE_DESC desc = { D3D12_RESOURCE_DIMENSION_TEXTURE2D };
    ID12MTSharedSurfaceV2 *shared = NULL;
    ID3D12Resource *res = NULL;
    HRESULT hr;

    desc.Width = p->width;
    desc.Height = p->height;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = (DXGI_FORMAT)p->format;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    hr = ID3D12Device_QueryInterface( dev(p->device), &IID_ID12MTSharedSurfaceV2, (void **)&shared );
    if (SUCCEEDED(hr))
    {
        hr = shared->lpVtbl->OpenSharedTexture2D( shared, &desc, p->port, &res );
        shared->lpVtbl->Release( shared );
    }
    mach_port_deallocate( mach_task_self(), (mach_port_t)p->port );
    p->resource = igx_slot_own( res, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_device_get_resource_tiling( struct d12mt_get_resource_tiling_params *p )
{
    ID3D12Device_GetResourceTiling( dev(p->device), (ID3D12Resource *)(uintptr_t)p->resource,
            (UINT *)(uintptr_t)p->total_ptr, (D3D12_PACKED_MIP_INFO *)(uintptr_t)p->packed_ptr,
            (D3D12_TILE_SHAPE *)(uintptr_t)p->shape_ptr, (UINT *)(uintptr_t)p->count_ptr, p->first,
            (D3D12_SUBRESOURCE_TILING *)(uintptr_t)p->tilings_ptr );
}

void igx_d12mt_op_queue_update_tile_mappings( struct d12mt_update_tile_mappings_params *p )
{
    ID3D12CommandQueue_UpdateTileMappings( (ID3D12CommandQueue *)(uintptr_t)p->queue,
            (ID3D12Resource *)(uintptr_t)p->resource, p->region_count,
            (const D3D12_TILED_RESOURCE_COORDINATE *)(uintptr_t)p->coords_ptr,
            (const D3D12_TILE_REGION_SIZE *)(uintptr_t)p->sizes_ptr, (ID3D12Heap *)(uintptr_t)p->heap,
            p->range_count, (const D3D12_TILE_RANGE_FLAGS *)(uintptr_t)p->range_flags_ptr,
            (const UINT *)(uintptr_t)p->heap_offsets_ptr, (const UINT *)(uintptr_t)p->tile_counts_ptr,
            (D3D12_TILE_MAPPING_FLAGS)p->flags );
}

void igx_d12mt_op_queue_copy_tile_mappings( struct d12mt_copy_tile_mappings_params *p )
{
    ID3D12CommandQueue_CopyTileMappings( (ID3D12CommandQueue *)(uintptr_t)p->queue,
            (ID3D12Resource *)(uintptr_t)p->dst, (const D3D12_TILED_RESOURCE_COORDINATE *)(uintptr_t)p->dst_coord_ptr,
            (ID3D12Resource *)(uintptr_t)p->src, (const D3D12_TILED_RESOURCE_COORDINATE *)(uintptr_t)p->src_coord_ptr,
            (const D3D12_TILE_REGION_SIZE *)(uintptr_t)p->size_ptr, (D3D12_TILE_MAPPING_FLAGS)p->flags );
}

void igx_d12mt_op_list_copy_tiles( struct d12mt_list_copy_tiles_params *p )
{
    ID3D12GraphicsCommandList_CopyTiles( list(p->list), (ID3D12Resource *)(uintptr_t)p->resource,
            (const D3D12_TILED_RESOURCE_COORDINATE *)(uintptr_t)p->coord_ptr,
            (const D3D12_TILE_REGION_SIZE *)(uintptr_t)p->size_ptr, (ID3D12Resource *)(uintptr_t)p->buffer,
            p->buffer_offset, (D3D12_TILE_COPY_FLAGS)p->flags );
}

void igx_d12mt_op_device_copy_descriptors_simple( struct d12mt_copy_descriptors_simple_params *p )
{
    D3D12_CPU_DESCRIPTOR_HANDLE dst, src;
    dst.ptr = (SIZE_T)p->dst_start;
    src.ptr = (SIZE_T)p->src_start;
    ID3D12Device_CopyDescriptorsSimple( dev(p->device), p->count, dst, src,
            (D3D12_DESCRIPTOR_HEAP_TYPE)p->heap_type );
}

void igx_d12mt_op_device_copy_descriptors( struct d12mt_copy_descriptors_params *p )
{
    ID3D12Device_CopyDescriptors( dev(p->device),
            p->dst_range_count,
            (const D3D12_CPU_DESCRIPTOR_HANDLE *)(uintptr_t)p->dst_offsets_ptr,
            (const UINT *)(uintptr_t)p->dst_sizes_ptr,
            p->src_range_count,
            (const D3D12_CPU_DESCRIPTOR_HANDLE *)(uintptr_t)p->src_offsets_ptr,
            (const UINT *)(uintptr_t)p->src_sizes_ptr,
            (D3D12_DESCRIPTOR_HEAP_TYPE)p->heap_type );
}

void igx_d12mt_op_device_get_adapter_luid( struct d12mt_get_adapter_luid_params *p )
{
    LUID luid = ID3D12Device_GetAdapterLuid( dev(p->device) );
    p->low = (int32_t)luid.LowPart;
    p->high = (int32_t)luid.HighPart;
}

void igx_d12mt_op_device_create_command_signature( struct d12mt_create_command_signature_params *p )
{
    ID3D12CommandSignature *cs = NULL;
    HRESULT hr = ID3D12Device_CreateCommandSignature( dev(p->device),
            (const D3D12_COMMAND_SIGNATURE_DESC *)(uintptr_t)p->desc_ptr,
            (ID3D12RootSignature *)(uintptr_t)p->root_signature,
            &IID_ID3D12CommandSignature, (void **)&cs );
    p->command_signature = igx_slot_own( cs, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_device_create_query_heap( struct d12mt_create_query_heap_params *p )
{
    D3D12_QUERY_HEAP_DESC desc;
    ID3D12QueryHeap *qh = NULL;
    HRESULT hr;
    desc.Type = (D3D12_QUERY_HEAP_TYPE)p->type;
    desc.Count = p->count;
    desc.NodeMask = p->node_mask;
    hr = ID3D12Device_CreateQueryHeap( dev(p->device), &desc,
            &IID_ID3D12QueryHeap, (void **)&qh );
    p->query_heap = igx_slot_own( qh, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_queue_get_timestamp_frequency( struct d12mt_queue_get_timestamp_frequency_params *p )
{
    UINT64 freq = 0;
    HRESULT hr = ID3D12CommandQueue_GetTimestampFrequency(
            (ID3D12CommandQueue *)(uintptr_t)p->queue, &freq );
    p->frequency = freq;
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_queue_get_clock_calibration( struct d12mt_queue_get_clock_calibration_params *p )
{
    UINT64 gpu = 0, cpu = 0;
    HRESULT hr = ID3D12CommandQueue_GetClockCalibration(
            (ID3D12CommandQueue *)(uintptr_t)p->queue, &gpu, &cpu );
    p->gpu = gpu;
    p->cpu = cpu;
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_device_create_pipeline_state_stream( struct d12mt_create_pso_stream_params *p )
{
    ID3D12Device2 *dev2 = NULL;
    ID3D12PipelineState *pso = NULL;
    D3D12_PIPELINE_STATE_STREAM_DESC desc;
    HRESULT hr = ID3D12Device_QueryInterface( dev(p->device), &IID_ID3D12Device2, (void **)&dev2 );
    if (SUCCEEDED( hr ) && dev2)
    {
        desc.SizeInBytes = (SIZE_T)p->stream_size;
        desc.pPipelineStateSubobjectStream = (void *)(uintptr_t)p->stream_ptr;
        hr = ID3D12Device2_CreatePipelineState( dev2, &desc,
                &IID_ID3D12PipelineState, (void **)&pso );
        ID3D12Device2_Release( dev2 );
    }
    fprintf( stderr, "[iGameCX d3d12.so] CreatePipelineState(stream=%llu bytes) -> hr=%#x\n",
             (unsigned long long)p->stream_size, (unsigned int)hr );
    p->pipeline_state = igx_slot_own( pso, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_queue_wait( struct d12mt_queue_wait_params *p )
{
    HRESULT hr = ID3D12CommandQueue_Wait( (ID3D12CommandQueue *)(uintptr_t)p->queue,
            (ID3D12Fence *)(uintptr_t)p->fence, p->value );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_list_om_set_blend_factor( struct d12mt_list_blend_factor_params *p )
{
    static const float defaults[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    ID3D12GraphicsCommandList_OMSetBlendFactor( list(p->list),
            p->has_factor ? p->factor : defaults );
}

void igx_d12mt_op_list_clear_uav_uint( struct d12mt_list_clear_uav_params *p )
{
    D3D12_GPU_DESCRIPTOR_HANDLE gpu; D3D12_CPU_DESCRIPTOR_HANDLE cpu;
    gpu.ptr = p->gpu_handle; cpu.ptr = (SIZE_T)p->cpu_handle;
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewUint( list(p->list), gpu, cpu,
            (ID3D12Resource *)(uintptr_t)p->resource, p->values,
            p->rect_count, (const D3D12_RECT *)(uintptr_t)p->rects_ptr );
}

void igx_d12mt_op_list_clear_uav_float( struct d12mt_list_clear_uav_params *p )
{
    D3D12_GPU_DESCRIPTOR_HANDLE gpu; D3D12_CPU_DESCRIPTOR_HANDLE cpu;
    gpu.ptr = p->gpu_handle; cpu.ptr = (SIZE_T)p->cpu_handle;
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewFloat( list(p->list), gpu, cpu,
            (ID3D12Resource *)(uintptr_t)p->resource, (const float *)p->values,
            p->rect_count, (const D3D12_RECT *)(uintptr_t)p->rects_ptr );
}

void igx_d12mt_op_device_create_command_list1( struct d12mt_create_command_list1_params *p )
{
    ID3D12Device4 *dev4 = NULL;
    ID3D12GraphicsCommandList *list = NULL;
    HRESULT hr = ID3D12Device_QueryInterface( dev(p->device), &IID_ID3D12Device4, (void **)&dev4 );
    if (SUCCEEDED( hr ) && dev4)
    {
        hr = ID3D12Device4_CreateCommandList1( dev4, p->node_mask,
                (D3D12_COMMAND_LIST_TYPE)p->type, (D3D12_COMMAND_LIST_FLAGS)p->flags,
                &IID_ID3D12GraphicsCommandList, (void **)&list );
        ID3D12Device4_Release( dev4 );
    }
    p->list = igx_slot_own( list, IGX_SLOT_OBJECT, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_get_copyable_footprints( struct d12mt_get_copyable_footprints_params *p )
{
    ID3D12Device_GetCopyableFootprints( dev(p->device),
            (const D3D12_RESOURCE_DESC *)(uintptr_t)p->desc_ptr,
            p->first, p->count, p->base_offset,
            (D3D12_PLACED_SUBRESOURCE_FOOTPRINT *)(uintptr_t)p->layouts_ptr,
            (UINT *)(uintptr_t)p->row_counts_ptr,
            (UINT64 *)(uintptr_t)p->row_sizes_ptr,
            (UINT64 *)(uintptr_t)p->total_ptr );
}

void igx_d12mt_op_execute_command_lists( struct d12mt_execute_command_lists_params *p )
{
    uint32_t n__ = p->count < (uint32_t)D12MT_MAX_LISTS ? p->count : (uint32_t)D12MT_MAX_LISTS;
    ID3D12CommandList *lists[D12MT_MAX_LISTS];
    uint32_t i;
    for (i = 0; i < n__ && i < D12MT_MAX_LISTS; i++)
        lists[i] = (ID3D12CommandList *)(uintptr_t)p->lists[i];
    ID3D12CommandQueue_ExecuteCommandLists( (ID3D12CommandQueue *)(uintptr_t)p->queue,
                                            n__, lists );
}

void igx_d12mt_op_queue_signal( struct d12mt_queue_signal_params *p )
{
    HRESULT hr = ID3D12CommandQueue_Signal( (ID3D12CommandQueue *)(uintptr_t)p->queue,
            (ID3D12Fence *)(uintptr_t)p->fence, p->value );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_fence_get_completed_value( struct d12mt_fence_get_completed_value_params *p )
{
    p->value = ID3D12Fence_GetCompletedValue( (ID3D12Fence *)(uintptr_t)p->fence );
}

void igx_d12mt_op_fence_signal( struct d12mt_fence_signal_params *p )
{
    p->hr = (uint32_t)ID3D12Fence_Signal( (ID3D12Fence *)(uintptr_t)p->fence, p->value );
}

void igx_d12mt_op_fence_wait( struct d12mt_fence_wait_params *p )
{
    ID3D12Fence *fence = (ID3D12Fence *)(uintptr_t)p->fence;
    d12mt_event *event;
    HRESULT hr;
    int rc;

    p->timed_out = 0;
    if (ID3D12Fence_GetCompletedValue( fence ) >= p->value) { p->hr = 0; return; }

    if (!(event = p_d12mt_event_create())) { p->hr = D12MT_E_FAIL; return; }
    hr = ID3D12Fence_SetEventOnCompletion( fence, p->value, (HANDLE)event );
    if (FAILED(hr))
    {
        p_d12mt_event_destroy( event );
        p->hr = (uint32_t)hr;
        return;
    }
    rc = p_d12mt_event_wait( event, p->timeout_ms );
    if (rc == 0)
    {
        p_d12mt_event_destroy( event );
        p->hr = 0;
    }
    else
    {
        fprintf( stderr, "[iGameCX d3d12.so] fence_wait TIMEOUT (value=%llu, %ums) — leaking d12mt_event %p\n",
                 (unsigned long long)p->value, p->timeout_ms, (void *)event );
        p->timed_out = 1;
        p->hr = 0;
    }
}

void igx_d12mt_op_resource_map( struct d12mt_resource_map_params *p )
{
    void *data = NULL;
    HRESULT hr = ID3D12Resource_Map( (ID3D12Resource *)(uintptr_t)p->resource,
            p->subresource, (const D3D12_RANGE *)(uintptr_t)p->range_ptr, p->data ? NULL : &data );
    p->data = (uint64_t)(uintptr_t)data;
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_resource_unmap( struct d12mt_resource_unmap_params *p )
{
    ID3D12Resource_Unmap( (ID3D12Resource *)(uintptr_t)p->resource,
            p->subresource, (const D3D12_RANGE *)(uintptr_t)p->range_ptr );
}

void igx_d12mt_op_resource_write_subresource( struct d12mt_resource_subresource_params *p )
{
    p->hr = (uint32_t)ID3D12Resource_WriteToSubresource( (ID3D12Resource *)(uintptr_t)p->resource, p->subresource,
            (const D3D12_BOX *)(uintptr_t)p->box_ptr, (const void *)(uintptr_t)p->data, p->row_pitch, p->slice_pitch );
}

void igx_d12mt_op_resource_read_subresource( struct d12mt_resource_subresource_params *p )
{
    p->hr = (uint32_t)ID3D12Resource_ReadFromSubresource( (ID3D12Resource *)(uintptr_t)p->resource,
            (void *)(uintptr_t)p->data, p->row_pitch, p->slice_pitch, p->subresource,
            (const D3D12_BOX *)(uintptr_t)p->box_ptr );
}

void igx_d12mt_op_resource_get_gpu_va( struct d12mt_resource_get_gpu_va_params *p )
{
    p->va = ID3D12Resource_GetGPUVirtualAddress( (ID3D12Resource *)(uintptr_t)p->resource );
}

void igx_d12mt_op_resource_get_desc( struct d12mt_resource_get_desc_params *p )
{
    D3D12_RESOURCE_DESC desc = ID3D12Resource_GetDesc( (ID3D12Resource *)(uintptr_t)p->resource );
    memcpy( p->desc, &desc, sizeof(desc) );
}

void igx_d12mt_op_resource_get_heap_properties( struct d12mt_resource_get_heap_properties_params *p )
{
    D3D12_HEAP_PROPERTIES properties = {0};
    D3D12_HEAP_FLAGS flags = 0;
    D12MT_STATIC_ASSERT( sizeof(properties) == sizeof(p->heap_properties) );
    p->hr = (uint32_t)ID3D12Resource_GetHeapProperties(
            (ID3D12Resource *)(uintptr_t)p->resource,
            (p->output_mask & 1) ? &properties : NULL,
            (p->output_mask & 2) ? &flags : NULL );
    if (SUCCEEDED((HRESULT)p->hr))
    {
        if (p->output_mask & 1) memcpy( p->heap_properties, &properties, sizeof(properties) );
        if (p->output_mask & 2) p->heap_flags = flags;
    }
}

void igx_d12mt_op_allocator_reset( struct d12mt_allocator_reset_params *p )
{
    p->hr = (uint32_t)ID3D12CommandAllocator_Reset(
            (ID3D12CommandAllocator *)(uintptr_t)p->allocator );
}

void igx_d12mt_op_list_reset( struct d12mt_list_reset_params *p )
{
    p->hr = (uint32_t)ID3D12GraphicsCommandList_Reset( list(p->list),
            (ID3D12CommandAllocator *)(uintptr_t)p->allocator,
            (ID3D12PipelineState *)(uintptr_t)p->initial_pso );
}

void igx_d12mt_op_list_close( struct d12mt_list_close_params *p )
{
    p->hr = (uint32_t)ID3D12GraphicsCommandList_Close( list(p->list) );
}

void igx_d12mt_op_list_set_pipeline_state( struct d12mt_list_handle_params *p )
{
    ID3D12GraphicsCommandList_SetPipelineState( list(p->list),
            (ID3D12PipelineState *)(uintptr_t)p->object );
}

void igx_d12mt_op_list_set_graphics_root_signature( struct d12mt_list_handle_params *p )
{
    ID3D12GraphicsCommandList_SetGraphicsRootSignature( list(p->list),
            (ID3D12RootSignature *)(uintptr_t)p->object );
}

void igx_d12mt_op_list_set_graphics_root_32bit_constants( struct d12mt_list_root_constants_params *p )
{
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants( list(p->list),
            p->param_index, p->num32, p->data, p->dest_offset );
}

void igx_d12mt_op_list_set_graphics_root_cbv( struct d12mt_list_root_cbv_params *p )
{
    ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView( list(p->list),
            p->param_index, p->gpu_va );
}

void igx_d12mt_op_list_set_graphics_root_srv( struct d12mt_list_root_cbv_params *p )
{
    ID3D12GraphicsCommandList_SetGraphicsRootShaderResourceView( list(p->list),
            p->param_index, p->gpu_va );
}

void igx_d12mt_op_list_set_compute_root_srv( struct d12mt_list_root_cbv_params *p )
{
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView( list(p->list),
            p->param_index, p->gpu_va );
}

void igx_d12mt_op_list_set_compute_root_cbv( struct d12mt_list_root_cbv_params *p )
{
    ID3D12GraphicsCommandList_SetComputeRootConstantBufferView( list(p->list),
            p->param_index, p->gpu_va );
}

void igx_d12mt_op_list_execute_indirect( struct d12mt_list_execute_indirect_params *p )
{
    ID3D12GraphicsCommandList_ExecuteIndirect( list(p->list),
            (ID3D12CommandSignature *)(uintptr_t)p->signature, p->max_command_count,
            (ID3D12Resource *)(uintptr_t)p->arg_buffer, p->arg_offset,
            (ID3D12Resource *)(uintptr_t)p->count_buffer, p->count_offset );
}

void igx_d12mt_op_list_set_graphics_root_uav( struct d12mt_list_root_cbv_params *p )
{
    ID3D12GraphicsCommandList_SetGraphicsRootUnorderedAccessView( list(p->list),
            p->param_index, p->gpu_va );
}

void igx_d12mt_op_list_set_compute_root_uav( struct d12mt_list_root_cbv_params *p )
{
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView( list(p->list),
            p->param_index, p->gpu_va );
}

void igx_d12mt_op_list_begin_query( struct d12mt_list_query_params *p )
{
    ID3D12GraphicsCommandList_BeginQuery( list(p->list),
            (ID3D12QueryHeap *)(uintptr_t)p->query_heap, (D3D12_QUERY_TYPE)p->type, p->index );
}

void igx_d12mt_op_list_end_query( struct d12mt_list_query_params *p )
{
    ID3D12GraphicsCommandList_EndQuery( list(p->list),
            (ID3D12QueryHeap *)(uintptr_t)p->query_heap, (D3D12_QUERY_TYPE)p->type, p->index );
}

void igx_d12mt_op_list_resolve_query_data( struct d12mt_list_resolve_query_params *p )
{
    ID3D12GraphicsCommandList_ResolveQueryData( list(p->list),
            (ID3D12QueryHeap *)(uintptr_t)p->query_heap, (D3D12_QUERY_TYPE)p->type,
            p->start_index, p->num_queries,
            (ID3D12Resource *)(uintptr_t)p->dest_buffer, p->aligned_dest_offset );
}

void igx_d12mt_op_list_set_predication( struct d12mt_list_predication_params *p )
{
    ID3D12GraphicsCommandList_SetPredication( list(p->list),
            (ID3D12Resource *)(uintptr_t)p->buffer, p->aligned_offset,
            (D3D12_PREDICATION_OP)p->operation );
}

void igx_d12mt_op_list_resolve_subresource_region( struct d12mt_list_resolve_region_params *p )
{
    ID3D12GraphicsCommandList1 *list1 = NULL;
    D3D12_RECT rect;

    if (FAILED(ID3D12GraphicsCommandList_QueryInterface( list(p->list),
            &IID_ID3D12GraphicsCommandList1, (void **)&list1 )) || !list1)
    {
        fprintf( stderr, "[iGameCX d3d12.so] ResolveSubresourceRegion: the native list "
                 "does not expose ID3D12GraphicsCommandList1\n" );
        return;
    }
    rect.left = p->rect[0]; rect.top = p->rect[1];
    rect.right = p->rect[2]; rect.bottom = p->rect[3];
    ID3D12GraphicsCommandList1_ResolveSubresourceRegion( list1,
            (ID3D12Resource *)(uintptr_t)p->dst, p->dst_subresource, p->dst_x, p->dst_y,
            (ID3D12Resource *)(uintptr_t)p->src, p->src_subresource,
            p->rect_valid ? &rect : NULL, (DXGI_FORMAT)p->format,
            (D3D12_RESOLVE_MODE)p->mode );
    ID3D12GraphicsCommandList1_Release( list1 );
}

void igx_d12mt_op_list_execute_bundle( struct d12mt_list_execute_bundle_params *p )
{
    ID3D12GraphicsCommandList_ExecuteBundle( list(p->list), list(p->bundle) );
}

void igx_d12mt_op_list_clear_state( struct d12mt_list_clear_state_params *p )
{
    ID3D12GraphicsCommandList_ClearState( list(p->list),
            (ID3D12PipelineState *)(uintptr_t)p->pipeline );
}

void igx_d12mt_op_list_om_set_depth_bounds( struct d12mt_list_depth_bounds_params *p )
{
    ID3D12GraphicsCommandList1 *list1 = NULL;

    if (FAILED(ID3D12GraphicsCommandList_QueryInterface( list(p->list),
            &IID_ID3D12GraphicsCommandList1, (void **)&list1 )) || !list1)
    {
        fprintf( stderr, "[iGameCX d3d12.so] OMSetDepthBounds: the native list does not "
                 "expose ID3D12GraphicsCommandList1\n" );
        return;
    }
    ID3D12GraphicsCommandList1_OMSetDepthBounds( list1, p->min_depth, p->max_depth );
    ID3D12GraphicsCommandList1_Release( list1 );
}


static void igx_rp_fill( D3D12_RENDER_PASS_BEGINNING_ACCESS *begin,
        D3D12_RENDER_PASS_ENDING_ACCESS *end, const struct d12mt_rp_attachment *a,
        D3D12_RENDER_PASS_ENDING_ACCESS_RESOLVE_SUBRESOURCE_PARAMETERS *sub )
{
    memset( begin, 0, sizeof(*begin) );
    memset( end, 0, sizeof(*end) );
    begin->Type = (D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE)a->begin_type;
    if (begin->Type == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR)
    {
        begin->Clear.ClearValue.Format = (DXGI_FORMAT)a->clear_format;
        memcpy( begin->Clear.ClearValue.Color, a->clear_u, sizeof(a->clear_u) );
    }
    end->Type = (D3D12_RENDER_PASS_ENDING_ACCESS_TYPE)a->end_type;
    if (end->Type == D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_RESOLVE)
    {
        memset( sub, 0, sizeof(*sub) );
        sub->SrcSubresource = a->resolve.src_subresource;
        sub->DstSubresource = a->resolve.dst_subresource;
        sub->DstX = a->resolve.dst_x;
        sub->DstY = a->resolve.dst_y;
        sub->SrcRect.left = a->resolve.rect[0];
        sub->SrcRect.top = a->resolve.rect[1];
        sub->SrcRect.right = a->resolve.rect[2];
        sub->SrcRect.bottom = a->resolve.rect[3];
        end->Resolve.pSrcResource = (ID3D12Resource *)(uintptr_t)a->resolve.src;
        end->Resolve.pDstResource = (ID3D12Resource *)(uintptr_t)a->resolve.dst;
        end->Resolve.SubresourceCount = a->resolve.count;
        end->Resolve.pSubresourceParameters = sub;
        end->Resolve.Format = (DXGI_FORMAT)a->resolve.format;
        end->Resolve.ResolveMode = (D3D12_RESOLVE_MODE)a->resolve.mode;
        end->Resolve.PreserveResolveSource = a->resolve.preserve_source ? TRUE : FALSE;
    }
}

void igx_d12mt_op_list_begin_render_pass( struct d12mt_list_begin_render_pass_params *p )
{
    D3D12_RENDER_PASS_RENDER_TARGET_DESC rts[D12MT_MAX_RP_RENDER_TARGETS];
    D3D12_RENDER_PASS_ENDING_ACCESS_RESOLVE_SUBRESOURCE_PARAMETERS subs[D12MT_MAX_RP_RENDER_TARGETS];
    D3D12_RENDER_PASS_ENDING_ACCESS_RESOLVE_SUBRESOURCE_PARAMETERS ds_sub;
    D3D12_RENDER_PASS_DEPTH_STENCIL_DESC ds;
    ID3D12GraphicsCommandList4 *list4 = NULL;
    uint32_t i, n = p->rt_count;

    if (n > D12MT_MAX_RP_RENDER_TARGETS)
        n = D12MT_MAX_RP_RENDER_TARGETS;
    memset( rts, 0, sizeof(rts) );
    memset( &ds, 0, sizeof(ds) );
    for (i = 0; i < n; ++i)
    {
        rts[i].cpuDescriptor.ptr = (SIZE_T)p->rt[i].cpu_descriptor;
        igx_rp_fill( &rts[i].BeginningAccess, &rts[i].EndingAccess, &p->rt[i], &subs[i] );
    }
    if (p->has_depth)
    {
        ds.cpuDescriptor.ptr = (SIZE_T)p->ds.cpu_descriptor;
        igx_rp_fill( &ds.DepthBeginningAccess, &ds.DepthEndingAccess, &p->ds, &ds_sub );
        ds.StencilBeginningAccess.Type =
                (D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE)p->ds_begin_stencil;
        if (ds.StencilBeginningAccess.Type == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR)
        {
            ds.StencilBeginningAccess.Clear.ClearValue.Format = (DXGI_FORMAT)p->ds.clear_format;
            memcpy( ds.StencilBeginningAccess.Clear.ClearValue.Color, p->ds.clear_u,
                    sizeof(p->ds.clear_u) );
        }
        ds.StencilEndingAccess.Type =
                (D3D12_RENDER_PASS_ENDING_ACCESS_TYPE)p->ds_end_stencil;
    }
    if (FAILED(ID3D12GraphicsCommandList_QueryInterface( list(p->list),
            &IID_ID3D12GraphicsCommandList4, (void **)&list4 )) || !list4)
    {
        fprintf( stderr, "[iGameCX d3d12.so] BeginRenderPass: the native list does not expose "
                 "ID3D12GraphicsCommandList4\n" );
        return;
    }
    ID3D12GraphicsCommandList4_BeginRenderPass( list4, n, n ? rts : NULL,
            p->has_depth ? &ds : NULL, (D3D12_RENDER_PASS_FLAGS)p->flags );
    ID3D12GraphicsCommandList4_Release( list4 );
}

void igx_d12mt_op_list_end_render_pass( struct d12mt_list_handle_params *p )
{
    ID3D12GraphicsCommandList4 *list4 = NULL;

    if (FAILED(ID3D12GraphicsCommandList_QueryInterface( list(p->list),
            &IID_ID3D12GraphicsCommandList4, (void **)&list4 )) || !list4)
    {
        fprintf( stderr, "[iGameCX d3d12.so] EndRenderPass: the native list does not expose "
                 "ID3D12GraphicsCommandList4\n" );
        return;
    }
    ID3D12GraphicsCommandList4_EndRenderPass( list4 );
    ID3D12GraphicsCommandList4_Release( list4 );
}

void igx_d12mt_op_list_write_buffer_immediate( struct d12mt_list_write_immediate_params *p )
{
    D3D12_WRITEBUFFERIMMEDIATE_PARAMETER params[D12MT_MAX_IMMEDIATE_WRITES];
    D3D12_WRITEBUFFERIMMEDIATE_MODE modes[D12MT_MAX_IMMEDIATE_WRITES];
    ID3D12GraphicsCommandList2 *list2 = NULL;
    uint32_t i, n = p->count;

    if (n > D12MT_MAX_IMMEDIATE_WRITES)
        n = D12MT_MAX_IMMEDIATE_WRITES;
    for (i = 0; i < n; ++i)
    {
        params[i].Dest = p->dest[i];
        params[i].Value = p->value[i];
        modes[i] = (D3D12_WRITEBUFFERIMMEDIATE_MODE)p->mode[i];
    }
    if (FAILED(ID3D12GraphicsCommandList_QueryInterface( list(p->list),
            &IID_ID3D12GraphicsCommandList2, (void **)&list2 )) || !list2)
    {
        fprintf( stderr, "[iGameCX d3d12.so] WriteBufferImmediate: the native list does not "
                 "expose ID3D12GraphicsCommandList2\n" );
        return;
    }
    ID3D12GraphicsCommandList2_WriteBufferImmediate( list2, n, params, modes );
    ID3D12GraphicsCommandList2_Release( list2 );
}

void igx_d12mt_op_list_dispatch_mesh( struct d12mt_list_dispatch_params *p )
{
    ID3D12GraphicsCommandList6 *list6 = NULL;

    if (FAILED(ID3D12GraphicsCommandList_QueryInterface( list(p->list),
            &IID_ID3D12GraphicsCommandList6, (void **)&list6 )) || !list6)
    {
        fprintf( stderr, "[iGameCX d3d12.so] DispatchMesh: the native list does not expose "
                 "ID3D12GraphicsCommandList6\n" );
        return;
    }
    ID3D12GraphicsCommandList6_DispatchMesh( list6, p->x, p->y, p->z );
    ID3D12GraphicsCommandList6_Release( list6 );
}

void igx_d12mt_op_list_resolve_subresource( struct d12mt_list_resolve_subresource_params *p )
{
    ID3D12GraphicsCommandList_ResolveSubresource( list(p->list),
            (ID3D12Resource *)(uintptr_t)p->dst, p->dst_subresource,
            (ID3D12Resource *)(uintptr_t)p->src, p->src_subresource,
            (DXGI_FORMAT)p->format );
}

void igx_d12mt_op_list_om_set_render_targets( struct d12mt_list_om_set_render_targets_params *p )
{
    uint32_t n__ = p->count < (uint32_t)D12MT_MAX_RTVS ? p->count : (uint32_t)D12MT_MAX_RTVS;
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[D12MT_MAX_RTVS];
    D3D12_CPU_DESCRIPTOR_HANDLE dsv;
    uint32_t i;
    for (i = 0; i < n__ && i < D12MT_MAX_RTVS; i++)
        rtvs[i].ptr = (SIZE_T)p->rtvs[i];
    dsv.ptr = (SIZE_T)p->dsv;
    ID3D12GraphicsCommandList_OMSetRenderTargets( list(p->list), n__,
            n__ ? rtvs : NULL, (BOOL)p->single_handle_to_range,
            p->has_dsv ? &dsv : NULL );
}

void igx_d12mt_op_list_rs_set_viewports( struct d12mt_list_viewports_params *p )
{
    uint32_t n__ = p->count < (uint32_t)D12MT_MAX_VIEWPORTS ? p->count : (uint32_t)D12MT_MAX_VIEWPORTS;
    D3D12_VIEWPORT vps[D12MT_MAX_VIEWPORTS];
    uint32_t i;
    for (i = 0; i < n__ && i < D12MT_MAX_VIEWPORTS; i++)
    {
        vps[i].TopLeftX = p->vp[i*6 + 0];
        vps[i].TopLeftY = p->vp[i*6 + 1];
        vps[i].Width    = p->vp[i*6 + 2];
        vps[i].Height   = p->vp[i*6 + 3];
        vps[i].MinDepth = p->vp[i*6 + 4];
        vps[i].MaxDepth = p->vp[i*6 + 5];
    }
    ID3D12GraphicsCommandList_RSSetViewports( list(p->list), n__, vps );
}

void igx_d12mt_op_list_rs_set_scissor_rects( struct d12mt_list_scissors_params *p )
{
    uint32_t n__ = p->count < (uint32_t)D12MT_MAX_VIEWPORTS ? p->count : (uint32_t)D12MT_MAX_VIEWPORTS;
    D3D12_RECT rects[D12MT_MAX_VIEWPORTS];
    uint32_t i;
    for (i = 0; i < n__ && i < D12MT_MAX_VIEWPORTS; i++)
    {
        rects[i].left   = p->rects[i*4 + 0];
        rects[i].top    = p->rects[i*4 + 1];
        rects[i].right  = p->rects[i*4 + 2];
        rects[i].bottom = p->rects[i*4 + 3];
    }
    ID3D12GraphicsCommandList_RSSetScissorRects( list(p->list), n__, rects );
}

void igx_d12mt_op_list_clear_render_target_view( struct d12mt_list_clear_rtv_params *p )
{
    uint32_t n__ = p->rect_count < (uint32_t)D12MT_MAX_VIEWPORTS ? p->rect_count : (uint32_t)D12MT_MAX_VIEWPORTS;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv;
    D3D12_RECT rects[D12MT_MAX_VIEWPORTS];
    uint32_t i;
    rtv.ptr = (SIZE_T)p->rtv;
    for (i = 0; i < n__ && i < D12MT_MAX_VIEWPORTS; i++)
    {
        rects[i].left   = p->rects[i*4 + 0];
        rects[i].top    = p->rects[i*4 + 1];
        rects[i].right  = p->rects[i*4 + 2];
        rects[i].bottom = p->rects[i*4 + 3];
    }
    ID3D12GraphicsCommandList_ClearRenderTargetView( list(p->list), rtv, p->color,
            n__, n__ ? rects : NULL );
}

void igx_d12mt_op_list_ia_set_primitive_topology( struct d12mt_list_topology_params *p )
{
    ID3D12GraphicsCommandList_IASetPrimitiveTopology( list(p->list),
            (D3D_PRIMITIVE_TOPOLOGY)p->topology );
}

void igx_d12mt_op_list_so_set_targets( struct d12mt_list_so_set_targets_params *p )
{
    D3D12_STREAM_OUTPUT_BUFFER_VIEW views[D12MT_MAX_SO_TARGETS];
    uint32_t i;
    if (p->has_views && p->count <= D12MT_MAX_SO_TARGETS)
    {
        for (i = 0; i < p->count; ++i)
        {
            views[i].BufferLocation = p->views[i].buffer_location;
            views[i].SizeInBytes = p->views[i].size_bytes;
            views[i].BufferFilledSizeLocation = p->views[i].filled_size_location;
        }
        ID3D12GraphicsCommandList_SOSetTargets( list(p->list), p->start_slot,
                p->count, views );
    }
    else
    {
        ID3D12GraphicsCommandList_SOSetTargets( list(p->list), p->start_slot,
                p->count, NULL );
    }
}

void igx_d12mt_op_list_ia_set_vertex_buffers( struct d12mt_list_ia_set_vertex_buffers_params *p )
{
    uint32_t n__ = p->count < (uint32_t)D12MT_MAX_VBVS ? p->count : (uint32_t)D12MT_MAX_VBVS;
    D3D12_VERTEX_BUFFER_VIEW views[D12MT_MAX_VBVS];
    uint32_t i;
    for (i = 0; i < n__ && i < D12MT_MAX_VBVS; i++)
    {
        views[i].BufferLocation = p->views[i].va;
        views[i].SizeInBytes    = p->views[i].size;
        views[i].StrideInBytes  = p->views[i].stride;
    }
    ID3D12GraphicsCommandList_IASetVertexBuffers( list(p->list), p->start_slot,
            n__, p->has_views ? views : NULL );
}

void igx_d12mt_op_list_ia_set_index_buffer( struct d12mt_list_ia_set_index_buffer_params *p )
{
    D3D12_INDEX_BUFFER_VIEW view;
    view.BufferLocation = p->va;
    view.SizeInBytes = p->size;
    view.Format = (DXGI_FORMAT)p->format;
    ID3D12GraphicsCommandList_IASetIndexBuffer( list(p->list), p->has_view ? &view : NULL );
}

void igx_d12mt_op_list_draw_instanced( struct d12mt_list_draw_instanced_params *p )
{
    ID3D12GraphicsCommandList_DrawInstanced( list(p->list), p->vertex_count,
            p->instance_count, p->start_vertex, p->start_instance );
}

void igx_d12mt_op_list_draw_indexed_instanced( struct d12mt_list_draw_indexed_params *p )
{
    ID3D12GraphicsCommandList_DrawIndexedInstanced( list(p->list), p->index_count,
            p->instance_count, p->start_index, p->base_vertex, p->start_instance );
}

void igx_d12mt_op_list_barrier( struct d12mt_list_barrier_params *p )
{
    ID3D12GraphicsCommandList7 *list7 = NULL;
    D3D12_GLOBAL_BARRIER global;
    D3D12_BARRIER_GROUP group;

    if (FAILED( ID3D12GraphicsCommandList_QueryInterface( list(p->list), &IID_ID3D12GraphicsCommandList7,
            (void **)&list7 ) )) return;
    memset( &global, 0, sizeof(global) );
    global.SyncBefore = global.SyncAfter = D3D12_BARRIER_SYNC_ALL;
    memset( &group, 0, sizeof(group) );
    group.Type = D3D12_BARRIER_TYPE_GLOBAL;
    group.NumBarriers = 1;
    group.pGlobalBarriers = &global;
    ID3D12GraphicsCommandList7_Barrier( list7, 1, &group );
    ID3D12GraphicsCommandList7_Release( list7 );
}

void igx_d12mt_op_list_resource_barrier( struct d12mt_list_resource_barrier_params *p )
{
    uint32_t n__ = p->count < (uint32_t)D12MT_MAX_BARRIERS ? p->count : (uint32_t)D12MT_MAX_BARRIERS;
    D3D12_RESOURCE_BARRIER barriers[D12MT_MAX_BARRIERS];
    uint32_t i;
    for (i = 0; i < n__ && i < D12MT_MAX_BARRIERS; i++)
    {
        memset( &barriers[i], 0, sizeof(barriers[i]) );
        barriers[i].Type = (D3D12_RESOURCE_BARRIER_TYPE)p->barriers[i].type;
        barriers[i].Flags = (D3D12_RESOURCE_BARRIER_FLAGS)p->barriers[i].flags;
        if (p->barriers[i].type == D3D12_RESOURCE_BARRIER_TYPE_UAV)
        {
            barriers[i].UAV.pResource = (ID3D12Resource *)(uintptr_t)p->barriers[i].resource;
        }
        else if (p->barriers[i].type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING)
        {
            barriers[i].Aliasing.pResourceBefore =
                    (ID3D12Resource *)(uintptr_t)p->barriers[i].resource;
            barriers[i].Aliasing.pResourceAfter =
                    (ID3D12Resource *)(uintptr_t)p->barriers[i].payload.aliasing.resource_after;
        }
        else
        {
            barriers[i].Transition.pResource = (ID3D12Resource *)(uintptr_t)p->barriers[i].resource;
            barriers[i].Transition.Subresource = p->barriers[i].payload.transition.subresource;
            barriers[i].Transition.StateBefore =
                    (D3D12_RESOURCE_STATES)p->barriers[i].payload.transition.state_before;
            barriers[i].Transition.StateAfter =
                    (D3D12_RESOURCE_STATES)p->barriers[i].payload.transition.state_after;
        }
    }
    ID3D12GraphicsCommandList_ResourceBarrier( list(p->list), n__, barriers );
}

static void unpack_copy_location( const struct d12mt_copy_location *w, D3D12_TEXTURE_COPY_LOCATION *loc )
{
    memset( loc, 0, sizeof(*loc) );
    loc->pResource = (ID3D12Resource *)(uintptr_t)w->resource;
    loc->Type = (D3D12_TEXTURE_COPY_TYPE)w->type;
    if (loc->Type == D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX)
    {
        loc->SubresourceIndex = w->subresource_index;
    }
    else
    {
        loc->PlacedFootprint.Offset = w->footprint_offset;
        loc->PlacedFootprint.Footprint.Format = (DXGI_FORMAT)w->fp_format;
        loc->PlacedFootprint.Footprint.Width = w->fp_width;
        loc->PlacedFootprint.Footprint.Height = w->fp_height;
        loc->PlacedFootprint.Footprint.Depth = w->fp_depth;
        loc->PlacedFootprint.Footprint.RowPitch = w->fp_row_pitch;
    }
}

void igx_d12mt_op_serialize_root_signature( struct d12mt_serialize_root_signature_params *p )
{
    const D3D12_ROOT_SIGNATURE_DESC *desc = (const D3D12_ROOT_SIGNATURE_DESC *)(uintptr_t)p->desc_ptr;
    ID3DBlob *blob = NULL, *error_blob = NULL;
    HRESULT hr;

    if (!p_D3D12SerializeRootSignature) { p->hr = D12MT_E_FAIL; return; }

    hr = p_D3D12SerializeRootSignature( desc, (D3D_ROOT_SIGNATURE_VERSION)p->version,
                                        &blob, &error_blob );
    if (error_blob)
    {
        fprintf( stderr, "[iGameCX d3d12.so] SerializeRootSignature error: %.*s\n",
                 (int)ID3D10Blob_GetBufferSize( error_blob ),
                 (const char *)ID3D10Blob_GetBufferPointer( error_blob ) );
        ID3D10Blob_Release( error_blob );
    }
    fprintf( stderr, "[iGameCX d3d12.so] SerializeRootSignature(version=%#x) -> hr=%#x size=%llu\n",
             p->version, (unsigned int)hr,
             blob ? (unsigned long long)ID3D10Blob_GetBufferSize( blob ) : 0ull );
    p->hr = (uint32_t)hr;
    p->blob = igx_slot_own( blob, IGX_SLOT_OBJECT, NULL );
    p->data = blob ? (uint64_t)(uintptr_t)ID3D10Blob_GetBufferPointer( blob ) : 0;
    p->size = blob ? (uint64_t)ID3D10Blob_GetBufferSize( blob ) : 0;
}

void igx_d12mt_op_list_copy_texture_region( struct d12mt_list_copy_texture_region_params *p )
{
    D3D12_TEXTURE_COPY_LOCATION dst, src;
    D3D12_BOX box;

    unpack_copy_location( &p->dst, &dst );
    unpack_copy_location( &p->src, &src );
    if (p->has_src_box)
    {
        box.left = p->src_box[0]; box.top = p->src_box[1]; box.front = p->src_box[2];
        box.right = p->src_box[3]; box.bottom = p->src_box[4]; box.back = p->src_box[5];
    }
    ID3D12GraphicsCommandList_CopyTextureRegion( list(p->list), &dst,
            p->dst_x, p->dst_y, p->dst_z, &src, p->has_src_box ? &box : NULL );
}

static HRESULT fe_meta_query(uint64_t command_list, uint32_t kind, void **out)
{
    const GUID *iid;
    HRESULT hr;
    *out = NULL;
    if (!command_list) return E_INVALIDARG;
    switch (kind) {
    case 0: iid = &kD12MT_IID_FEOcclusionPredicateV1; break;
    case 1: iid = &kD12MT_IID_FEMetaCopyV1; break;
    case 2: iid = &kD12MT_IID_FEMetaTextureCopyV1; break;
    case 3: iid = &kD12MT_IID_FEOcclusionCountV1; break;
    case 4: iid = &kD12MT_IID_FESOStatisticsV1; break;
    case 5: iid = &kD12MT_IID_FESOOverflow; break;
    case 6: iid = &kD12MT_IID_FEMetaDispatchV1; break;
    default: return E_INVALIDARG;
    }
    hr = ID3D12GraphicsCommandList_QueryInterface(list(command_list), iid, out);
    if (SUCCEEDED(hr) && !*out) return E_FAIL;
    if (FAILED(hr) && *out) { IUnknown_Release((IUnknown *)*out); *out = NULL; }
    return hr;
}

void igx_d12mt_op_list_fe_meta_available(struct d12mt_list_fe_meta_available_params *p)
{
    IUnknown *meta = NULL;
    p->hr = (uint32_t)fe_meta_query(p->list, p->kind, (void **)&meta);
    if (meta) IUnknown_Release(meta);
}

void igx_d12mt_op_list_fe_occlusion_predicate(struct d12mt_list_fe_occlusion_predicate_params *p)
{
    ID12MTFEOcclusionPredicateV1 *meta = NULL;
    HRESULT hr;
    if (p->accumulate > 1) { p->hr = E_INVALIDARG; return; }
    hr = fe_meta_query(p->list, 0, (void **)&meta);
    if (SUCCEEDED(hr)) {
        ID3D12Resource *accumulator = (ID3D12Resource *)(uintptr_t)p->accumulator;
        hr = p->accumulate ? meta->lpVtbl->Accumulate(meta,
                (ID3D12QueryHeap *)(uintptr_t)p->heap, p->index, accumulator)
                : meta->lpVtbl->Reset(meta, accumulator);
        meta->lpVtbl->Release(meta);
    }
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_list_fe_occlusion_count(struct d12mt_list_fe_occlusion_predicate_params *p)
{
    ID12MTFEOcclusionCountV1 *meta = NULL;
    HRESULT hr;
    if (p->accumulate > 1) { p->hr = E_INVALIDARG; return; }
    hr = fe_meta_query(p->list, 3, (void **)&meta);
    if (SUCCEEDED(hr)) {
        ID3D12Resource *accumulator = (ID3D12Resource *)(uintptr_t)p->accumulator;
        hr = p->accumulate ? meta->lpVtbl->Accumulate(meta,
                (ID3D12QueryHeap *)(uintptr_t)p->heap, p->index, accumulator)
                : meta->lpVtbl->Reset(meta, accumulator);
        meta->lpVtbl->Release(meta);
    }
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_list_fe_so_statistics(struct d12mt_list_fe_occlusion_predicate_params *p)
{
    ID12MTFESOStatisticsV1 *meta = NULL;
    HRESULT hr;
    if (p->accumulate > 1) { p->hr = E_INVALIDARG; return; }
    hr = fe_meta_query(p->list, 4, (void **)&meta);
    if (SUCCEEDED(hr)) {
        ID3D12Resource *accumulator = (ID3D12Resource *)(uintptr_t)p->accumulator;
        hr = p->accumulate ? meta->lpVtbl->Accumulate(meta,
                (ID3D12QueryHeap *)(uintptr_t)p->heap, p->index, accumulator)
                : meta->lpVtbl->Reset(meta, accumulator);
        meta->lpVtbl->Release(meta);
    }
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_list_fe_so_overflow(struct d12mt_list_fe_so_overflow_params *p)
{
    ID12MTFESOOverflow *meta = NULL;
    HRESULT hr;
    if (p->accumulate > 1) { p->hr = E_INVALIDARG; return; }
    hr = fe_meta_query(p->list, 5, (void **)&meta);
    if (SUCCEEDED(hr)) {
        ID3D12Resource *accumulator = (ID3D12Resource *)(uintptr_t)p->accumulator;
        hr = p->accumulate ? meta->lpVtbl->Accumulate(meta,
                (ID3D12QueryHeap *)(uintptr_t)p->heap, p->first_stream, p->count, accumulator)
                : meta->lpVtbl->Reset(meta, accumulator);
        meta->lpVtbl->Release(meta);
    }
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_list_fe_meta_dispatch(struct d12mt_list_fe_meta_dispatch_params *p)
{
    ID12MTFEMetaDispatchV1 *meta = NULL;
    HRESULT hr = fe_meta_query(p->list, 6, (void **)&meta);
    if (SUCCEEDED(hr)) {
        hr = meta->lpVtbl->DispatchUnpredicated(meta, p->x, p->y, p->z);
        meta->lpVtbl->Release(meta);
    }
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_list_fe_meta_copy_buffer(struct d12mt_list_fe_meta_copy_buffer_params *p)
{
    ID12MTFEMetaCopyV1 *meta = NULL;
    HRESULT hr = fe_meta_query(p->copy.list, 1, (void **)&meta);
    if (SUCCEEDED(hr)) {
        hr = meta->lpVtbl->CopyBufferRegionUnpredicated(meta,
                (ID3D12Resource *)(uintptr_t)p->copy.dst, p->copy.dst_offset,
                (ID3D12Resource *)(uintptr_t)p->copy.src, p->copy.src_offset, p->copy.byte_count);
        meta->lpVtbl->Release(meta);
    }
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_list_fe_meta_copy_texture(struct d12mt_list_fe_meta_copy_texture_params *p)
{
    ID12MTFEMetaTextureCopyV1 *meta = NULL;
    HRESULT hr = fe_meta_query(p->copy.list, 2, (void **)&meta);
    if (SUCCEEDED(hr)) {
        D3D12_TEXTURE_COPY_LOCATION dst, src;
        D3D12_BOX box;
        unpack_copy_location(&p->copy.dst, &dst);
        unpack_copy_location(&p->copy.src, &src);
        if (p->copy.has_src_box) {
            box.left = p->copy.src_box[0]; box.top = p->copy.src_box[1]; box.front = p->copy.src_box[2];
            box.right = p->copy.src_box[3]; box.bottom = p->copy.src_box[4]; box.back = p->copy.src_box[5];
        }
        hr = meta->lpVtbl->CopyTextureRegionUnpredicated(meta, &dst,
                p->copy.dst_x, p->copy.dst_y, p->copy.dst_z, &src, p->copy.has_src_box ? &box : NULL);
        meta->lpVtbl->Release(meta);
    }
    p->hr = (uint32_t)hr;
}

static d12mt_swapchain *sc_of( uint64_t h ) { return (d12mt_swapchain *)(uintptr_t)h; }

#define IGX_LAYER_OWNER_D12MT 2
#define IGX_D12MT_LEASE_MAX 8
static struct { void *sc; unsigned long long token; } igx_sc_leases[IGX_D12MT_LEASE_MAX];

static unsigned long long (*igx_layer_acquire)(int, const char *);
static void (*igx_layer_release)(unsigned long long);
static int igx_lease_resolved;

static void igx_resolve_lease_api(void)
{
    if (igx_lease_resolved) return;
    *(void **)&igx_layer_acquire = dlsym( RTLD_DEFAULT, "igamecx_ios_layer_acquire" );
    *(void **)&igx_layer_release = dlsym( RTLD_DEFAULT, "igamecx_ios_layer_release" );
    igx_lease_resolved = 1;
}

static void igx_sc_lease_take( void *sc )
{
    int i;
    igx_resolve_lease_api();
    if (!igx_layer_acquire || !sc) return;
    for (i = 0; i < IGX_D12MT_LEASE_MAX; i++) if (igx_sc_leases[i].sc == sc) return;
    for (i = 0; i < IGX_D12MT_LEASE_MAX; i++)
        if (!igx_sc_leases[i].sc)
        {
            igx_sc_leases[i].sc = sc;
            igx_sc_leases[i].token = igx_layer_acquire( IGX_LAYER_OWNER_D12MT, "d12mt-swapchain" );
            return;
        }
    fprintf( stderr, "[iGameCX d3d12.so] layer lease table full; swapchain %p unclaimed\n", sc );
}

static void igx_sc_lease_drop( void *sc )
{
    int i;
    igx_resolve_lease_api();
    for (i = 0; i < IGX_D12MT_LEASE_MAX; i++)
        if (igx_sc_leases[i].sc == sc)
        {
            if (igx_layer_release) igx_layer_release( igx_sc_leases[i].token );
            igx_sc_leases[i].sc = NULL;
            igx_sc_leases[i].token = 0;
            return;
        }
    fprintf( stderr, "[iGameCX d3d12.so] swapchain_destroy(%p): no layer lease held by this "
             "swapchain -- NOT releasing (the old code released unconditionally)\n", sc );
}

static const igx_host_presentation_v1 *igx_present_svc( void )
{
    static const igx_host_presentation_v1 *svc;
    static int resolved;
    if (!resolved)
    {
        igx_host_presentation_get_v1_fn get = (igx_host_presentation_get_v1_fn)dlsym( RTLD_DEFAULT, "igx_host_presentation_get_v1" );
        const igx_host_presentation_v1 *t = get ? get() : NULL;
        if (t && t->version >= 1 && t->struct_size >= IGX_PRESENTATION_BASE_SIZE) svc = t;
        resolved = 1;
    }
    return svc;
}

#define IGX_SURFACE_MAX 16
static struct { void *sc; uint64_t token; } igx_sc_surfaces[IGX_SURFACE_MAX];
static pthread_mutex_t igx_sc_surfaces_mtx = PTHREAD_MUTEX_INITIALIZER;

static uint64_t igx_sc_surface_of( void *sc, int take )
{
    uint64_t token = 0;
    int i;
    if (!sc) return 0;
    pthread_mutex_lock( &igx_sc_surfaces_mtx );
    for (i = 0; i < IGX_SURFACE_MAX; i++)
        if (igx_sc_surfaces[i].sc == sc)
        {
            token = igx_sc_surfaces[i].token;
            if (take) igx_sc_surfaces[i].sc = NULL, igx_sc_surfaces[i].token = 0;
            break;
        }
    pthread_mutex_unlock( &igx_sc_surfaces_mtx );
    return token;
}

static int igx_sc_surface_add( void *sc, uint64_t token )
{
    int i, ok = 0;
    pthread_mutex_lock( &igx_sc_surfaces_mtx );
    for (i = 0; i < IGX_SURFACE_MAX && !ok; i++)
        if (!igx_sc_surfaces[i].sc) igx_sc_surfaces[i].sc = sc, igx_sc_surfaces[i].token = token, ok = 1;
    pthread_mutex_unlock( &igx_sc_surfaces_mtx );
    return ok;
}

static void *igx_resolve_and_config_layer( uint32_t w, uint32_t h, char *err, size_t errlen )
{
    static void *(*get_layer)(void);
    static int (*config_layer)(void *, uint32_t, uint32_t);
    static void (*set_owns)(int);
    static int resolved;
    void *layer = NULL;
    int i;

    if (!resolved)
    {
        *(void **)&get_layer = dlsym( RTLD_DEFAULT, "igamecx_ios_get_metal_layer" );
        *(void **)&config_layer = dlsym( RTLD_DEFAULT, "igamecx_ios_configure_metal_layer" );
        *(void **)&set_owns = dlsym( RTLD_DEFAULT, "igamecx_ios_set_vulkan_owns_layer" );
        resolved = 1;
    }
    if (!get_layer) { snprintf( err, errlen, "igamecx_ios_get_metal_layer not exported by host" ); return NULL; }
    for (i = 0; i < 200 && !layer; i++) { layer = get_layer(); if (!layer) usleep( 10000 ); }
    if (!layer) { snprintf( err, errlen, "host CAMetalLayer never published" ); return NULL; }
    if (!config_layer)
    {
        snprintf( err, errlen, "igamecx_ios_configure_metal_layer not exported by host "
                  "(app/harness needs the M2 hook)" );
        return NULL;
    }
    if (config_layer( layer, w, h ))
    {
        snprintf( err, errlen, "igamecx_ios_configure_metal_layer(%ux%u) failed", w, h );
        {
            void (*clear_sized)(void) = dlsym( RTLD_DEFAULT, "igamecx_ios_clear_d12mt_sized_layer" );
            if (clear_sized) clear_sized();
        }
        return NULL;
    }
    igx_resolve_lease_api();
    if (!igx_layer_acquire && set_owns) set_owns( 1 );
    return layer;
}

void igx_d12mt_op_abi_version( struct d12mt_abi_version_params *p )
{
    p->version = p_d12mt_abi_version ? p_d12mt_abi_version() : 0;
    p->present_available = d12mt_present_available;
}

static void release_swapchain( void *sc )
{
    static void (*set_owns)(int);
    static int resolved;
    if (p_d12mt_swapchain_destroy) p_d12mt_swapchain_destroy( sc );
    if (igx_present_svc())
    {
        uint64_t token = igx_sc_surface_of( sc, 1 );
        if (token) igx_present_svc()->release_surface( token );
        return;
    }
    igx_resolve_lease_api();
    if (igx_layer_release) { igx_sc_lease_drop( sc ); return; }
    if (!resolved) { *(void **)&set_owns = dlsym( RTLD_DEFAULT, "igamecx_ios_set_vulkan_owns_layer" ); resolved = 1; }
    if (set_owns) set_owns( 0 );
}

void igx_d12mt_op_swapchain_create( struct d12mt_swapchain_create_params *p )
{
    d12mt_swapchain_desc desc;
    d12mt_swapchain *sc = NULL;
    char err[192] = {0};
    void *layer;

    const igx_host_presentation_v1 *svc = igx_present_svc();
    uint64_t token = 0;

    p->swapchain = 0;
    p->latency_control = 0;
    if (!d12mt_present_available) { p->hr = D12MT_E_NOTIMPL; return; }

    if (svc)
    {
        int known = p->owner_abi == D12MT_SWAPCHAIN_OWNER_ABI;
        layer = NULL;
        token = svc->prepare_surface( igx_self_slot(), known ? p->pid : 0, known ? p->hwnd : 0,
                                      known ? p->root_hwnd : 0, 12, p->width, p->height, &layer );
        if (!token || !layer)
        {
            fprintf( stderr, "[iGameCX d3d12.so] swapchain_create: the host refused a surface (%ux%u)\n", p->width, p->height );
            p->hr = D12MT_E_FAIL;
            return;
        }
    }
    else
    {
        layer = igx_resolve_and_config_layer( p->width, p->height, err, sizeof(err) );
        if (!layer)
        {
            fprintf( stderr, "[iGameCX d3d12.so] swapchain_create: %s\n", err );
            p->hr = D12MT_E_FAIL;
            return;
        }
    }

    desc.struct_size = sizeof(desc);
    desc.width = p->width;
    desc.height = p->height;
    desc.format = p->format;
    desc.buffer_count = p->buffer_count;
    desc.flags = 0;

    p->hr = (uint32_t)p_d12mt_swapchain_create(
            (ID3D12CommandQueue *)(uintptr_t)p->queue, layer, &desc, &sc );
    p->swapchain = (uint64_t)(uintptr_t)sc;
    if (!((int32_t)p->hr < 0) && sc && (p->flags & 1u))
    {
        ID3D12Resource *bb = NULL;
        ID12MTPresentLatencyControl *control = NULL;
        UINT size = sizeof(control);
        HRESULT chr = p_d12mt_swapchain_get_buffer(sc, 0, &bb);
        if (SUCCEEDED(chr) && bb)
            chr = ID3D12Resource_GetPrivateData(bb, &IID_D12MTPresentLatencyControl,
                    &size, &control);
        if (bb) ID3D12Resource_Release(bb);
        if (SUCCEEDED(chr) && control)
            chr = control->lpVtbl->Activate(control, 1);
        if (FAILED(chr) || !control)
        {
            if (control) control->lpVtbl->Release(control);
            p_d12mt_swapchain_destroy(sc);
            sc = NULL;
            p->swapchain = 0;
            p->hr = (uint32_t)(FAILED(chr) ? chr : D12MT_E_NOTIMPL);
        }
        else
            p->latency_control = (uint64_t)(uintptr_t)control;
    }
    if (token)
    {
        if (!( (int32_t)p->hr < 0 ) && sc && igx_sc_surface_add( sc, token )) svc->commit_surface( token, sc );
        else
        {
            svc->cancel_surface( token );
            if (!( (int32_t)p->hr < 0 ) && sc)
            {
                fprintf( stderr, "[iGameCX d3d12.so] swapchain_create: surface table full\n" );
                if (p->latency_control)
                {
                    ID12MTPresentLatencyControl *c = (ID12MTPresentLatencyControl *)(uintptr_t)p->latency_control;
                    c->lpVtbl->Cancel( c );
                    c->lpVtbl->Release( c );
                    p->latency_control = 0;
                }
                p_d12mt_swapchain_destroy( sc );
                sc = NULL;
                p->swapchain = 0;
                p->hr = D12MT_E_FAIL;
            }
        }
    }
    else if (!( (int32_t)p->hr < 0 ) && sc) igx_sc_lease_take( sc );
    if (p->swapchain)
    {
        igx_slot_own( sc, IGX_SLOT_SWAPCHAIN, release_swapchain );
        igx_slot_own( (void *)(uintptr_t)p->latency_control, IGX_SLOT_OBJECT, NULL );
    }
    fprintf( stderr, "[iGameCX d3d12.so] swapchain_create(%ux%u fmt=%u n=%u) -> hr=%#x sc=%p surface=%llu slot=%d pid=%u hwnd=%#llx\n",
             p->width, p->height, p->format, p->buffer_count, (unsigned int)p->hr, sc, (unsigned long long)token,
             igx_self_slot(), p->owner_abi == D12MT_SWAPCHAIN_OWNER_ABI ? p->pid : 0,
             (unsigned long long)(p->owner_abi == D12MT_SWAPCHAIN_OWNER_ABI ? p->hwnd : 0) );
}

void igx_d12mt_op_swapchain_latency_set( struct d12mt_swapchain_latency_params *p )
{
    ID12MTPresentLatencyControl *c = (ID12MTPresentLatencyControl *)(uintptr_t)p->control;
    p->hr = c ? (uint32_t)c->lpVtbl->SetLimit(c, p->value) : 0x80070057u;
}

void igx_d12mt_op_swapchain_latency_wait( struct d12mt_swapchain_latency_params *p )
{
    ID12MTPresentLatencyControl *c = (ID12MTPresentLatencyControl *)(uintptr_t)p->control;
    p->hr = c ? (uint32_t)c->lpVtbl->WaitRetirement(c, p->value) : 0x80070057u;
}

void igx_d12mt_op_swapchain_latency_cancel( struct d12mt_swapchain_latency_params *p )
{
    ID12MTPresentLatencyControl *c = (ID12MTPresentLatencyControl *)(uintptr_t)p->control;
    if (!c) { p->hr = 0x80070057u; return; }
    igx_slot_disown( p->control );
    c->lpVtbl->Cancel(c);
    c->lpVtbl->Release(c);
    p->hr = 0;
}

void igx_d12mt_op_fence_export_archive( struct d12mt_fence_archive_params *p )
{
    ID3D12Fence *fence = (ID3D12Fence *)(uintptr_t)p->object;
    ID12MTSharedFenceArchive *archive = NULL;
    uint32_t size = D12MT_SHARED_FENCE_ARCHIVE_MAX;
    HRESULT hr;
    p->fence = 0;
    if (!fence) { p->hr = 0x80070057u; return; }
    hr = ID3D12Fence_QueryInterface(fence, &IID_D12MTSharedFenceArchive, (void **)&archive);
    if (SUCCEEDED(hr)) hr = archive->lpVtbl->ExportArchive(archive,
            D12MT_SHARED_FENCE_ARCHIVE_MAX, p->bytes, &size);
    if (archive) archive->lpVtbl->Release(archive);
    p->size = size;
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_fence_import_archive( struct d12mt_fence_archive_params *p )
{
    ID3D12Device *device = (ID3D12Device *)(uintptr_t)p->object;
    ID3D12Fence *fence = NULL;
    ID12MTSharedFenceArchive *archive = NULL;
    HRESULT hr;
    p->fence = 0;
    if (!device || !p->size || p->size > D12MT_SHARED_FENCE_ARCHIVE_MAX)
    { p->hr = 0x80070057u; return; }
    hr = ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_SHARED,
            &IID_ID3D12Fence, (void **)&fence);
    if (SUCCEEDED(hr)) hr = ID3D12Fence_QueryInterface(fence,
            &IID_D12MTSharedFenceArchive, (void **)&archive);
    if (SUCCEEDED(hr)) hr = archive->lpVtbl->ImportArchive(archive, p->size, p->bytes);
    if (archive) archive->lpVtbl->Release(archive);
    if (FAILED(hr) && fence) { ID3D12Fence_Release(fence); fence = NULL; }
    p->fence = igx_slot_own( fence, IGX_SLOT_FENCE, NULL );
    p->hr = (uint32_t)hr;
}

void igx_d12mt_op_swapchain_get_buffer( struct d12mt_swapchain_get_buffer_params *p )
{
    ID3D12Resource *res = NULL;
    p->resource = 0;
    if (!p_d12mt_swapchain_get_buffer) { p->hr = D12MT_E_NOTIMPL; return; }
    p->hr = (uint32_t)p_d12mt_swapchain_get_buffer( sc_of(p->swapchain), p->index, &res );
    p->resource = igx_slot_own( res, IGX_SLOT_OBJECT, NULL );
}

void igx_d12mt_op_swapchain_get_current_index( struct d12mt_swapchain_get_current_index_params *p )
{
    p->index = p_d12mt_swapchain_get_current_index
            ? p_d12mt_swapchain_get_current_index( sc_of(p->swapchain) ) : 0;
}

void igx_d12mt_op_swapchain_present( struct d12mt_swapchain_present_params *p )
{
    d12mt_present_desc pd;
    if (!p_d12mt_swapchain_present) { p->hr = D12MT_E_NOTIMPL; return; }
    pd.struct_size = sizeof(pd);
    pd.flags = p->flags;
    pd.minimum_display_duration_ns = p->minimum_display_duration_ns;
    if (p_d12mt_swapchain_set_source_size)
        p_d12mt_swapchain_set_source_size( sc_of(p->swapchain), p->source_width, p->source_height );
    p->hr = (uint32_t)p_d12mt_swapchain_present( sc_of(p->swapchain), &pd );
}

void igx_d12mt_op_swapchain_display( struct d12mt_swapchain_display_params *p )
{
    d12mt_swapchain *sc = sc_of(p->swapchain);

    p->hr = (uint32_t)D12MT_E_NOTIMPL;
    p->behind = 0;
    p->age_ns = 0;
    switch (p->op)
    {
    case D12MT_DISPLAY_COLOR_SPACE:
        if (p_d12mt_swapchain_set_color_space) p->hr = p_d12mt_swapchain_set_color_space( sc, p->value );
        break;
    case D12MT_DISPLAY_METADATA:
        if (p_d12mt_swapchain_set_hdr_metadata)
            p->hr = p_d12mt_swapchain_set_hdr_metadata( sc, p->value / 10000.0f, (float)p->value2 );
        break;
    case D12MT_DISPLAY_SHOWN:
        if (p_d12mt_swapchain_get_shown) p->hr = p_d12mt_swapchain_get_shown( sc, &p->behind, &p->age_ns );
        break;
    case D12MT_DISPLAY_HEADROOM:
        p->behind = p_d12mt_display_headroom ? (uint32_t)(p_d12mt_display_headroom() * 1000.0f) : 1000;
        p->hr = 0;
        break;
    }
}

void igx_d12mt_op_swapchain_resize( struct d12mt_swapchain_resize_params *p )
{
    d12mt_swapchain_desc desc;
    if (!p_d12mt_swapchain_resize) { p->hr = D12MT_E_NOTIMPL; return; }
    desc.struct_size = sizeof(desc);
    desc.width = p->width;
    desc.height = p->height;
    desc.format = p->format;
    desc.buffer_count = p->buffer_count;
    desc.flags = p->flags;

    p->hr = (uint32_t)p_d12mt_swapchain_resize( sc_of(p->swapchain), &desc );
    if (!( (int32_t)p->hr < 0 ) && igx_present_svc())
    {
        uint64_t token = igx_sc_surface_of( sc_of(p->swapchain), 0 );
        if (token && igx_present_svc()->resize_surface( token, p->width, p->height ))
            fprintf( stderr, "[iGameCX d3d12.so] swapchain_resize: surface %llu resize to %ux%u refused\n",
                     (unsigned long long)token, p->width, p->height );
    }
    else if (!( (int32_t)p->hr < 0 ))
    {
        char err[192] = {0};
        if (!igx_resolve_and_config_layer( p->width, p->height, err, sizeof(err) ))
            fprintf( stderr, "[iGameCX d3d12.so] swapchain_resize: post-resize layer reconfig: %s\n", err );
    }
}

void igx_d12mt_op_swapchain_destroy( struct d12mt_swapchain_destroy_params *p )
{
    igx_slot_disown( p->swapchain );
    release_swapchain( sc_of(p->swapchain) );
}

__attribute__((visibility("default"))) int igx_slot_image_release( void )
{
    static unsigned int attempts;
    void *objects[64];
    unsigned int i, n, wait, busy = 0;

    n = igx_slot_owned( IGX_SLOT_QUEUE, objects, 64 );
    if (n && ++attempts == 3)
    {
        void *fences[256];
        unsigned int count = igx_slot_owned( IGX_SLOT_FENCE, fences, 256 );
        for (i = 0; i < count; i++) ID3D12Fence_Signal( (ID3D12Fence *)fences[i], UINT64_MAX );
        fprintf( stderr, "[iGameCX d3d12.so] a queue of the ended process still waits; completed its %u fence(s)\n", count );
    }
    for (i = 0; i < n; i++)
    {
        ID3D12CommandQueue *queue = objects[i];
        ID3D12Device *device = NULL;
        ID3D12Fence *fence = NULL;
        HRESULT hr = ID3D12CommandQueue_GetDevice( queue, &IID_ID3D12Device, (void **)&device );
        if (SUCCEEDED(hr)) hr = ID3D12Device_CreateFence( device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence );
        if (SUCCEEDED(hr)) hr = ID3D12CommandQueue_Signal( queue, fence, 1 );
        for (wait = 0; SUCCEEDED(hr) && wait < 1000 && ID3D12Fence_GetCompletedValue( fence ) < 1; wait++) usleep( 1000 );
        if (SUCCEEDED(hr) && wait == 1000) busy = 1;
        if (fence) ID3D12Fence_Release( fence );
        if (device) ID3D12Device_Release( device );
    }
    return busy;
}
