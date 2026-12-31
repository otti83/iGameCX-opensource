#ifndef __WINE_D3D11_FE11_UNIXLIB_H
#define __WINE_D3D11_FE11_UNIXLIB_H

#include <stdint.h>
#include <stddef.h>
#include "igxmt_wire.h"

#ifndef FE11_WIRE_ONLY
#include "wine/unixlib.h"
#endif

#define FE11_ABI_MAGIC   0x46453131u
#define FE11_ABI_VERSION 11u

enum fe11_funcs
{
    unix_fe11_init,
    unix_fe11_create_device,
    unix_fe11_release,
    unix_fe11_device_create_texture2d,
    unix_fe11_device_create_rtv,
    unix_fe11_context_clear_rtv,
    unix_fe11_context_copy_resource,
    unix_fe11_context_flush,
    unix_fe11_context_map,
    unix_fe11_context_unmap,
    unix_fe11_device_create_buffer,
    unix_fe11_device_create_vertex_shader,
    unix_fe11_device_create_pixel_shader,
    unix_fe11_device_create_input_layout,
    unix_fe11_context_om_set_render_targets,
    unix_fe11_context_rs_set_viewports,
    unix_fe11_context_ia_set_input_layout,
    unix_fe11_context_ia_set_vertex_buffers,
    unix_fe11_context_ia_set_primitive_topology,
    unix_fe11_context_vs_set_shader,
    unix_fe11_context_ps_set_shader,
    unix_fe11_context_vs_set_constant_buffers,
    unix_fe11_context_ps_set_constant_buffers,
    unix_fe11_context_draw,
    unix_fe11_device_get_fe_queue,
    unix_fe11_device_get_wrap_device,
    unix_fe11_wrap_create,
    unix_fe11_wrap_acquire,
    unix_fe11_wrap_release,
    unix_fe11_wrap_retarget,
    unix_fe11_device_create_srv,
    unix_fe11_device_create_sampler,
    unix_fe11_device_create_rasterizer,
    unix_fe11_device_create_depth_stencil_state,
    unix_fe11_device_create_blend_state,
    unix_fe11_device_create_dsv,
    unix_fe11_device_check_feature_support,
    unix_fe11_device_check_format_support,
    unix_fe11_device_check_msaa,
    unix_fe11_context_ia_set_index_buffer,
    unix_fe11_context_draw_indexed,
    unix_fe11_context_vs_set_shader_resources,
    unix_fe11_context_ps_set_shader_resources,
    unix_fe11_context_vs_set_samplers,
    unix_fe11_context_ps_set_samplers,
    unix_fe11_context_om_set_blend_state,
    unix_fe11_context_om_set_depth_stencil_state,
    unix_fe11_context_rs_set_state,
    unix_fe11_context_rs_set_scissor_rects,
    unix_fe11_context_update_subresource,
    unix_fe11_context_clear_dsv,
    unix_fe11_context_clear_state,
    unix_fe11_device_create_query,
    unix_fe11_context_begin,
    unix_fe11_context_end,
    unix_fe11_context_get_data,
    unix_fe11_context_copy_subresource,
    unix_fe11_device_create_texture3d,
    unix_fe11_device_create_compute_shader,
    unix_fe11_device_create_geometry_shader,
    unix_fe11_device_create_hull_shader,
    unix_fe11_device_create_domain_shader,
    unix_fe11_device_create_uav,
    unix_fe11_device_create_texture1d,
    unix_fe11_context_gs_set_shader,
    unix_fe11_context_hs_set_shader,
    unix_fe11_context_ds_set_shader,
    unix_fe11_context_cs_set_shader,
    unix_fe11_context_gs_set_shader_resources,
    unix_fe11_context_hs_set_shader_resources,
    unix_fe11_context_ds_set_shader_resources,
    unix_fe11_context_cs_set_shader_resources,
    unix_fe11_context_gs_set_constant_buffers,
    unix_fe11_context_hs_set_constant_buffers,
    unix_fe11_context_ds_set_constant_buffers,
    unix_fe11_context_cs_set_constant_buffers,
    unix_fe11_context_gs_set_samplers,
    unix_fe11_context_hs_set_samplers,
    unix_fe11_context_ds_set_samplers,
    unix_fe11_context_cs_set_samplers,
    unix_fe11_context_cs_set_uavs,
    unix_fe11_context_om_set_rt_uav,
    unix_fe11_context_clear_uav_uint,
    unix_fe11_context_clear_uav_float,
    unix_fe11_context_dispatch,
    unix_fe11_context_dispatch_indirect,
    unix_fe11_context_draw_instanced,
    unix_fe11_context_draw_indexed_instanced,
    unix_fe11_context_draw_auto,
    unix_fe11_context_draw_instanced_indirect,
    unix_fe11_context_draw_indexed_instanced_indirect,
    unix_fe11_context_generate_mips,
    unix_fe11_context_resolve_subresource,
    unix_fe11_context_copy_structure_count,
    unix_fe11_texture2d_get_desc,
    unix_fe11_texture3d_get_desc,
    unix_fe11_texture1d_get_desc,
    unix_fe11_buffer_get_desc,
    unix_fe11_device_set_max_frame_latency,
    unix_fe11_device_get_max_frame_latency,
    unix_fe11_device_create_deferred_context,
    unix_fe11_context_finish_command_list,
    unix_fe11_context_execute_command_list,
    unix_fe11_device_get_removed_reason,
    unix_fe11_device_create_predicate,
    unix_fe11_context_set_predication,
    unix_fe11_device_create_so_shader,
    unix_fe11_context_so_set_targets,
    unix_fe11_shared_surface_transfer,
    unix_fe11_shared_surface_make_texture,
    unix_fe11_shared_surface_bind_lifetime,
    unix_fe11_shared_surface_make_texture_flags,
    unix_fe11_shared_surface_release_keyed,
    unix_fe11_context_clear_view,
    unix_fe11_child_attach,
    unix_fe11_child_addref,
    unix_fe11_child_release,
    unix_fe11_context_get,
    unix_fe11_state_get_desc,
    unix_fe11_device_create_context_state,
    unix_fe11_context_swap_state,
    unix_fe11_context_clear_view_rects,
    unix_fe11_device_create_fence,
    unix_fe11_fence_get_completed,
    unix_fe11_context_fence,
    unix_fe11_create_device_on12,
    unix_fe11_shared_fence,
    unix_fe11_funcs_count
};

