#define COBJMACROS

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "d12mt_proxy_private.h"
#include <d12mt_occlusion_predicate_internal.h>
#include <d12mt_occlusion_count_internal.h>
#include <d12mt_so_statistics_internal.h>
#include <d12mt_so_overflow_internal.h>
#include <d12mt_meta_copy_internal.h>
#include <d12mt_meta_dispatch_internal.h>

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d12);

struct d12mt_list
{
    ID3D12GraphicsCommandList ID3D12GraphicsCommandList_iface;
    LONG refcount;
    UINT64 handle;
    D3D12_COMMAND_LIST_TYPE type;
    HRESULT record_error;
    UINT fe_meta_capabilities;
    ID12MTFEOcclusionPredicateV1 occlusion_iface;
    ID12MTFEOcclusionCountV1 occlusion_count_iface;
    ID12MTFESOStatisticsV1 so_statistics_iface;
    ID12MTFESOOverflow so_overflow_iface;
    ID12MTFEMetaDispatchV1 meta_dispatch_iface;
    ID12MTFEMetaCopyV1 meta_copy_iface;
    ID12MTFEMetaTextureCopyV1 meta_texture_iface;
    struct d12mt_private_store private_store;
};

static const ID3D12GraphicsCommandList7Vtbl d12mt_list_vtbl;

static inline struct d12mt_list *list_from_iface( ID3D12GraphicsCommandList *iface )
{
    return CONTAINING_RECORD( iface, struct d12mt_list, ID3D12GraphicsCommandList_iface );
}

#define LIST_CALL( func, params_ptr )                                   \
    do {                                                                \
        NTSTATUS status__ = D12MT_CALL( func, params_ptr );             \
        if (status__) ERR( "dispatch failed, status %#lx.\n", (long)status__ ); \
    } while (0)

#define D12MT_LIST_ERR_BOUNDED( name, ... ) do { \
    static LONG errcount_##name; \
    LONG en = InterlockedIncrement( &errcount_##name ); \
    if (en <= 3 || en == 10 || en == 100 || en == 1000 || en == 10000 || en == 100000) { \
        ERR( __VA_ARGS__ ); \
        ERR( "  (%s: occurrence #%ld)\n", #name, (long)en ); \
    } \
} while (0)

#define D12MT_LIST_POISON( name, why ) do { \
    struct d12mt_list *poison_list = list_from_iface( (ID3D12GraphicsCommandList *)iface ); \
    if (SUCCEEDED( poison_list->record_error )) \
    { \
        ERR( #name ": " why "; poisoning the command list so Close() fails rather than " \
             "submitting work this layer cannot carry.\n" ); \
        poison_list->record_error = E_NOTIMPL; \
    } \
} while (0)

#define D12MT_LIST_STUB( name ) do { \
    static LONG count_##name; \
    LONG n = InterlockedIncrement( &count_##name ); \
    if (n <= 3 || n == 10 || n == 100 || n == 1000 || n == 10000 || n == 100000 || n == 1000000) \
        FIXME( "iface %p stub (d12mt M1) -- call #%ld.\n", iface, (long)n ); \
} while (0)

static HRESULT d12mt_list_fe_meta_query(struct d12mt_list *, REFIID, void **);

static HRESULT STDMETHODCALLTYPE d12mt_list_QueryInterface( ID3D12GraphicsCommandList *iface,
        REFIID riid, void **object )
{
    TRACE( "iface %p, riid %s, object %p.\n", iface, debugstr_guid(riid), object );

    if (!object) return E_POINTER;
    if (IsEqualGUID(riid, &kD12MT_IID_FEMetaDispatchV1)
            || IsEqualGUID(riid, &kD12MT_IID_FESOStatisticsV1)
            || IsEqualGUID(riid, &kD12MT_IID_FESOOverflow)
            || IsEqualGUID(riid, &kD12MT_IID_FEOcclusionCountV1)
            || IsEqualGUID(riid, &kD12MT_IID_FEOcclusionPredicateV1)
            || IsEqualGUID(riid, &kD12MT_IID_FEMetaCopyV1)
            || IsEqualGUID(riid, &kD12MT_IID_FEMetaTextureCopyV1))
        return d12mt_list_fe_meta_query(list_from_iface(iface), riid, object);
    if (IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList )
            || IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList1 )
            || IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList2 )
            || IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList3 )
            || IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList4 )
            || IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList5 )
            || IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList6 )
            || IsEqualGUID( riid, &IID_ID3D12GraphicsCommandList7 )
            || IsEqualGUID( riid, &IID_ID3D12CommandList )
            || IsEqualGUID( riid, &IID_ID3D12DeviceChild )
            || IsEqualGUID( riid, &IID_ID3D12Object )
            || IsEqualGUID( riid, &IID_IUnknown ))
    {
        ID3D12GraphicsCommandList_AddRef( iface );
        *object = iface;
        return S_OK;
    }
    FIXME( "unsupported riid %s.\n", debugstr_guid(riid) );
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d12mt_list_AddRef( ID3D12GraphicsCommandList *iface )
{
    struct d12mt_list *list = list_from_iface( iface );
    return InterlockedIncrement( &list->refcount );
}

static ULONG STDMETHODCALLTYPE d12mt_list_Release( ID3D12GraphicsCommandList *iface )
{
    struct d12mt_list *list = list_from_iface( iface );
    ULONG refcount = InterlockedDecrement( &list->refcount );
    if (!refcount)
    {
        d12mt_release_handle( list->handle );
        d12mt_private_store_cleanup( &list->private_store );
        free( list );
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE d12mt_list_GetPrivateData( ID3D12GraphicsCommandList *iface,
        REFGUID guid, UINT *data_size, void *data )
{
    return d12mt_private_store_get( &list_from_iface( iface )->private_store, guid, data_size, data );
}

static HRESULT STDMETHODCALLTYPE d12mt_list_SetPrivateData( ID3D12GraphicsCommandList *iface,
        REFGUID guid, UINT data_size, const void *data )
{
    return d12mt_private_store_set( &list_from_iface( iface )->private_store, guid, data_size, data, FALSE );
}

static HRESULT STDMETHODCALLTYPE d12mt_list_SetPrivateDataInterface( ID3D12GraphicsCommandList *iface,
        REFGUID guid, const IUnknown *data )
{
    return d12mt_private_store_set( &list_from_iface( iface )->private_store, guid, 0, data, TRUE );
}

static HRESULT STDMETHODCALLTYPE d12mt_list_SetName( ID3D12GraphicsCommandList *iface, const WCHAR *name )
{
    TRACE( "iface %p, name %s (accepted, not forwarded).\n", iface, debugstr_w(name) );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d12mt_list_GetDevice( ID3D12GraphicsCommandList *iface,
        REFIID riid, void **device )
{
    D12MT_LIST_STUB( GetDevice );
    return E_NOTIMPL;
}

static D3D12_COMMAND_LIST_TYPE STDMETHODCALLTYPE d12mt_list_GetType( ID3D12GraphicsCommandList *iface )
{
    struct d12mt_list *list = list_from_iface( iface );
    TRACE( "iface %p -> %u (cached at creation).\n", iface, list->type );
    return list->type;
}

static HRESULT STDMETHODCALLTYPE d12mt_list_Close( ID3D12GraphicsCommandList *iface )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_close_params params;
    NTSTATUS status;

    TRACE( "iface %p.\n", iface );
    if (FAILED( list->record_error ))
    {
        HRESULT poisoned = list->record_error;
        ERR( "Close: command list poisoned by a recording call this proxy cannot carry "
             "(%#lx).\n", (long)poisoned );
        return poisoned;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( list_close, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE d12mt_list_Reset( ID3D12GraphicsCommandList *iface,
        ID3D12CommandAllocator *allocator, ID3D12PipelineState *initial_pipeline_state )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_reset_params params;
    NTSTATUS status;

    TRACE( "iface %p, allocator %p, initial_pipeline_state %p.\n",
           iface, allocator, initial_pipeline_state );
    list->record_error = S_OK;
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.allocator = d12mt_handle_from_allocator( allocator );
    params.initial_pso = d12mt_handle_from_pipeline_state( initial_pipeline_state );
    params.hr = (UINT32)E_FAIL;
    if ((status = D12MT_CALL( list_reset, &params )))
    {
        ERR( "dispatch failed, status %#lx.\n", (long)status );
        return E_FAIL;
    }
    return (HRESULT)params.hr;
}

static void STDMETHODCALLTYPE d12mt_list_ClearState( ID3D12GraphicsCommandList *iface,
        ID3D12PipelineState *pipeline_state )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_clear_state_params params;

    TRACE( "iface %p, pipeline %p.\n", iface, pipeline_state );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.pipeline = d12mt_handle_from_pipeline_state( pipeline_state );
    LIST_CALL( list_clear_state, &params );
}

static void STDMETHODCALLTYPE d12mt_list_DrawInstanced( ID3D12GraphicsCommandList *iface,
        UINT vertex_count_per_instance, UINT instance_count, UINT start_vertex_location,
        UINT start_instance_location )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_draw_instanced_params params;

    TRACE( "iface %p, %u/%u/%u/%u.\n", iface, vertex_count_per_instance, instance_count,
           start_vertex_location, start_instance_location );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.vertex_count = vertex_count_per_instance;
    params.instance_count = instance_count;
    params.start_vertex = start_vertex_location;
    params.start_instance = start_instance_location;
    LIST_CALL( list_draw_instanced, &params );
}

static void STDMETHODCALLTYPE d12mt_list_DrawIndexedInstanced( ID3D12GraphicsCommandList *iface,
        UINT index_count_per_instance, UINT instance_count, UINT start_index_location,
        INT base_vertex_location, UINT start_instance_location )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_draw_indexed_params params;

    TRACE( "iface %p, %u/%u/%u/%d/%u.\n", iface, index_count_per_instance, instance_count,
           start_index_location, base_vertex_location, start_instance_location );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.index_count = index_count_per_instance;
    params.instance_count = instance_count;
    params.start_index = start_index_location;
    params.base_vertex = base_vertex_location;
    params.start_instance = start_instance_location;
    LIST_CALL( list_draw_indexed_instanced, &params );
}

static void STDMETHODCALLTYPE d12mt_list_Dispatch( ID3D12GraphicsCommandList *iface,
        UINT x, UINT y, UINT z )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_dispatch_params params;

    TRACE( "iface %p, x %u, y %u, z %u.\n", iface, x, y, z );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.x = x;
    params.y = y;
    params.z = z;
    LIST_CALL( list_dispatch, &params );
}

