#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"

#include "wine/debug.h"
#include "wine/igamecx_guest_ptr.h"
#include "fe11_unixlib.h"
#include "fe11_unix_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d11);

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

static NTSTATUS fe11_unix_init( void *args )
{
    struct fe11_init_params *params = args;
    uint64_t x18val = 0, tpidrro = 0;
    void *pool;

    params->err[0] = 0;

    if (params->magic != FE11_ABI_MAGIC || params->abi_version != FE11_ABI_VERSION ||
        params->table_count != unix_fe11_funcs_count)
    {
        ERR( "ABI handshake mismatch: magic %#x/%#x version %u/%u table %u/%u\n",
             params->magic, FE11_ABI_MAGIC, params->abi_version, FE11_ABI_VERSION,
             params->table_count, (unsigned int)unix_fe11_funcs_count );
        snprintf( params->err, sizeof(params->err),
                  "ABI handshake mismatch (PE magic %#x ver %u table %u, unix ver %u table %u)",
                  params->magic, params->abi_version, params->table_count,
                  FE11_ABI_VERSION, (unsigned int)unix_fe11_funcs_count );
        params->hr = 0x80004005;
        return STATUS_SUCCESS;
    }

#if defined(__aarch64__)
    __asm__ volatile( "mov %0, x18" : "=r"(x18val) );
    __asm__ volatile( "mrs %0, tpidrro_el0" : "=r"(tpidrro) );
#endif
    fprintf( stderr, "[iGameCX d3d11.so] init: x18=%#llx tpidrro_el0=%#llx\n",
             (unsigned long long)x18val, (unsigned long long)tpidrro );

    pool = objc_autoreleasePoolPush();
    params->hr = igx_fe11_native_load( params->err, sizeof(params->err) );
    objc_autoreleasePoolPop( pool );

    fprintf( stderr, "[iGameCX d3d11.so] init: native load hr=%#x %s\n",
             params->hr, params->err[0] ? params->err : "(ok)" );
    return STATUS_SUCCESS;
}

static void fe11_close_shared_handle( uint32_t handle )
{
    NTSTATUS status = NtClose( (HANDLE)(ULONG_PTR)handle );
    if (status) ERR( "shared texture finalizer NtClose(%#x) failed %#lx.\n",
                     handle, (long)status );
}

static void fe11_drain_shared_after_call(void)
{
    static __thread int draining;
    TEB *teb;
    if (!igx_fe11_shared_releases_waiting()) return;
    if (draining || !(teb = NtCurrentTeb())) return;
    draining = 1;
    igx_fe11_drain_shared_releases( (uint64_t)(uintptr_t)teb->ClientId.UniqueProcess,
                                    fe11_close_shared_handle );
    draining = 0;
}

#define FE11_ENTRY( name, op, type )                      \
    static NTSTATUS name( void *args )                    \
    {                                                     \
        void *pool = objc_autoreleasePoolPush();          \
        op( (struct type *)args );                        \
        objc_autoreleasePoolPop( pool );                  \
        fe11_drain_shared_after_call();                   \
        return STATUS_SUCCESS;                            \
    }

