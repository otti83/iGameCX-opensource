#define COBJMACROS
#include "d12mt_proxy_private.h"
#include "d3d12video.h"
#include "../winegstreamer/unixlib_dxva.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d12);

const GUID IID_ID3D12VideoDevice = {0x1f052807, 0x0b46, 0x4acc, {0x8a, 0x89, 0x36, 0x4f, 0x79, 0x37, 0x18, 0xa4}};
const GUID IID_ID3D12VideoDecoder = {0xc59b6bdc, 0x7720, 0x4074, {0xa1, 0x36, 0x17, 0xa1, 0x56, 0x03, 0x74, 0x70}};
const GUID IID_ID3D12VideoDecoderHeap = {0x0946b7c9, 0xebf6, 0x4047, {0xbb, 0x73, 0x86, 0x83, 0xe2, 0x7d, 0xbb, 0x1f}};
const GUID IID_ID3D12VideoDecodeCommandList = {0x3b60536e, 0xad29, 0x4e64, {0xa2, 0x69, 0xf8, 0x53, 0x83, 0x7e, 0x5e, 0x53}};

static const GUID video_profiles[] =
{
    {0x1b81be68, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}},
    {0x5b11d51b, 0x2f4c, 0x4452, {0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0}},
    {0x107af0e0, 0xef1a, 0x4d19, {0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13}},
};

static NTSTATUS video_call(unsigned int code, void *params)
{
    static NTSTATUS (WINAPI *call)(unsigned int, void *);
    HMODULE module;

    if (!call && (!(module = LoadLibraryA("winegstreamer.dll"))
            || !(call = (void *)GetProcAddress(module, "winegstreamer_dxva"))))
        return (NTSTATUS)0xc00000bb;
    return call(code, params);
}

static int profile_index(const GUID *profile)
{
    unsigned int i;
    for (i = 0; i < ARRAY_SIZE(video_profiles); ++i)
        if (IsEqualGUID(profile, &video_profiles[i])) return i;
    return -1;
}

static DXGI_FORMAT profile_format(int index)
{
    return index == 2 ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
}

struct video_object
{
    LONG refcount;
    ID3D12Device *device;
    struct d12mt_private_store store;
};

static void object_init(struct video_object *object, ID3D12Device *device)
{
    object->refcount = 1;
    object->device = device;
    ID3D12Device_AddRef(device);
}

static void object_cleanup(struct video_object *object)
{
    d12mt_private_store_cleanup(&object->store);
    ID3D12Device_Release(object->device);
}

struct video_decoder
{
    ID3D12VideoDecoder ID3D12VideoDecoder_iface;
    struct video_object object;
    D3D12_VIDEO_DECODER_DESC desc;
    UINT64 handle;
    int profile;
};

struct video_heap
{
    ID3D12VideoDecoderHeap ID3D12VideoDecoderHeap_iface;
    struct video_object object;
    D3D12_VIDEO_DECODER_HEAP_DESC desc;
};

struct video_allocator
{
    ID3D12CommandAllocator ID3D12CommandAllocator_iface;
    struct video_object object;
};

struct decode_op
{
    struct video_decoder *decoder;
    ID3D12Resource *bitstream, *output;
    UINT64 offset, size;
    UINT output_subresource;
    UINT picture_size, matrices_size;
    BYTE picture[2048], matrices[1024];
};

struct video_list
{
    ID3D12VideoDecodeCommandList ID3D12VideoDecodeCommandList_iface;
    struct video_object object;
    struct decode_op **ops;
    unsigned int count, capacity;
    BOOL recording;
    HRESULT error;
};

static struct video_decoder *impl_from_ID3D12VideoDecoder(ID3D12VideoDecoder *iface)
{
    return CONTAINING_RECORD(iface, struct video_decoder, ID3D12VideoDecoder_iface);
}

static struct video_heap *impl_from_ID3D12VideoDecoderHeap(ID3D12VideoDecoderHeap *iface)
{
    return CONTAINING_RECORD(iface, struct video_heap, ID3D12VideoDecoderHeap_iface);
}

static struct video_allocator *impl_from_ID3D12CommandAllocator(ID3D12CommandAllocator *iface)
{
    return CONTAINING_RECORD(iface, struct video_allocator, ID3D12CommandAllocator_iface);
}

