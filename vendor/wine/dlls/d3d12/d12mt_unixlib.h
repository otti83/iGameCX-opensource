#ifndef __WINE_D3D12_D12MT_UNIXLIB_H
#define __WINE_D3D12_D12MT_UNIXLIB_H

#include <stdint.h>
#include "igxmt_wire.h"

#ifndef D12MT_WIRE_ONLY
#include "wine/unixlib.h"
#endif

#define D12MT_ABI_MAGIC   0x44313254u
#define D12MT_ABI_VERSION 1u

enum d12mt_funcs
{
    unix_d12mt_init,
    unix_d12mt_create_device,
    unix_d12mt_device_check_feature_support,
    unix_d12mt_device_create_command_queue,
    unix_d12mt_release,
    unix_d12mt_device_create_command_allocator,
    unix_d12mt_device_create_command_list,
    unix_d12mt_device_create_fence,
    unix_d12mt_device_create_root_signature,
    unix_d12mt_device_create_pipeline_state,
    unix_d12mt_device_create_committed_resource,
    unix_d12mt_device_create_descriptor_heap,
    unix_d12mt_device_create_render_target_view,
    unix_d12mt_device_get_copyable_footprints,
    unix_d12mt_queue_execute_command_lists,
    unix_d12mt_queue_signal,
    unix_d12mt_fence_get_completed_value,
    unix_d12mt_fence_wait,
    unix_d12mt_resource_map,
    unix_d12mt_resource_unmap,
    unix_d12mt_resource_get_gpu_va,
    unix_d12mt_resource_get_desc,
    unix_d12mt_allocator_reset,
    unix_d12mt_list_reset,
    unix_d12mt_list_close,
    unix_d12mt_list_set_pipeline_state,
    unix_d12mt_list_set_graphics_root_signature,
    unix_d12mt_list_set_graphics_root_32bit_constants,
    unix_d12mt_list_set_graphics_root_cbv,
    unix_d12mt_list_om_set_render_targets,
    unix_d12mt_list_rs_set_viewports,
    unix_d12mt_list_rs_set_scissor_rects,
    unix_d12mt_list_clear_render_target_view,
    unix_d12mt_list_ia_set_primitive_topology,
    unix_d12mt_list_ia_set_vertex_buffers,
    unix_d12mt_list_ia_set_index_buffer,
    unix_d12mt_list_draw_instanced,
    unix_d12mt_list_draw_indexed_instanced,
    unix_d12mt_list_resource_barrier,
    unix_d12mt_list_copy_texture_region,
    unix_d12mt_serialize_root_signature,
    unix_d12mt_abi_version,
    unix_d12mt_swapchain_create,
    unix_d12mt_swapchain_get_buffer,
    unix_d12mt_swapchain_get_current_index,
    unix_d12mt_swapchain_present,
    unix_d12mt_swapchain_resize,
    unix_d12mt_swapchain_destroy,
    unix_d12mt_device_create_shader_resource_view,
    unix_d12mt_device_create_unordered_access_view,
    unix_d12mt_device_create_constant_buffer_view,
    unix_d12mt_device_create_depth_stencil_view,
    unix_d12mt_device_create_sampler,
    unix_d12mt_list_dispatch,
    unix_d12mt_list_copy_buffer_region,
    unix_d12mt_list_clear_depth_stencil_view,
    unix_d12mt_list_set_descriptor_heaps,
    unix_d12mt_list_set_graphics_root_descriptor_table,
    unix_d12mt_list_set_compute_root_descriptor_table,
    unix_d12mt_list_set_compute_root_signature,
    unix_d12mt_list_set_compute_root_32bit_constants,
    unix_d12mt_list_om_set_stencil_ref,
    unix_d12mt_descriptor_heap_get_gpu_handle,
    unix_d12mt_device_create_compute_pipeline_state,
    unix_d12mt_device_get_resource_allocation_info,
    unix_d12mt_device_create_heap,
    unix_d12mt_device_create_placed_resource,
    unix_d12mt_device_copy_descriptors_simple,
    unix_d12mt_device_copy_descriptors,
    unix_d12mt_device_get_adapter_luid,
    unix_d12mt_device_create_command_signature,
    unix_d12mt_device_create_query_heap,
    unix_d12mt_queue_get_timestamp_frequency,
    unix_d12mt_device_create_command_list1,
    unix_d12mt_device_create_pipeline_state_stream,
    unix_d12mt_queue_wait,
    unix_d12mt_list_om_set_blend_factor,
    unix_d12mt_list_clear_uav_uint,
    unix_d12mt_list_clear_uav_float,
    unix_d12mt_list_set_graphics_root_srv,
    unix_d12mt_list_set_compute_root_srv,
    unix_d12mt_list_set_compute_root_cbv,
    unix_d12mt_list_execute_indirect,
    unix_d12mt_list_set_graphics_root_uav,
    unix_d12mt_list_set_compute_root_uav,
    unix_d12mt_list_resolve_subresource,
    unix_d12mt_pipeline_state_get_cached_blob,
    unix_d12mt_list_begin_query,
    unix_d12mt_list_end_query,
    unix_d12mt_list_resolve_query_data,
    unix_d12mt_list_set_predication,
    unix_d12mt_list_resolve_subresource_region,
    unix_d12mt_list_execute_bundle,
    unix_d12mt_list_dispatch_mesh,
    unix_d12mt_list_clear_state,
    unix_d12mt_list_om_set_depth_bounds,
    unix_d12mt_list_write_buffer_immediate,
    unix_d12mt_list_begin_render_pass,
    unix_d12mt_list_end_render_pass,
    unix_d12mt_swapchain_latency_set,
    unix_d12mt_swapchain_latency_wait,
    unix_d12mt_swapchain_latency_cancel,
    unix_d12mt_fence_export_archive,
    unix_d12mt_fence_import_archive,
    unix_d12mt_resource_get_heap_properties,
    unix_d12mt_fence_signal,
    unix_d12mt_device_get_resource_allocation_info1,
    unix_d12mt_list_so_set_targets,
    unix_d12mt_device_get_removed_reason,
    unix_d12mt_sparse_available,
    unix_d12mt_sparse_create,
    unix_d12mt_sparse_update,
    unix_d12mt_sparse_copy,
    unix_d12mt_sparse_tiling,
    unix_d12mt_list_copy_resource,
    unix_d12mt_list_fe_meta_available,
    unix_d12mt_list_fe_occlusion_predicate,
    unix_d12mt_list_fe_meta_copy_buffer,
    unix_d12mt_list_fe_meta_copy_texture,
    unix_d12mt_list_fe_occlusion_count,
    unix_d12mt_list_fe_so_statistics,
    unix_d12mt_list_fe_so_overflow,
    unix_d12mt_list_fe_meta_dispatch,
    unix_d12mt_queue_get_clock_calibration,
    unix_d12mt_device_get_custom_heap_properties,
    unix_d12mt_resource_write_subresource,
    unix_d12mt_resource_read_subresource,
    unix_d12mt_list_barrier,
    unix_d12mt_device_create_reserved_resource,
    unix_d12mt_device_get_resource_tiling,
    unix_d12mt_queue_update_tile_mappings,
    unix_d12mt_queue_copy_tile_mappings,
    unix_d12mt_list_copy_tiles,
    unix_d12mt_swapchain_display,
    unix_d12mt_device_open_shared_surface,
    unix_d12mt_funcs_count
};

