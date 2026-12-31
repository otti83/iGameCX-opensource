#ifndef __WINE_D3D12_D12MT_PROXY_PRIVATE_H
#define __WINE_D3D12_D12MT_PROXY_PRIVATE_H

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "d3d12.h"
#include "d3d12video.h"
#include "dxgi1_4.h"

#include "d12mt_unixlib.h"

void d12mt_release_handle( UINT64 handle );
ID3D12CommandQueue *d12mt_queue_create( UINT64 handle, const D3D12_COMMAND_QUEUE_DESC *desc,
                                        ID3D12Device *device );
HRESULT d12mt_sparse_bridge_query(ID3D12Device *, UINT64, void **);
UINT64 d12mt_sparse_queue_handle(ID3D12CommandQueue *, ID3D12Device *);
ID3D12Resource *d12mt_sparse_resource_create(UINT64, ID3D12Device *, UINT);
ID3D12Heap *d12mt_sparse_heap_create(UINT64, const D3D12_HEAP_DESC *, ID3D12Device *, UINT);
UINT64 d12mt_sparse_resource_handle(ID3D12Resource *, ID3D12Device *, UINT *);
UINT64 d12mt_sparse_heap_handle(ID3D12Heap *, ID3D12Device *, UINT);

void d12mt_queue_execute_native( ID3D12CommandQueue *queue, UINT count, ID3D12CommandList *const *lists );

struct d12mt_video_queue;
HRESULT d12mt_video_device_create( ID3D12Device *device, void **out );
ID3D12CommandAllocator *d12mt_video_allocator_create( ID3D12Device *device );
HRESULT d12mt_video_list_create( ID3D12Device *device, BOOL recording, REFIID riid, void **out );
void d12mt_video_execute( struct d12mt_video_queue **state, ID3D12CommandQueue *queue, ID3D12Device *device,
        UINT count, ID3D12CommandList *const *lists );
void d12mt_video_queue_destroy( struct d12mt_video_queue *state );

ID3D12CommandAllocator *d12mt_allocator_create( UINT64 handle );
ID3D12Fence *d12mt_fence_create( UINT64 handle );
ID3D12Resource *d12mt_resource_create( UINT64 handle, ID3D12Device *device );
ID3D12DescriptorHeap *d12mt_descriptor_heap_create( UINT64 handle, UINT64 cpu_handle_start,
                                                    const D3D12_DESCRIPTOR_HEAP_DESC *desc );
ID3D12RootSignature *d12mt_root_signature_create( UINT64 handle );
ID3D12PipelineState *d12mt_pipeline_state_create( UINT64 handle );
ID3D12Heap *d12mt_heap_create( UINT64 handle, const D3D12_HEAP_DESC *desc );
ID3D12CommandSignature *d12mt_command_signature_create( UINT64 handle );
UINT64 d12mt_handle_from_command_signature( ID3D12CommandSignature *iface );
ID3D12QueryHeap *d12mt_query_heap_create( UINT64 handle );

UINT64 d12mt_handle_from_allocator( ID3D12CommandAllocator *iface );
UINT64 d12mt_handle_from_fence( ID3D12Fence *iface );
UINT64 d12mt_handle_from_fence_checked( ID3D12Fence *iface );
UINT64 d12mt_handle_from_resource( ID3D12Resource *iface );
UINT64 d12mt_handle_from_query_heap( ID3D12QueryHeap *iface );
UINT64 d12mt_query_heap_unbox_tagged( ID3D12QueryHeap *iface );
UINT64 d12mt_resource_unbox_tagged( ID3D12Resource *iface );
UINT64 d12mt_handle_from_root_signature( ID3D12RootSignature *iface );
UINT64 d12mt_handle_from_descriptor_heap( ID3D12DescriptorHeap *iface );
UINT64 d12mt_handle_from_pipeline_state( ID3D12PipelineState *iface );
UINT64 d12mt_handle_from_heap( ID3D12Heap *iface );

ID3D12GraphicsCommandList *d12mt_list_create( UINT64 handle, D3D12_COMMAND_LIST_TYPE type );
UINT64 d12mt_handle_from_command_list( ID3D12CommandList *iface );

ID3DBlob *d12mt_blob_create( UINT64 native_blob, void *data, SIZE_T size );

HRESULT d12mt_swapchain_proxy_create( UINT64 queue_handle, ID3D12CommandQueue *queue_iface,
        IUnknown *factory,
        D3D12_COMMAND_LIST_TYPE queue_type, HWND window,
        const DXGI_SWAP_CHAIN_DESC1 *desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen_desc,
        IDXGIOutput *output, IDXGISwapChain1 **out );

static inline void d12mt_pin_module( void )
{
    static LONG pinned;
    HMODULE module;
    if (InterlockedCompareExchange( &pinned, 1, 0 )) return;
    GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                        (const WCHAR *)d12mt_pin_module, &module );
}

struct d12mt_private_entry
{
    struct d12mt_private_entry *next;
    GUID tag;
    BOOL is_interface;
    UINT size;
    union { IUnknown *object; void *data; } u;
};

struct d12mt_private_store
{
    SRWLOCK lock;
    struct d12mt_private_entry *head;
};

void d12mt_private_store_cleanup( struct d12mt_private_store *store );
HRESULT d12mt_private_store_set( struct d12mt_private_store *store, REFGUID tag, UINT size, const void *data,
        BOOL is_interface );
HRESULT d12mt_private_store_get( struct d12mt_private_store *store, REFGUID tag, UINT *size, void *data );

#endif