static struct video_list *impl_from_ID3D12VideoDecodeCommandList(ID3D12VideoDecodeCommandList *iface)
{
    return CONTAINING_RECORD(iface, struct video_list, ID3D12VideoDecodeCommandList_iface);
}

#define VIDEO_OBJECT(type, prefix, extra_iid, destroy) \
static HRESULT STDMETHODCALLTYPE prefix##_QueryInterface(type *iface, REFIID riid, void **out) \
{ \
    if (!out) return E_POINTER; \
    if (IsEqualGUID(riid, &IID_##type) || IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_ID3D12Object) \
            || IsEqualGUID(riid, &IID_ID3D12DeviceChild) || IsEqualGUID(riid, extra_iid)) \
    { \
        InterlockedIncrement(&impl_from_##type(iface)->object.refcount); \
        *out = iface; \
        return S_OK; \
    } \
    *out = NULL; \
    return E_NOINTERFACE; \
} \
static ULONG STDMETHODCALLTYPE prefix##_AddRef(type *iface) \
{ \
    return InterlockedIncrement(&impl_from_##type(iface)->object.refcount); \
} \
static ULONG STDMETHODCALLTYPE prefix##_Release(type *iface) \
{ \
    ULONG refcount = InterlockedDecrement(&impl_from_##type(iface)->object.refcount); \
    if (!refcount) \
    { \
        destroy(impl_from_##type(iface)); \
    } \
    return refcount; \
} \
static HRESULT STDMETHODCALLTYPE prefix##_GetPrivateData(type *iface, REFGUID guid, UINT *size, void *data) \
{ \
    return d12mt_private_store_get(&impl_from_##type(iface)->object.store, guid, size, data); \
} \
static HRESULT STDMETHODCALLTYPE prefix##_SetPrivateData(type *iface, REFGUID guid, UINT size, const void *data) \
{ \
    return d12mt_private_store_set(&impl_from_##type(iface)->object.store, guid, size, data, FALSE); \
} \
static HRESULT STDMETHODCALLTYPE prefix##_SetPrivateDataInterface(type *iface, REFGUID guid, const IUnknown *data) \
{ \
    return d12mt_private_store_set(&impl_from_##type(iface)->object.store, guid, data ? sizeof(data) : 0, data, TRUE); \
} \
static HRESULT STDMETHODCALLTYPE prefix##_SetName(type *iface, const WCHAR *name) \
{ \
    return S_OK; \
} \
static HRESULT STDMETHODCALLTYPE prefix##_GetDevice(type *iface, REFIID riid, void **device) \
{ \
    return ID3D12Device_QueryInterface(impl_from_##type(iface)->object.device, riid, device); \
}

static void decoder_destroy(struct video_decoder *decoder)
{
    struct wg_dxva_close_params params = {decoder->handle};

    video_call(unix_wg_dxva_close, &params);
    object_cleanup(&decoder->object);
    free(decoder);
}

static void heap_destroy(struct video_heap *heap)
{
    object_cleanup(&heap->object);
    free(heap);
}

static void allocator_destroy(struct video_allocator *allocator)
{
    object_cleanup(&allocator->object);
    free(allocator);
}

static void list_clear(struct video_list *list)
{
    unsigned int i;

    for (i = 0; i < list->count; ++i)
    {
        struct decode_op *op = list->ops[i];

        ID3D12VideoDecoder_Release(&op->decoder->ID3D12VideoDecoder_iface);
        ID3D12Resource_Release(op->bitstream);
        ID3D12Resource_Release(op->output);
        free(op);
    }
    list->count = 0;
}

static void list_destroy(struct video_list *list)
{
    list_clear(list);
    free(list->ops);
    object_cleanup(&list->object);
    free(list);
}

VIDEO_OBJECT(ID3D12VideoDecoder, decoder, &IID_ID3D12Pageable, decoder_destroy)
VIDEO_OBJECT(ID3D12VideoDecoderHeap, heap, &IID_ID3D12Pageable, heap_destroy)
VIDEO_OBJECT(ID3D12CommandAllocator, allocator, &IID_ID3D12Pageable, allocator_destroy)
VIDEO_OBJECT(ID3D12VideoDecodeCommandList, list, &IID_ID3D12CommandList, list_destroy)

#define OBJECT_METHODS(prefix) \
    prefix##_QueryInterface, prefix##_AddRef, prefix##_Release, prefix##_GetPrivateData, prefix##_SetPrivateData, \
    prefix##_SetPrivateDataInterface, prefix##_SetName, prefix##_GetDevice

static D3D12_VIDEO_DECODER_DESC * STDMETHODCALLTYPE decoder_GetDesc(ID3D12VideoDecoder *iface,
        D3D12_VIDEO_DECODER_DESC *desc)
{
    *desc = impl_from_ID3D12VideoDecoder(iface)->desc;
    return desc;
}

static const ID3D12VideoDecoderVtbl decoder_vtbl = {OBJECT_METHODS(decoder), decoder_GetDesc};

static D3D12_VIDEO_DECODER_HEAP_DESC * STDMETHODCALLTYPE heap_GetDesc(ID3D12VideoDecoderHeap *iface,
        D3D12_VIDEO_DECODER_HEAP_DESC *desc)
{
    *desc = impl_from_ID3D12VideoDecoderHeap(iface)->desc;
    return desc;
}

static const ID3D12VideoDecoderHeapVtbl heap_vtbl = {OBJECT_METHODS(heap), heap_GetDesc};

static HRESULT STDMETHODCALLTYPE allocator_Reset(ID3D12CommandAllocator *iface)
{
    return S_OK;
}

static const ID3D12CommandAllocatorVtbl allocator_vtbl = {OBJECT_METHODS(allocator), allocator_Reset};

static D3D12_COMMAND_LIST_TYPE STDMETHODCALLTYPE list_GetType(ID3D12VideoDecodeCommandList *iface)
{
    return D3D12_COMMAND_LIST_TYPE_VIDEO_DECODE;
}

static HRESULT STDMETHODCALLTYPE list_Close(ID3D12VideoDecodeCommandList *iface)
{
    struct video_list *list = impl_from_ID3D12VideoDecodeCommandList(iface);

    if (!list->recording) return E_FAIL;
    list->recording = FALSE;
    return list->error;
}

static HRESULT STDMETHODCALLTYPE list_Reset(ID3D12VideoDecodeCommandList *iface, ID3D12CommandAllocator *allocator)
{
    struct video_list *list = impl_from_ID3D12VideoDecodeCommandList(iface);

    if (!allocator || list->recording) return E_INVALIDARG;
    list_clear(list);
    list->error = S_OK;
    list->recording = TRUE;
    return S_OK;
}

static void STDMETHODCALLTYPE list_ClearState(ID3D12VideoDecodeCommandList *iface)
{
}

static void STDMETHODCALLTYPE list_ResourceBarrier(ID3D12VideoDecodeCommandList *iface, UINT count,
        const D3D12_RESOURCE_BARRIER *barriers)
{
}

static void STDMETHODCALLTYPE list_DiscardResource(ID3D12VideoDecodeCommandList *iface, ID3D12Resource *resource,
        const D3D12_DISCARD_REGION *region)
{
}

static void STDMETHODCALLTYPE list_BeginQuery(ID3D12VideoDecodeCommandList *iface, ID3D12QueryHeap *heap,
        D3D12_QUERY_TYPE type, UINT index)
{
    FIXME("Video decode queries are not supported.\n");
}

static void STDMETHODCALLTYPE list_EndQuery(ID3D12VideoDecodeCommandList *iface, ID3D12QueryHeap *heap,
        D3D12_QUERY_TYPE type, UINT index)
{
    FIXME("Video decode queries are not supported.\n");
}

static void STDMETHODCALLTYPE list_ResolveQueryData(ID3D12VideoDecodeCommandList *iface, ID3D12QueryHeap *heap,
        D3D12_QUERY_TYPE type, UINT start, UINT count, ID3D12Resource *buffer, UINT64 offset)
{
    FIXME("Video decode queries are not supported.\n");
}

static void STDMETHODCALLTYPE list_SetPredication(ID3D12VideoDecodeCommandList *iface, ID3D12Resource *buffer,
        UINT64 offset, D3D12_PREDICATION_OP op)
{
    if (buffer) FIXME("Predicated video decoding is not supported.\n");
}

static void STDMETHODCALLTYPE list_SetMarker(ID3D12VideoDecodeCommandList *iface, UINT metadata, const void *data,
        UINT size)
{
}

static void STDMETHODCALLTYPE list_BeginEvent(ID3D12VideoDecodeCommandList *iface, UINT metadata, const void *data,
        UINT size)
{
}

static void STDMETHODCALLTYPE list_EndEvent(ID3D12VideoDecodeCommandList *iface)
{
}

static void STDMETHODCALLTYPE list_DecodeFrame(ID3D12VideoDecodeCommandList *iface, ID3D12VideoDecoder *decoder,
        const D3D12_VIDEO_DECODE_OUTPUT_STREAM_ARGUMENTS *output,
        const D3D12_VIDEO_DECODE_INPUT_STREAM_ARGUMENTS *input)
{
    struct video_list *list = impl_from_ID3D12VideoDecodeCommandList(iface);
    struct decode_op *op, **grown;
    unsigned int i;

    if (!list->recording || !decoder || !output || !input || !output->pOutputTexture2D
            || !input->CompressedBitstream.pBuffer || !input->CompressedBitstream.Size
            || output->ConversionArguments.Enable)
    {
        WARN("The decode cannot be recorded (output conversion is not supported).\n");
        list->error = E_INVALIDARG;
        return;
    }
    if (list->count == list->capacity)
    {
        if (!(grown = realloc(list->ops, (list->capacity * 2 + 4) * sizeof(*grown)))) goto oom;
        list->ops = grown;
        list->capacity = list->capacity * 2 + 4;
    }
    if (!(op = calloc(1, sizeof(*op)))) goto oom;
    for (i = 0; i < input->NumFrameArguments && i < ARRAY_SIZE(input->FrameArguments); ++i)
    {
        const D3D12_VIDEO_DECODE_FRAME_ARGUMENT *arg = &input->FrameArguments[i];

        if (!arg->pData) continue;
        if (arg->Type == D3D12_VIDEO_DECODE_ARGUMENT_TYPE_PICTURE_PARAMETERS && arg->Size <= sizeof(op->picture))
        {
            memcpy(op->picture, arg->pData, arg->Size);
            op->picture_size = arg->Size;
        }
        else if (arg->Type == D3D12_VIDEO_DECODE_ARGUMENT_TYPE_INVERSE_QUANTIZATION_MATRIX
                && arg->Size <= sizeof(op->matrices))
        {
            memcpy(op->matrices, arg->pData, arg->Size);
            op->matrices_size = arg->Size;
        }
    }
    op->decoder = impl_from_ID3D12VideoDecoder(decoder);
    ID3D12VideoDecoder_AddRef(decoder);
    op->bitstream = input->CompressedBitstream.pBuffer;
    ID3D12Resource_AddRef(op->bitstream);
    op->offset = input->CompressedBitstream.Offset;
    op->size = input->CompressedBitstream.Size;
    op->output = output->pOutputTexture2D;
    ID3D12Resource_AddRef(op->output);
    op->output_subresource = output->OutputSubresource;
    list->ops[list->count++] = op;
    return;
oom:
    list->error = E_OUTOFMEMORY;
}

static void STDMETHODCALLTYPE list_WriteBufferImmediate(ID3D12VideoDecodeCommandList *iface, UINT count,
        const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER *params, const D3D12_WRITEBUFFERIMMEDIATE_MODE *modes)
{
    FIXME("WriteBufferImmediate is not supported in video lists.\n");
}

static const ID3D12VideoDecodeCommandListVtbl list_vtbl =
{
    OBJECT_METHODS(list),
    list_GetType,
    list_Close,
    list_Reset,
    list_ClearState,
    list_ResourceBarrier,
    list_DiscardResource,
    list_BeginQuery,
    list_EndQuery,
    list_ResolveQueryData,
    list_SetPredication,
    list_SetMarker,
    list_BeginEvent,
    list_EndEvent,
    list_DecodeFrame,
    list_WriteBufferImmediate,
};

ID3D12CommandAllocator *d12mt_video_allocator_create(ID3D12Device *device)
{
    struct video_allocator *allocator;

    if (!(allocator = calloc(1, sizeof(*allocator)))) return NULL;
    allocator->ID3D12CommandAllocator_iface.lpVtbl = &allocator_vtbl;
    object_init(&allocator->object, device);
    return &allocator->ID3D12CommandAllocator_iface;
}

HRESULT d12mt_video_list_create(ID3D12Device *device, BOOL recording, REFIID riid, void **out)
{
    struct video_list *list;
    HRESULT hr;

    if (!(list = calloc(1, sizeof(*list)))) return E_OUTOFMEMORY;
    list->ID3D12VideoDecodeCommandList_iface.lpVtbl = &list_vtbl;
    object_init(&list->object, device);
    list->recording = recording;
    hr = list_QueryInterface(&list->ID3D12VideoDecodeCommandList_iface, riid, out);
    list_Release(&list->ID3D12VideoDecodeCommandList_iface);
    return hr;
}

struct d12mt_video_queue
{
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList *list;
    ID3D12Fence *fence;
    ID3D12Resource *upload;
    UINT64 upload_size, value;
    HANDLE event;
};

void d12mt_video_queue_destroy(struct d12mt_video_queue *state)
{
    if (!state) return;
    if (state->fence && state->value && ID3D12Fence_GetCompletedValue(state->fence) < state->value
            && SUCCEEDED(ID3D12Fence_SetEventOnCompletion(state->fence, state->value, state->event)))
        WaitForSingleObject(state->event, 5000);
    if (state->list) ID3D12GraphicsCommandList_Release(state->list);
    if (state->allocator) ID3D12CommandAllocator_Release(state->allocator);
    if (state->fence) ID3D12Fence_Release(state->fence);
    if (state->upload) ID3D12Resource_Release(state->upload);
    if (state->event) CloseHandle(state->event);
    free(state);
}

static struct d12mt_video_queue *queue_state(struct d12mt_video_queue **state, ID3D12Device *device)
{
    struct d12mt_video_queue *s = *state;

    if (s) return s;
    if (!(s = calloc(1, sizeof(*s)))) return NULL;
    if (!(s->event = CreateEventW(NULL, FALSE, FALSE, NULL))
            || FAILED(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_COPY,
                    &IID_ID3D12CommandAllocator, (void **)&s->allocator))
            || FAILED(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_COPY, s->allocator, NULL,
                    &IID_ID3D12GraphicsCommandList, (void **)&s->list))
            || FAILED(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&s->fence))
            || FAILED(ID3D12GraphicsCommandList_Close(s->list)))
    {
        d12mt_video_queue_destroy(s);
        return NULL;
    }
    return *state = s;
}

static void decode(struct d12mt_video_queue *state, ID3D12CommandQueue *queue, ID3D12Device *device,
        struct decode_op *op)
{
    struct wg_dxva_decode_params params = {0};
    D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_UPLOAD};
    D3D12_RESOURCE_DESC desc, buffer = {D3D12_RESOURCE_DIMENSION_BUFFER};
    D3D12_TEXTURE_COPY_LOCATION to, from;
    const UINT ten_bit = op->decoder->profile == 2;
    UINT pitch, plane, slices;
    BYTE *bitstream = NULL, *picture = NULL;
    D3D12_RANGE none = {0, 0};
    ID3D12CommandList *lists[1];
    UINT64 size;

    op->output->lpVtbl->GetDesc(op->output, &desc);
    if (desc.Format != profile_format(op->decoder->profile))
    {
        ERR("The output texture has format %#x.\n", desc.Format);
        return;
    }
    slices = desc.DepthOrArraySize * (desc.MipLevels ? desc.MipLevels : 1);
    pitch = (((UINT)desc.Width << ten_bit) + 255) & ~255u;
    size = (UINT64)pitch * desc.Height * 3 / 2;

    if (ID3D12Fence_GetCompletedValue(state->fence) < state->value
            && (FAILED(ID3D12Fence_SetEventOnCompletion(state->fence, state->value, state->event))
            || WaitForSingleObject(state->event, 5000) != WAIT_OBJECT_0))
    {
        ERR("The previous picture's copy did not finish.\n");
        return;
    }
    if (size > state->upload_size)
    {
        if (state->upload) ID3D12Resource_Release(state->upload);
        state->upload = NULL;
        state->upload_size = 0;
        buffer.Width = size;
        buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(ID3D12Device_CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE, &buffer,
                D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void **)&state->upload)))
            return;
        state->upload_size = size;
    }
    if (FAILED(ID3D12Resource_Map(op->bitstream, 0, NULL, (void **)&bitstream)))
    {
        ERR("The bitstream buffer cannot be mapped; only upload heaps are supported.\n");
        return;
    }
    if (FAILED(ID3D12Resource_Map(state->upload, 0, &none, (void **)&picture)))
    {
        ID3D12Resource_Unmap(op->bitstream, 0, &none);
        return;
    }
    params.handle = op->decoder->handle;
    params.picture = (ULONG_PTR)op->picture;
    params.picture_size = op->picture_size;
    if (op->matrices_size)
    {
        params.matrices = (ULONG_PTR)op->matrices;
        params.matrices_size = op->matrices_size;
    }
    params.data = (ULONG_PTR)(bitstream + op->offset);
    params.data_size = op->size;
    params.output = (ULONG_PTR)picture;
    params.pitch = pitch;
    params.width = desc.Width;
    params.height = desc.Height;
    params.ten_bit = ten_bit;
    if (video_call(unix_wg_dxva_decode, &params))
    {
        WARN("The picture could not be decoded.\n");
        params.got = 0;
    }
    ID3D12Resource_Unmap(state->upload, 0, NULL);
    ID3D12Resource_Unmap(op->bitstream, 0, &none);
    if (!params.got) return;

    if (FAILED(ID3D12CommandAllocator_Reset(state->allocator))
            || FAILED(ID3D12GraphicsCommandList_Reset(state->list, state->allocator, NULL)))
        return;
    for (plane = 0; plane < 2; ++plane)
    {
        memset(&to, 0, sizeof(to));
        memset(&from, 0, sizeof(from));
        to.pResource = op->output;
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.SubresourceIndex = op->output_subresource + plane * slices;
        from.pResource = state->upload;
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint.Offset = plane ? (UINT64)pitch * desc.Height : 0;
        from.PlacedFootprint.Footprint.Format = plane
                ? (ten_bit ? DXGI_FORMAT_R16G16_TYPELESS : DXGI_FORMAT_R8G8_TYPELESS)
                : (ten_bit ? DXGI_FORMAT_R16_TYPELESS : DXGI_FORMAT_R8_TYPELESS);
        from.PlacedFootprint.Footprint.Width = desc.Width >> plane;
        from.PlacedFootprint.Footprint.Height = desc.Height >> plane;
        from.PlacedFootprint.Footprint.Depth = 1;
        from.PlacedFootprint.Footprint.RowPitch = pitch;
        ID3D12GraphicsCommandList_CopyTextureRegion(state->list, &to, 0, 0, 0, &from, NULL);
    }
    if (FAILED(ID3D12GraphicsCommandList_Close(state->list))) return;
    lists[0] = (ID3D12CommandList *)state->list;
    d12mt_queue_execute_native(queue, 1, lists);
    ID3D12CommandQueue_Signal(queue, state->fence, ++state->value);
}

void d12mt_video_execute(struct d12mt_video_queue **state, ID3D12CommandQueue *queue, ID3D12Device *device,
        UINT count, ID3D12CommandList *const *lists)
{
    struct d12mt_video_queue *s;
    unsigned int i, j;

    if (!(s = queue_state(state, device)))
    {
        ERR("The video queue has no copy list.\n");
        return;
    }
    for (i = 0; i < count; ++i)
    {
        struct video_list *list;

        if ((const void *)lists[i]->lpVtbl != (const void *)&list_vtbl)
        {
            ERR("A list that is not a video list on a video queue.\n");
            continue;
        }
        list = impl_from_ID3D12VideoDecodeCommandList((ID3D12VideoDecodeCommandList *)lists[i]);
        if (list->recording || FAILED(list->error)) continue;
        for (j = 0; j < list->count; ++j)
            decode(s, queue, device, list->ops[j]);
    }
}

struct video_device
{
    ID3D12VideoDevice ID3D12VideoDevice_iface;
    LONG refcount;
    ID3D12Device *device;
};

static struct video_device *impl_from_ID3D12VideoDevice(ID3D12VideoDevice *iface)
{
    return CONTAINING_RECORD(iface, struct video_device, ID3D12VideoDevice_iface);
}

static HRESULT STDMETHODCALLTYPE video_device_QueryInterface(ID3D12VideoDevice *iface, REFIID riid, void **out)
{
    struct video_device *video = impl_from_ID3D12VideoDevice(iface);

    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, &IID_ID3D12VideoDevice))
    {
        InterlockedIncrement(&video->refcount);
        *out = iface;
        return S_OK;
    }
    return ID3D12Device_QueryInterface(video->device, riid, out);
}

