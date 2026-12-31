#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"

#include "wine/debug.h"
#include "d12mt_unixlib.h"
#include "d12mt_unix_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d12);

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

static NTSTATUS d12mt_unix_init( void *args )
{
    struct d12mt_init_params *params = args;
    uint64_t x18val = 0, tpidrro = 0;
    void *pool;

    params->err[0] = 0;

    if (params->magic != D12MT_ABI_MAGIC || params->abi_version != D12MT_ABI_VERSION ||
        params->table_count != unix_d12mt_funcs_count)
    {
        ERR( "ABI handshake mismatch: magic %#x/%#x version %u/%u table %u/%u\n",
             params->magic, D12MT_ABI_MAGIC, params->abi_version, D12MT_ABI_VERSION,
             params->table_count, (unsigned int)unix_d12mt_funcs_count );
        snprintf( params->err, sizeof(params->err),
                  "ABI handshake mismatch (PE magic %#x ver %u table %u, unix ver %u table %u)",
                  params->magic, params->abi_version, params->table_count,
                  D12MT_ABI_VERSION, (unsigned int)unix_d12mt_funcs_count );
        params->hr = 0x80004005;
        return STATUS_SUCCESS;
    }

#if defined(__aarch64__)
    __asm__ volatile( "mov %0, x18" : "=r"(x18val) );
    __asm__ volatile( "mrs %0, tpidrro_el0" : "=r"(tpidrro) );
#endif
    fprintf( stderr, "[iGameCX d3d12.so] init: x18=%#llx tpidrro_el0=%#llx\n",
             (unsigned long long)x18val, (unsigned long long)tpidrro );

    pool = objc_autoreleasePoolPush();
    params->hr = igx_d12mt_native_load( params->err, sizeof(params->err) );
    objc_autoreleasePoolPop( pool );

    fprintf( stderr, "[iGameCX d3d12.so] init: native load hr=%#x %s\n",
             params->hr, params->err[0] ? params->err : "(ok)" );
    return STATUS_SUCCESS;
}

#define D12MT_ENTRY( name, op, type )                     \
    static NTSTATUS name( void *args )                    \
    {                                                     \
        void *pool = objc_autoreleasePoolPush();          \
        op( (struct type *)args );                        \
        objc_autoreleasePoolPop( pool );                  \
        return STATUS_SUCCESS;                            \
    }