FE11_ENTRY( fe11_unix_create_device, igx_fe11_op_create_device, fe11_create_device_params )
FE11_ENTRY( fe11_unix_create_device_on12, igx_fe11_op_create_device_on12, fe11_create_device_on12_params )
FE11_ENTRY( fe11_unix_release, igx_fe11_op_release, fe11_release_params )
FE11_ENTRY( fe11_unix_device_create_texture2d, igx_fe11_op_device_create_texture2d, fe11_create_texture2d_params )
FE11_ENTRY( fe11_unix_device_create_rtv, igx_fe11_op_device_create_rtv, fe11_create_rtv_params )
FE11_ENTRY( fe11_unix_context_clear_rtv, igx_fe11_op_context_clear_rtv, fe11_context_clear_rtv_params )
FE11_ENTRY( fe11_unix_context_copy_resource, igx_fe11_op_context_copy_resource, fe11_context_copy_resource_params )
FE11_ENTRY( fe11_unix_context_flush, igx_fe11_op_context_flush, fe11_context_flush_params )
FE11_ENTRY( fe11_unix_context_map, igx_fe11_op_context_map, fe11_context_map_params )
FE11_ENTRY( fe11_unix_context_unmap, igx_fe11_op_context_unmap, fe11_context_unmap_params )
FE11_ENTRY( fe11_unix_device_create_buffer, igx_fe11_op_device_create_buffer, fe11_create_buffer_params )
FE11_ENTRY( fe11_unix_device_create_vertex_shader, igx_fe11_op_device_create_vertex_shader, fe11_create_shader_params )
FE11_ENTRY( fe11_unix_device_create_pixel_shader, igx_fe11_op_device_create_pixel_shader, fe11_create_shader_params )
FE11_ENTRY( fe11_unix_device_create_input_layout, igx_fe11_op_device_create_input_layout, fe11_create_input_layout_params )
FE11_ENTRY( fe11_unix_context_om_set_render_targets, igx_fe11_op_context_om_set_render_targets, fe11_om_set_render_targets_params )
FE11_ENTRY( fe11_unix_context_rs_set_viewports, igx_fe11_op_context_rs_set_viewports, fe11_rs_set_viewports_params )
FE11_ENTRY( fe11_unix_context_ia_set_input_layout, igx_fe11_op_context_ia_set_input_layout, fe11_ia_set_input_layout_params )
FE11_ENTRY( fe11_unix_context_ia_set_vertex_buffers, igx_fe11_op_context_ia_set_vertex_buffers, fe11_ia_set_vertex_buffers_params )
FE11_ENTRY( fe11_unix_context_ia_set_primitive_topology, igx_fe11_op_context_ia_set_primitive_topology, fe11_ia_set_primitive_topology_params )
FE11_ENTRY( fe11_unix_context_vs_set_shader, igx_fe11_op_context_vs_set_shader, fe11_set_shader_params )
FE11_ENTRY( fe11_unix_context_ps_set_shader, igx_fe11_op_context_ps_set_shader, fe11_set_shader_params )
FE11_ENTRY( fe11_unix_context_vs_set_constant_buffers, igx_fe11_op_context_vs_set_constant_buffers, fe11_set_constant_buffers_params )
FE11_ENTRY( fe11_unix_context_ps_set_constant_buffers, igx_fe11_op_context_ps_set_constant_buffers, fe11_set_constant_buffers_params )
FE11_ENTRY( fe11_unix_context_draw, igx_fe11_op_context_draw, fe11_draw_params )
FE11_ENTRY( fe11_unix_device_get_fe_queue, igx_fe11_op_device_get_fe_queue, fe11_get_fe_queue_params )
FE11_ENTRY( fe11_unix_device_set_max_frame_latency, igx_fe11_op_device_set_max_frame_latency, fe11_max_frame_latency_params )
FE11_ENTRY( fe11_unix_device_get_max_frame_latency, igx_fe11_op_device_get_max_frame_latency, fe11_max_frame_latency_params )
FE11_ENTRY( fe11_unix_device_get_removed_reason, igx_fe11_op_device_get_removed_reason, fe11_removed_reason_params )
FE11_ENTRY( fe11_unix_device_get_wrap_device, igx_fe11_op_device_get_wrap_device, fe11_get_wrap_device_params )
FE11_ENTRY( fe11_unix_wrap_create, igx_fe11_op_wrap_create, fe11_wrap_create_params )
FE11_ENTRY( fe11_unix_wrap_acquire, igx_fe11_op_wrap_acquire, fe11_wrap_acquire_release_params )
FE11_ENTRY( fe11_unix_wrap_release, igx_fe11_op_wrap_release, fe11_wrap_acquire_release_params )
FE11_ENTRY( fe11_unix_wrap_retarget, igx_fe11_op_wrap_retarget, fe11_wrap_retarget_params )
FE11_ENTRY( fe11_unix_device_create_srv, igx_fe11_op_device_create_srv, fe11_create_view_params )
FE11_ENTRY( fe11_unix_device_create_sampler, igx_fe11_op_device_create_sampler, fe11_create_state_params )
FE11_ENTRY( fe11_unix_device_create_rasterizer, igx_fe11_op_device_create_rasterizer, fe11_create_state_params )
FE11_ENTRY( fe11_unix_device_create_depth_stencil_state, igx_fe11_op_device_create_depth_stencil_state, fe11_create_state_params )
FE11_ENTRY( fe11_unix_device_create_blend_state, igx_fe11_op_device_create_blend_state, fe11_create_state_params )
FE11_ENTRY( fe11_unix_device_create_dsv, igx_fe11_op_device_create_dsv, fe11_create_view_params )
FE11_ENTRY( fe11_unix_device_check_feature_support, igx_fe11_op_device_check_feature_support, fe11_check_feature_support_params )
FE11_ENTRY( fe11_unix_device_check_format_support, igx_fe11_op_device_check_format_support, fe11_check_format_support_params )
FE11_ENTRY( fe11_unix_device_check_msaa, igx_fe11_op_device_check_msaa, fe11_check_msaa_params )
FE11_ENTRY( fe11_unix_context_ia_set_index_buffer, igx_fe11_op_context_ia_set_index_buffer, fe11_ia_set_index_buffer_params )
FE11_ENTRY( fe11_unix_context_draw_indexed, igx_fe11_op_context_draw_indexed, fe11_draw_indexed_params )
FE11_ENTRY( fe11_unix_context_vs_set_shader_resources, igx_fe11_op_context_vs_set_shader_resources, fe11_set_shader_resources_params )
FE11_ENTRY( fe11_unix_context_ps_set_shader_resources, igx_fe11_op_context_ps_set_shader_resources, fe11_set_shader_resources_params )
FE11_ENTRY( fe11_unix_context_vs_set_samplers, igx_fe11_op_context_vs_set_samplers, fe11_set_samplers_params )
FE11_ENTRY( fe11_unix_context_ps_set_samplers, igx_fe11_op_context_ps_set_samplers, fe11_set_samplers_params )
FE11_ENTRY( fe11_unix_context_om_set_blend_state, igx_fe11_op_context_om_set_blend_state, fe11_om_set_blend_state_params )
FE11_ENTRY( fe11_unix_context_om_set_depth_stencil_state, igx_fe11_op_context_om_set_depth_stencil_state, fe11_om_set_depth_stencil_state_params )
FE11_ENTRY( fe11_unix_context_rs_set_state, igx_fe11_op_context_rs_set_state, fe11_rs_set_state_params )
FE11_ENTRY( fe11_unix_context_rs_set_scissor_rects, igx_fe11_op_context_rs_set_scissor_rects, fe11_rs_set_scissor_rects_params )
FE11_ENTRY( fe11_unix_context_update_subresource, igx_fe11_op_context_update_subresource, fe11_update_subresource_params )
FE11_ENTRY( fe11_unix_context_clear_dsv, igx_fe11_op_context_clear_dsv, fe11_clear_dsv_params )
FE11_ENTRY( fe11_unix_context_clear_state, igx_fe11_op_context_clear_state, fe11_context_flush_params )
FE11_ENTRY( fe11_unix_device_create_query, igx_fe11_op_device_create_query, fe11_create_query_params )
FE11_ENTRY( fe11_unix_device_create_predicate, igx_fe11_op_device_create_predicate, fe11_create_query_params )
FE11_ENTRY( fe11_unix_context_set_predication, igx_fe11_op_context_set_predication, fe11_set_predication_params )
FE11_ENTRY( fe11_unix_device_create_deferred_context, igx_fe11_op_device_create_deferred_context, fe11_create_deferred_context_params )
FE11_ENTRY( fe11_unix_context_finish_command_list, igx_fe11_op_context_finish_command_list, fe11_finish_command_list_params )
FE11_ENTRY( fe11_unix_context_execute_command_list, igx_fe11_op_context_execute_command_list, fe11_execute_command_list_params )
FE11_ENTRY( fe11_unix_context_begin, igx_fe11_op_context_begin, fe11_context_async_params )
FE11_ENTRY( fe11_unix_context_end, igx_fe11_op_context_end, fe11_context_async_params )
FE11_ENTRY( fe11_unix_context_get_data, igx_fe11_op_context_get_data, fe11_context_get_data_params )
FE11_ENTRY( fe11_unix_context_copy_subresource, igx_fe11_op_context_copy_subresource, fe11_context_copy_subresource_params )
FE11_ENTRY( fe11_unix_device_create_texture3d, igx_fe11_op_device_create_texture3d, fe11_create_texture3d_params )
FE11_ENTRY( fe11_unix_device_create_compute_shader, igx_fe11_op_device_create_compute_shader, fe11_create_shader_params )
FE11_ENTRY( fe11_unix_device_create_geometry_shader, igx_fe11_op_device_create_geometry_shader, fe11_create_shader_params )
FE11_ENTRY( fe11_unix_device_create_so_shader, igx_fe11_op_device_create_so_shader, fe11_create_so_shader_params )
FE11_ENTRY( fe11_unix_context_so_set_targets, igx_fe11_op_context_so_set_targets, fe11_so_set_targets_params )
FE11_ENTRY( fe11_unix_shared_surface_transfer, igx_fe11_op_shared_surface_transfer, fe11_shared_surface_transfer_params )
FE11_ENTRY( fe11_unix_shared_surface_make_texture, igx_fe11_op_shared_surface_make_texture, fe11_shared_surface_make_texture_params )
FE11_ENTRY( fe11_unix_shared_surface_make_texture_flags, igx_fe11_op_shared_surface_make_texture_flags, fe11_shared_surface_make_texture_flags_params )
FE11_ENTRY( fe11_unix_shared_surface_release_keyed, igx_fe11_op_shared_surface_release_keyed, fe11_shared_surface_release_keyed_params )