#define FE11_MAX_RTV     8
#define FE11_MAX_VP      16
#define FE11_MAX_VB      32
#define FE11_MAX_CB      14
#define FE11_MAX_WRAP    8
#define FE11_MAX_SRV     128
#define FE11_MAX_SAMP    16
#define FE11_MAX_SCISSOR 16
#define FE11_MAX_UAV     8
#define FE11_FEATURE_DATA_MAX 256

#define FE11_STATIC_ASSERT(e) IGXMT_STATIC_ASSERT(e)

#pragma pack(push,8)

struct fe11_init_params
{
    uint32_t magic;
    uint32_t abi_version;
    uint32_t table_count;
    uint32_t hr;
    char     err[184];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_init_params) == 200 );

#define FE11_MAX_FEATURE_LEVELS 16

#define FE11_FL_HAVE_ARRAY 0x1u

struct fe11_create_device_params
{
    uint32_t flags;
    uint32_t requested_count;
    uint32_t requested_flags;
    uint32_t hr;
    uint32_t obtained_fl;
    uint32_t pad;
    uint64_t device;
    uint64_t immediate_context;
    uint32_t requested_fl[FE11_MAX_FEATURE_LEVELS];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_device_params) == 104 );

struct fe11_create_device_on12_params
{
    struct fe11_create_device_params create;
    uint64_t device12;
    uint64_t queue12;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_device_on12_params) == 120 );

struct fe11_release_params
{
    uint64_t object;
    uint32_t refcount;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_release_params) == 16 );

struct fe11_create_texture2d_params
{
    uint64_t device;
    uint32_t width;
    uint32_t height;
    uint32_t mip_levels;
    uint32_t array_size;
    uint32_t format;
    uint32_t sample_count;
    uint32_t sample_quality;
    uint32_t usage;
    uint32_t bind_flags;
    uint32_t cpu_access_flags;
    uint32_t misc_flags;
    uint32_t subresource_count;
    uint32_t hr;
    uint32_t pad;
    uint64_t initial_data_ptr;
    uint64_t texture;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_texture2d_params) == 80 );

struct fe11_create_rtv_params
{
    uint64_t device;
    uint64_t resource;
    uint32_t has_desc;
    uint32_t hr;
    uint64_t rtv;
    uint64_t desc_ptr;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_rtv_params) == 40 );