#define D12MT_STATIC_ASSERT(e) IGXMT_STATIC_ASSERT(e)

#pragma pack(push,8)

struct d12mt_list_barrier_params { uint64_t list; };

struct d12mt_sparse_available_params { uint64_t device; uint32_t hr, reserved; };
struct d12mt_sparse_create_params {
    uint64_t device, object;
    uint32_t kind, heap, hr, reserved;
    uint8_t desc[56];
};
struct d12mt_sparse_mapping_params {
    uint64_t device, queue, resource, other;
    uint32_t coord[4], other_coord[4];
    uint32_t region[5];
    uint32_t range_flags, heap_offset, tile_count, hr;
    uint32_t reserved;
};
struct d12mt_sparse_tiling_params {
    uint64_t device, resource;
    uint32_t first, capacity, count, hr;
    uint32_t total, packed[4], shape[3];
    uint32_t tilings[9][4];
};
D12MT_STATIC_ASSERT(sizeof(struct d12mt_sparse_available_params) == 16);
D12MT_STATIC_ASSERT(sizeof(struct d12mt_sparse_create_params) == 88);
D12MT_STATIC_ASSERT(sizeof(struct d12mt_sparse_mapping_params) == 104);
D12MT_STATIC_ASSERT(sizeof(struct d12mt_sparse_tiling_params) == 208);
D12MT_STATIC_ASSERT(__builtin_offsetof(struct d12mt_sparse_create_params, desc) == 32);
D12MT_STATIC_ASSERT(__builtin_offsetof(struct d12mt_sparse_mapping_params, hr) == 96);
D12MT_STATIC_ASSERT(__builtin_offsetof(struct d12mt_sparse_tiling_params, tilings) == 64);

struct d12mt_device_removed_reason_params
{
    uint64_t device;
    uint32_t hr;
    uint32_t reserved;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_device_removed_reason_params) == 16 );