static NTSTATUS fe11_unix_shared_surface_bind_lifetime( void *args )
{
    struct fe11_shared_surface_bind_lifetime_params *params = args;
    TEB *teb = NtCurrentTeb();
    void *pool = objc_autoreleasePoolPush();
    params->owner_process = teb ? (uint64_t)(uintptr_t)teb->ClientId.UniqueProcess : 0;
    igx_fe11_op_shared_surface_bind_lifetime( params );
    objc_autoreleasePoolPop( pool );
    fe11_drain_shared_after_call();
    return STATUS_SUCCESS;
}
FE11_ENTRY( fe11_unix_device_create_hull_shader, igx_fe11_op_device_create_hull_shader, fe11_create_shader_params )
FE11_ENTRY( fe11_unix_device_create_domain_shader, igx_fe11_op_device_create_domain_shader, fe11_create_shader_params )
FE11_ENTRY( fe11_unix_device_create_uav, igx_fe11_op_device_create_uav, fe11_create_view_params )
FE11_ENTRY( fe11_unix_device_create_texture1d, igx_fe11_op_device_create_texture1d, fe11_create_texture1d_params )
FE11_ENTRY( fe11_unix_context_gs_set_shader, igx_fe11_op_context_gs_set_shader, fe11_set_shader_params )
FE11_ENTRY( fe11_unix_context_hs_set_shader, igx_fe11_op_context_hs_set_shader, fe11_set_shader_params )
FE11_ENTRY( fe11_unix_context_ds_set_shader, igx_fe11_op_context_ds_set_shader, fe11_set_shader_params )
FE11_ENTRY( fe11_unix_context_cs_set_shader, igx_fe11_op_context_cs_set_shader, fe11_set_shader_params )
FE11_ENTRY( fe11_unix_context_gs_set_shader_resources, igx_fe11_op_context_gs_set_shader_resources, fe11_set_shader_resources_params )
FE11_ENTRY( fe11_unix_context_hs_set_shader_resources, igx_fe11_op_context_hs_set_shader_resources, fe11_set_shader_resources_params )
FE11_ENTRY( fe11_unix_context_ds_set_shader_resources, igx_fe11_op_context_ds_set_shader_resources, fe11_set_shader_resources_params )
FE11_ENTRY( fe11_unix_context_cs_set_shader_resources, igx_fe11_op_context_cs_set_shader_resources, fe11_set_shader_resources_params )
FE11_ENTRY( fe11_unix_context_gs_set_constant_buffers, igx_fe11_op_context_gs_set_constant_buffers, fe11_set_constant_buffers_params )
FE11_ENTRY( fe11_unix_context_hs_set_constant_buffers, igx_fe11_op_context_hs_set_constant_buffers, fe11_set_constant_buffers_params )
FE11_ENTRY( fe11_unix_context_ds_set_constant_buffers, igx_fe11_op_context_ds_set_constant_buffers, fe11_set_constant_buffers_params )
FE11_ENTRY( fe11_unix_context_cs_set_constant_buffers, igx_fe11_op_context_cs_set_constant_buffers, fe11_set_constant_buffers_params )
FE11_ENTRY( fe11_unix_context_gs_set_samplers, igx_fe11_op_context_gs_set_samplers, fe11_set_samplers_params )
FE11_ENTRY( fe11_unix_context_hs_set_samplers, igx_fe11_op_context_hs_set_samplers, fe11_set_samplers_params )
FE11_ENTRY( fe11_unix_context_ds_set_samplers, igx_fe11_op_context_ds_set_samplers, fe11_set_samplers_params )
FE11_ENTRY( fe11_unix_context_cs_set_samplers, igx_fe11_op_context_cs_set_samplers, fe11_set_samplers_params )
FE11_ENTRY( fe11_unix_context_cs_set_uavs, igx_fe11_op_context_cs_set_uavs, fe11_set_uavs_params )
FE11_ENTRY( fe11_unix_context_om_set_rt_uav, igx_fe11_op_context_om_set_rt_uav, fe11_om_set_rt_uav_params )
FE11_ENTRY( fe11_unix_context_clear_uav_uint, igx_fe11_op_context_clear_uav_uint, fe11_clear_uav_params )
FE11_ENTRY( fe11_unix_context_clear_uav_float, igx_fe11_op_context_clear_uav_float, fe11_clear_uav_params )
FE11_ENTRY( fe11_unix_context_dispatch, igx_fe11_op_context_dispatch, fe11_dispatch_params )
FE11_ENTRY( fe11_unix_context_dispatch_indirect, igx_fe11_op_context_dispatch_indirect, fe11_indirect_params )
FE11_ENTRY( fe11_unix_context_draw_instanced, igx_fe11_op_context_draw_instanced, fe11_draw_instanced_params )
FE11_ENTRY( fe11_unix_context_draw_indexed_instanced, igx_fe11_op_context_draw_indexed_instanced, fe11_draw_indexed_instanced_params )
FE11_ENTRY( fe11_unix_context_draw_auto, igx_fe11_op_context_draw_auto, fe11_context_flush_params )
FE11_ENTRY( fe11_unix_context_draw_instanced_indirect, igx_fe11_op_context_draw_instanced_indirect, fe11_indirect_params )
FE11_ENTRY( fe11_unix_context_draw_indexed_instanced_indirect, igx_fe11_op_context_draw_indexed_instanced_indirect, fe11_indirect_params )
FE11_ENTRY( fe11_unix_context_generate_mips, igx_fe11_op_context_generate_mips, fe11_generate_mips_params )
FE11_ENTRY( fe11_unix_context_resolve_subresource, igx_fe11_op_context_resolve_subresource, fe11_resolve_params )
FE11_ENTRY( fe11_unix_context_copy_structure_count, igx_fe11_op_context_copy_structure_count, fe11_copy_structure_count_params )
FE11_ENTRY( fe11_unix_context_clear_view, igx_fe11_op_context_clear_view, fe11_clear_view_params )
FE11_ENTRY( fe11_unix_child_attach, igx_fe11_op_child_attach, fe11_child_attach_params )
FE11_ENTRY( fe11_unix_child_addref, igx_fe11_op_child_addref, fe11_child_addref_params )
FE11_ENTRY( fe11_unix_child_release, igx_fe11_op_child_release, fe11_child_release_params )
FE11_ENTRY( fe11_unix_context_get, igx_fe11_op_context_get, fe11_context_get_params )
FE11_ENTRY( fe11_unix_state_get_desc, igx_fe11_op_state_get_desc, fe11_state_get_desc_params )
FE11_ENTRY( fe11_unix_device_create_context_state, igx_fe11_op_device_create_context_state, fe11_create_context_state_params )
FE11_ENTRY( fe11_unix_context_swap_state, igx_fe11_op_context_swap_state, fe11_context_swap_state_params )
FE11_ENTRY( fe11_unix_context_clear_view_rects, igx_fe11_op_context_clear_view_rects, fe11_clear_view_rects_params )
FE11_ENTRY( fe11_unix_device_create_fence, igx_fe11_op_device_create_fence, fe11_create_fence_params )
FE11_ENTRY( fe11_unix_fence_get_completed, igx_fe11_op_fence_get_completed, fe11_fence_get_completed_params )
FE11_ENTRY( fe11_unix_context_fence, igx_fe11_op_context_fence, fe11_context_fence_params )
FE11_ENTRY( fe11_unix_shared_fence, igx_fe11_op_shared_fence, fe11_shared_fence_params )
FE11_ENTRY( fe11_unix_texture2d_get_desc, igx_fe11_op_texture2d_get_desc, fe11_get_desc_params )
FE11_ENTRY( fe11_unix_texture3d_get_desc, igx_fe11_op_texture3d_get_desc, fe11_get_desc_params )
FE11_ENTRY( fe11_unix_texture1d_get_desc, igx_fe11_op_texture1d_get_desc, fe11_get_desc_params )
FE11_ENTRY( fe11_unix_buffer_get_desc, igx_fe11_op_buffer_get_desc, fe11_get_desc_params )

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    fe11_unix_init,
    fe11_unix_create_device,
    fe11_unix_release,
    fe11_unix_device_create_texture2d,
    fe11_unix_device_create_rtv,
    fe11_unix_context_clear_rtv,
    fe11_unix_context_copy_resource,
    fe11_unix_context_flush,
    fe11_unix_context_map,
    fe11_unix_context_unmap,
    fe11_unix_device_create_buffer,
    fe11_unix_device_create_vertex_shader,
    fe11_unix_device_create_pixel_shader,
    fe11_unix_device_create_input_layout,
    fe11_unix_context_om_set_render_targets,
    fe11_unix_context_rs_set_viewports,
    fe11_unix_context_ia_set_input_layout,
    fe11_unix_context_ia_set_vertex_buffers,
    fe11_unix_context_ia_set_primitive_topology,
    fe11_unix_context_vs_set_shader,
    fe11_unix_context_ps_set_shader,
    fe11_unix_context_vs_set_constant_buffers,
    fe11_unix_context_ps_set_constant_buffers,
    fe11_unix_context_draw,
    fe11_unix_device_get_fe_queue,
    fe11_unix_device_get_wrap_device,
    fe11_unix_wrap_create,
    fe11_unix_wrap_acquire,
    fe11_unix_wrap_release,
    fe11_unix_wrap_retarget,
    fe11_unix_device_create_srv,
    fe11_unix_device_create_sampler,
    fe11_unix_device_create_rasterizer,
    fe11_unix_device_create_depth_stencil_state,
    fe11_unix_device_create_blend_state,
    fe11_unix_device_create_dsv,
    fe11_unix_device_check_feature_support,
    fe11_unix_device_check_format_support,
    fe11_unix_device_check_msaa,
    fe11_unix_context_ia_set_index_buffer,
    fe11_unix_context_draw_indexed,
    fe11_unix_context_vs_set_shader_resources,
    fe11_unix_context_ps_set_shader_resources,
    fe11_unix_context_vs_set_samplers,
    fe11_unix_context_ps_set_samplers,
    fe11_unix_context_om_set_blend_state,
    fe11_unix_context_om_set_depth_stencil_state,
    fe11_unix_context_rs_set_state,
    fe11_unix_context_rs_set_scissor_rects,
    fe11_unix_context_update_subresource,
    fe11_unix_context_clear_dsv,
    fe11_unix_context_clear_state,
    fe11_unix_device_create_query,
    fe11_unix_context_begin,
    fe11_unix_context_end,
    fe11_unix_context_get_data,
    fe11_unix_context_copy_subresource,
    fe11_unix_device_create_texture3d,
    fe11_unix_device_create_compute_shader,
    fe11_unix_device_create_geometry_shader,
    fe11_unix_device_create_hull_shader,
    fe11_unix_device_create_domain_shader,
    fe11_unix_device_create_uav,
    fe11_unix_device_create_texture1d,
    fe11_unix_context_gs_set_shader,
    fe11_unix_context_hs_set_shader,
    fe11_unix_context_ds_set_shader,
    fe11_unix_context_cs_set_shader,
    fe11_unix_context_gs_set_shader_resources,
    fe11_unix_context_hs_set_shader_resources,
    fe11_unix_context_ds_set_shader_resources,
    fe11_unix_context_cs_set_shader_resources,
    fe11_unix_context_gs_set_constant_buffers,
    fe11_unix_context_hs_set_constant_buffers,
    fe11_unix_context_ds_set_constant_buffers,
    fe11_unix_context_cs_set_constant_buffers,
    fe11_unix_context_gs_set_samplers,
    fe11_unix_context_hs_set_samplers,
    fe11_unix_context_ds_set_samplers,
    fe11_unix_context_cs_set_samplers,
    fe11_unix_context_cs_set_uavs,
    fe11_unix_context_om_set_rt_uav,
    fe11_unix_context_clear_uav_uint,
    fe11_unix_context_clear_uav_float,
    fe11_unix_context_dispatch,
    fe11_unix_context_dispatch_indirect,
    fe11_unix_context_draw_instanced,
    fe11_unix_context_draw_indexed_instanced,
    fe11_unix_context_draw_auto,
    fe11_unix_context_draw_instanced_indirect,
    fe11_unix_context_draw_indexed_instanced_indirect,
    fe11_unix_context_generate_mips,
    fe11_unix_context_resolve_subresource,
    fe11_unix_context_copy_structure_count,
    fe11_unix_texture2d_get_desc,
    fe11_unix_texture3d_get_desc,
    fe11_unix_texture1d_get_desc,
    fe11_unix_buffer_get_desc,
    fe11_unix_device_set_max_frame_latency,
    fe11_unix_device_get_max_frame_latency,
    fe11_unix_device_create_deferred_context,
    fe11_unix_context_finish_command_list,
    fe11_unix_context_execute_command_list,
    fe11_unix_device_get_removed_reason,
    fe11_unix_device_create_predicate,
    fe11_unix_context_set_predication,
    fe11_unix_device_create_so_shader,
    fe11_unix_context_so_set_targets,
    fe11_unix_shared_surface_transfer,
    fe11_unix_shared_surface_make_texture,
    fe11_unix_shared_surface_bind_lifetime,
    fe11_unix_shared_surface_make_texture_flags,
    fe11_unix_shared_surface_release_keyed,
    fe11_unix_context_clear_view,
    fe11_unix_child_attach,
    fe11_unix_child_addref,
    fe11_unix_child_release,
    fe11_unix_context_get,
    fe11_unix_state_get_desc,
    fe11_unix_device_create_context_state,
    fe11_unix_context_swap_state,
    fe11_unix_context_clear_view_rects,
    fe11_unix_device_create_fence,
    fe11_unix_fence_get_completed,
    fe11_unix_context_fence,
    fe11_unix_create_device_on12,
    fe11_unix_shared_fence,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_funcs) == unix_fe11_funcs_count );