struct fe11_context_clear_rtv_params
{
    uint64_t context;
    uint64_t rtv;
    float    color[4];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_clear_rtv_params) == 32 );

struct fe11_context_copy_resource_params
{
    uint64_t context;
    uint64_t dst;
    uint64_t src;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_copy_resource_params) == 24 );

struct fe11_context_flush_params
{
    uint64_t context;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_flush_params) == 8 );

struct fe11_context_map_params
{
    uint64_t context;
    uint64_t resource;
    uint32_t subresource;
    uint32_t map_type;
    uint32_t map_flags;
    uint32_t hr;
    uint64_t data_ptr;
    uint32_t row_pitch;
    uint32_t depth_pitch;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_map_params) == 48 );

struct fe11_context_unmap_params
{
    uint64_t context;
    uint64_t resource;
    uint32_t subresource;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_unmap_params) == 24 );

struct fe11_create_query_params
{
    uint64_t device;
    uint32_t query_type;
    uint32_t misc_flags;
    uint32_t hr;
    uint32_t pad;
    uint64_t query;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_query_params) == 32 );

struct fe11_context_async_params
{
    uint64_t context;
    uint64_t async;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_async_params) == 16 );

struct fe11_context_get_data_params
{
    uint64_t context;
    uint64_t async;
    uint64_t data_ptr;
    uint32_t data_size;
    uint32_t flags;
    uint32_t hr;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_get_data_params) == 40 );

struct fe11_context_copy_subresource_params
{
    uint64_t context;
    uint64_t dst;
    uint64_t src;
    uint32_t dst_subresource;
    uint32_t dst_x;
    uint32_t dst_y;
    uint32_t dst_z;
    uint32_t src_subresource;
    uint32_t has_box;
    uint32_t box_[6];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_copy_subresource_params) == 72 );

struct fe11_create_texture3d_params
{
    uint64_t device;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t mip_levels;
    uint32_t format;
    uint32_t usage;
    uint32_t bind_flags;
    uint32_t cpu_access_flags;
    uint32_t misc_flags;
    uint32_t subresource_count;
    uint32_t hr;
    uint32_t pad;
    uint64_t initial_data_ptr;
    uint64_t texture;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_texture3d_params) == 72 );

struct fe11_create_texture1d_params
{
    uint64_t device;
    uint32_t width;
    uint32_t mip_levels;
    uint32_t array_size;
    uint32_t format;
    uint32_t usage;
    uint32_t bind_flags;
    uint32_t cpu_access_flags;
    uint32_t misc_flags;
    uint32_t subresource_count;
    uint32_t hr;
    uint64_t initial_data_ptr;
    uint64_t texture;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_texture1d_params) == 64 );

struct fe11_set_uavs_params
{
    uint64_t context;
    uint32_t start_slot;
    uint32_t num;
    uint64_t uavs[FE11_MAX_UAV];
    uint32_t initial_counts[FE11_MAX_UAV];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_set_uavs_params) == 16 + FE11_MAX_UAV * 8 + FE11_MAX_UAV * 4 );

struct fe11_om_set_rt_uav_params
{
    uint64_t context;
    uint32_t num_rtvs;
    uint32_t uav_start;
    uint32_t num_uavs;
    uint32_t pad;
    uint64_t rtvs[FE11_MAX_RTV];
    uint64_t dsv;
    uint64_t uavs[FE11_MAX_UAV];
    uint32_t initial_counts[FE11_MAX_UAV];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_om_set_rt_uav_params) == 24 + FE11_MAX_RTV * 8 + 8 + FE11_MAX_UAV * 8 + FE11_MAX_UAV * 4 );

struct fe11_clear_uav_params
{
    uint64_t context;
    uint64_t uav;
    uint32_t values[4];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_clear_uav_params) == 32 );

struct fe11_dispatch_params
{
    uint64_t context;
    uint32_t x, y, z;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_dispatch_params) == 24 );

struct fe11_indirect_params
{
    uint64_t context;
    uint64_t buffer;
    uint32_t offset;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_indirect_params) == 24 );

struct fe11_draw_instanced_params
{
    uint64_t context;
    uint32_t vertex_count_per_instance;
    uint32_t instance_count;
    uint32_t start_vertex;
    uint32_t start_instance;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_draw_instanced_params) == 24 );