D12MT_ENTRY( d12mt_unix_create_device, igx_d12mt_op_create_device, d12mt_create_device_params )
D12MT_ENTRY( d12mt_unix_check_feature_support, igx_d12mt_op_check_feature_support, d12mt_check_feature_support_params )
D12MT_ENTRY( d12mt_unix_create_command_queue, igx_d12mt_op_create_command_queue, d12mt_create_command_queue_params )
D12MT_ENTRY( d12mt_unix_release, igx_d12mt_op_release, d12mt_release_params )
D12MT_ENTRY( d12mt_unix_create_command_allocator, igx_d12mt_op_create_command_allocator, d12mt_create_command_allocator_params )
D12MT_ENTRY( d12mt_unix_create_command_list, igx_d12mt_op_create_command_list, d12mt_create_command_list_params )
D12MT_ENTRY( d12mt_unix_create_fence, igx_d12mt_op_create_fence, d12mt_create_fence_params )
D12MT_ENTRY( d12mt_unix_create_root_signature, igx_d12mt_op_create_root_signature, d12mt_create_root_signature_params )
D12MT_ENTRY( d12mt_unix_create_pipeline_state, igx_d12mt_op_create_pipeline_state, d12mt_create_pipeline_state_params )
D12MT_ENTRY( d12mt_unix_pipeline_state_get_cached_blob, igx_d12mt_op_pipeline_state_get_cached_blob, d12mt_pso_cached_blob_params )
D12MT_ENTRY( d12mt_unix_list_begin_query, igx_d12mt_op_list_begin_query, d12mt_list_query_params )
D12MT_ENTRY( d12mt_unix_list_end_query, igx_d12mt_op_list_end_query, d12mt_list_query_params )
D12MT_ENTRY( d12mt_unix_list_resolve_query_data, igx_d12mt_op_list_resolve_query_data, d12mt_list_resolve_query_params )
D12MT_ENTRY( d12mt_unix_list_set_predication, igx_d12mt_op_list_set_predication, d12mt_list_predication_params )
D12MT_ENTRY( d12mt_unix_list_resolve_subresource_region, igx_d12mt_op_list_resolve_subresource_region, d12mt_list_resolve_region_params )
D12MT_ENTRY( d12mt_unix_list_execute_bundle, igx_d12mt_op_list_execute_bundle, d12mt_list_execute_bundle_params )
D12MT_ENTRY( d12mt_unix_list_dispatch_mesh, igx_d12mt_op_list_dispatch_mesh, d12mt_list_dispatch_params )
D12MT_ENTRY( d12mt_unix_list_clear_state, igx_d12mt_op_list_clear_state, d12mt_list_clear_state_params )
D12MT_ENTRY( d12mt_unix_list_om_set_depth_bounds, igx_d12mt_op_list_om_set_depth_bounds, d12mt_list_depth_bounds_params )
D12MT_ENTRY( d12mt_unix_list_write_buffer_immediate, igx_d12mt_op_list_write_buffer_immediate, d12mt_list_write_immediate_params )
D12MT_ENTRY( d12mt_unix_list_begin_render_pass, igx_d12mt_op_list_begin_render_pass, d12mt_list_begin_render_pass_params )
D12MT_ENTRY( d12mt_unix_list_end_render_pass, igx_d12mt_op_list_end_render_pass, d12mt_list_handle_params )
D12MT_ENTRY( d12mt_unix_swapchain_latency_set, igx_d12mt_op_swapchain_latency_set, d12mt_swapchain_latency_params )
D12MT_ENTRY( d12mt_unix_swapchain_latency_wait, igx_d12mt_op_swapchain_latency_wait, d12mt_swapchain_latency_params )
D12MT_ENTRY( d12mt_unix_swapchain_latency_cancel, igx_d12mt_op_swapchain_latency_cancel, d12mt_swapchain_latency_params )
D12MT_ENTRY( d12mt_unix_fence_export_archive, igx_d12mt_op_fence_export_archive, d12mt_fence_archive_params )
D12MT_ENTRY( d12mt_unix_fence_import_archive, igx_d12mt_op_fence_import_archive, d12mt_fence_archive_params )
D12MT_ENTRY( d12mt_unix_resource_get_heap_properties, igx_d12mt_op_resource_get_heap_properties, d12mt_resource_get_heap_properties_params )
D12MT_ENTRY( d12mt_unix_fence_signal, igx_d12mt_op_fence_signal, d12mt_fence_signal_params )
D12MT_ENTRY( d12mt_unix_device_get_resource_allocation_info1, igx_d12mt_op_device_get_resource_allocation_info1, d12mt_get_alloc_info1_params )
D12MT_ENTRY( d12mt_unix_create_committed_resource, igx_d12mt_op_create_committed_resource, d12mt_create_committed_resource_params )
D12MT_ENTRY( d12mt_unix_device_get_removed_reason, igx_d12mt_op_device_get_removed_reason, d12mt_device_removed_reason_params )
D12MT_ENTRY( d12mt_unix_create_descriptor_heap, igx_d12mt_op_create_descriptor_heap, d12mt_create_descriptor_heap_params )
D12MT_ENTRY( d12mt_unix_create_rtv, igx_d12mt_op_create_rtv, d12mt_create_rtv_params )
D12MT_ENTRY( d12mt_unix_get_copyable_footprints, igx_d12mt_op_get_copyable_footprints, d12mt_get_copyable_footprints_params )
D12MT_ENTRY( d12mt_unix_execute_command_lists, igx_d12mt_op_execute_command_lists, d12mt_execute_command_lists_params )
D12MT_ENTRY( d12mt_unix_queue_signal, igx_d12mt_op_queue_signal, d12mt_queue_signal_params )
D12MT_ENTRY( d12mt_unix_fence_get_completed_value, igx_d12mt_op_fence_get_completed_value, d12mt_fence_get_completed_value_params )
D12MT_ENTRY( d12mt_unix_fence_wait, igx_d12mt_op_fence_wait, d12mt_fence_wait_params )
D12MT_ENTRY( d12mt_unix_resource_map, igx_d12mt_op_resource_map, d12mt_resource_map_params )
D12MT_ENTRY( d12mt_unix_resource_unmap, igx_d12mt_op_resource_unmap, d12mt_resource_unmap_params )
D12MT_ENTRY( d12mt_unix_resource_write_subresource, igx_d12mt_op_resource_write_subresource, d12mt_resource_subresource_params )
D12MT_ENTRY( d12mt_unix_resource_read_subresource, igx_d12mt_op_resource_read_subresource, d12mt_resource_subresource_params )
D12MT_ENTRY( d12mt_unix_resource_get_gpu_va, igx_d12mt_op_resource_get_gpu_va, d12mt_resource_get_gpu_va_params )
D12MT_ENTRY( d12mt_unix_resource_get_desc, igx_d12mt_op_resource_get_desc, d12mt_resource_get_desc_params )
D12MT_ENTRY( d12mt_unix_allocator_reset, igx_d12mt_op_allocator_reset, d12mt_allocator_reset_params )
D12MT_ENTRY( d12mt_unix_list_reset, igx_d12mt_op_list_reset, d12mt_list_reset_params )
D12MT_ENTRY( d12mt_unix_list_close, igx_d12mt_op_list_close, d12mt_list_close_params )
D12MT_ENTRY( d12mt_unix_list_set_pipeline_state, igx_d12mt_op_list_set_pipeline_state, d12mt_list_handle_params )
D12MT_ENTRY( d12mt_unix_list_set_graphics_root_signature, igx_d12mt_op_list_set_graphics_root_signature, d12mt_list_handle_params )
D12MT_ENTRY( d12mt_unix_list_set_graphics_root_32bit_constants, igx_d12mt_op_list_set_graphics_root_32bit_constants, d12mt_list_root_constants_params )
D12MT_ENTRY( d12mt_unix_list_set_graphics_root_cbv, igx_d12mt_op_list_set_graphics_root_cbv, d12mt_list_root_cbv_params )
D12MT_ENTRY( d12mt_unix_list_om_set_render_targets, igx_d12mt_op_list_om_set_render_targets, d12mt_list_om_set_render_targets_params )
D12MT_ENTRY( d12mt_unix_list_rs_set_viewports, igx_d12mt_op_list_rs_set_viewports, d12mt_list_viewports_params )
D12MT_ENTRY( d12mt_unix_list_rs_set_scissor_rects, igx_d12mt_op_list_rs_set_scissor_rects, d12mt_list_scissors_params )
D12MT_ENTRY( d12mt_unix_list_clear_render_target_view, igx_d12mt_op_list_clear_render_target_view, d12mt_list_clear_rtv_params )
D12MT_ENTRY( d12mt_unix_list_ia_set_primitive_topology, igx_d12mt_op_list_ia_set_primitive_topology, d12mt_list_topology_params )
D12MT_ENTRY( d12mt_unix_list_so_set_targets, igx_d12mt_op_list_so_set_targets, d12mt_list_so_set_targets_params )
D12MT_ENTRY( d12mt_unix_list_ia_set_vertex_buffers, igx_d12mt_op_list_ia_set_vertex_buffers, d12mt_list_ia_set_vertex_buffers_params )
D12MT_ENTRY( d12mt_unix_list_ia_set_index_buffer, igx_d12mt_op_list_ia_set_index_buffer, d12mt_list_ia_set_index_buffer_params )
D12MT_ENTRY( d12mt_unix_list_draw_instanced, igx_d12mt_op_list_draw_instanced, d12mt_list_draw_instanced_params )
D12MT_ENTRY( d12mt_unix_list_draw_indexed_instanced, igx_d12mt_op_list_draw_indexed_instanced, d12mt_list_draw_indexed_params )
D12MT_ENTRY( d12mt_unix_list_resource_barrier, igx_d12mt_op_list_resource_barrier, d12mt_list_resource_barrier_params )
D12MT_ENTRY( d12mt_unix_list_copy_resource, igx_d12mt_op_list_copy_resource, d12mt_list_copy_resource_params )
D12MT_ENTRY( d12mt_unix_list_copy_texture_region, igx_d12mt_op_list_copy_texture_region, d12mt_list_copy_texture_region_params )
D12MT_ENTRY( d12mt_unix_serialize_root_signature, igx_d12mt_op_serialize_root_signature, d12mt_serialize_root_signature_params )
D12MT_ENTRY( d12mt_unix_abi_version, igx_d12mt_op_abi_version, d12mt_abi_version_params )
D12MT_ENTRY( d12mt_unix_swapchain_create, igx_d12mt_op_swapchain_create, d12mt_swapchain_create_params )
D12MT_ENTRY( d12mt_unix_swapchain_get_buffer, igx_d12mt_op_swapchain_get_buffer, d12mt_swapchain_get_buffer_params )
D12MT_ENTRY( d12mt_unix_swapchain_get_current_index, igx_d12mt_op_swapchain_get_current_index, d12mt_swapchain_get_current_index_params )
D12MT_ENTRY( d12mt_unix_swapchain_present, igx_d12mt_op_swapchain_present, d12mt_swapchain_present_params )
D12MT_ENTRY( d12mt_unix_swapchain_resize, igx_d12mt_op_swapchain_resize, d12mt_swapchain_resize_params )
D12MT_ENTRY( d12mt_unix_swapchain_destroy, igx_d12mt_op_swapchain_destroy, d12mt_swapchain_destroy_params )
D12MT_ENTRY( d12mt_unix_create_srv, igx_d12mt_op_create_srv, d12mt_create_srv_params )
D12MT_ENTRY( d12mt_unix_create_uav, igx_d12mt_op_create_uav, d12mt_create_uav_params )
D12MT_ENTRY( d12mt_unix_create_cbv, igx_d12mt_op_create_cbv, d12mt_create_cbv_params )
D12MT_ENTRY( d12mt_unix_create_dsv, igx_d12mt_op_create_dsv, d12mt_create_dsv_params )
D12MT_ENTRY( d12mt_unix_create_sampler, igx_d12mt_op_create_sampler, d12mt_create_sampler_params )
D12MT_ENTRY( d12mt_unix_list_dispatch, igx_d12mt_op_list_dispatch, d12mt_list_dispatch_params )
D12MT_ENTRY( d12mt_unix_list_copy_buffer_region, igx_d12mt_op_list_copy_buffer_region, d12mt_list_copy_buffer_region_params )
D12MT_ENTRY( d12mt_unix_list_clear_depth_stencil_view, igx_d12mt_op_list_clear_depth_stencil_view, d12mt_list_clear_dsv_params )
D12MT_ENTRY( d12mt_unix_list_set_descriptor_heaps, igx_d12mt_op_list_set_descriptor_heaps, d12mt_list_set_descriptor_heaps_params )
D12MT_ENTRY( d12mt_unix_list_set_graphics_root_descriptor_table, igx_d12mt_op_list_set_graphics_root_descriptor_table, d12mt_list_root_descriptor_table_params )
D12MT_ENTRY( d12mt_unix_list_set_compute_root_descriptor_table, igx_d12mt_op_list_set_compute_root_descriptor_table, d12mt_list_root_descriptor_table_params )
D12MT_ENTRY( d12mt_unix_list_set_compute_root_signature, igx_d12mt_op_list_set_compute_root_signature, d12mt_list_handle_params )
D12MT_ENTRY( d12mt_unix_list_set_compute_root_32bit_constants, igx_d12mt_op_list_set_compute_root_32bit_constants, d12mt_list_root_constants_params )
D12MT_ENTRY( d12mt_unix_list_om_set_stencil_ref, igx_d12mt_op_list_om_set_stencil_ref, d12mt_list_stencil_ref_params )
D12MT_ENTRY( d12mt_unix_descriptor_heap_get_gpu_handle, igx_d12mt_op_descriptor_heap_get_gpu_handle, d12mt_get_gpu_handle_params )
D12MT_ENTRY( d12mt_unix_device_create_compute_pipeline_state, igx_d12mt_op_device_create_compute_pipeline_state, d12mt_create_compute_pso_params )
D12MT_ENTRY( d12mt_unix_device_get_resource_allocation_info, igx_d12mt_op_device_get_resource_allocation_info, d12mt_get_alloc_info_params )
D12MT_ENTRY( d12mt_unix_device_create_heap, igx_d12mt_op_device_create_heap, d12mt_create_heap_params )
D12MT_ENTRY( d12mt_unix_device_create_placed_resource, igx_d12mt_op_device_create_placed_resource, d12mt_create_placed_resource_params )
D12MT_ENTRY( d12mt_unix_device_copy_descriptors_simple, igx_d12mt_op_device_copy_descriptors_simple, d12mt_copy_descriptors_simple_params )
D12MT_ENTRY( d12mt_unix_device_copy_descriptors, igx_d12mt_op_device_copy_descriptors, d12mt_copy_descriptors_params )
D12MT_ENTRY( d12mt_unix_device_get_adapter_luid, igx_d12mt_op_device_get_adapter_luid, d12mt_get_adapter_luid_params )
D12MT_ENTRY( d12mt_unix_device_create_command_signature, igx_d12mt_op_device_create_command_signature, d12mt_create_command_signature_params )
D12MT_ENTRY( d12mt_unix_device_create_query_heap, igx_d12mt_op_device_create_query_heap, d12mt_create_query_heap_params )
D12MT_ENTRY( d12mt_unix_queue_get_timestamp_frequency, igx_d12mt_op_queue_get_timestamp_frequency, d12mt_queue_get_timestamp_frequency_params )
D12MT_ENTRY( d12mt_unix_device_create_command_list1, igx_d12mt_op_device_create_command_list1, d12mt_create_command_list1_params )
D12MT_ENTRY( d12mt_unix_device_create_pipeline_state_stream, igx_d12mt_op_device_create_pipeline_state_stream, d12mt_create_pso_stream_params )
D12MT_ENTRY( d12mt_unix_queue_wait, igx_d12mt_op_queue_wait, d12mt_queue_wait_params )
D12MT_ENTRY( d12mt_unix_list_om_set_blend_factor, igx_d12mt_op_list_om_set_blend_factor, d12mt_list_blend_factor_params )
D12MT_ENTRY( d12mt_unix_list_clear_uav_uint, igx_d12mt_op_list_clear_uav_uint, d12mt_list_clear_uav_params )
D12MT_ENTRY( d12mt_unix_list_clear_uav_float, igx_d12mt_op_list_clear_uav_float, d12mt_list_clear_uav_params )
D12MT_ENTRY( d12mt_unix_list_set_graphics_root_srv, igx_d12mt_op_list_set_graphics_root_srv, d12mt_list_root_cbv_params )
D12MT_ENTRY( d12mt_unix_list_set_compute_root_srv, igx_d12mt_op_list_set_compute_root_srv, d12mt_list_root_cbv_params )
D12MT_ENTRY( d12mt_unix_list_set_compute_root_cbv, igx_d12mt_op_list_set_compute_root_cbv, d12mt_list_root_cbv_params )
D12MT_ENTRY( d12mt_unix_list_execute_indirect, igx_d12mt_op_list_execute_indirect, d12mt_list_execute_indirect_params )
D12MT_ENTRY( d12mt_unix_list_set_graphics_root_uav, igx_d12mt_op_list_set_graphics_root_uav, d12mt_list_root_cbv_params )
D12MT_ENTRY( d12mt_unix_list_set_compute_root_uav, igx_d12mt_op_list_set_compute_root_uav, d12mt_list_root_cbv_params )
D12MT_ENTRY( d12mt_unix_list_resolve_subresource, igx_d12mt_op_list_resolve_subresource, d12mt_list_resolve_subresource_params )