#ifdef _WIN64
C_ASSERT( sizeof(struct fe11_create_view_params) == 40 && sizeof(struct fe11_context_map_params) % 8 == 0 );

static inline uint64_t guest_ptr( uint64_t ptr )
{
    return (uint64_t)(uintptr_t)igamecx_guest_to_host32( (uint32_t)ptr );
}

struct subresource_data32 { uint32_t mem, row_pitch, slice_pitch; };
struct subresource_data64 { uint64_t mem; uint32_t row_pitch, slice_pitch; };
struct input_element32 { uint32_t name, index, format, slot, offset, slot_class, step; };
struct input_element64 { uint64_t name; uint32_t index, format, slot, offset, slot_class, step; };
C_ASSERT( sizeof(struct subresource_data32) == 12 && sizeof(struct subresource_data64) == 16 );
C_ASSERT( sizeof(struct input_element32) == 28 && sizeof(struct input_element64) == 32 );

#define FE11_WOW64_PTR( name, base, type, field )         \
    static NTSTATUS name( void *args )                    \
    {                                                     \
        struct type *params = args;                       \
        params->field = guest_ptr( params->field );       \
        return base( args );                              \
    }

FE11_WOW64_PTR( wow64_device_create_vertex_shader, fe11_unix_device_create_vertex_shader, fe11_create_shader_params, bytecode_ptr )
FE11_WOW64_PTR( wow64_device_create_pixel_shader, fe11_unix_device_create_pixel_shader, fe11_create_shader_params, bytecode_ptr )
FE11_WOW64_PTR( wow64_device_create_compute_shader, fe11_unix_device_create_compute_shader, fe11_create_shader_params, bytecode_ptr )
FE11_WOW64_PTR( wow64_device_create_geometry_shader, fe11_unix_device_create_geometry_shader, fe11_create_shader_params, bytecode_ptr )
FE11_WOW64_PTR( wow64_device_create_hull_shader, fe11_unix_device_create_hull_shader, fe11_create_shader_params, bytecode_ptr )
FE11_WOW64_PTR( wow64_device_create_domain_shader, fe11_unix_device_create_domain_shader, fe11_create_shader_params, bytecode_ptr )
FE11_WOW64_PTR( wow64_device_create_so_shader, fe11_unix_device_create_so_shader, fe11_create_so_shader_params, bytecode_ptr )
FE11_WOW64_PTR( wow64_device_create_sampler, fe11_unix_device_create_sampler, fe11_create_state_params, desc_ptr )
FE11_WOW64_PTR( wow64_device_create_rasterizer, fe11_unix_device_create_rasterizer, fe11_create_state_params, desc_ptr )
FE11_WOW64_PTR( wow64_device_create_depth_stencil_state, fe11_unix_device_create_depth_stencil_state, fe11_create_state_params, desc_ptr )
FE11_WOW64_PTR( wow64_device_create_blend_state, fe11_unix_device_create_blend_state, fe11_create_state_params, desc_ptr )
FE11_WOW64_PTR( wow64_device_create_srv, fe11_unix_device_create_srv, fe11_create_view_params, desc_ptr )
FE11_WOW64_PTR( wow64_device_create_dsv, fe11_unix_device_create_dsv, fe11_create_view_params, desc_ptr )
FE11_WOW64_PTR( wow64_device_create_uav, fe11_unix_device_create_uav, fe11_create_view_params, desc_ptr )
FE11_WOW64_PTR( wow64_device_create_rtv, fe11_unix_device_create_rtv, fe11_create_rtv_params, desc_ptr )
FE11_WOW64_PTR( wow64_texture2d_get_desc, fe11_unix_texture2d_get_desc, fe11_get_desc_params, desc_ptr )
FE11_WOW64_PTR( wow64_texture3d_get_desc, fe11_unix_texture3d_get_desc, fe11_get_desc_params, desc_ptr )
FE11_WOW64_PTR( wow64_texture1d_get_desc, fe11_unix_texture1d_get_desc, fe11_get_desc_params, desc_ptr )
FE11_WOW64_PTR( wow64_buffer_get_desc, fe11_unix_buffer_get_desc, fe11_get_desc_params, desc_ptr )
FE11_WOW64_PTR( wow64_device_create_buffer, fe11_unix_device_create_buffer, fe11_create_buffer_params, initial_data_ptr )
FE11_WOW64_PTR( wow64_context_update_subresource, fe11_unix_context_update_subresource, fe11_update_subresource_params, data_ptr )
FE11_WOW64_PTR( wow64_context_clear_view_rects, fe11_unix_context_clear_view_rects, fe11_clear_view_rects_params, rects_ptr )
FE11_WOW64_PTR( wow64_context_get_data, fe11_unix_context_get_data, fe11_context_get_data_params, data_ptr )
FE11_WOW64_PTR( wow64_shared_surface_make_texture, fe11_unix_shared_surface_make_texture, fe11_shared_surface_make_texture_params, initial_data_ptr )
FE11_WOW64_PTR( wow64_shared_surface_make_texture_flags, fe11_unix_shared_surface_make_texture_flags, fe11_shared_surface_make_texture_flags_params, initial_data_ptr )