static ULONG STDMETHODCALLTYPE video_device_AddRef(ID3D12VideoDevice *iface)
{
    return InterlockedIncrement(&impl_from_ID3D12VideoDevice(iface)->refcount);
}

static ULONG STDMETHODCALLTYPE video_device_Release(ID3D12VideoDevice *iface)
{
    struct video_device *video = impl_from_ID3D12VideoDevice(iface);
    ULONG refcount = InterlockedDecrement(&video->refcount);

    if (!refcount)
    {
        ID3D12Device_Release(video->device);
        free(video);
    }
    return refcount;
}

static BOOL configuration_supported(const D3D12_VIDEO_DECODE_CONFIGURATION *config, int *profile)
{
    *profile = profile_index(&config->DecodeProfile);
    return *profile >= 0 && config->BitstreamEncryption == D3D12_BITSTREAM_ENCRYPTION_TYPE_NONE;
}

static HRESULT STDMETHODCALLTYPE video_device_CheckFeatureSupport(ID3D12VideoDevice *iface,
        D3D12_FEATURE_VIDEO feature, void *data, UINT size)
{
    int profile;

    TRACE("iface %p, feature %u, data %p, size %u.\n", iface, feature, data, size);

    if (!data) return E_INVALIDARG;
    switch (feature)
    {
        case D3D12_FEATURE_VIDEO_DECODE_SUPPORT:
        {
            D3D12_FEATURE_DATA_VIDEO_DECODE_SUPPORT *s = data;

            if (size != sizeof(*s)) return E_INVALIDARG;
            s->SupportFlags = D3D12_VIDEO_DECODE_SUPPORT_FLAG_NONE;
            s->ConfigurationFlags = D3D12_VIDEO_DECODE_CONFIGURATION_FLAG_NONE;
            s->DecodeTier = D3D12_VIDEO_DECODE_TIER_NOT_SUPPORTED;
            if (configuration_supported(&s->Configuration, &profile) && s->DecodeFormat == profile_format(profile)
                    && s->Width <= 4096 && s->Height <= 4096)
            {
                s->SupportFlags = D3D12_VIDEO_DECODE_SUPPORT_FLAG_SUPPORTED;
                s->DecodeTier = D3D12_VIDEO_DECODE_TIER_2;
            }
            return S_OK;
        }
        case D3D12_FEATURE_VIDEO_DECODE_PROFILE_COUNT:
        {
            D3D12_FEATURE_DATA_VIDEO_DECODE_PROFILE_COUNT *s = data;

            if (size != sizeof(*s)) return E_INVALIDARG;
            s->ProfileCount = ARRAY_SIZE(video_profiles);
            return S_OK;
        }
        case D3D12_FEATURE_VIDEO_DECODE_PROFILES:
        {
            D3D12_FEATURE_DATA_VIDEO_DECODE_PROFILES *s = data;

            if (size != sizeof(*s) || !s->pProfiles || s->ProfileCount != ARRAY_SIZE(video_profiles))
                return E_INVALIDARG;
            memcpy(s->pProfiles, video_profiles, sizeof(video_profiles));
            return S_OK;
        }
        case D3D12_FEATURE_VIDEO_DECODE_FORMAT_COUNT:
        {
            D3D12_FEATURE_DATA_VIDEO_DECODE_FORMAT_COUNT *s = data;

            if (size != sizeof(*s)) return E_INVALIDARG;
            s->FormatCount = configuration_supported(&s->Configuration, &profile) ? 1 : 0;
            return S_OK;
        }
        case D3D12_FEATURE_VIDEO_DECODE_FORMATS:
        {
            D3D12_FEATURE_DATA_VIDEO_DECODE_FORMATS *s = data;

            if (size != sizeof(*s) || !s->pOutputFormats || s->FormatCount != 1
                    || !configuration_supported(&s->Configuration, &profile))
                return E_INVALIDARG;
            s->pOutputFormats[0] = profile_format(profile);
            return S_OK;
        }
        default:
            WARN("Video feature %u is not supported.\n", feature);
            return E_NOTIMPL;
    }
}