struct d12mt_init_params
{
    uint32_t magic;
    uint32_t abi_version;
    uint32_t table_count;
    uint32_t hr;
    char     err[184];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_init_params) == 200 );

struct d12mt_create_device_params
{
    uint32_t minimum_feature_level;
    uint32_t hr;
    uint64_t device;
    uint32_t descriptor_increments[4];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_device_params) == 32 );

#define D12MT_FEATURE_DATA_MAX 512
struct d12mt_check_feature_support_params
{
    uint64_t device;
    uint32_t feature;
    uint32_t size;
    uint32_t hr;
    uint32_t inline_array_offset;
    unsigned char data[D12MT_FEATURE_DATA_MAX];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_check_feature_support_params) == 536 );

struct d12mt_create_command_queue_params
{
    uint64_t device;
    uint32_t type;
    int32_t  priority;
    uint32_t flags;
    uint32_t node_mask;
    uint32_t hr;
    uint32_t pad;
    uint64_t queue;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_command_queue_params) == 40 );

struct d12mt_release_params
{
    uint64_t object;
    uint32_t refcount;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_release_params) == 16 );

struct d12mt_create_command_allocator_params
{
    uint64_t device;
    uint32_t type;
    uint32_t hr;
    uint64_t allocator;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_command_allocator_params) == 24 );

struct d12mt_create_command_list_params
{
    uint64_t device;
    uint32_t node_mask;
    uint32_t type;
    uint64_t allocator;
    uint64_t initial_pso;
    uint32_t hr;
    uint32_t pad;
    uint64_t list;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_command_list_params) == 48 );

struct d12mt_create_fence_params
{
    uint64_t device;
    uint64_t initial_value;
    uint32_t flags;
    uint32_t hr;
    uint64_t fence;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_fence_params) == 32 );

struct d12mt_create_root_signature_params
{
    uint64_t device;
    uint32_t node_mask;
    uint32_t hr;
    uint64_t blob_ptr;
    uint64_t blob_size;
    uint64_t root_signature;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_root_signature_params) == 40 );

struct d12mt_create_pipeline_state_params
{
    uint64_t device;
    uint64_t desc_ptr;
    uint32_t hr;
    uint32_t pad;
    uint64_t pipeline_state;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_pipeline_state_params) == 32 );

struct d12mt_create_committed_resource_params
{
    uint64_t device;
    uint64_t heap_props_ptr;
    uint32_t heap_flags;
    uint32_t initial_state;
    uint64_t desc_ptr;
    uint64_t clear_value_ptr;
    uint32_t hr;
    uint32_t pad;
    uint64_t resource;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_committed_resource_params) == 56 );

struct d12mt_create_descriptor_heap_params
{
    uint64_t device;
    uint32_t type;
    uint32_t num_descriptors;
    uint32_t flags;
    uint32_t node_mask;
    uint32_t hr;
    uint32_t pad;
    uint64_t heap;
    uint64_t cpu_handle_start;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_descriptor_heap_params) == 48 );

struct d12mt_create_rtv_params
{
    uint64_t device;
    uint64_t resource;
    uint64_t desc_ptr;
    uint64_t cpu_handle;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_rtv_params) == 32 );

struct d12mt_create_srv_params
{
    uint64_t device;
    uint64_t resource;
    uint64_t desc_ptr;
    uint64_t cpu_handle;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_srv_params) == 32 );

struct d12mt_create_uav_params
{
    uint64_t device;
    uint64_t resource;
    uint64_t counter_resource;
    uint64_t desc_ptr;
    uint64_t cpu_handle;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_uav_params) == 40 );

struct d12mt_create_cbv_params
{
    uint64_t device;
    uint64_t desc_ptr;
    uint64_t cpu_handle;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_cbv_params) == 24 );

struct d12mt_create_dsv_params
{
    uint64_t device;
    uint64_t resource;
    uint64_t desc_ptr;
    uint64_t cpu_handle;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_dsv_params) == 32 );

struct d12mt_create_sampler_params
{
    uint64_t device;
    uint64_t desc_ptr;
    uint64_t cpu_handle;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_sampler_params) == 24 );

struct d12mt_get_copyable_footprints_params
{
    uint64_t device;
    uint64_t desc_ptr;
    uint32_t first;
    uint32_t count;
    uint64_t base_offset;
    uint64_t layouts_ptr;
    uint64_t row_counts_ptr;
    uint64_t row_sizes_ptr;
    uint64_t total_ptr;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_get_copyable_footprints_params) == 64 );

#define D12MT_MAX_LISTS 8
struct d12mt_execute_command_lists_params
{
    uint64_t queue;
    uint32_t count;
    uint32_t pad;
    uint64_t lists[D12MT_MAX_LISTS];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_execute_command_lists_params) == 80 );