struct fe11_draw_indexed_instanced_params
{
    uint64_t context;
    uint32_t index_count_per_instance;
    uint32_t instance_count;
    uint32_t start_index;
    int32_t  base_vertex;
    uint32_t start_instance;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_draw_indexed_instanced_params) == 32 );

struct fe11_generate_mips_params
{
    uint64_t context;
    uint64_t srv;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_generate_mips_params) == 16 );

struct fe11_resolve_params
{
    uint64_t context;
    uint64_t dst;
    uint64_t src;
    uint32_t dst_subresource;
    uint32_t src_subresource;
    uint32_t format;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_resolve_params) == 40 );

struct fe11_copy_structure_count_params
{
    uint64_t context;
    uint64_t dst_buffer;
    uint64_t uav;
    uint32_t dst_offset;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_copy_structure_count_params) == 32 );

struct fe11_get_desc_params
{
    uint64_t resource;
    uint64_t desc_ptr;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_get_desc_params) == 16 );

struct fe11_create_buffer_params
{
    uint64_t device;
    uint32_t byte_width;
    uint32_t usage;
    uint32_t bind_flags;
    uint32_t cpu_access_flags;
    uint32_t misc_flags;
    uint32_t struct_byte_stride;
    uint32_t has_initial_data;
    uint32_t pad0;
    uint64_t initial_data_ptr;
    uint64_t initial_data_size;
    uint32_t hr;
    uint32_t pad1;
    uint64_t buffer;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_buffer_params) == 72 );

struct fe11_create_shader_params
{
    uint64_t device;
    uint64_t bytecode_ptr;
    uint64_t bytecode_size;
    uint32_t hr;
    uint32_t pad;
    uint64_t shader;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_shader_params) == 40 );

#define FE11_MAX_SO_ENTRIES 128
struct fe11_so_decl_entry
{
    uint32_t stream;
    uint32_t semantic_index;
    uint32_t start_component;
    uint32_t component_count;
    uint32_t output_slot;
    uint32_t has_name;
    char semantic_name[32];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_so_decl_entry) == 56 );
struct fe11_create_so_shader_params
{
    uint64_t device;
    uint64_t bytecode_ptr;
    uint64_t bytecode_size;
    uint32_t entry_count;
    uint32_t stride_count;
    uint32_t rasterized_stream;
    uint32_t has_class_linkage;
    uint32_t wants_output;
    uint32_t reserved;
    uint32_t strides[4];
    struct fe11_so_decl_entry entries[FE11_MAX_SO_ENTRIES];
    uint32_t hr;
    uint32_t reserved_out;
    uint64_t shader;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_so_shader_params) == 64 + 56 * FE11_MAX_SO_ENTRIES + 16 );
FE11_STATIC_ASSERT( offsetof(struct fe11_create_so_shader_params, entries) == 64 );
FE11_STATIC_ASSERT( offsetof(struct fe11_create_so_shader_params, hr) == 64 + 56 * FE11_MAX_SO_ENTRIES );
FE11_STATIC_ASSERT( offsetof(struct fe11_create_so_shader_params, shader) == 64 + 56 * FE11_MAX_SO_ENTRIES + 8 );

struct fe11_so_set_targets_params
{
    uint64_t context;
    uint64_t targets[4];
    uint32_t offsets[4];
    uint32_t count;
    uint32_t has_targets;
    uint32_t has_offsets;
    uint32_t accepted;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_so_set_targets_params) == 72 );

struct fe11_create_input_layout_params
{
    uint64_t device;
    uint64_t elements_ptr;
    uint32_t num_elements;
    uint32_t pad;
    uint64_t bytecode_ptr;
    uint64_t bytecode_size;
    uint32_t hr;
    uint32_t pad2;
    uint64_t layout;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_input_layout_params) == 56 );

struct fe11_om_set_render_targets_params
{
    uint64_t context;
    uint32_t num_views;
    uint32_t pad;
    uint64_t rtvs[FE11_MAX_RTV];
    uint64_t dsv;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_om_set_render_targets_params) == 88 );

struct fe11_rs_set_viewports_params
{
    uint64_t context;
    uint32_t num;
    uint32_t pad;
    float    viewports[FE11_MAX_VP * 6];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_rs_set_viewports_params) == 400 );