static void STDMETHODCALLTYPE d12mt_list_CopyBufferRegion( ID3D12GraphicsCommandList *iface,
        ID3D12Resource *dst, UINT64 dst_offset, ID3D12Resource *src, UINT64 src_offset,
        UINT64 byte_count )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_copy_buffer_region_params params;

    TRACE( "iface %p, dst %p, dst_offset %#I64x, src %p, src_offset %#I64x, byte_count %#I64x.\n",
           iface, dst, dst_offset, src, src_offset, byte_count );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.dst = d12mt_handle_from_resource( dst );
    params.dst_offset = dst_offset;
    params.src = d12mt_handle_from_resource( src );
    params.src_offset = src_offset;
    params.byte_count = byte_count;
    LIST_CALL( list_copy_buffer_region, &params );
}

static void pack_copy_location( struct d12mt_copy_location *w, const D3D12_TEXTURE_COPY_LOCATION *loc )
{
    memset( w, 0, sizeof(*w) );
    w->resource = d12mt_handle_from_resource( loc->pResource );
    w->type = loc->Type;
    if (loc->Type == D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX)
    {
        w->subresource_index = loc->SubresourceIndex;
    }
    else
    {
        w->footprint_offset = loc->PlacedFootprint.Offset;
        w->fp_format = loc->PlacedFootprint.Footprint.Format;
        w->fp_width = loc->PlacedFootprint.Footprint.Width;
        w->fp_height = loc->PlacedFootprint.Footprint.Height;
        w->fp_depth = loc->PlacedFootprint.Footprint.Depth;
        w->fp_row_pitch = loc->PlacedFootprint.Footprint.RowPitch;
    }
}

static HRESULT STDMETHODCALLTYPE occlusion_QueryInterface(ID12MTFEOcclusionPredicateV1 *iface, REFIID iid, void **out)
{ return d12mt_list_QueryInterface(&CONTAINING_RECORD(iface, struct d12mt_list, occlusion_iface)->ID3D12GraphicsCommandList_iface, iid, out); }
static ULONG STDMETHODCALLTYPE occlusion_AddRef(ID12MTFEOcclusionPredicateV1 *iface)
{ return d12mt_list_AddRef(&CONTAINING_RECORD(iface, struct d12mt_list, occlusion_iface)->ID3D12GraphicsCommandList_iface); }
static ULONG STDMETHODCALLTYPE occlusion_Release(ID12MTFEOcclusionPredicateV1 *iface)
{ return d12mt_list_Release(&CONTAINING_RECORD(iface, struct d12mt_list, occlusion_iface)->ID3D12GraphicsCommandList_iface); }

static HRESULT STDMETHODCALLTYPE occlusion_count_QueryInterface(ID12MTFEOcclusionCountV1 *iface, REFIID iid, void **out)
{ return d12mt_list_QueryInterface(&CONTAINING_RECORD(iface, struct d12mt_list, occlusion_count_iface)->ID3D12GraphicsCommandList_iface, iid, out); }
static ULONG STDMETHODCALLTYPE occlusion_count_AddRef(ID12MTFEOcclusionCountV1 *iface)
{ return d12mt_list_AddRef(&CONTAINING_RECORD(iface, struct d12mt_list, occlusion_count_iface)->ID3D12GraphicsCommandList_iface); }
static ULONG STDMETHODCALLTYPE occlusion_count_Release(ID12MTFEOcclusionCountV1 *iface)
{ return d12mt_list_Release(&CONTAINING_RECORD(iface, struct d12mt_list, occlusion_count_iface)->ID3D12GraphicsCommandList_iface); }

static HRESULT STDMETHODCALLTYPE so_statistics_QueryInterface(ID12MTFESOStatisticsV1 *iface, REFIID iid, void **out)
{ return d12mt_list_QueryInterface(&CONTAINING_RECORD(iface, struct d12mt_list, so_statistics_iface)->ID3D12GraphicsCommandList_iface, iid, out); }
static ULONG STDMETHODCALLTYPE so_statistics_AddRef(ID12MTFESOStatisticsV1 *iface)
{ return d12mt_list_AddRef(&CONTAINING_RECORD(iface, struct d12mt_list, so_statistics_iface)->ID3D12GraphicsCommandList_iface); }
static ULONG STDMETHODCALLTYPE so_statistics_Release(ID12MTFESOStatisticsV1 *iface)
{ return d12mt_list_Release(&CONTAINING_RECORD(iface, struct d12mt_list, so_statistics_iface)->ID3D12GraphicsCommandList_iface); }

static HRESULT STDMETHODCALLTYPE so_overflow_QueryInterface(ID12MTFESOOverflow *iface, REFIID iid, void **out)
{ return d12mt_list_QueryInterface(&CONTAINING_RECORD(iface, struct d12mt_list, so_overflow_iface)->ID3D12GraphicsCommandList_iface, iid, out); }
static ULONG STDMETHODCALLTYPE so_overflow_AddRef(ID12MTFESOOverflow *iface)
{ return d12mt_list_AddRef(&CONTAINING_RECORD(iface, struct d12mt_list, so_overflow_iface)->ID3D12GraphicsCommandList_iface); }
static ULONG STDMETHODCALLTYPE so_overflow_Release(ID12MTFESOOverflow *iface)
{ return d12mt_list_Release(&CONTAINING_RECORD(iface, struct d12mt_list, so_overflow_iface)->ID3D12GraphicsCommandList_iface); }

static HRESULT STDMETHODCALLTYPE meta_dispatch_QueryInterface(ID12MTFEMetaDispatchV1 *iface, REFIID iid, void **out)
{ return d12mt_list_QueryInterface(&CONTAINING_RECORD(iface, struct d12mt_list, meta_dispatch_iface)->ID3D12GraphicsCommandList_iface, iid, out); }
static ULONG STDMETHODCALLTYPE meta_dispatch_AddRef(ID12MTFEMetaDispatchV1 *iface)
{ return d12mt_list_AddRef(&CONTAINING_RECORD(iface, struct d12mt_list, meta_dispatch_iface)->ID3D12GraphicsCommandList_iface); }
static ULONG STDMETHODCALLTYPE meta_dispatch_Release(ID12MTFEMetaDispatchV1 *iface)
{ return d12mt_list_Release(&CONTAINING_RECORD(iface, struct d12mt_list, meta_dispatch_iface)->ID3D12GraphicsCommandList_iface); }

static HRESULT STDMETHODCALLTYPE meta_copy_QueryInterface(ID12MTFEMetaCopyV1 *iface, REFIID iid, void **out)
{ return d12mt_list_QueryInterface(&CONTAINING_RECORD(iface, struct d12mt_list, meta_copy_iface)->ID3D12GraphicsCommandList_iface, iid, out); }
static ULONG STDMETHODCALLTYPE meta_copy_AddRef(ID12MTFEMetaCopyV1 *iface)
{ return d12mt_list_AddRef(&CONTAINING_RECORD(iface, struct d12mt_list, meta_copy_iface)->ID3D12GraphicsCommandList_iface); }
static ULONG STDMETHODCALLTYPE meta_copy_Release(ID12MTFEMetaCopyV1 *iface)
{ return d12mt_list_Release(&CONTAINING_RECORD(iface, struct d12mt_list, meta_copy_iface)->ID3D12GraphicsCommandList_iface); }

static HRESULT STDMETHODCALLTYPE meta_texture_QueryInterface(ID12MTFEMetaTextureCopyV1 *iface, REFIID iid, void **out)
{ return d12mt_list_QueryInterface(&CONTAINING_RECORD(iface, struct d12mt_list, meta_texture_iface)->ID3D12GraphicsCommandList_iface, iid, out); }
static ULONG STDMETHODCALLTYPE meta_texture_AddRef(ID12MTFEMetaTextureCopyV1 *iface)
{ return d12mt_list_AddRef(&CONTAINING_RECORD(iface, struct d12mt_list, meta_texture_iface)->ID3D12GraphicsCommandList_iface); }
static ULONG STDMETHODCALLTYPE meta_texture_Release(ID12MTFEMetaTextureCopyV1 *iface)
{ return d12mt_list_Release(&CONTAINING_RECORD(iface, struct d12mt_list, meta_texture_iface)->ID3D12GraphicsCommandList_iface); }

static HRESULT occlusion_record(struct d12mt_list *owner,
        ID3D12QueryHeap *heap, UINT index, ID3D12Resource *accumulator, BOOL accumulate, BOOL count)
{
    struct d12mt_list_fe_occlusion_predicate_params params = {0};
    params.list = owner->handle;
    params.accumulator = d12mt_resource_unbox_tagged(accumulator);
    params.heap = d12mt_query_heap_unbox_tagged(heap);
    params.index = index; params.accumulate = accumulate; params.hr = E_FAIL;
    if (!params.accumulator || (accumulate && !params.heap)) return E_INVALIDARG;
    if (count) {
        if (D12MT_CALL(list_fe_occlusion_count, &params)) return E_FAIL;
    } else if (D12MT_CALL(list_fe_occlusion_predicate, &params)) return E_FAIL;
    return (HRESULT)params.hr;
}
static HRESULT STDMETHODCALLTYPE occlusion_Reset(ID12MTFEOcclusionPredicateV1 *iface, ID3D12Resource *accumulator)
{ return occlusion_record(CONTAINING_RECORD(iface, struct d12mt_list, occlusion_iface), NULL, 0, accumulator, FALSE, FALSE); }
static HRESULT STDMETHODCALLTYPE occlusion_Accumulate(ID12MTFEOcclusionPredicateV1 *iface,
        ID3D12QueryHeap *heap, UINT index, ID3D12Resource *accumulator)
{ return occlusion_record(CONTAINING_RECORD(iface, struct d12mt_list, occlusion_iface), heap, index, accumulator, TRUE, FALSE); }