struct d12mt_queue_signal_params
{
    uint64_t queue;
    uint64_t fence;
    uint64_t value;
    uint32_t hr;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_queue_signal_params) == 32 );

struct d12mt_fence_get_completed_value_params
{
    uint64_t fence;
    uint64_t value;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_fence_get_completed_value_params) == 16 );

struct d12mt_fence_signal_params
{
    uint64_t fence;
    uint64_t value;
    uint32_t hr;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_fence_signal_params) == 24 );

struct d12mt_fence_wait_params
{
    uint64_t fence;
    uint64_t value;
    uint32_t timeout_ms;
    uint32_t hr;
    uint32_t timed_out;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_fence_wait_params) == 32 );

struct d12mt_resource_map_params
{
    uint64_t resource;
    uint32_t subresource;
    uint32_t hr;
    uint64_t range_ptr;
    uint64_t data;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_resource_map_params) == 32 );

struct d12mt_resource_subresource_params
{
    uint64_t resource;
    uint64_t data;
    uint64_t box_ptr;
    uint32_t subresource;
    uint32_t row_pitch;
    uint32_t slice_pitch;
    uint32_t hr;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_resource_subresource_params) == 40 );

struct d12mt_resource_unmap_params
{
    uint64_t resource;
    uint32_t subresource;
    uint32_t pad;
    uint64_t range_ptr;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_resource_unmap_params) == 24 );

struct d12mt_resource_get_gpu_va_params
{
    uint64_t resource;
    uint64_t va;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_resource_get_gpu_va_params) == 16 );

#define D12MT_RESOURCE_DESC_SIZE 56
struct d12mt_resource_get_desc_params
{
    uint64_t resource;
    unsigned char desc[D12MT_RESOURCE_DESC_SIZE];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_resource_get_desc_params) == 64 );

struct d12mt_resource_get_heap_properties_params
{
    uint64_t resource;
    uint32_t output_mask;
    uint32_t hr;
    unsigned char heap_properties[20];
    uint32_t heap_flags;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_resource_get_heap_properties_params) == 40 );

struct d12mt_allocator_reset_params
{
    uint64_t allocator;
    uint32_t hr;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_allocator_reset_params) == 16 );

struct d12mt_list_reset_params
{
    uint64_t list;
    uint64_t allocator;
    uint64_t initial_pso;
    uint32_t hr;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_reset_params) == 32 );

struct d12mt_list_close_params
{
    uint64_t list;
    uint32_t hr;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_close_params) == 16 );

struct d12mt_list_handle_params
{
    uint64_t list;
    uint64_t object;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_handle_params) == 16 );

#define D12MT_MAX_ROOT_CONSTANTS 64
struct d12mt_list_root_constants_params
{
    uint64_t list;
    uint32_t param_index;
    uint32_t num32;
    uint32_t dest_offset;
    uint32_t pad;
    uint32_t data[D12MT_MAX_ROOT_CONSTANTS];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_root_constants_params) == 280 );

struct d12mt_list_resolve_subresource_params
{
    uint64_t list;
    uint64_t dst;
    uint64_t src;
    uint32_t dst_subresource;
    uint32_t src_subresource;
    uint32_t format;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_resolve_subresource_params) == 40 );

struct d12mt_list_execute_indirect_params
{
    uint64_t list;
    uint64_t signature;
    uint64_t arg_buffer;
    uint64_t arg_offset;
    uint64_t count_buffer;
    uint64_t count_offset;
    uint32_t max_command_count;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_execute_indirect_params) == 56 );

struct d12mt_list_root_cbv_params
{
    uint64_t list;
    uint32_t param_index;
    uint32_t pad;
    uint64_t gpu_va;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_root_cbv_params) == 24 );

#define D12MT_MAX_RTVS 8
struct d12mt_list_om_set_render_targets_params
{
    uint64_t list;
    uint32_t count;
    uint32_t single_handle_to_range;
    uint64_t rtvs[D12MT_MAX_RTVS];
    uint64_t dsv;
    uint32_t has_dsv;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_om_set_render_targets_params) == 96 );

#define D12MT_MAX_VIEWPORTS 8
struct d12mt_list_viewports_params
{
    uint64_t list;
    uint32_t count;
    uint32_t pad;
    float vp[D12MT_MAX_VIEWPORTS * 6];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_viewports_params) == 208 );

struct d12mt_list_scissors_params
{
    uint64_t list;
    uint32_t count;
    uint32_t pad;
    int32_t rects[D12MT_MAX_VIEWPORTS * 4];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_scissors_params) == 144 );

struct d12mt_list_clear_rtv_params
{
    uint64_t list;
    uint64_t rtv;
    float color[4];
    uint32_t rect_count;
    uint32_t pad;
    int32_t rects[D12MT_MAX_VIEWPORTS * 4];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_clear_rtv_params) == 168 );