D12MT_ENTRY( d12mt_unix_sparse_available, igx_d12mt_op_sparse_available, d12mt_sparse_available_params )
D12MT_ENTRY( d12mt_unix_sparse_create, igx_d12mt_op_sparse_create, d12mt_sparse_create_params )
D12MT_ENTRY( d12mt_unix_sparse_update, igx_d12mt_op_sparse_update, d12mt_sparse_mapping_params )
D12MT_ENTRY( d12mt_unix_sparse_copy, igx_d12mt_op_sparse_copy, d12mt_sparse_mapping_params )
D12MT_ENTRY( d12mt_unix_sparse_tiling, igx_d12mt_op_sparse_tiling, d12mt_sparse_tiling_params )

D12MT_ENTRY( d12mt_unix_list_fe_meta_available, igx_d12mt_op_list_fe_meta_available, d12mt_list_fe_meta_available_params )

D12MT_ENTRY( d12mt_unix_list_fe_occlusion_predicate, igx_d12mt_op_list_fe_occlusion_predicate, d12mt_list_fe_occlusion_predicate_params )

D12MT_ENTRY( d12mt_unix_list_fe_meta_copy_buffer, igx_d12mt_op_list_fe_meta_copy_buffer, d12mt_list_fe_meta_copy_buffer_params )