#define FE11_WOW64_TEXTURE( name, base, type )                                                                   \
    static NTSTATUS name( void *args )                                                                           \
    {                                                                                                            \
        struct type *params = args;                                                                              \
        struct subresource_data64 *data = NULL;                                                                  \
        NTSTATUS status;                                                                                         \
        if (params->subresource_count && params->initial_data_ptr &&                                             \
            !(data = guest_subresources( params->initial_data_ptr, params->subresource_count )))                 \
        {                                                                                                        \
            params->hr = 0x8007000e; \
            return STATUS_SUCCESS;                                                                               \
        }                                                                                                        \
        params->initial_data_ptr = (uint64_t)(uintptr_t)data;                                                    \
        status = base( args );                                                                                   \
        free( data );                                                                                            \
        return status;                                                                                           \
    }

static struct subresource_data64 *guest_subresources( uint64_t ptr, uint32_t count )
{
    const struct subresource_data32 *src = igamecx_guest_to_host32( (uint32_t)ptr );
    struct subresource_data64 *dst = calloc( count, sizeof(*dst) );
    uint32_t i;

    for (i = 0; dst && i < count; i++)
    {
        dst[i].mem = guest_ptr( src[i].mem );
        dst[i].row_pitch = src[i].row_pitch;
        dst[i].slice_pitch = src[i].slice_pitch;
    }
    return dst;
}