struct d12mt_list_topology_params
{
    uint64_t list;
    uint32_t topology;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_topology_params) == 16 );

#define D12MT_MAX_SO_TARGETS 4
struct d12mt_so_view
{
    uint64_t buffer_location;
    uint64_t size_bytes;
    uint64_t filled_size_location;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_so_view) == 24 );

struct d12mt_list_so_set_targets_params
{
    uint64_t list;
    uint32_t start_slot;
    uint32_t count;
    uint32_t has_views;
    uint32_t pad;
    struct d12mt_so_view views[D12MT_MAX_SO_TARGETS];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_so_set_targets_params) == 120 );

struct d12mt_vbv
{
    uint64_t va;
    uint32_t size;
    uint32_t stride;
};
#define D12MT_MAX_VBVS 8
struct d12mt_list_ia_set_vertex_buffers_params
{
    uint64_t list;
    uint32_t start_slot;
    uint32_t count;
    struct d12mt_vbv views[D12MT_MAX_VBVS];
    uint32_t has_views;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_ia_set_vertex_buffers_params) == 152 );

struct d12mt_list_ia_set_index_buffer_params
{
    uint64_t list;
    uint64_t va;
    uint32_t size;
    uint32_t format;
    uint32_t has_view;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_ia_set_index_buffer_params) == 32 );

struct d12mt_list_draw_instanced_params
{
    uint64_t list;
    uint32_t vertex_count;
    uint32_t instance_count;
    uint32_t start_vertex;
    uint32_t start_instance;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_draw_instanced_params) == 24 );

struct d12mt_list_draw_indexed_params
{
    uint64_t list;
    uint32_t index_count;
    uint32_t instance_count;
    uint32_t start_index;
    int32_t  base_vertex;
    uint32_t start_instance;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_draw_indexed_params) == 32 );

struct d12mt_barrier
{
    uint32_t type;
    uint32_t flags;
    uint64_t resource;
    union
    {
        struct
        {
            uint32_t subresource;
            uint32_t state_before;
            uint32_t state_after;
            uint32_t pad;
        } transition;
        struct
        {
            uint64_t resource_after;
            uint64_t pad;
        } aliasing;
    } payload;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_barrier) == 32 );
#define D12MT_MAX_BARRIERS 8
struct d12mt_list_resource_barrier_params
{
    uint64_t list;
    uint32_t count;
    uint32_t pad;
    struct d12mt_barrier barriers[D12MT_MAX_BARRIERS];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_resource_barrier_params) == 272 );

struct d12mt_list_copy_resource_params
{
    uint64_t list, dst, src;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_copy_resource_params) == 24 );

struct d12mt_copy_location
{
    uint64_t resource;
    uint32_t type;
    uint32_t subresource_index;
    uint64_t footprint_offset;
    uint32_t fp_format;
    uint32_t fp_width;
    uint32_t fp_height;
    uint32_t fp_depth;
    uint32_t fp_row_pitch;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_copy_location) == 48 );

struct d12mt_list_copy_texture_region_params
{
    uint64_t list;
    struct d12mt_copy_location dst;
    uint32_t dst_x, dst_y, dst_z;
    uint32_t has_src_box;
    struct d12mt_copy_location src;
    int32_t src_box[6];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_copy_texture_region_params) == 144 );

struct d12mt_serialize_root_signature_params
{
    uint64_t desc_ptr;
    uint32_t version;
    uint32_t hr;
    uint64_t blob;
    uint64_t data;
    uint64_t size;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_serialize_root_signature_params) == 40 );

struct d12mt_pso_cached_blob_params
{
    uint64_t pipeline_state;
    uint32_t hr;
    uint32_t reserved;
    uint64_t blob;
    uint64_t data;
    uint64_t size;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_pso_cached_blob_params) == 40 );

struct d12mt_abi_version_params
{
    uint32_t version;
    uint32_t present_available;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_abi_version_params) == 8 );

struct d12mt_swapchain_create_params
{
    uint64_t queue;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t buffer_count;
    uint32_t flags;
    uint32_t hr;
    uint64_t swapchain;
    uint64_t latency_control;
    uint64_t hwnd;
    uint32_t pid;
    uint32_t owner_abi;
    uint64_t root_hwnd;
};
#define D12MT_SWAPCHAIN_OWNER_ABI 0x49475832u
D12MT_STATIC_ASSERT( sizeof(struct d12mt_swapchain_create_params) == 72 );

struct d12mt_swapchain_get_buffer_params
{
    uint64_t swapchain;
    uint32_t index;
    uint32_t hr;
    uint64_t resource;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_swapchain_get_buffer_params) == 24 );