D12MT_ENTRY( d12mt_unix_list_fe_meta_copy_texture, igx_d12mt_op_list_fe_meta_copy_texture, d12mt_list_fe_meta_copy_texture_params )
D12MT_ENTRY( d12mt_unix_list_fe_occlusion_count, igx_d12mt_op_list_fe_occlusion_count, d12mt_list_fe_occlusion_predicate_params )
D12MT_ENTRY( d12mt_unix_list_fe_so_statistics, igx_d12mt_op_list_fe_so_statistics, d12mt_list_fe_occlusion_predicate_params )
D12MT_ENTRY( d12mt_unix_list_fe_so_overflow, igx_d12mt_op_list_fe_so_overflow, d12mt_list_fe_so_overflow_params )
D12MT_ENTRY( d12mt_unix_list_fe_meta_dispatch, igx_d12mt_op_list_fe_meta_dispatch, d12mt_list_fe_meta_dispatch_params )
D12MT_ENTRY( d12mt_unix_queue_get_clock_calibration, igx_d12mt_op_queue_get_clock_calibration, d12mt_queue_get_clock_calibration_params )
D12MT_ENTRY( d12mt_unix_device_get_custom_heap_properties, igx_d12mt_op_device_get_custom_heap_properties, d12mt_device_get_custom_heap_properties_params )