struct fe11_ia_set_input_layout_params
{
    uint64_t context;
    uint64_t layout;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_ia_set_input_layout_params) == 16 );

struct fe11_ia_set_vertex_buffers_params
{
    uint64_t context;
    uint32_t start_slot;
    uint32_t num;
    uint64_t buffers[FE11_MAX_VB];
    uint32_t strides[FE11_MAX_VB];
    uint32_t offsets[FE11_MAX_VB];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_ia_set_vertex_buffers_params) == 528 );

struct fe11_ia_set_primitive_topology_params
{
    uint64_t context;
    uint32_t topology;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_ia_set_primitive_topology_params) == 16 );

struct fe11_set_shader_params
{
    uint64_t context;
    uint64_t shader;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_set_shader_params) == 16 );

struct fe11_set_constant_buffers_params
{
    uint64_t context;
    uint32_t start_slot;
    uint32_t num;
    uint64_t buffers[FE11_MAX_CB];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_set_constant_buffers_params) == 128 );

struct fe11_draw_params
{
    uint64_t context;
    uint32_t vertex_count;
    uint32_t start_vertex;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_draw_params) == 16 );

struct fe11_get_fe_queue_params
{
    uint64_t device;
    uint32_t hr;
    uint32_t queue_type;
    int32_t  queue_priority;
    uint32_t queue_flags;
    uint32_t queue_node_mask;
    uint32_t pad;
    uint64_t queue;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_get_fe_queue_params) == 40 );

struct fe11_max_frame_latency_params
{
    uint64_t device;
    uint32_t latency;
    uint32_t hr;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_max_frame_latency_params) == 16 );

struct fe11_clear_view_params
{
    uint64_t context;
    uint64_t view;
    float color[4];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_clear_view_params) == 32 );

struct fe11_removed_reason_params
{
    uint64_t device;
    uint32_t hr;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_removed_reason_params) == 16 );

struct fe11_get_wrap_device_params
{
    uint64_t device;
    uint32_t hr;
    uint32_t pad;
    uint64_t wrapdev;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_get_wrap_device_params) == 24 );

struct fe11_wrap_create_params
{
    uint64_t wrapdev;
    uint64_t resource12;
    uint32_t bind_flags;
    uint32_t misc_flags;
    uint32_t cpu_access_flags;
    uint32_t struct_byte_stride;
    uint32_t in_state;
    uint32_t out_state;
    uint32_t hr;
    uint32_t pad;
    uint64_t wrapped11;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_wrap_create_params) == 56 );

struct fe11_wrap_acquire_release_params
{
    uint64_t wrapdev;
    uint32_t count;
    uint32_t hr;
    uint64_t resources[FE11_MAX_WRAP];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_wrap_acquire_release_params) == 80 );

struct fe11_wrap_retarget_params
{
    uint64_t wrapdev;
    uint64_t wrapped11;
    uint64_t new_resource12;
    uint32_t hr;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_wrap_retarget_params) == 32 );

struct fe11_create_view_params
{
    uint64_t device;
    uint64_t resource;
    uint32_t has_desc;
    uint32_t hr;
    uint64_t desc_ptr;
    uint64_t view;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_view_params) == 40 );

struct fe11_create_state_params
{
    uint64_t device;
    uint64_t desc_ptr;
    uint32_t hr;
    uint32_t pad;
    uint64_t state;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_state_params) == 32 );

struct fe11_check_feature_support_params
{
    uint64_t device;
    uint32_t feature;
    uint32_t size;
    uint32_t hr;
    uint32_t pad;
    unsigned char data[FE11_FEATURE_DATA_MAX];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_check_feature_support_params) == 24 + FE11_FEATURE_DATA_MAX );

struct fe11_check_format_support_params
{
    uint64_t device;
    uint32_t format;
    uint32_t support;
    uint32_t hr;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_check_format_support_params) == 24 );

struct fe11_check_msaa_params
{
    uint64_t device;
    uint32_t format;
    uint32_t sample_count;
    uint32_t quality_levels;
    uint32_t hr;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_check_msaa_params) == 24 );

struct fe11_ia_set_index_buffer_params
{
    uint64_t context;
    uint64_t buffer;
    uint32_t format;
    uint32_t offset;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_ia_set_index_buffer_params) == 24 );