struct d12mt_swapchain_get_current_index_params
{
    uint64_t swapchain;
    uint32_t index;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_swapchain_get_current_index_params) == 16 );

struct d12mt_swapchain_present_params
{
    uint64_t swapchain;
    uint64_t minimum_display_duration_ns;
    uint32_t flags;
    uint32_t hr;
    uint32_t source_width, source_height;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_swapchain_present_params) == 32 );

enum d12mt_display_op
{
    D12MT_DISPLAY_COLOR_SPACE,
    D12MT_DISPLAY_METADATA,
    D12MT_DISPLAY_SHOWN,
    D12MT_DISPLAY_HEADROOM,
};

struct d12mt_swapchain_display_params
{
    uint64_t swapchain;
    uint32_t op, value, value2;
    uint32_t hr;
    uint32_t behind;
    uint32_t pad;
    uint64_t age_ns;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_swapchain_display_params) == 40 );

struct d12mt_swapchain_resize_params
{
    uint64_t swapchain;
    uint32_t width, height, format, buffer_count, flags;
    uint32_t hr;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_swapchain_resize_params) == 32 );

struct d12mt_swapchain_destroy_params
{
    uint64_t swapchain;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_swapchain_destroy_params) == 8 );

struct d12mt_swapchain_latency_params
{
    uint64_t control;
    uint32_t value;
    uint32_t hr;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_swapchain_latency_params) == 16 );

#define D12MT_SHARED_FENCE_ARCHIVE_MAX 4096
struct d12mt_fence_archive_params
{
    uint64_t object;
    uint64_t fence;
    uint32_t size;
    uint32_t hr;
    uint8_t bytes[D12MT_SHARED_FENCE_ARCHIVE_MAX];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_fence_archive_params) == 4120 );

struct d12mt_list_dispatch_params
{
    uint64_t list;
    uint32_t x, y, z;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_dispatch_params) == 24 );

struct d12mt_list_copy_buffer_region_params
{
    uint64_t list;
    uint64_t dst;
    uint64_t dst_offset;
    uint64_t src;
    uint64_t src_offset;
    uint64_t byte_count;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_copy_buffer_region_params) == 48 );

struct d12mt_list_fe_meta_available_params { uint64_t list; uint32_t kind, hr; };
struct d12mt_list_fe_occlusion_predicate_params {
    uint64_t list, heap, accumulator;
    uint32_t index, accumulate, hr, reserved;
};
struct d12mt_list_fe_meta_dispatch_params {
    uint64_t list;
    uint32_t x, y, z, hr;
};
D12MT_STATIC_ASSERT(sizeof(struct d12mt_list_fe_meta_dispatch_params) == 24);
struct d12mt_list_fe_so_overflow_params {
    uint64_t list, heap, accumulator;
    uint32_t first_stream, count, accumulate, hr;
};
D12MT_STATIC_ASSERT(sizeof(struct d12mt_list_fe_so_overflow_params) == 40);
struct d12mt_list_fe_meta_copy_buffer_params {
    struct d12mt_list_copy_buffer_region_params copy;
    uint32_t hr, reserved;
};
struct d12mt_list_fe_meta_copy_texture_params {
    struct d12mt_list_copy_texture_region_params copy;
    uint32_t hr, reserved;
};
D12MT_STATIC_ASSERT(sizeof(struct d12mt_list_fe_meta_available_params) == 16);
D12MT_STATIC_ASSERT(sizeof(struct d12mt_list_fe_occlusion_predicate_params) == 40);
D12MT_STATIC_ASSERT(sizeof(struct d12mt_list_fe_meta_copy_buffer_params) == 56);
D12MT_STATIC_ASSERT(sizeof(struct d12mt_list_fe_meta_copy_texture_params) == 152);


struct d12mt_list_clear_dsv_params
{
    uint64_t list;
    uint64_t dsv;
    uint32_t flags;
    float    depth;
    uint32_t stencil;
    uint32_t rect_count;
    int32_t  rects[D12MT_MAX_VIEWPORTS * 4];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_clear_dsv_params) == 160 );

#define D12MT_MAX_HEAPS 4
struct d12mt_list_set_descriptor_heaps_params
{
    uint64_t list;
    uint32_t count;
    uint32_t pad;
    uint64_t heaps[D12MT_MAX_HEAPS];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_set_descriptor_heaps_params) == 48 );

struct d12mt_list_root_descriptor_table_params
{
    uint64_t list;
    uint32_t param_index;
    uint32_t pad;
    uint64_t gpu_handle;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_root_descriptor_table_params) == 24 );

struct d12mt_list_stencil_ref_params
{
    uint64_t list;
    uint32_t ref;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_stencil_ref_params) == 16 );