D12MT_ENTRY( d12mt_unix_list_barrier, igx_d12mt_op_list_barrier, d12mt_list_barrier_params )

D12MT_ENTRY( d12mt_unix_device_create_reserved_resource, igx_d12mt_op_device_create_reserved_resource, d12mt_create_reserved_resource_params )
D12MT_ENTRY( d12mt_unix_device_get_resource_tiling, igx_d12mt_op_device_get_resource_tiling, d12mt_get_resource_tiling_params )
D12MT_ENTRY( d12mt_unix_queue_update_tile_mappings, igx_d12mt_op_queue_update_tile_mappings, d12mt_update_tile_mappings_params )
D12MT_ENTRY( d12mt_unix_queue_copy_tile_mappings, igx_d12mt_op_queue_copy_tile_mappings, d12mt_copy_tile_mappings_params )
D12MT_ENTRY( d12mt_unix_list_copy_tiles, igx_d12mt_op_list_copy_tiles, d12mt_list_copy_tiles_params )
D12MT_ENTRY( d12mt_unix_swapchain_display, igx_d12mt_op_swapchain_display, d12mt_swapchain_display_params )
D12MT_ENTRY( d12mt_unix_device_open_shared_surface, igx_d12mt_op_device_open_shared_surface, d12mt_open_shared_surface_params )

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    d12mt_unix_init,
    d12mt_unix_create_device,
    d12mt_unix_check_feature_support,
    d12mt_unix_create_command_queue,
    d12mt_unix_release,
    d12mt_unix_create_command_allocator,
    d12mt_unix_create_command_list,
    d12mt_unix_create_fence,
    d12mt_unix_create_root_signature,
    d12mt_unix_create_pipeline_state,
    d12mt_unix_create_committed_resource,
    d12mt_unix_create_descriptor_heap,
    d12mt_unix_create_rtv,
    d12mt_unix_get_copyable_footprints,
    d12mt_unix_execute_command_lists,
    d12mt_unix_queue_signal,
    d12mt_unix_fence_get_completed_value,
    d12mt_unix_fence_wait,
    d12mt_unix_resource_map,
    d12mt_unix_resource_unmap,
    d12mt_unix_resource_get_gpu_va,
    d12mt_unix_resource_get_desc,
    d12mt_unix_allocator_reset,
    d12mt_unix_list_reset,
    d12mt_unix_list_close,
    d12mt_unix_list_set_pipeline_state,
    d12mt_unix_list_set_graphics_root_signature,
    d12mt_unix_list_set_graphics_root_32bit_constants,
    d12mt_unix_list_set_graphics_root_cbv,
    d12mt_unix_list_om_set_render_targets,
    d12mt_unix_list_rs_set_viewports,
    d12mt_unix_list_rs_set_scissor_rects,
    d12mt_unix_list_clear_render_target_view,
    d12mt_unix_list_ia_set_primitive_topology,
    d12mt_unix_list_ia_set_vertex_buffers,
    d12mt_unix_list_ia_set_index_buffer,
    d12mt_unix_list_draw_instanced,
    d12mt_unix_list_draw_indexed_instanced,
    d12mt_unix_list_resource_barrier,
    d12mt_unix_list_copy_texture_region,
    d12mt_unix_serialize_root_signature,
    d12mt_unix_abi_version,
    d12mt_unix_swapchain_create,
    d12mt_unix_swapchain_get_buffer,
    d12mt_unix_swapchain_get_current_index,
    d12mt_unix_swapchain_present,
    d12mt_unix_swapchain_resize,
    d12mt_unix_swapchain_destroy,
    d12mt_unix_create_srv,
    d12mt_unix_create_uav,
    d12mt_unix_create_cbv,
    d12mt_unix_create_dsv,
    d12mt_unix_create_sampler,
    d12mt_unix_list_dispatch,
    d12mt_unix_list_copy_buffer_region,
    d12mt_unix_list_clear_depth_stencil_view,
    d12mt_unix_list_set_descriptor_heaps,
    d12mt_unix_list_set_graphics_root_descriptor_table,
    d12mt_unix_list_set_compute_root_descriptor_table,
    d12mt_unix_list_set_compute_root_signature,
    d12mt_unix_list_set_compute_root_32bit_constants,
    d12mt_unix_list_om_set_stencil_ref,
    d12mt_unix_descriptor_heap_get_gpu_handle,
    d12mt_unix_device_create_compute_pipeline_state,
    d12mt_unix_device_get_resource_allocation_info,
    d12mt_unix_device_create_heap,
    d12mt_unix_device_create_placed_resource,
    d12mt_unix_device_copy_descriptors_simple,
    d12mt_unix_device_copy_descriptors,
    d12mt_unix_device_get_adapter_luid,
    d12mt_unix_device_create_command_signature,
    d12mt_unix_device_create_query_heap,
    d12mt_unix_queue_get_timestamp_frequency,
    d12mt_unix_device_create_command_list1,
    d12mt_unix_device_create_pipeline_state_stream,
    d12mt_unix_queue_wait,
    d12mt_unix_list_om_set_blend_factor,
    d12mt_unix_list_clear_uav_uint,
    d12mt_unix_list_clear_uav_float,
    d12mt_unix_list_set_graphics_root_srv,
    d12mt_unix_list_set_compute_root_srv,
    d12mt_unix_list_set_compute_root_cbv,
    d12mt_unix_list_execute_indirect,
    d12mt_unix_list_set_graphics_root_uav,
    d12mt_unix_list_set_compute_root_uav,
    d12mt_unix_list_resolve_subresource,
    d12mt_unix_pipeline_state_get_cached_blob,
    d12mt_unix_list_begin_query,
    d12mt_unix_list_end_query,
    d12mt_unix_list_resolve_query_data,
    d12mt_unix_list_set_predication,
    d12mt_unix_list_resolve_subresource_region,
    d12mt_unix_list_execute_bundle,
    d12mt_unix_list_dispatch_mesh,
    d12mt_unix_list_clear_state,
    d12mt_unix_list_om_set_depth_bounds,
    d12mt_unix_list_write_buffer_immediate,
    d12mt_unix_list_begin_render_pass,
    d12mt_unix_list_end_render_pass,
    d12mt_unix_swapchain_latency_set,
    d12mt_unix_swapchain_latency_wait,
    d12mt_unix_swapchain_latency_cancel,
    d12mt_unix_fence_export_archive,
    d12mt_unix_fence_import_archive,
    d12mt_unix_resource_get_heap_properties,
    d12mt_unix_fence_signal,
    d12mt_unix_device_get_resource_allocation_info1,
    d12mt_unix_list_so_set_targets,
    d12mt_unix_device_get_removed_reason,
    d12mt_unix_sparse_available,
    d12mt_unix_sparse_create,
    d12mt_unix_sparse_update,
    d12mt_unix_sparse_copy,
    d12mt_unix_sparse_tiling,
    d12mt_unix_list_copy_resource,
    d12mt_unix_list_fe_meta_available,
    d12mt_unix_list_fe_occlusion_predicate,
    d12mt_unix_list_fe_meta_copy_buffer,
    d12mt_unix_list_fe_meta_copy_texture,
    d12mt_unix_list_fe_occlusion_count,
    d12mt_unix_list_fe_so_statistics,
    d12mt_unix_list_fe_so_overflow,
    d12mt_unix_list_fe_meta_dispatch,
    d12mt_unix_queue_get_clock_calibration,
    d12mt_unix_device_get_custom_heap_properties,
    d12mt_unix_resource_write_subresource,
    d12mt_unix_resource_read_subresource,
    d12mt_unix_list_barrier,
    d12mt_unix_device_create_reserved_resource,
    d12mt_unix_device_get_resource_tiling,
    d12mt_unix_queue_update_tile_mappings,
    d12mt_unix_queue_copy_tile_mappings,
    d12mt_unix_list_copy_tiles,
    d12mt_unix_swapchain_display,
    d12mt_unix_device_open_shared_surface,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_funcs) == unix_d12mt_funcs_count );