static HRESULT STDMETHODCALLTYPE video_device_CreateVideoDecoder(ID3D12VideoDevice *iface,
        const D3D12_VIDEO_DECODER_DESC *desc, REFIID riid, void **out)
{
    struct video_device *video = impl_from_ID3D12VideoDevice(iface);
    struct wg_dxva_open_params params = {0};
    struct video_decoder *decoder;
    int profile;
    HRESULT hr;

    if (!desc || !out) return E_INVALIDARG;
    *out = NULL;
    if (!configuration_supported(&desc->Configuration, &profile)) return E_INVALIDARG;
    params.codec = profile ? WG_DXVA_HEVC : WG_DXVA_H264;
    if (video_call(unix_wg_dxva_open, &params) || !params.handle) return E_FAIL;
    if (!(decoder = calloc(1, sizeof(*decoder))))
    {
        struct wg_dxva_close_params close = {params.handle};
        video_call(unix_wg_dxva_close, &close);
        return E_OUTOFMEMORY;
    }
    decoder->ID3D12VideoDecoder_iface.lpVtbl = &decoder_vtbl;
    object_init(&decoder->object, video->device);
    decoder->desc = *desc;
    decoder->profile = profile;
    decoder->handle = params.handle;
    hr = decoder_QueryInterface(&decoder->ID3D12VideoDecoder_iface, riid, out);
    decoder_Release(&decoder->ID3D12VideoDecoder_iface);
    return hr;
}