struct d12mt_get_gpu_handle_params
{
    uint64_t heap;
    uint64_t gpu_handle;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_get_gpu_handle_params) == 16 );

struct d12mt_create_compute_pso_params
{
    uint64_t device;
    uint64_t desc_ptr;
    uint32_t hr;
    uint32_t pad;
    uint64_t pipeline_state;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_compute_pso_params) == 32 );

struct d12mt_get_alloc_info_params
{
    uint64_t device;
    uint64_t descs_ptr;
    uint32_t visible_mask;
    uint32_t desc_count;
    uint64_t size;
    uint64_t alignment;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_get_alloc_info_params) == 40 );

struct d12mt_get_alloc_info1_params
{
    uint64_t device;
    uint64_t descs_ptr;
    uint64_t infos_ptr;
    uint32_t visible_mask;
    uint32_t desc_count;
    uint64_t size;
    uint64_t alignment;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_get_alloc_info1_params) == 48 );

struct d12mt_create_heap_params
{
    uint64_t device;
    uint64_t desc_ptr;
    uint32_t hr;
    uint32_t pad;
    uint64_t heap;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_heap_params) == 32 );

struct d12mt_create_placed_resource_params
{
    uint64_t device;
    uint64_t heap;
    uint64_t heap_offset;
    uint64_t desc_ptr;
    uint32_t initial_state;
    uint32_t pad;
    uint64_t clear_value_ptr;
    uint32_t hr;
    uint32_t pad2;
    uint64_t resource;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_placed_resource_params) == 64 );

struct d12mt_copy_descriptors_simple_params
{
    uint64_t device;
    uint64_t dst_start;
    uint64_t src_start;
    uint32_t count;
    uint32_t heap_type;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_copy_descriptors_simple_params) == 32 );

struct d12mt_copy_descriptors_params
{
    uint64_t device;
    uint64_t dst_offsets_ptr;
    uint64_t dst_sizes_ptr;
    uint64_t src_offsets_ptr;
    uint64_t src_sizes_ptr;
    uint32_t dst_range_count;
    uint32_t src_range_count;
    uint32_t heap_type;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_copy_descriptors_params) == 56 );

struct d12mt_get_adapter_luid_params
{
    uint64_t device;
    int32_t  low;
    int32_t  high;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_get_adapter_luid_params) == 16 );

struct d12mt_create_command_signature_params
{
    uint64_t device;
    uint64_t desc_ptr;
    uint64_t root_signature;
    uint32_t hr;
    uint32_t pad;
    uint64_t command_signature;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_command_signature_params) == 40 );

struct d12mt_create_query_heap_params
{
    uint64_t device;
    uint32_t type;
    uint32_t count;
    uint32_t node_mask;
    uint32_t hr;
    uint64_t query_heap;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_query_heap_params) == 32 );

struct d12mt_queue_get_timestamp_frequency_params
{
    uint64_t queue;
    uint64_t frequency;
    uint32_t hr;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_queue_get_timestamp_frequency_params) == 24 );

struct d12mt_queue_get_clock_calibration_params
{
    uint64_t queue;
    uint64_t gpu;
    uint64_t cpu;
    uint32_t hr;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_queue_get_clock_calibration_params) == 32 );

struct d12mt_device_get_custom_heap_properties_params
{
    uint64_t device;
    uint32_t node_mask;
    uint32_t heap_type;
    unsigned char heap_properties[20];
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_device_get_custom_heap_properties_params) == 40 );

struct d12mt_create_command_list1_params
{
    uint64_t device;
    uint32_t node_mask;
    uint32_t type;
    uint32_t flags;
    uint32_t hr;
    uint64_t list;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_command_list1_params) == 32 );

struct d12mt_create_pso_stream_params
{
    uint64_t device;
    uint64_t stream_ptr;
    uint64_t stream_size;
    uint32_t hr;
    uint32_t pad;
    uint64_t pipeline_state;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_create_pso_stream_params) == 40 );

struct d12mt_queue_wait_params
{
    uint64_t queue;
    uint64_t fence;
    uint64_t value;
    uint32_t hr;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_queue_wait_params) == 32 );

struct d12mt_list_blend_factor_params
{
    uint64_t list;
    float    factor[4];
    uint32_t has_factor;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_blend_factor_params) == 32 );

struct d12mt_list_clear_uav_params
{
    uint64_t list;
    uint64_t gpu_handle;
    uint64_t cpu_handle;
    uint64_t resource;
    uint32_t values[4];
    uint32_t rect_count;
    uint32_t pad;
    uint64_t rects_ptr;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_clear_uav_params) == 64 );