#ifdef _WIN64
static NTSTATUS wow64_not_converted( void *args )
{
    ERR( "a D3D12 call that carries guest addresses came from a 32-bit program; not converted, refused.\n" );
    return STATUS_NOT_SUPPORTED;
}

const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
    d12mt_unix_init,
    d12mt_unix_create_device,
    d12mt_unix_check_feature_support,
    d12mt_unix_create_command_queue,
    d12mt_unix_release,
    d12mt_unix_create_command_allocator,
    d12mt_unix_create_command_list,
    d12mt_unix_create_fence,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    d12mt_unix_create_descriptor_heap,
    wow64_not_converted ,
    wow64_not_converted ,
    d12mt_unix_execute_command_lists,
    d12mt_unix_queue_signal,
    d12mt_unix_fence_get_completed_value,
    d12mt_unix_fence_wait,
    wow64_not_converted ,
    wow64_not_converted ,
    d12mt_unix_resource_get_gpu_va,
    d12mt_unix_resource_get_desc,
    d12mt_unix_allocator_reset,
    d12mt_unix_list_reset,
    d12mt_unix_list_close,
    d12mt_unix_list_set_pipeline_state,
    d12mt_unix_list_set_graphics_root_signature,
    d12mt_unix_list_set_graphics_root_32bit_constants,
    d12mt_unix_list_set_graphics_root_cbv,
    d12mt_unix_list_om_set_render_targets,
    d12mt_unix_list_rs_set_viewports,
    d12mt_unix_list_rs_set_scissor_rects,
    d12mt_unix_list_clear_render_target_view,
    d12mt_unix_list_ia_set_primitive_topology,
    d12mt_unix_list_ia_set_vertex_buffers,
    d12mt_unix_list_ia_set_index_buffer,
    d12mt_unix_list_draw_instanced,
    d12mt_unix_list_draw_indexed_instanced,
    d12mt_unix_list_resource_barrier,
    d12mt_unix_list_copy_texture_region,
    wow64_not_converted ,
    d12mt_unix_abi_version,
    d12mt_unix_swapchain_create,
    d12mt_unix_swapchain_get_buffer,
    d12mt_unix_swapchain_get_current_index,
    d12mt_unix_swapchain_present,
    d12mt_unix_swapchain_resize,
    d12mt_unix_swapchain_destroy,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    d12mt_unix_list_dispatch,
    d12mt_unix_list_copy_buffer_region,
    d12mt_unix_list_clear_depth_stencil_view,
    d12mt_unix_list_set_descriptor_heaps,
    d12mt_unix_list_set_graphics_root_descriptor_table,
    d12mt_unix_list_set_compute_root_descriptor_table,
    d12mt_unix_list_set_compute_root_signature,
    d12mt_unix_list_set_compute_root_32bit_constants,
    d12mt_unix_list_om_set_stencil_ref,
    d12mt_unix_descriptor_heap_get_gpu_handle,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    d12mt_unix_device_copy_descriptors_simple,
    wow64_not_converted ,
    d12mt_unix_device_get_adapter_luid,
    wow64_not_converted ,
    d12mt_unix_device_create_query_heap,
    d12mt_unix_queue_get_timestamp_frequency,
    d12mt_unix_device_create_command_list1,
    wow64_not_converted ,
    d12mt_unix_queue_wait,
    d12mt_unix_list_om_set_blend_factor,
    wow64_not_converted ,
    wow64_not_converted ,
    d12mt_unix_list_set_graphics_root_srv,
    d12mt_unix_list_set_compute_root_srv,
    d12mt_unix_list_set_compute_root_cbv,
    d12mt_unix_list_execute_indirect,
    d12mt_unix_list_set_graphics_root_uav,
    d12mt_unix_list_set_compute_root_uav,
    d12mt_unix_list_resolve_subresource,
    d12mt_unix_pipeline_state_get_cached_blob,
    d12mt_unix_list_begin_query,
    d12mt_unix_list_end_query,
    d12mt_unix_list_resolve_query_data,
    d12mt_unix_list_set_predication,
    d12mt_unix_list_resolve_subresource_region,
    d12mt_unix_list_execute_bundle,
    d12mt_unix_list_dispatch_mesh,
    d12mt_unix_list_clear_state,
    d12mt_unix_list_om_set_depth_bounds,
    d12mt_unix_list_write_buffer_immediate,
    d12mt_unix_list_begin_render_pass,
    d12mt_unix_list_end_render_pass,
    d12mt_unix_swapchain_latency_set,
    d12mt_unix_swapchain_latency_wait,
    d12mt_unix_swapchain_latency_cancel,
    d12mt_unix_fence_export_archive,
    d12mt_unix_fence_import_archive,
    d12mt_unix_resource_get_heap_properties,
    d12mt_unix_fence_signal,
    wow64_not_converted ,
    d12mt_unix_list_so_set_targets,
    d12mt_unix_device_get_removed_reason,
    d12mt_unix_sparse_available,
    d12mt_unix_sparse_create,
    d12mt_unix_sparse_update,
    d12mt_unix_sparse_copy,
    d12mt_unix_sparse_tiling,
    d12mt_unix_list_copy_resource,
    d12mt_unix_list_fe_meta_available,
    d12mt_unix_list_fe_occlusion_predicate,
    d12mt_unix_list_fe_meta_copy_buffer,
    d12mt_unix_list_fe_meta_copy_texture,
    d12mt_unix_list_fe_occlusion_count,
    d12mt_unix_list_fe_so_statistics,
    d12mt_unix_list_fe_so_overflow,
    d12mt_unix_list_fe_meta_dispatch,
    d12mt_unix_queue_get_clock_calibration,
    d12mt_unix_device_get_custom_heap_properties,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    wow64_not_converted ,
    d12mt_unix_swapchain_display ,
    d12mt_unix_device_open_shared_surface ,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_wow64_funcs) == unix_d12mt_funcs_count );
#endif