FE11_WOW64_TEXTURE( wow64_device_create_texture1d, fe11_unix_device_create_texture1d, fe11_create_texture1d_params )
FE11_WOW64_TEXTURE( wow64_device_create_texture2d, fe11_unix_device_create_texture2d, fe11_create_texture2d_params )
FE11_WOW64_TEXTURE( wow64_device_create_texture3d, fe11_unix_device_create_texture3d, fe11_create_texture3d_params )

static NTSTATUS wow64_device_create_input_layout( void *args )
{
    struct fe11_create_input_layout_params *params = args;
    const struct input_element32 *src = igamecx_guest_to_host32( (uint32_t)params->elements_ptr );
    struct input_element64 *dst = NULL;
    NTSTATUS status;
    uint32_t i;

    if (src && !(dst = calloc( params->num_elements ? params->num_elements : 1, sizeof(*dst) )))
    {
        params->hr = 0x8007000e;
        return STATUS_SUCCESS;
    }
    for (i = 0; dst && i < params->num_elements; i++)
    {
        dst[i].name = guest_ptr( src[i].name );
        memcpy( &dst[i].index, &src[i].index, sizeof(*src) - offsetof( struct input_element32, index ) );
    }
    params->elements_ptr = (uint64_t)(uintptr_t)dst;
    params->bytecode_ptr = guest_ptr( params->bytecode_ptr );
    status = fe11_unix_device_create_input_layout( args );
    free( dst );
    return status;
}