struct fe11_draw_indexed_params
{
    uint64_t context;
    uint32_t index_count;
    uint32_t start_index;
    int32_t  base_vertex;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_draw_indexed_params) == 24 );

struct fe11_set_shader_resources_params
{
    uint64_t context;
    uint32_t start_slot;
    uint32_t num;
    uint64_t srvs[FE11_MAX_SRV];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_set_shader_resources_params) == 16 + FE11_MAX_SRV * 8 );

struct fe11_set_samplers_params
{
    uint64_t context;
    uint32_t start_slot;
    uint32_t num;
    uint64_t samplers[FE11_MAX_SAMP];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_set_samplers_params) == 16 + FE11_MAX_SAMP * 8 );

struct fe11_om_set_blend_state_params
{
    uint64_t context;
    uint64_t blend;
    float    blend_factor[4];
    uint32_t sample_mask;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_om_set_blend_state_params) == 40 );

struct fe11_om_set_depth_stencil_state_params
{
    uint64_t context;
    uint64_t dss;
    uint32_t stencil_ref;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_om_set_depth_stencil_state_params) == 24 );

struct fe11_rs_set_state_params
{
    uint64_t context;
    uint64_t rs;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_rs_set_state_params) == 16 );

struct fe11_rs_set_scissor_rects_params
{
    uint64_t context;
    uint32_t num;
    uint32_t pad;
    int32_t  rects[FE11_MAX_SCISSOR * 4];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_rs_set_scissor_rects_params) == 16 + FE11_MAX_SCISSOR * 16 );

struct fe11_update_subresource_params
{
    uint64_t context;
    uint64_t resource;
    uint32_t subresource;
    uint32_t has_box;
    uint32_t box[6];
    uint64_t data_ptr;
    uint32_t row_pitch;
    uint32_t depth_pitch;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_update_subresource_params) == 64 );

struct fe11_clear_dsv_params
{
    uint64_t context;
    uint64_t dsv;
    uint32_t clear_flags;
    float    depth;
    uint32_t stencil;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_clear_dsv_params) == 32 );

#pragma pack(pop)

#ifndef FE11_WIRE_ONLY
#define FE11_CALL(func, params) WINE_UNIX_CALL( unix_fe11_ ## func, params )
#endif

struct fe11_create_deferred_context_params
{
    uint64_t device;
    uint32_t flags;
    uint32_t hr;
    uint64_t context;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_deferred_context_params) == 24 );

struct fe11_finish_command_list_params
{
    uint64_t context;
    uint32_t restore;
    uint32_t hr;
    uint64_t list;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_finish_command_list_params) == 24 );

struct fe11_execute_command_list_params
{
    uint64_t context;
    uint64_t list;
    uint32_t restore;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_execute_command_list_params) == 24 );

struct fe11_set_predication_params
{
    uint64_t context;
    uint64_t predicate;
    int32_t value;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_set_predication_params) == 24 );

#define FE11_SHARED_CREATE 1u
#define FE11_SHARED_OPEN   2u
#pragma pack(push,8)
struct fe11_shared_surface_transfer_params
{
    uint64_t device;
    uint64_t lease;
    uint64_t broker_id;
    uint64_t resource;
    uint32_t width;
    uint32_t height;
    uint32_t operation;
    uint32_t hr;
    uint32_t broker_status;
    uint32_t format;
    uint32_t keep_port;
    uint32_t port;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_shared_surface_transfer_params) == 64 );
FE11_STATIC_ASSERT( offsetof(struct fe11_shared_surface_transfer_params, format) == 52 );

struct fe11_shared_surface_make_texture_params
{
    uint64_t device;
    uint64_t resource;
    uint64_t initial_data_ptr;
    uint64_t texture;
    uint64_t ticket;
    uint32_t initial_row_pitch;
    uint32_t initial_slice_pitch;
    uint32_t hr;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_shared_surface_make_texture_params) == 56 );

struct fe11_shared_surface_make_texture_flags_params
{
    uint64_t device;
    uint64_t resource;
    uint64_t initial_data_ptr;
    uint64_t texture;
    uint64_t ticket;
    uint32_t initial_row_pitch;
    uint32_t initial_slice_pitch;
    uint32_t misc_flags;
    uint32_t shared_token;
    uint32_t hr;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_shared_surface_make_texture_flags_params) == 64 );