static HRESULT STDMETHODCALLTYPE occlusion_count_Reset(ID12MTFEOcclusionCountV1 *iface, ID3D12Resource *accumulator)
{ return occlusion_record(CONTAINING_RECORD(iface, struct d12mt_list, occlusion_count_iface), NULL, 0, accumulator, FALSE, TRUE); }
static HRESULT STDMETHODCALLTYPE occlusion_count_Accumulate(ID12MTFEOcclusionCountV1 *iface,
        ID3D12QueryHeap *heap, UINT index, ID3D12Resource *accumulator)
{ return occlusion_record(CONTAINING_RECORD(iface, struct d12mt_list, occlusion_count_iface), heap, index, accumulator, TRUE, TRUE); }

static HRESULT so_statistics_record(ID12MTFESOStatisticsV1 *iface, ID3D12QueryHeap *heap,
        UINT index, ID3D12Resource *accumulator, BOOL accumulate)
{
    struct d12mt_list *owner = CONTAINING_RECORD(iface, struct d12mt_list, so_statistics_iface);
    struct d12mt_list_fe_occlusion_predicate_params params = {0};
    params.list = owner->handle; params.accumulator = d12mt_resource_unbox_tagged(accumulator);
    params.heap = d12mt_query_heap_unbox_tagged(heap);
    params.index = index; params.accumulate = accumulate; params.hr = E_FAIL;
    if (!params.accumulator || (accumulate && !params.heap)) return E_INVALIDARG;
    if (D12MT_CALL(list_fe_so_statistics, &params)) return E_FAIL;
    return (HRESULT)params.hr;
}
static HRESULT STDMETHODCALLTYPE so_statistics_Reset(ID12MTFESOStatisticsV1 *iface, ID3D12Resource *accumulator)
{ return so_statistics_record(iface, NULL, 0, accumulator, FALSE); }
static HRESULT STDMETHODCALLTYPE so_statistics_Accumulate(ID12MTFESOStatisticsV1 *iface,
        ID3D12QueryHeap *heap, UINT index, ID3D12Resource *accumulator)
{ return so_statistics_record(iface, heap, index, accumulator, TRUE); }

static HRESULT so_overflow_record(ID12MTFESOOverflow *iface, ID3D12QueryHeap *heap,
        UINT first_stream, UINT count, ID3D12Resource *accumulator, BOOL accumulate)
{
    struct d12mt_list *owner = CONTAINING_RECORD(iface, struct d12mt_list, so_overflow_iface);
    struct d12mt_list_fe_so_overflow_params params = {0};
    params.list = owner->handle; params.accumulator = d12mt_resource_unbox_tagged(accumulator);
    params.heap = d12mt_query_heap_unbox_tagged(heap);
    params.first_stream = first_stream; params.count = count;
    params.accumulate = accumulate; params.hr = E_FAIL;
    if (!params.accumulator || (accumulate && !params.heap)) return E_INVALIDARG;
    if (D12MT_CALL(list_fe_so_overflow, &params)) return E_FAIL;
    return (HRESULT)params.hr;
}
static HRESULT STDMETHODCALLTYPE so_overflow_Reset(ID12MTFESOOverflow *iface, ID3D12Resource *accumulator)
{ return so_overflow_record(iface, NULL, 0, 0, accumulator, FALSE); }
static HRESULT STDMETHODCALLTYPE so_overflow_Accumulate(ID12MTFESOOverflow *iface,
        ID3D12QueryHeap *heap, UINT first_stream, UINT count, ID3D12Resource *accumulator)
{ return so_overflow_record(iface, heap, first_stream, count, accumulator, TRUE); }

static HRESULT STDMETHODCALLTYPE meta_dispatch_Dispatch(ID12MTFEMetaDispatchV1 *iface, UINT x, UINT y, UINT z)
{
    struct d12mt_list *owner = CONTAINING_RECORD(iface, struct d12mt_list, meta_dispatch_iface);
    struct d12mt_list_fe_meta_dispatch_params params = {0};
    params.list = owner->handle; params.x = x; params.y = y; params.z = z; params.hr = E_FAIL;
    if (D12MT_CALL(list_fe_meta_dispatch, &params)) return E_FAIL;
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE meta_copy_Copy(ID12MTFEMetaCopyV1 *iface,
        ID3D12Resource *dst, UINT64 dst_offset, ID3D12Resource *src, UINT64 src_offset, UINT64 bytes)
{
    struct d12mt_list *owner = CONTAINING_RECORD(iface, struct d12mt_list, meta_copy_iface);
    struct d12mt_list_fe_meta_copy_buffer_params params = {0};
    params.copy.list = owner->handle;
    params.copy.dst = d12mt_resource_unbox_tagged(dst); params.copy.dst_offset = dst_offset;
    params.copy.src = d12mt_resource_unbox_tagged(src); params.copy.src_offset = src_offset;
    params.copy.byte_count = bytes; params.hr = E_FAIL;
    if (!params.copy.dst || !params.copy.src) return E_INVALIDARG;
    if (D12MT_CALL(list_fe_meta_copy_buffer, &params)) return E_FAIL;
    return (HRESULT)params.hr;
}

static HRESULT STDMETHODCALLTYPE meta_texture_Copy(ID12MTFEMetaTextureCopyV1 *iface,
        const D3D12_TEXTURE_COPY_LOCATION *dst, UINT x, UINT y, UINT z,
        const D3D12_TEXTURE_COPY_LOCATION *src, const D3D12_BOX *box)
{
    struct d12mt_list *owner = CONTAINING_RECORD(iface, struct d12mt_list, meta_texture_iface);
    struct d12mt_list_fe_meta_copy_texture_params params = {0};
    if (!dst || !src || !d12mt_resource_unbox_tagged(dst->pResource)
            || !d12mt_resource_unbox_tagged(src->pResource)) return E_INVALIDARG;
    params.copy.list = owner->handle;
    pack_copy_location(&params.copy.dst, dst); pack_copy_location(&params.copy.src, src);
    params.copy.dst_x = x; params.copy.dst_y = y; params.copy.dst_z = z;
    if (box) {
        params.copy.has_src_box = 1;
        params.copy.src_box[0] = box->left; params.copy.src_box[1] = box->top; params.copy.src_box[2] = box->front;
        params.copy.src_box[3] = box->right; params.copy.src_box[4] = box->bottom; params.copy.src_box[5] = box->back;
    }
    params.hr = E_FAIL;
    if (D12MT_CALL(list_fe_meta_copy_texture, &params)) return E_FAIL;
    return (HRESULT)params.hr;
}

static const ID12MTFEOcclusionPredicateV1Vtbl occlusion_vtbl = {
    occlusion_QueryInterface, occlusion_AddRef, occlusion_Release, occlusion_Reset, occlusion_Accumulate
};
static const ID12MTFEOcclusionCountV1Vtbl occlusion_count_vtbl = {
    occlusion_count_QueryInterface, occlusion_count_AddRef, occlusion_count_Release, occlusion_count_Reset, occlusion_count_Accumulate
};
static const ID12MTFESOStatisticsV1Vtbl so_statistics_vtbl = {
    so_statistics_QueryInterface, so_statistics_AddRef, so_statistics_Release, so_statistics_Reset, so_statistics_Accumulate
};
static const ID12MTFESOOverflowVtbl so_overflow_vtbl = {
    so_overflow_QueryInterface, so_overflow_AddRef, so_overflow_Release, so_overflow_Reset, so_overflow_Accumulate
};
static const ID12MTFEMetaDispatchV1Vtbl meta_dispatch_vtbl = {
    meta_dispatch_QueryInterface, meta_dispatch_AddRef, meta_dispatch_Release, meta_dispatch_Dispatch
};
static const ID12MTFEMetaCopyV1Vtbl meta_copy_vtbl = {
    meta_copy_QueryInterface, meta_copy_AddRef, meta_copy_Release, meta_copy_Copy
};
static const ID12MTFEMetaTextureCopyV1Vtbl meta_texture_vtbl = {
    meta_texture_QueryInterface, meta_texture_AddRef, meta_texture_Release, meta_texture_Copy
};

static HRESULT d12mt_list_fe_meta_query(struct d12mt_list *owner, REFIID iid, void **out)
{
    UINT bit;
    void *object;
    *out = NULL;
    if (IsEqualGUID(iid, &kD12MT_IID_FEOcclusionPredicateV1)) { bit = 1; object = &owner->occlusion_iface; }
    else if (IsEqualGUID(iid, &kD12MT_IID_FEMetaCopyV1)) { bit = 2; object = &owner->meta_copy_iface; }
    else if (IsEqualGUID(iid, &kD12MT_IID_FEMetaTextureCopyV1)) { bit = 4; object = &owner->meta_texture_iface; }
    else if (IsEqualGUID(iid, &kD12MT_IID_FEOcclusionCountV1)) { bit = 8; object = &owner->occlusion_count_iface; }
    else if (IsEqualGUID(iid, &kD12MT_IID_FESOStatisticsV1)) { bit = 16; object = &owner->so_statistics_iface; }
    else if (IsEqualGUID(iid, &kD12MT_IID_FESOOverflow)) { bit = 32; object = &owner->so_overflow_iface; }
    else if (IsEqualGUID(iid, &kD12MT_IID_FEMetaDispatchV1)) { bit = 64; object = &owner->meta_dispatch_iface; }
    else return E_NOINTERFACE;
    if (!(owner->fe_meta_capabilities & bit)) return E_NOINTERFACE;
    d12mt_list_AddRef(&owner->ID3D12GraphicsCommandList_iface);
    *out = object;
    return S_OK;
}

static void STDMETHODCALLTYPE d12mt_list_CopyTextureRegion( ID3D12GraphicsCommandList *iface,
        const D3D12_TEXTURE_COPY_LOCATION *dst, UINT dst_x, UINT dst_y, UINT dst_z,
        const D3D12_TEXTURE_COPY_LOCATION *src, const D3D12_BOX *src_box )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_copy_texture_region_params params;

    TRACE( "iface %p, dst %p, %u/%u/%u, src %p, src_box %p.\n",
           iface, dst, dst_x, dst_y, dst_z, src, src_box );
    if (!dst || !src)
    {
        ERR( "NULL copy location.\n" );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    pack_copy_location( &params.dst, dst );
    params.dst_x = dst_x; params.dst_y = dst_y; params.dst_z = dst_z;
    pack_copy_location( &params.src, src );
    if (src_box)
    {
        params.has_src_box = 1;
        params.src_box[0] = src_box->left;   params.src_box[1] = src_box->top;
        params.src_box[2] = src_box->front;  params.src_box[3] = src_box->right;
        params.src_box[4] = src_box->bottom; params.src_box[5] = src_box->back;
    }
    LIST_CALL( list_copy_texture_region, &params );
}

static void STDMETHODCALLTYPE d12mt_list_CopyResource( ID3D12GraphicsCommandList *iface,
        ID3D12Resource *dst, ID3D12Resource *src )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_copy_resource_params params;
    NTSTATUS status;

    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.dst = d12mt_resource_unbox_tagged( dst );
    params.src = d12mt_resource_unbox_tagged( src );
    if (!params.dst || !params.src)
    {
        if (SUCCEEDED( list->record_error )) list->record_error = E_INVALIDARG;
        return;
    }
    status = D12MT_CALL( list_copy_resource, &params );
    if (status && SUCCEEDED( list->record_error )) list->record_error = E_FAIL;
}