static NTSTATUS wow64_create_device( void *args )
{
    struct fe11_create_device_params *params = args;
    NTSTATUS status = fe11_unix_create_device( args );

    if (!status && (int32_t)params->hr >= 0 && params->device) fe11_guest_attach_device( params->device );
    return status;
}

static NTSTATUS wow64_create_device_on12( void *args )
{
    struct fe11_create_device_on12_params *params = args;
    NTSTATUS status = fe11_unix_create_device_on12( args );

    if (!status && (int32_t)params->create.hr >= 0 && params->create.device)
        fe11_guest_attach_device( params->create.device );
    return status;
}

static NTSTATUS wow64_context_map( void *args )
{
    struct fe11_context_map_params *params = args;
    NTSTATUS status = fe11_unix_context_map( args );

    if (!status && (int32_t)params->hr >= 0 && params->data_ptr) fe11_guest_map( params );
    return status;
}

static NTSTATUS wow64_context_unmap( void *args )
{
    fe11_guest_unmap( args );
    return fe11_unix_context_unmap( args );
}

const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
    fe11_unix_init,
    wow64_create_device,
    fe11_unix_release,
    wow64_device_create_texture2d,
    wow64_device_create_rtv,
    fe11_unix_context_clear_rtv,
    fe11_unix_context_copy_resource,
    fe11_unix_context_flush,
    wow64_context_map,
    wow64_context_unmap,
    wow64_device_create_buffer,
    wow64_device_create_vertex_shader,
    wow64_device_create_pixel_shader,
    wow64_device_create_input_layout,
    fe11_unix_context_om_set_render_targets,
    fe11_unix_context_rs_set_viewports,
    fe11_unix_context_ia_set_input_layout,
    fe11_unix_context_ia_set_vertex_buffers,
    fe11_unix_context_ia_set_primitive_topology,
    fe11_unix_context_vs_set_shader,
    fe11_unix_context_ps_set_shader,
    fe11_unix_context_vs_set_constant_buffers,
    fe11_unix_context_ps_set_constant_buffers,
    fe11_unix_context_draw,
    fe11_unix_device_get_fe_queue,
    fe11_unix_device_get_wrap_device,
    fe11_unix_wrap_create,
    fe11_unix_wrap_acquire,
    fe11_unix_wrap_release,
    fe11_unix_wrap_retarget,
    wow64_device_create_srv,
    wow64_device_create_sampler,
    wow64_device_create_rasterizer,
    wow64_device_create_depth_stencil_state,
    wow64_device_create_blend_state,
    wow64_device_create_dsv,
    fe11_unix_device_check_feature_support,
    fe11_unix_device_check_format_support,
    fe11_unix_device_check_msaa,
    fe11_unix_context_ia_set_index_buffer,
    fe11_unix_context_draw_indexed,
    fe11_unix_context_vs_set_shader_resources,
    fe11_unix_context_ps_set_shader_resources,
    fe11_unix_context_vs_set_samplers,
    fe11_unix_context_ps_set_samplers,
    fe11_unix_context_om_set_blend_state,
    fe11_unix_context_om_set_depth_stencil_state,
    fe11_unix_context_rs_set_state,
    fe11_unix_context_rs_set_scissor_rects,
    wow64_context_update_subresource,
    fe11_unix_context_clear_dsv,
    fe11_unix_context_clear_state,
    fe11_unix_device_create_query,
    fe11_unix_context_begin,
    fe11_unix_context_end,
    wow64_context_get_data,
    fe11_unix_context_copy_subresource,
    wow64_device_create_texture3d,
    wow64_device_create_compute_shader,
    wow64_device_create_geometry_shader,
    wow64_device_create_hull_shader,
    wow64_device_create_domain_shader,
    wow64_device_create_uav,
    wow64_device_create_texture1d,
    fe11_unix_context_gs_set_shader,
    fe11_unix_context_hs_set_shader,
    fe11_unix_context_ds_set_shader,
    fe11_unix_context_cs_set_shader,
    fe11_unix_context_gs_set_shader_resources,
    fe11_unix_context_hs_set_shader_resources,
    fe11_unix_context_ds_set_shader_resources,
    fe11_unix_context_cs_set_shader_resources,
    fe11_unix_context_gs_set_constant_buffers,
    fe11_unix_context_hs_set_constant_buffers,
    fe11_unix_context_ds_set_constant_buffers,
    fe11_unix_context_cs_set_constant_buffers,
    fe11_unix_context_gs_set_samplers,
    fe11_unix_context_hs_set_samplers,
    fe11_unix_context_ds_set_samplers,
    fe11_unix_context_cs_set_samplers,
    fe11_unix_context_cs_set_uavs,
    fe11_unix_context_om_set_rt_uav,
    fe11_unix_context_clear_uav_uint,
    fe11_unix_context_clear_uav_float,
    fe11_unix_context_dispatch,
    fe11_unix_context_dispatch_indirect,
    fe11_unix_context_draw_instanced,
    fe11_unix_context_draw_indexed_instanced,
    fe11_unix_context_draw_auto,
    fe11_unix_context_draw_instanced_indirect,
    fe11_unix_context_draw_indexed_instanced_indirect,
    fe11_unix_context_generate_mips,
    fe11_unix_context_resolve_subresource,
    fe11_unix_context_copy_structure_count,
    wow64_texture2d_get_desc,
    wow64_texture3d_get_desc,
    wow64_texture1d_get_desc,
    wow64_buffer_get_desc,
    fe11_unix_device_set_max_frame_latency,
    fe11_unix_device_get_max_frame_latency,
    fe11_unix_device_create_deferred_context,
    fe11_unix_context_finish_command_list,
    fe11_unix_context_execute_command_list,
    fe11_unix_device_get_removed_reason,
    fe11_unix_device_create_predicate,
    fe11_unix_context_set_predication,
    wow64_device_create_so_shader,
    fe11_unix_context_so_set_targets,
    fe11_unix_shared_surface_transfer,
    wow64_shared_surface_make_texture,
    fe11_unix_shared_surface_bind_lifetime,
    wow64_shared_surface_make_texture_flags,
    fe11_unix_shared_surface_release_keyed,
    fe11_unix_context_clear_view,
    fe11_unix_child_attach,
    fe11_unix_child_addref,
    fe11_unix_child_release,
    fe11_unix_context_get,
    fe11_unix_state_get_desc,
    fe11_unix_device_create_context_state,
    fe11_unix_context_swap_state,
    wow64_context_clear_view_rects,
    fe11_unix_device_create_fence,
    fe11_unix_fence_get_completed,
    fe11_unix_context_fence,
    wow64_create_device_on12,
    fe11_unix_shared_fence,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_wow64_funcs) == unix_fe11_funcs_count );
#endif