struct d12mt_list_query_params
{
    uint64_t list;
    uint64_t query_heap;
    uint32_t type;
    uint32_t index;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_query_params) == 24 );

struct d12mt_list_resolve_query_params
{
    uint64_t list;
    uint64_t query_heap;
    uint64_t dest_buffer;
    uint64_t aligned_dest_offset;
    uint32_t type;
    uint32_t start_index;
    uint32_t num_queries;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_resolve_query_params) == 48 );

struct d12mt_list_predication_params
{
    uint64_t list;
    uint64_t buffer;
    uint64_t aligned_offset;
    uint32_t operation;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_predication_params) == 32 );

struct d12mt_list_resolve_region_params
{
    uint64_t list;
    uint64_t dst;
    uint64_t src;
    uint32_t dst_subresource;
    uint32_t dst_x;
    uint32_t dst_y;
    uint32_t src_subresource;
    int32_t  rect[4];
    uint32_t rect_valid;
    uint32_t format;
    uint32_t mode;
    uint32_t pad;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_resolve_region_params) == 72 );

struct d12mt_list_execute_bundle_params
{
    uint64_t list;
    uint64_t bundle;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_execute_bundle_params) == 16 );

struct d12mt_list_clear_state_params
{
    uint64_t list;
    uint64_t pipeline;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_clear_state_params) == 16 );

struct d12mt_list_depth_bounds_params
{
    uint64_t list;
    float    min_depth;
    float    max_depth;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_depth_bounds_params) == 16 );

#define D12MT_MAX_IMMEDIATE_WRITES 16
struct d12mt_list_write_immediate_params
{
    uint64_t list;
    uint32_t count;
    uint32_t pad;
    uint64_t dest[D12MT_MAX_IMMEDIATE_WRITES];
    uint32_t value[D12MT_MAX_IMMEDIATE_WRITES];
    uint32_t mode[D12MT_MAX_IMMEDIATE_WRITES];
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_write_immediate_params) == 272 );

#define D12MT_MAX_RP_RENDER_TARGETS 8
#define D12MT_MAX_RP_RESOLVES 8
struct d12mt_rp_resolve
{
    uint64_t src;
    uint64_t dst;
    uint32_t format;
    uint32_t mode;
    uint32_t preserve_source;
    uint32_t count;
    uint32_t src_subresource, dst_subresource, dst_x, dst_y;
    int32_t  rect[4];
};
struct d12mt_rp_attachment
{
    uint64_t cpu_descriptor;
    uint32_t begin_type;
    uint32_t end_type;
    uint32_t clear_format;
    uint32_t clear_u[4];
    uint32_t pad;
    struct d12mt_rp_resolve resolve;
};
struct d12mt_list_begin_render_pass_params
{
    uint64_t list;
    uint32_t rt_count;
    uint32_t has_depth;
    uint32_t flags;
    uint32_t ds_begin_stencil;
    uint32_t ds_end_stencil;
    uint32_t pad;
    struct d12mt_rp_attachment rt[D12MT_MAX_RP_RENDER_TARGETS];
    struct d12mt_rp_attachment ds;
};
D12MT_STATIC_ASSERT( sizeof(struct d12mt_rp_resolve) == 64 );
D12MT_STATIC_ASSERT( sizeof(struct d12mt_rp_attachment) == 104 );
D12MT_STATIC_ASSERT( sizeof(struct d12mt_list_begin_render_pass_params) == 968 );

struct d12mt_create_reserved_resource_params
{
    uint64_t device, desc_ptr, clear_value_ptr, resource;
    uint32_t initial_state, hr;
};

struct d12mt_open_shared_surface_params
{
    uint64_t device, resource;
    uint32_t port, width, height, format, hr, pad;
};

struct d12mt_get_resource_tiling_params
{
    uint64_t device, resource, total_ptr, packed_ptr, shape_ptr, count_ptr, tilings_ptr;
    uint32_t first, pad;
};

struct d12mt_update_tile_mappings_params
{
    uint64_t queue, resource, coords_ptr, sizes_ptr, heap, range_flags_ptr, heap_offsets_ptr, tile_counts_ptr;
    uint32_t region_count, range_count, flags, pad;
};

struct d12mt_copy_tile_mappings_params
{
    uint64_t queue, dst, dst_coord_ptr, src, src_coord_ptr, size_ptr;
    uint32_t flags, pad;
};

struct d12mt_list_copy_tiles_params
{
    uint64_t list, resource, coord_ptr, size_ptr, buffer, buffer_offset;
    uint32_t flags, pad;
};

#pragma pack(pop)

#ifndef D12MT_WIRE_ONLY
#define D12MT_CALL(func, params) WINE_UNIX_CALL( unix_d12mt_ ## func, params )
#endif

#endif