static void STDMETHODCALLTYPE d12mt_list_CopyTiles( ID3D12GraphicsCommandList *iface,
        ID3D12Resource *tiled_resource, const D3D12_TILED_RESOURCE_COORDINATE *region_coord,
        const D3D12_TILE_REGION_SIZE *region_size, ID3D12Resource *buffer, UINT64 buffer_offset,
        D3D12_TILE_COPY_FLAGS flags )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_copy_tiles_params params;

    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.resource = d12mt_resource_unbox_tagged( tiled_resource );
    params.buffer = d12mt_resource_unbox_tagged( buffer );
    if (!params.resource || !params.buffer)
    {
        if (SUCCEEDED( list->record_error )) list->record_error = E_INVALIDARG;
        return;
    }
    params.coord_ptr = (UINT64)(UINT_PTR)region_coord;
    params.size_ptr = (UINT64)(UINT_PTR)region_size;
    params.buffer_offset = buffer_offset;
    params.flags = flags;
    if (D12MT_CALL( list_copy_tiles, &params ) && SUCCEEDED( list->record_error )) list->record_error = E_FAIL;
}

static void STDMETHODCALLTYPE d12mt_list_ResolveSubresource( ID3D12GraphicsCommandList *iface,
        ID3D12Resource *dst, UINT dst_sub_resource, ID3D12Resource *src, UINT src_sub_resource,
        DXGI_FORMAT format )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_resolve_subresource_params params;

    TRACE( "iface %p, dst %p/%u, src %p/%u, format %u.\n", iface, dst, dst_sub_resource,
           src, src_sub_resource, format );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.dst = d12mt_handle_from_resource( dst );
    params.src = d12mt_handle_from_resource( src );
    params.dst_subresource = dst_sub_resource;
    params.src_subresource = src_sub_resource;
    params.format = format;
    LIST_CALL( list_resolve_subresource, &params );
}

static void STDMETHODCALLTYPE d12mt_list_IASetPrimitiveTopology( ID3D12GraphicsCommandList *iface,
        D3D_PRIMITIVE_TOPOLOGY topology )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_topology_params params;

    TRACE( "iface %p, topology %#x.\n", iface, topology );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.topology = topology;
    LIST_CALL( list_ia_set_primitive_topology, &params );
}

static void STDMETHODCALLTYPE d12mt_list_RSSetViewports( ID3D12GraphicsCommandList *iface,
        UINT viewport_count, const D3D12_VIEWPORT *viewports )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_viewports_params params;
    UINT i;

    TRACE( "iface %p, viewport_count %u, viewports %p.\n", iface, viewport_count, viewports );
    if (viewport_count > D12MT_MAX_VIEWPORTS)
    {
        ERR( "viewport_count %u exceeds M1 marshal max %u — dropping call.\n",
             viewport_count, (unsigned int)D12MT_MAX_VIEWPORTS );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.count = viewport_count;
    for (i = 0; i < viewport_count; i++)
    {
        params.vp[i*6 + 0] = viewports[i].TopLeftX;
        params.vp[i*6 + 1] = viewports[i].TopLeftY;
        params.vp[i*6 + 2] = viewports[i].Width;
        params.vp[i*6 + 3] = viewports[i].Height;
        params.vp[i*6 + 4] = viewports[i].MinDepth;
        params.vp[i*6 + 5] = viewports[i].MaxDepth;
    }
    LIST_CALL( list_rs_set_viewports, &params );
}

static void STDMETHODCALLTYPE d12mt_list_RSSetScissorRects( ID3D12GraphicsCommandList *iface,
        UINT rect_count, const D3D12_RECT *rects )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_scissors_params params;
    UINT i;

    TRACE( "iface %p, rect_count %u, rects %p.\n", iface, rect_count, rects );
    if (rect_count > D12MT_MAX_VIEWPORTS)
    {
        ERR( "rect_count %u exceeds M1 marshal max %u — dropping call.\n",
             rect_count, (unsigned int)D12MT_MAX_VIEWPORTS );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.count = rect_count;
    for (i = 0; i < rect_count; i++)
    {
        params.rects[i*4 + 0] = rects[i].left;
        params.rects[i*4 + 1] = rects[i].top;
        params.rects[i*4 + 2] = rects[i].right;
        params.rects[i*4 + 3] = rects[i].bottom;
    }
    LIST_CALL( list_rs_set_scissor_rects, &params );
}

static void STDMETHODCALLTYPE d12mt_list_OMSetBlendFactor( ID3D12GraphicsCommandList *iface,
        const FLOAT blend_factor[4] )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_blend_factor_params params;

    TRACE( "iface %p, blend_factor %p.\n", iface, blend_factor );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    if (blend_factor)
    {
        memcpy( params.factor, blend_factor, sizeof(params.factor) );
        params.has_factor = 1;
    }
    LIST_CALL( list_om_set_blend_factor, &params );
}

static void STDMETHODCALLTYPE d12mt_list_OMSetStencilRef( ID3D12GraphicsCommandList *iface,
        UINT stencil_ref )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_stencil_ref_params params;

    TRACE( "iface %p, stencil_ref %u.\n", iface, stencil_ref );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.ref = stencil_ref;
    LIST_CALL( list_om_set_stencil_ref, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetPipelineState( ID3D12GraphicsCommandList *iface,
        ID3D12PipelineState *pipeline_state )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_handle_params params;

    TRACE( "iface %p, pipeline_state %p.\n", iface, pipeline_state );
    params.list = list->handle;
    params.object = d12mt_handle_from_pipeline_state( pipeline_state );
    LIST_CALL( list_set_pipeline_state, &params );
}

static void STDMETHODCALLTYPE d12mt_list_ResourceBarrier( ID3D12GraphicsCommandList *iface,
        UINT barrier_count, const D3D12_RESOURCE_BARRIER *barriers )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_resource_barrier_params params;
    UINT i;

    TRACE( "iface %p, barrier_count %u, barriers %p.\n", iface, barrier_count, barriers );

    for (i = 0; i < barrier_count; i++)
    {
        if (barriers[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION
                && barriers[i].Type != D3D12_RESOURCE_BARRIER_TYPE_UAV
                && barriers[i].Type != D3D12_RESOURCE_BARRIER_TYPE_ALIASING)
        {
            ERR( "barrier type %u not marshaled in M1 — dropping call.\n", barriers[i].Type );
            return;
        }
    }

    {
        UINT base = 0;
        do
        {
            UINT n = barrier_count - base;
            if (n > D12MT_MAX_BARRIERS) n = D12MT_MAX_BARRIERS;

            memset( &params, 0, sizeof(params) );
            params.list = list->handle;
            params.count = n;
            for (i = 0; i < n; i++)
            {
                const D3D12_RESOURCE_BARRIER *b = &barriers[base + i];
                params.barriers[i].type = b->Type;
                params.barriers[i].flags = b->Flags;
                if (b->Type == D3D12_RESOURCE_BARRIER_TYPE_UAV)
                {
                    params.barriers[i].resource = d12mt_handle_from_resource( b->UAV.pResource );
                }
                else if (b->Type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING)
                {
                    params.barriers[i].resource = d12mt_handle_from_resource( b->Aliasing.pResourceBefore );
                    params.barriers[i].payload.aliasing.resource_after =
                            d12mt_handle_from_resource( b->Aliasing.pResourceAfter );
                }
                else
                {
                    params.barriers[i].resource = d12mt_handle_from_resource( b->Transition.pResource );
                    params.barriers[i].payload.transition.subresource = b->Transition.Subresource;
                    params.barriers[i].payload.transition.state_before = b->Transition.StateBefore;
                    params.barriers[i].payload.transition.state_after = b->Transition.StateAfter;
                }
            }
            LIST_CALL( list_resource_barrier, &params );
            base += n ? n : D12MT_MAX_BARRIERS;
        } while (base < barrier_count);
    }
}