static HRESULT STDMETHODCALLTYPE video_device_CreateVideoDecoderHeap(ID3D12VideoDevice *iface,
        const D3D12_VIDEO_DECODER_HEAP_DESC *desc, REFIID riid, void **out)
{
    struct video_device *video = impl_from_ID3D12VideoDevice(iface);
    struct video_heap *heap;
    int profile;
    HRESULT hr;

    if (!desc) return E_INVALIDARG;
    if (out) *out = NULL;
    if (!configuration_supported(&desc->Configuration, &profile)) return E_INVALIDARG;
    if (!out) return S_FALSE;
    if (!(heap = calloc(1, sizeof(*heap)))) return E_OUTOFMEMORY;
    heap->ID3D12VideoDecoderHeap_iface.lpVtbl = &heap_vtbl;
    object_init(&heap->object, video->device);
    heap->desc = *desc;
    hr = heap_QueryInterface(&heap->ID3D12VideoDecoderHeap_iface, riid, out);
    heap_Release(&heap->ID3D12VideoDecoderHeap_iface);
    return hr;
}

static HRESULT STDMETHODCALLTYPE video_device_CreateVideoProcessor(ID3D12VideoDevice *iface, UINT node_mask,
        const D3D12_VIDEO_PROCESS_OUTPUT_STREAM_DESC *output, UINT count,
        const D3D12_VIDEO_PROCESS_INPUT_STREAM_DESC *inputs, REFIID riid, void **out)
{
    FIXME("Direct3D 12 video processing is not supported.\n");
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static const ID3D12VideoDeviceVtbl video_device_vtbl =
{
    video_device_QueryInterface,
    video_device_AddRef,
    video_device_Release,
    video_device_CheckFeatureSupport,
    video_device_CreateVideoDecoder,
    video_device_CreateVideoDecoderHeap,
    video_device_CreateVideoProcessor,
};

HRESULT d12mt_video_device_create(ID3D12Device *device, void **out)
{
    struct video_device *video;

    if (!(video = calloc(1, sizeof(*video)))) return E_OUTOFMEMORY;
    video->ID3D12VideoDevice_iface.lpVtbl = &video_device_vtbl;
    video->refcount = 1;
    video->device = device;
    ID3D12Device_AddRef(device);
    *out = &video->ID3D12VideoDevice_iface;
    return S_OK;
}