struct fe11_shared_surface_release_keyed_params
{
    uint64_t device;
    uint64_t texture;
    uint32_t shared_token;
    uint32_t rtv_mask;
    uint32_t hr;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_shared_surface_release_keyed_params) == 32 );

struct fe11_shared_surface_bind_lifetime_params
{
    uint64_t ticket;
    uint64_t owner_process;
    uint64_t server_cookie;
    uint64_t generation;
    uint32_t server_handle;
    uint32_t hr;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_shared_surface_bind_lifetime_params) == 40 );

struct fe11_child_attach_params
{
    uint64_t object;
    uint64_t proxy;
    uint32_t hr;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_child_attach_params) == 24 );

struct fe11_child_addref_params { uint64_t object; };

#define FE11_DEAD_MAX 15
struct fe11_child_release_params
{
    uint64_t object;
    uint32_t dead_count;
    uint32_t pad;
    uint64_t dead[FE11_DEAD_MAX];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_child_release_params) == 136 );

enum fe11_get_what
{
    FE11_GET_SHADER_RESOURCES,
    FE11_GET_SAMPLERS,
    FE11_GET_CONSTANT_BUFFERS,
    FE11_GET_SHADER,
    FE11_GET_CS_UAVS,
    FE11_GET_INPUT_LAYOUT,
    FE11_GET_VERTEX_BUFFERS,
    FE11_GET_INDEX_BUFFER,
    FE11_GET_TOPOLOGY,
    FE11_GET_RENDER_TARGETS,
    FE11_GET_BLEND_STATE,
    FE11_GET_DEPTH_STENCIL_STATE,
    FE11_GET_RASTERIZER_STATE,
    FE11_GET_VIEWPORTS,
    FE11_GET_SCISSOR_RECTS,
    FE11_GET_SO_TARGETS,
    FE11_GET_PREDICATION,
};
enum fe11_stage { FE11_STAGE_VS, FE11_STAGE_PS, FE11_STAGE_GS, FE11_STAGE_HS, FE11_STAGE_DS, FE11_STAGE_CS };

struct fe11_context_get_params
{
    uint64_t context;
    uint32_t what;
    uint32_t stage;
    uint32_t start;
    uint32_t num;
    uint32_t num_uavs;
    uint32_t want_dsv;
    uint32_t data[FE11_MAX_VP * 6];
    uint64_t proxy[FE11_MAX_SRV];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_get_params) == 32 + 384 + 1024 );

enum fe11_state_kind { FE11_STATE_SAMPLER, FE11_STATE_RASTERIZER, FE11_STATE_DEPTH_STENCIL, FE11_STATE_BLEND };
struct fe11_state_get_desc_params
{
    uint64_t object;
    uint32_t kind;
    uint32_t pad;
    uint32_t data[84];
};
FE11_STATIC_ASSERT( sizeof(struct fe11_state_get_desc_params) == 352 );

struct fe11_create_context_state_params
{
    uint64_t device;
    uint64_t state;
    uint32_t flags;
    uint32_t sdk_version;
    uint32_t level_count;
    uint32_t want_state;
    uint32_t levels[FE11_MAX_FEATURE_LEVELS];
    uint8_t  iid[16];
    uint32_t chosen;
    uint32_t hr;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_context_state_params) == 120 );

struct fe11_context_swap_state_params
{
    uint64_t context;
    uint64_t state;
    uint64_t previous;
    uint64_t previous_proxy;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_swap_state_params) == 32 );

struct fe11_clear_view_rects_params
{
    uint64_t context;
    uint64_t view;
    float    color[4];
    uint64_t rects_ptr;
    uint32_t num_rects;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_clear_view_rects_params) == 48 );

struct fe11_create_fence_params
{
    uint64_t device;
    uint64_t initial_value;
    uint64_t fence;
    uint32_t flags;
    uint32_t hr;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_create_fence_params) == 32 );

struct fe11_fence_get_completed_params { uint64_t fence, value; };

struct fe11_context_fence_params
{
    uint64_t context;
    uint64_t fence;
    uint64_t value;
    uint32_t wait;
    uint32_t hr;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_context_fence_params) == 32 );

struct fe11_shared_fence_params
{
    uint64_t device;
    uint64_t fence;
    uint64_t backend;
    uint32_t hr;
    uint32_t pad;
};
FE11_STATIC_ASSERT( sizeof(struct fe11_shared_fence_params) == 32 );
#pragma pack(pop)

#endif