static void STDMETHODCALLTYPE d12mt_list_ExecuteBundle( ID3D12GraphicsCommandList *iface,
        ID3D12GraphicsCommandList *command_list )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_execute_bundle_params params;
    struct d12mt_list *bundle;

    TRACE( "iface %p, bundle %p.\n", iface, command_list );
    if (!command_list)
    {
        D12MT_LIST_ERR_BOUNDED( ExecuteBundleNull, "ExecuteBundle: NULL bundle.\n" );
        return;
    }
    if (command_list->lpVtbl != (const ID3D12GraphicsCommandListVtbl *)&d12mt_list_vtbl)
    {
        D12MT_LIST_ERR_BOUNDED( ExecuteBundleForeign,
                "ExecuteBundle: bundle %p was not created by this proxy; refusing.\n",
                command_list );
        return;
    }
    bundle = list_from_iface( command_list );
    if (bundle->type != D3D12_COMMAND_LIST_TYPE_BUNDLE)
    {
        D12MT_LIST_ERR_BOUNDED( ExecuteBundleType,
                "ExecuteBundle: list %p has type %u, not BUNDLE.\n",
                command_list, (unsigned int)bundle->type );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.bundle = bundle->handle;
    LIST_CALL( list_execute_bundle, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetDescriptorHeaps( ID3D12GraphicsCommandList *iface,
        UINT heap_count, ID3D12DescriptorHeap *const *heaps )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_set_descriptor_heaps_params params;
    UINT i;

    TRACE( "iface %p, heap_count %u, heaps %p.\n", iface, heap_count, heaps );
    if (heap_count > D12MT_MAX_HEAPS)
    {
        ERR( "heap_count %u exceeds marshal max %u — dropping call.\n",
             heap_count, (unsigned int)D12MT_MAX_HEAPS );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.count = heap_count;
    for (i = 0; i < heap_count && heaps; i++)
        params.heaps[i] = d12mt_handle_from_descriptor_heap( heaps[i] );
    LIST_CALL( list_set_descriptor_heaps, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetComputeRootSignature( ID3D12GraphicsCommandList *iface,
        ID3D12RootSignature *root_signature )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_handle_params params;

    TRACE( "iface %p, root_signature %p.\n", iface, root_signature );
    params.list = list->handle;
    params.object = d12mt_handle_from_root_signature( root_signature );
    LIST_CALL( list_set_compute_root_signature, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetGraphicsRootSignature( ID3D12GraphicsCommandList *iface,
        ID3D12RootSignature *root_signature )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_handle_params params;

    TRACE( "iface %p, root_signature %p.\n", iface, root_signature );
    params.list = list->handle;
    params.object = d12mt_handle_from_root_signature( root_signature );
    LIST_CALL( list_set_graphics_root_signature, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetComputeRootDescriptorTable( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, D3D12_GPU_DESCRIPTOR_HANDLE base_descriptor )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_root_descriptor_table_params params;

    TRACE( "iface %p, index %u, base %#I64x.\n", iface, root_parameter_index, base_descriptor.ptr );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.param_index = root_parameter_index;
    params.gpu_handle = base_descriptor.ptr;
    LIST_CALL( list_set_compute_root_descriptor_table, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetGraphicsRootDescriptorTable( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, D3D12_GPU_DESCRIPTOR_HANDLE base_descriptor )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_root_descriptor_table_params params;

    TRACE( "iface %p, index %u, base %#I64x.\n", iface, root_parameter_index, base_descriptor.ptr );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.param_index = root_parameter_index;
    params.gpu_handle = base_descriptor.ptr;
    LIST_CALL( list_set_graphics_root_descriptor_table, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetComputeRoot32BitConstants( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, UINT constant_count, const void *data, UINT dest_offset );
static void STDMETHODCALLTYPE d12mt_list_SetGraphicsRoot32BitConstants( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, UINT constant_count, const void *data, UINT dest_offset );

static void STDMETHODCALLTYPE d12mt_list_SetComputeRoot32BitConstant( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, UINT data, UINT dest_offset )
{
    TRACE( "iface %p, index %u, data %#x, offset %u.\n",
           iface, root_parameter_index, data, dest_offset );
    d12mt_list_SetComputeRoot32BitConstants( iface, root_parameter_index, 1, &data, dest_offset );
}

static void STDMETHODCALLTYPE d12mt_list_SetGraphicsRoot32BitConstant( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, UINT data, UINT dest_offset )
{
    TRACE( "iface %p, index %u, data %#x, offset %u.\n",
           iface, root_parameter_index, data, dest_offset );
    d12mt_list_SetGraphicsRoot32BitConstants( iface, root_parameter_index, 1, &data, dest_offset );
}

static void STDMETHODCALLTYPE d12mt_list_SetComputeRoot32BitConstants( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, UINT constant_count, const void *data, UINT dest_offset )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_root_constants_params params;

    TRACE( "iface %p, index %u, count %u, data %p, offset %u.\n",
           iface, root_parameter_index, constant_count, data, dest_offset );
    if (constant_count > D12MT_MAX_ROOT_CONSTANTS)
    {
        ERR( "constant_count %u exceeds M1 marshal max %u — dropping call.\n",
             constant_count, (unsigned int)D12MT_MAX_ROOT_CONSTANTS );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.param_index = root_parameter_index;
    params.num32 = constant_count;
    params.dest_offset = dest_offset;
    if (data) memcpy( params.data, data, constant_count * sizeof(UINT) );
    LIST_CALL( list_set_compute_root_32bit_constants, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetGraphicsRoot32BitConstants( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, UINT constant_count, const void *data, UINT dest_offset )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_root_constants_params params;

    TRACE( "iface %p, index %u, count %u, data %p, offset %u.\n",
           iface, root_parameter_index, constant_count, data, dest_offset );
    if (constant_count > D12MT_MAX_ROOT_CONSTANTS)
    {
        ERR( "constant_count %u exceeds M1 marshal max %u — dropping call.\n",
             constant_count, (unsigned int)D12MT_MAX_ROOT_CONSTANTS );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.param_index = root_parameter_index;
    params.num32 = constant_count;
    params.dest_offset = dest_offset;
    if (data) memcpy( params.data, data, constant_count * sizeof(UINT) );
    LIST_CALL( list_set_graphics_root_32bit_constants, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetComputeRootConstantBufferView( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, D3D12_GPU_VIRTUAL_ADDRESS address )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_root_cbv_params params;

    TRACE( "iface %p, index %u, address %#I64x.\n", iface, root_parameter_index, address );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.param_index = root_parameter_index;
    params.gpu_va = address;
    LIST_CALL( list_set_compute_root_cbv, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetGraphicsRootConstantBufferView( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, D3D12_GPU_VIRTUAL_ADDRESS address )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_root_cbv_params params;

    TRACE( "iface %p, index %u, address %#I64x.\n", iface, root_parameter_index, address );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.param_index = root_parameter_index;
    params.gpu_va = address;
    LIST_CALL( list_set_graphics_root_cbv, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetComputeRootShaderResourceView( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, D3D12_GPU_VIRTUAL_ADDRESS address )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_root_cbv_params params;

    TRACE( "iface %p, index %u, address %#I64x.\n", iface, root_parameter_index, address );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.param_index = root_parameter_index;
    params.gpu_va = address;
    LIST_CALL( list_set_compute_root_srv, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetGraphicsRootShaderResourceView( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, D3D12_GPU_VIRTUAL_ADDRESS address )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_root_cbv_params params;

    TRACE( "iface %p, index %u, address %#I64x.\n", iface, root_parameter_index, address );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.param_index = root_parameter_index;
    params.gpu_va = address;
    LIST_CALL( list_set_graphics_root_srv, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetComputeRootUnorderedAccessView( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, D3D12_GPU_VIRTUAL_ADDRESS address )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_root_cbv_params params;

    TRACE( "iface %p, index %u, address %#I64x.\n", iface, root_parameter_index, address );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.param_index = root_parameter_index;
    params.gpu_va = address;
    LIST_CALL( list_set_compute_root_uav, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetGraphicsRootUnorderedAccessView( ID3D12GraphicsCommandList *iface,
        UINT root_parameter_index, D3D12_GPU_VIRTUAL_ADDRESS address )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_root_cbv_params params;

    TRACE( "iface %p, index %u, address %#I64x.\n", iface, root_parameter_index, address );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.param_index = root_parameter_index;
    params.gpu_va = address;
    LIST_CALL( list_set_graphics_root_uav, &params );
}

static void STDMETHODCALLTYPE d12mt_list_IASetIndexBuffer( ID3D12GraphicsCommandList *iface,
        const D3D12_INDEX_BUFFER_VIEW *view )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_ia_set_index_buffer_params params;

    TRACE( "iface %p, view %p.\n", iface, view );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    if (view)
    {
        params.has_view = 1;
        params.va = view->BufferLocation;
        params.size = view->SizeInBytes;
        params.format = view->Format;
    }
    LIST_CALL( list_ia_set_index_buffer, &params );
}

static void STDMETHODCALLTYPE d12mt_list_IASetVertexBuffers( ID3D12GraphicsCommandList *iface,
        UINT start_slot, UINT view_count, const D3D12_VERTEX_BUFFER_VIEW *views )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_ia_set_vertex_buffers_params params;
    UINT i;

    TRACE( "iface %p, start_slot %u, view_count %u, views %p.\n",
           iface, start_slot, view_count, views );
    if (view_count > D12MT_MAX_VBVS)
    {
        ERR( "view_count %u exceeds M1 marshal max %u — dropping call.\n",
             view_count, (unsigned int)D12MT_MAX_VBVS );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.start_slot = start_slot;
    params.count = view_count;
    if (views)
    {
        params.has_views = 1;
        for (i = 0; i < view_count; i++)
        {
            params.views[i].va = views[i].BufferLocation;
            params.views[i].size = views[i].SizeInBytes;
            params.views[i].stride = views[i].StrideInBytes;
        }
    }
    LIST_CALL( list_ia_set_vertex_buffers, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SOSetTargets( ID3D12GraphicsCommandList *iface,
        UINT start_slot, UINT view_count, const D3D12_STREAM_OUTPUT_BUFFER_VIEW *views )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_so_set_targets_params params;
    NTSTATUS status;
    UINT i;

    TRACE( "iface %p, start_slot %u, view_count %u, views %p.\n",
           iface, start_slot, view_count, views );
    if (view_count > D12MT_MAX_SO_TARGETS ||
            (view_count && start_slot > D12MT_MAX_SO_TARGETS - view_count))
    {
        if (SUCCEEDED( list->record_error )) list->record_error = E_INVALIDARG;
        D12MT_LIST_ERR_BOUNDED( SOSetTargets, "invalid SO target range.\n" );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.start_slot = start_slot;
    params.count = view_count;
    if (views)
    {
        params.has_views = 1;
        for (i = 0; i < view_count; ++i)
        {
            params.views[i].buffer_location = views[i].BufferLocation;
            params.views[i].size_bytes = views[i].SizeInBytes;
            params.views[i].filled_size_location = views[i].BufferFilledSizeLocation;
        }
    }
    status = D12MT_CALL( list_so_set_targets, &params );
    if (status)
    {
        if (SUCCEEDED( list->record_error )) list->record_error = E_FAIL;
        D12MT_LIST_ERR_BOUNDED( SOSetTargetsDispatch,
                "SOSetTargets dispatch failed, status %#lx.\n", (long)status );
    }
}

static void STDMETHODCALLTYPE d12mt_list_OMSetRenderTargets( ID3D12GraphicsCommandList *iface,
        UINT render_target_descriptor_count, const D3D12_CPU_DESCRIPTOR_HANDLE *render_target_descriptors,
        BOOL single_descriptor_handle, const D3D12_CPU_DESCRIPTOR_HANDLE *depth_stencil_descriptor )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_om_set_render_targets_params params;
    UINT i;

    TRACE( "iface %p, count %u, rtvs %p, single %d, dsv %p.\n",
           iface, render_target_descriptor_count, render_target_descriptors,
           single_descriptor_handle, depth_stencil_descriptor );
    if (render_target_descriptor_count > D12MT_MAX_RTVS)
    {
        ERR( "rtv count %u exceeds M1 marshal max %u — dropping call.\n",
             render_target_descriptor_count, (unsigned int)D12MT_MAX_RTVS );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.count = render_target_descriptor_count;
    params.single_handle_to_range = single_descriptor_handle ? 1 : 0;
    for (i = 0; i < render_target_descriptor_count && render_target_descriptors; i++)
        params.rtvs[i] = render_target_descriptors[i].ptr;
    if (depth_stencil_descriptor)
    {
        params.has_dsv = 1;
        params.dsv = depth_stencil_descriptor->ptr;
    }
    LIST_CALL( list_om_set_render_targets, &params );
}

static void STDMETHODCALLTYPE d12mt_list_ClearDepthStencilView( ID3D12GraphicsCommandList *iface,
        D3D12_CPU_DESCRIPTOR_HANDLE dsv, D3D12_CLEAR_FLAGS flags, FLOAT depth, UINT8 stencil,
        UINT rect_count, const D3D12_RECT *rects )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_clear_dsv_params params;
    UINT offset = 0, i;

    TRACE( "iface %p, dsv %#Ix, flags %#x, depth %f, stencil %u, rect_count %u.\n",
           iface, (ULONG_PTR)dsv.ptr, flags, depth, stencil, rect_count );
    if (rect_count && !rects)
    {
        ERR( "null rectangle array.\n" );
        return;
    }
    do
    {
        UINT remaining = rect_count - offset;
        UINT count = remaining < D12MT_MAX_VIEWPORTS ? remaining : D12MT_MAX_VIEWPORTS;
        memset( &params, 0, sizeof(params) );
        params.list = list->handle;
        params.dsv = dsv.ptr;
        params.flags = flags;
        params.depth = depth;
        params.stencil = stencil;
        params.rect_count = count;
        for (i = 0; i < count; ++i)
        {
            params.rects[i*4 + 0] = rects[offset+i].left;
            params.rects[i*4 + 1] = rects[offset+i].top;
            params.rects[i*4 + 2] = rects[offset+i].right;
            params.rects[i*4 + 3] = rects[offset+i].bottom;
        }
        LIST_CALL( list_clear_depth_stencil_view, &params );
        offset += count;
    } while (offset < rect_count);
}

static void STDMETHODCALLTYPE d12mt_list_ClearRenderTargetView( ID3D12GraphicsCommandList *iface,
        D3D12_CPU_DESCRIPTOR_HANDLE rtv, const FLOAT color[4], UINT rect_count,
        const D3D12_RECT *rects )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_clear_rtv_params params;
    UINT offset = 0, i;

    TRACE( "iface %p, rtv %#Ix, color %p, rect_count %u.\n",
           iface, (ULONG_PTR)rtv.ptr, color, rect_count );
    if (!color || (rect_count && !rects))
    {
        ERR( "null clear color or rectangle array.\n" );
        return;
    }
    do
    {
        UINT remaining = rect_count - offset;
        UINT count = remaining < D12MT_MAX_VIEWPORTS ? remaining : D12MT_MAX_VIEWPORTS;
        memset( &params, 0, sizeof(params) );
        params.list = list->handle;
        params.rtv = rtv.ptr;
        memcpy( params.color, color, sizeof(params.color) );
        params.rect_count = count;
        for (i = 0; i < count; ++i)
        {
            params.rects[i*4 + 0] = rects[offset+i].left;
            params.rects[i*4 + 1] = rects[offset+i].top;
            params.rects[i*4 + 2] = rects[offset+i].right;
            params.rects[i*4 + 3] = rects[offset+i].bottom;
        }
        LIST_CALL( list_clear_render_target_view, &params );
        offset += count;
    } while (offset < rect_count);
}

static void STDMETHODCALLTYPE d12mt_list_ClearUnorderedAccessViewUint( ID3D12GraphicsCommandList *iface,
        D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle, D3D12_CPU_DESCRIPTOR_HANDLE cpu_handle,
        ID3D12Resource *resource, const UINT values[4], UINT rect_count, const D3D12_RECT *rects )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_clear_uav_params params;

    TRACE( "iface %p, resource %p, rect_count %u.\n", iface, resource, rect_count );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.gpu_handle = gpu_handle.ptr;
    params.cpu_handle = cpu_handle.ptr;
    params.resource = d12mt_handle_from_resource( resource );
    memcpy( params.values, values, sizeof(params.values) );
    params.rect_count = rect_count;
    params.rects_ptr = (UINT64)(UINT_PTR)rects;
    LIST_CALL( list_clear_uav_uint, &params );
}

static void STDMETHODCALLTYPE d12mt_list_ClearUnorderedAccessViewFloat( ID3D12GraphicsCommandList *iface,
        D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle, D3D12_CPU_DESCRIPTOR_HANDLE cpu_handle,
        ID3D12Resource *resource, const FLOAT values[4], UINT rect_count, const D3D12_RECT *rects )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_clear_uav_params params;

    TRACE( "iface %p, resource %p, rect_count %u.\n", iface, resource, rect_count );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.gpu_handle = gpu_handle.ptr;
    params.cpu_handle = cpu_handle.ptr;
    params.resource = d12mt_handle_from_resource( resource );
    memcpy( params.values, values, sizeof(params.values) );
    params.rect_count = rect_count;
    params.rects_ptr = (UINT64)(UINT_PTR)rects;
    LIST_CALL( list_clear_uav_float, &params );
}

static void STDMETHODCALLTYPE d12mt_list_DiscardResource( ID3D12GraphicsCommandList *iface,
        ID3D12Resource *resource, const D3D12_DISCARD_REGION *region )
{
    D12MT_LIST_STUB( DiscardResource );
}

static void STDMETHODCALLTYPE d12mt_list_BeginQuery( ID3D12GraphicsCommandList *iface,
        ID3D12QueryHeap *heap, D3D12_QUERY_TYPE type, UINT index )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_query_params params;

    TRACE( "iface %p, heap %p, type %u, index %u.\n", iface, heap, type, index );
    if (!heap)
    {
        D12MT_LIST_ERR_BOUNDED( BeginQuery, "BeginQuery: NULL query heap.\n" );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.query_heap = d12mt_handle_from_query_heap( heap );
    params.type = type;
    params.index = index;
    LIST_CALL( list_begin_query, &params );
}

static void STDMETHODCALLTYPE d12mt_list_EndQuery( ID3D12GraphicsCommandList *iface,
        ID3D12QueryHeap *heap, D3D12_QUERY_TYPE type, UINT index )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_query_params params;

    TRACE( "iface %p, heap %p, type %u, index %u.\n", iface, heap, type, index );
    if (!heap)
    {
        D12MT_LIST_ERR_BOUNDED( EndQuery, "EndQuery: NULL query heap.\n" );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.query_heap = d12mt_handle_from_query_heap( heap );
    params.type = type;
    params.index = index;
    LIST_CALL( list_end_query, &params );
}

static void STDMETHODCALLTYPE d12mt_list_ResolveQueryData( ID3D12GraphicsCommandList *iface,
        ID3D12QueryHeap *heap, D3D12_QUERY_TYPE type, UINT start_index, UINT query_count,
        ID3D12Resource *dst_buffer, UINT64 aligned_dst_buffer_offset )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_resolve_query_params params;

    TRACE( "iface %p, heap %p, type %u, start %u, count %u, dst %p, offset %#I64x.\n",
           iface, heap, type, start_index, query_count, dst_buffer, aligned_dst_buffer_offset );
    if (!heap || !dst_buffer)
    {
        D12MT_LIST_ERR_BOUNDED( ResolveQueryData,
                "ResolveQueryData: NULL heap %p or destination %p.\n", heap, dst_buffer );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.query_heap = d12mt_handle_from_query_heap( heap );
    params.dest_buffer = d12mt_handle_from_resource( dst_buffer );
    params.aligned_dest_offset = aligned_dst_buffer_offset;
    params.type = type;
    params.start_index = start_index;
    params.num_queries = query_count;
    LIST_CALL( list_resolve_query_data, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetPredication( ID3D12GraphicsCommandList *iface,
        ID3D12Resource *buffer, UINT64 aligned_buffer_offset, D3D12_PREDICATION_OP operation )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_predication_params params;

    TRACE( "iface %p, buffer %p, offset %#I64x, op %u.\n",
           iface, buffer, aligned_buffer_offset, operation );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.buffer = d12mt_handle_from_resource( buffer );
    params.aligned_offset = aligned_buffer_offset;
    params.operation = operation;
    LIST_CALL( list_set_predication, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetMarker( ID3D12GraphicsCommandList *iface,
        UINT metadata, const void *data, UINT size )
{
    D12MT_LIST_STUB( SetMarker );
}

static void STDMETHODCALLTYPE d12mt_list_BeginEvent( ID3D12GraphicsCommandList *iface,
        UINT metadata, const void *data, UINT size )
{
    D12MT_LIST_STUB( BeginEvent );
}

static void STDMETHODCALLTYPE d12mt_list_EndEvent( ID3D12GraphicsCommandList *iface )
{
    D12MT_LIST_STUB( EndEvent );
}

static void STDMETHODCALLTYPE d12mt_list_ExecuteIndirect( ID3D12GraphicsCommandList *iface,
        ID3D12CommandSignature *command_signature, UINT max_command_count, ID3D12Resource *arg_buffer,
        UINT64 arg_buffer_offset, ID3D12Resource *count_buffer, UINT64 count_buffer_offset )
{
    struct d12mt_list *list = list_from_iface( iface );
    struct d12mt_list_execute_indirect_params params;

    TRACE( "iface %p, signature %p, count %u, args %p+%#I64x, count_buf %p+%#I64x.\n",
           iface, command_signature, max_command_count, arg_buffer, arg_buffer_offset,
           count_buffer, count_buffer_offset );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.signature = d12mt_handle_from_command_signature( command_signature );
    params.max_command_count = max_command_count;
    params.arg_buffer = d12mt_handle_from_resource( arg_buffer );
    params.arg_offset = arg_buffer_offset;
    params.count_buffer = count_buffer ? d12mt_handle_from_resource( count_buffer ) : 0;
    params.count_offset = count_buffer_offset;
    LIST_CALL( list_execute_indirect, &params );
}


static void STDMETHODCALLTYPE d12mt_list_AtomicCopyBufferUINT( ID3D12GraphicsCommandList1 *iface, ID3D12Resource *dst_buffer, UINT64 dst_offset, ID3D12Resource *src_buffer, UINT64 src_offset, UINT dependent_resource_count, ID3D12Resource *const *dependent_resources, const D3D12_SUBRESOURCE_RANGE_UINT64 *dependent_sub_resource_ranges )
{
    D12MT_LIST_STUB( AtomicCopyBufferUINT );
}

static void STDMETHODCALLTYPE d12mt_list_AtomicCopyBufferUINT64( ID3D12GraphicsCommandList1 *iface, ID3D12Resource *dst_buffer, UINT64 dst_offset, ID3D12Resource *src_buffer, UINT64 src_offset, UINT dependent_resource_count, ID3D12Resource *const *dependent_resources, const D3D12_SUBRESOURCE_RANGE_UINT64 *dependent_sub_resource_ranges )
{
    D12MT_LIST_STUB( AtomicCopyBufferUINT64 );
}

static void STDMETHODCALLTYPE d12mt_list_OMSetDepthBounds( ID3D12GraphicsCommandList1 *iface, FLOAT min, FLOAT max )
{
    struct d12mt_list *list = list_from_iface( (ID3D12GraphicsCommandList *)iface );
    struct d12mt_list_depth_bounds_params params;

    TRACE( "iface %p, min %f, max %f.\n", iface, min, max );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.min_depth = min;
    params.max_depth = max;
    LIST_CALL( list_om_set_depth_bounds, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetSamplePositions( ID3D12GraphicsCommandList1 *iface, UINT sample_count, UINT pixel_count, D3D12_SAMPLE_POSITION *sample_positions )
{
    D12MT_LIST_STUB( SetSamplePositions );
}

static void STDMETHODCALLTYPE d12mt_list_ResolveSubresourceRegion( ID3D12GraphicsCommandList1 *iface, ID3D12Resource *dst_resource, UINT dst_sub_resource_idx, UINT dst_x, UINT dst_y, ID3D12Resource *src_resource, UINT src_sub_resource_idx, D3D12_RECT *src_rect, DXGI_FORMAT format, D3D12_RESOLVE_MODE mode )
{
    struct d12mt_list *list = list_from_iface( (ID3D12GraphicsCommandList *)iface );
    struct d12mt_list_resolve_region_params params;

    TRACE( "iface %p, dst %p, dst_sub %u, dst_x %u, dst_y %u, src %p, src_sub %u, rect %p, "
           "format %u, mode %u.\n", iface, dst_resource, dst_sub_resource_idx, dst_x, dst_y,
           src_resource, src_sub_resource_idx, src_rect, format, mode );
    if (!dst_resource || !src_resource)
    {
        D12MT_LIST_ERR_BOUNDED( ResolveSubresourceRegion,
                "ResolveSubresourceRegion: NULL resource (dst %p, src %p).\n",
                dst_resource, src_resource );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.dst = d12mt_handle_from_resource( dst_resource );
    params.src = d12mt_handle_from_resource( src_resource );
    params.dst_subresource = dst_sub_resource_idx;
    params.dst_x = dst_x;
    params.dst_y = dst_y;
    params.src_subresource = src_sub_resource_idx;
    if (src_rect)
    {
        params.rect[0] = src_rect->left;  params.rect[1] = src_rect->top;
        params.rect[2] = src_rect->right; params.rect[3] = src_rect->bottom;
        params.rect_valid = 1;
    }
    params.format = format;
    params.mode = mode;
    LIST_CALL( list_resolve_subresource_region, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetViewInstanceMask( ID3D12GraphicsCommandList1 *iface, UINT mask )
{
    D12MT_LIST_STUB( SetViewInstanceMask );
}

static void STDMETHODCALLTYPE d12mt_list_WriteBufferImmediate( ID3D12GraphicsCommandList2 *iface, UINT count, const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER *parameters, const D3D12_WRITEBUFFERIMMEDIATE_MODE *modes )
{
    struct d12mt_list *list = list_from_iface( (ID3D12GraphicsCommandList *)iface );
    struct d12mt_list_write_immediate_params params;
    UINT i;

    TRACE( "iface %p, count %u, parameters %p, modes %p.\n", iface, count, parameters, modes );
    if (!count) return;
    if (!parameters)
    {
        ERR( "WriteBufferImmediate: %u parameter(s) with a null array.\n", count );
        return;
    }
    if (count > D12MT_MAX_IMMEDIATE_WRITES)
    {
        ERR( "WriteBufferImmediate: %u writes exceed the M1 marshal max %u — refusing the "
             "whole call rather than writing part of it.\n",
             count, (unsigned int)D12MT_MAX_IMMEDIATE_WRITES );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.count = count;
    for (i = 0; i < count; ++i)
    {
        params.dest[i] = parameters[i].Dest;
        params.value[i] = parameters[i].Value;
        params.mode[i] = modes ? (UINT32)modes[i] : 0;
    }
    LIST_CALL( list_write_buffer_immediate, &params );
}

static void STDMETHODCALLTYPE d12mt_list_SetProtectedResourceSession( ID3D12GraphicsCommandList3 *iface, ID3D12ProtectedResourceSession *protected_resource_session )
{
    D12MT_LIST_STUB( SetProtectedResourceSession );
}

static void fill_rp_attachment( struct d12mt_rp_attachment *out, SIZE_T cpu,
        const D3D12_RENDER_PASS_BEGINNING_ACCESS *begin,
        const D3D12_RENDER_PASS_ENDING_ACCESS *end, BOOL *refused )
{
    memset( out, 0, sizeof(*out) );
    out->cpu_descriptor = (UINT64)cpu;
    out->begin_type = begin->Type;
    out->end_type = end->Type;
    if (begin->Type == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR)
    {
        out->clear_format = begin->Clear.ClearValue.Format;
        memcpy( out->clear_u, begin->Clear.ClearValue.Color, sizeof(out->clear_u) );
    }
    if (end->Type == D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_RESOLVE)
    {
        if (end->Resolve.SubresourceCount != 1 || !end->Resolve.pSubresourceParameters)
        {
            *refused = TRUE;
            return;
        }
        out->resolve.src = d12mt_handle_from_resource( end->Resolve.pSrcResource );
        out->resolve.dst = d12mt_handle_from_resource( end->Resolve.pDstResource );
        out->resolve.format = end->Resolve.Format;
        out->resolve.mode = end->Resolve.ResolveMode;
        out->resolve.preserve_source = end->Resolve.PreserveResolveSource ? 1 : 0;
        out->resolve.count = 1;
        out->resolve.src_subresource = end->Resolve.pSubresourceParameters[0].SrcSubresource;
        out->resolve.dst_subresource = end->Resolve.pSubresourceParameters[0].DstSubresource;
        out->resolve.dst_x = end->Resolve.pSubresourceParameters[0].DstX;
        out->resolve.dst_y = end->Resolve.pSubresourceParameters[0].DstY;
        out->resolve.rect[0] = end->Resolve.pSubresourceParameters[0].SrcRect.left;
        out->resolve.rect[1] = end->Resolve.pSubresourceParameters[0].SrcRect.top;
        out->resolve.rect[2] = end->Resolve.pSubresourceParameters[0].SrcRect.right;
        out->resolve.rect[3] = end->Resolve.pSubresourceParameters[0].SrcRect.bottom;
    }
}

static void STDMETHODCALLTYPE d12mt_list_BeginRenderPass( ID3D12GraphicsCommandList4 *iface, UINT num_render_targets, const D3D12_RENDER_PASS_RENDER_TARGET_DESC *render_targets, const D3D12_RENDER_PASS_DEPTH_STENCIL_DESC *depth_stencil, D3D12_RENDER_PASS_FLAGS flags )
{
    struct d12mt_list *list = list_from_iface( (ID3D12GraphicsCommandList *)iface );
    struct d12mt_list_begin_render_pass_params params;
    BOOL refused = FALSE;
    UINT i;

    TRACE( "iface %p, num_render_targets %u, render_targets %p, depth_stencil %p, flags %#x.\n",
           iface, num_render_targets, render_targets, depth_stencil, flags );
    if (num_render_targets > D12MT_MAX_RP_RENDER_TARGETS)
    {
        D12MT_LIST_POISON( BeginRenderPassCount,
                "more render targets than this proxy marshals; refusing the whole pass "
                "rather than binding a subset of its attachments" );
        return;
    }
    if (num_render_targets && !render_targets)
    {
        D12MT_LIST_POISON( BeginRenderPassNull,
                "a render-target count with a null array" );
        return;
    }
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.rt_count = num_render_targets;
    params.flags = flags;
    for (i = 0; i < num_render_targets; ++i)
        fill_rp_attachment( &params.rt[i], render_targets[i].cpuDescriptor.ptr,
                &render_targets[i].BeginningAccess, &render_targets[i].EndingAccess, &refused );
    if (depth_stencil)
    {
        params.has_depth = 1;
        fill_rp_attachment( &params.ds, depth_stencil->cpuDescriptor.ptr,
                &depth_stencil->DepthBeginningAccess, &depth_stencil->DepthEndingAccess,
                &refused );
        params.ds_begin_stencil = depth_stencil->StencilBeginningAccess.Type;
        params.ds_end_stencil = depth_stencil->StencilEndingAccess.Type;
    }
    if (refused)
    {
        D12MT_LIST_POISON( BeginRenderPassResolve,
                "a RESOLVE ending access with a subresource count this proxy does not "
                "marshal; resolving only the first region would be a wrong picture that "
                "still looks like a render pass" );
        return;
    }
    LIST_CALL( list_begin_render_pass, &params );
}

static void STDMETHODCALLTYPE d12mt_list_EndRenderPass( ID3D12GraphicsCommandList4 *iface )
{
    struct d12mt_list *list = list_from_iface( (ID3D12GraphicsCommandList *)iface );
    struct d12mt_list_handle_params params;

    TRACE( "iface %p.\n", iface );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    LIST_CALL( list_end_render_pass, &params );
}

static void STDMETHODCALLTYPE d12mt_list_InitializeMetaCommand( ID3D12GraphicsCommandList4 *iface, ID3D12MetaCommand *meta_command, const void *parameter_data, SIZE_T parameter_data_size )
{
    D12MT_LIST_STUB( InitializeMetaCommand );
}

static void STDMETHODCALLTYPE d12mt_list_ExecuteMetaCommand( ID3D12GraphicsCommandList4 *iface, ID3D12MetaCommand *meta_command, const void *parameter_data, SIZE_T parameter_data_size )
{
    D12MT_LIST_STUB( ExecuteMetaCommand );
}

static void STDMETHODCALLTYPE d12mt_list_BuildRaytracingAccelerationStructure( ID3D12GraphicsCommandList4 *iface, const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC *desc, UINT num_postbuild_info_descs, const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC *postbuild_info_descs )
{
    D12MT_LIST_STUB( BuildRaytracingAccelerationStructure );
}

static void STDMETHODCALLTYPE d12mt_list_EmitRaytracingAccelerationStructurePostbuildInfo( ID3D12GraphicsCommandList4 *iface, const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC *desc, UINT num_acceleration_structures, const D3D12_GPU_VIRTUAL_ADDRESS *source_acceleration_structure_data )
{
    D12MT_LIST_STUB( EmitRaytracingAccelerationStructurePostbuildInfo );
}

static void STDMETHODCALLTYPE d12mt_list_CopyRaytracingAccelerationStructure( ID3D12GraphicsCommandList4 *iface, D3D12_GPU_VIRTUAL_ADDRESS dst_acceleration_structure_data, D3D12_GPU_VIRTUAL_ADDRESS src_acceleration_structure_data, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE mode )
{
    D12MT_LIST_STUB( CopyRaytracingAccelerationStructure );
}

static void STDMETHODCALLTYPE d12mt_list_SetPipelineState1( ID3D12GraphicsCommandList4 *iface, ID3D12StateObject *state_object )
{
    D12MT_LIST_STUB( SetPipelineState1 );
}

static void STDMETHODCALLTYPE d12mt_list_DispatchRays( ID3D12GraphicsCommandList4 *iface, const D3D12_DISPATCH_RAYS_DESC *desc )
{
    D12MT_LIST_STUB( DispatchRays );
}

static void STDMETHODCALLTYPE d12mt_list_RSSetShadingRate( ID3D12GraphicsCommandList5 *iface, D3D12_SHADING_RATE base, const D3D12_SHADING_RATE_COMBINER *combiners )
{
    D12MT_LIST_STUB( RSSetShadingRate );
}

static void STDMETHODCALLTYPE d12mt_list_RSSetShadingRateImage( ID3D12GraphicsCommandList5 *iface, ID3D12Resource *image )
{
    D12MT_LIST_STUB( RSSetShadingRateImage );
}

static void STDMETHODCALLTYPE d12mt_list_DispatchMesh( ID3D12GraphicsCommandList6 *iface, UINT x, UINT y, UINT z )
{
    struct d12mt_list *list = list_from_iface( (ID3D12GraphicsCommandList *)iface );
    struct d12mt_list_dispatch_params params;

    TRACE( "iface %p, x %u, y %u, z %u.\n", iface, x, y, z );
    memset( &params, 0, sizeof(params) );
    params.list = list->handle;
    params.x = x;
    params.y = y;
    params.z = z;
    LIST_CALL( list_dispatch_mesh, &params );
}

static void STDMETHODCALLTYPE d12mt_list_Barrier( ID3D12GraphicsCommandList7 *iface, UINT32 group_count,
        const D3D12_BARRIER_GROUP *groups )
{
    struct d12mt_list *list = list_from_iface( (ID3D12GraphicsCommandList *)iface );
    struct d12mt_list_barrier_params params;
    UINT i, j;

    TRACE( "iface %p, group_count %u, groups %p.\n", iface, group_count, groups );
    if (!group_count) return;
    if (!groups) { ERR( "Barrier: %u groups and no array.\n", group_count ); return; }
    for (i = 0; i < group_count; ++i)
    {
        if (groups[i].Type == D3D12_BARRIER_TYPE_BUFFER)
            for (j = 0; j < groups[i].NumBarriers; ++j)
                if (!groups[i].pBufferBarriers[j].pResource) ERR( "Barrier: null buffer resource.\n" );
        if (groups[i].Type == D3D12_BARRIER_TYPE_TEXTURE)
            for (j = 0; j < groups[i].NumBarriers; ++j)
                if (!groups[i].pTextureBarriers[j].pResource) ERR( "Barrier: null texture resource.\n" );
    }
    params.list = list->handle;
    LIST_CALL( list_barrier, &params );
}

#define LIST6_(fn) (void *)d12mt_list_##fn
#define LIST0_(fn) (void *)d12mt_list_##fn

static const ID3D12GraphicsCommandList7Vtbl d12mt_list_vtbl =
{
    LIST0_(QueryInterface),
    LIST0_(AddRef),
    LIST0_(Release),
    LIST0_(GetPrivateData),
    LIST0_(SetPrivateData),
    LIST0_(SetPrivateDataInterface),
    LIST0_(SetName),
    LIST0_(GetDevice),
    LIST0_(GetType),
    LIST0_(Close),
    LIST0_(Reset),
    LIST0_(ClearState),
    LIST0_(DrawInstanced),
    LIST0_(DrawIndexedInstanced),
    LIST0_(Dispatch),
    LIST0_(CopyBufferRegion),
    LIST0_(CopyTextureRegion),
    LIST0_(CopyResource),
    LIST0_(CopyTiles),
    LIST0_(ResolveSubresource),
    LIST0_(IASetPrimitiveTopology),
    LIST0_(RSSetViewports),
    LIST0_(RSSetScissorRects),
    LIST0_(OMSetBlendFactor),
    LIST0_(OMSetStencilRef),
    LIST0_(SetPipelineState),
    LIST0_(ResourceBarrier),
    LIST0_(ExecuteBundle),
    LIST0_(SetDescriptorHeaps),
    LIST0_(SetComputeRootSignature),
    LIST0_(SetGraphicsRootSignature),
    LIST0_(SetComputeRootDescriptorTable),
    LIST0_(SetGraphicsRootDescriptorTable),
    LIST0_(SetComputeRoot32BitConstant),
    LIST0_(SetGraphicsRoot32BitConstant),
    LIST0_(SetComputeRoot32BitConstants),
    LIST0_(SetGraphicsRoot32BitConstants),
    LIST0_(SetComputeRootConstantBufferView),
    LIST0_(SetGraphicsRootConstantBufferView),
    LIST0_(SetComputeRootShaderResourceView),
    LIST0_(SetGraphicsRootShaderResourceView),
    LIST0_(SetComputeRootUnorderedAccessView),
    LIST0_(SetGraphicsRootUnorderedAccessView),
    LIST0_(IASetIndexBuffer),
    LIST0_(IASetVertexBuffers),
    LIST0_(SOSetTargets),
    LIST0_(OMSetRenderTargets),
    LIST0_(ClearDepthStencilView),
    LIST0_(ClearRenderTargetView),
    LIST0_(ClearUnorderedAccessViewUint),
    LIST0_(ClearUnorderedAccessViewFloat),
    LIST0_(DiscardResource),
    LIST0_(BeginQuery),
    LIST0_(EndQuery),
    LIST0_(ResolveQueryData),
    LIST0_(SetPredication),
    LIST0_(SetMarker),
    LIST0_(BeginEvent),
    LIST0_(EndEvent),
    LIST0_(ExecuteIndirect),
    LIST6_(AtomicCopyBufferUINT),
    LIST6_(AtomicCopyBufferUINT64),
    LIST6_(OMSetDepthBounds),
    LIST6_(SetSamplePositions),
    LIST6_(ResolveSubresourceRegion),
    LIST6_(SetViewInstanceMask),
    LIST6_(WriteBufferImmediate),
    LIST6_(SetProtectedResourceSession),
    LIST6_(BeginRenderPass),
    LIST6_(EndRenderPass),
    LIST6_(InitializeMetaCommand),
    LIST6_(ExecuteMetaCommand),
    LIST6_(BuildRaytracingAccelerationStructure),
    LIST6_(EmitRaytracingAccelerationStructurePostbuildInfo),
    LIST6_(CopyRaytracingAccelerationStructure),
    LIST6_(SetPipelineState1),
    LIST6_(DispatchRays),
    LIST6_(RSSetShadingRate),
    LIST6_(RSSetShadingRateImage),
    LIST6_(DispatchMesh),
    (void *)d12mt_list_Barrier,
};

ID3D12GraphicsCommandList *d12mt_list_create( UINT64 handle, D3D12_COMMAND_LIST_TYPE type )
{
    struct d12mt_list *object;
    if (!(object = calloc( 1, sizeof(*object) ))) return NULL;
    object->ID3D12GraphicsCommandList_iface.lpVtbl = (const ID3D12GraphicsCommandListVtbl *)&d12mt_list_vtbl;
    object->refcount = 1;
    object->handle = handle;
    object->type = type;
    object->occlusion_iface.lpVtbl = &occlusion_vtbl;
    object->occlusion_count_iface.lpVtbl = &occlusion_count_vtbl;
    object->so_statistics_iface.lpVtbl = &so_statistics_vtbl;
    object->so_overflow_iface.lpVtbl = &so_overflow_vtbl;
    object->meta_dispatch_iface.lpVtbl = &meta_dispatch_vtbl;
    object->meta_copy_iface.lpVtbl = &meta_copy_vtbl;
    object->meta_texture_iface.lpVtbl = &meta_texture_vtbl;
    for (UINT kind = 0; kind < 7; ++kind) {
        struct d12mt_list_fe_meta_available_params params = {0};
        params.list = handle; params.kind = kind; params.hr = E_FAIL;
        if (!D12MT_CALL(list_fe_meta_available, &params) && params.hr == S_OK)
            object->fe_meta_capabilities |= 1u << kind;
    }
    return &object->ID3D12GraphicsCommandList_iface;
}

UINT64 d12mt_handle_from_command_list( ID3D12CommandList *iface )
{
    return iface ? list_from_iface( (ID3D12GraphicsCommandList *)iface )->handle : 0;
}
