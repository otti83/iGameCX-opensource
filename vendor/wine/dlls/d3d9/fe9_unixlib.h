#ifndef __WINE_D3D9_FE9_UNIXLIB_H
#define __WINE_D3D9_FE9_UNIXLIB_H

#include <stdint.h>

#ifndef FE9_WIRE_ONLY
#include "wine/unixlib.h"
#endif

#define FE9_ABI_MAGIC   0x66653900
#define FE9_ABI_VERSION 7

struct fe9_init_params
{
    uint32_t magic;
    uint32_t abi_version;
    uint32_t table_count;
    uint32_t hr;
    char     err[256];
};

struct fe9_create_d3d9_params
{
    uint32_t sdk_version;
    uint32_t hr;
    uint64_t d3d9;
};

struct fe9_release_params
{
    uint64_t handle;
};

struct fe9_display_mode_params
{
    uint64_t d3d9;
    uint32_t adapter;
    uint32_t desktop_width;
    uint32_t desktop_height;
    uint32_t desktop_refresh;
    uint32_t hr;
    uint32_t width;
    uint32_t height;
    uint32_t refresh_rate;
    uint32_t format;
};

struct fe9_create_device_params
{
    uint64_t d3d9;
    uint32_t adapter;
    uint32_t device_type;
    uint32_t behavior_flags;
    uint32_t back_buffer_width;
    uint32_t back_buffer_height;
    uint32_t back_buffer_format;
    uint32_t back_buffer_count;
    uint32_t swap_effect;
    uint32_t windowed;
    uint32_t enable_auto_depth;
    uint32_t auto_depth_format;
    uint32_t presentation_interval;
    uint32_t client_width;
    uint32_t client_height;
    uint32_t hr;
    uint64_t device;
    uint32_t got_width;
    uint32_t got_height;
    char     err[256];
    uint64_t hwnd;
    uint64_t root_hwnd;
    uint32_t pid;
    uint32_t owner_abi;
    uint32_t multisample_type;
    uint32_t multisample_quality;
    uint32_t present_flags;
    uint32_t reserved;
};
#define FE9_DEVICE_OWNER_ABI 0x49475832u

struct fe9_clear_params
{
    uint64_t device;
    uint32_t count;
    uint32_t flags;
    uint32_t color;
    float    z;
    uint32_t stencil;
    uint32_t hr;
};

struct fe9_scene_params
{
    uint64_t device;
    uint32_t hr;
};

struct fe9_present_params
{
    uint64_t device;
    uint32_t hr;
};

#define FE9_MAX_ARGS 6

struct fe9_call_params
{
    uint64_t obj;
    uint64_t args[FE9_MAX_ARGS];
    uint64_t ret;
    uint32_t op;
    uint32_t in_size;
    uint32_t out_size;
    uint32_t hr;
};

struct fe9_adapter_id
{
    uint64_t driver_version;
    uint32_t vendor_id;
    uint32_t device_id;
    uint32_t subsys_id;
    uint32_t revision;
    uint32_t whql_level;
    uint32_t reserved;
    uint8_t  device_identifier[16];
    char     driver[512];
    char     description[512];
    char     device_name[32];
};

struct fe9_buffer_desc
{
    uint32_t format;
    uint32_t type;
    uint32_t usage;
    uint32_t pool;
    uint32_t size;
    uint32_t fvf;
};

struct fe9_lock_info
{
    uint32_t pitch;
    uint32_t rows;
    uint32_t bytes;
    uint32_t slice;
};

enum fe9_res_kind
{
    FE9_RES_VERTEX_BUFFER = 0,
    FE9_RES_INDEX_BUFFER  = 1,
    FE9_RES_SURFACE       = 2,
    FE9_RES_TEXTURE       = 3,
    FE9_RES_CUBE          = 4,
    FE9_RES_VOLUME        = 5,
};

#define FE9_SLOT( face, level )   (((uint32_t)(face) << 16) | ((uint32_t)(level) & 0xffff))
#define FE9_SLOT_LEVEL( slot )    ((uint32_t)(slot) & 0xffff)
#define FE9_SLOT_FACE( slot )     ((uint32_t)(slot) >> 16)

#define FE9_HAS_SRC_RECT   0x1
#define FE9_HAS_DST_RECT   0x2
#define FE9_HAS_DST_POINT  0x4
#define FE9_HAS_FRAME      0x8

struct fe9_present_desc
{
    uint32_t back_buffer_width;
    uint32_t back_buffer_height;
    uint32_t back_buffer_format;
    uint32_t back_buffer_count;
    uint32_t swap_effect;
    uint32_t windowed;
    uint32_t enable_auto_depth;
    uint32_t auto_depth_format;
    uint32_t presentation_interval;
    uint32_t flags;
    uint32_t client_width;
    uint32_t client_height;
    uint32_t multisample_type;
    uint32_t multisample_quality;
};

struct fe9_swapchain_desc
{
    struct fe9_present_desc pp;
    uint64_t hwnd;
    uint64_t root_hwnd;
    uint32_t pid;
    uint32_t reserved;
    uint64_t frame[3];
};

struct fe9_surface_desc
{
    uint32_t format;
    uint32_t type;
    uint32_t usage;
    uint32_t pool;
    uint32_t multisample_type;
    uint32_t multisample_quality;
    uint32_t width;
    uint32_t height;
};

enum fe9_op
{
    FE9_OP_DEV_SET_RENDER_STATE = 1,
    FE9_OP_DEV_GET_RENDER_STATE,
    FE9_OP_DEV_SET_FVF,
    FE9_OP_DEV_GET_FVF,
    FE9_OP_DEV_SET_TEXTURE_STAGE_STATE,
    FE9_OP_DEV_GET_TEXTURE_STAGE_STATE,
    FE9_OP_DEV_SET_SAMPLER_STATE,
    FE9_OP_DEV_GET_SAMPLER_STATE,
    FE9_OP_DEV_DRAW_PRIMITIVE_UP,
    FE9_OP_DEV_SET_TRANSFORM,
    FE9_OP_DEV_GET_TRANSFORM,
    FE9_OP_DEV_MULTIPLY_TRANSFORM,
    FE9_OP_DEV_SET_VIEWPORT,
    FE9_OP_DEV_GET_VIEWPORT,
    FE9_OP_DEV_SET_MATERIAL,
    FE9_OP_DEV_GET_MATERIAL,
    FE9_OP_DEV_SET_LIGHT,
    FE9_OP_DEV_GET_LIGHT,
    FE9_OP_DEV_LIGHT_ENABLE,
    FE9_OP_DEV_GET_LIGHT_ENABLE,
    FE9_OP_DEV_SET_SCISSOR_RECT,
    FE9_OP_DEV_GET_SCISSOR_RECT,
    FE9_OP_DEV_SET_SOFTWARE_VP,
    FE9_OP_DEV_GET_SOFTWARE_VP,
    FE9_OP_DEV_GET_DEVICE_CAPS,
    FE9_OP_DEV_GET_DISPLAY_MODE,
    FE9_OP_DEV_VALIDATE_DEVICE,
    FE9_OP_DEV_SET_CLIP_PLANE,
    FE9_OP_DEV_GET_CLIP_PLANE,
    FE9_OP_DEV_SET_GAMMA_RAMP,
    FE9_OP_DEV_GET_GAMMA_RAMP,
    FE9_OP_DEV_GET_AVAILABLE_TEX_MEM,
    FE9_OP_DEV_SET_CURSOR_POSITION,
    FE9_OP_DEV_SHOW_CURSOR,
    FE9_OP_DEV_GET_NPATCH_MODE,
    FE9_OP_DEV_GET_STREAM_SOURCE_FREQ,
    FE9_OP_DEV_RESET,

    FE9_OP_DEV_CREATE_VERTEX_BUFFER,
    FE9_OP_DEV_CREATE_INDEX_BUFFER,
    FE9_OP_DEV_CREATE_TEXTURE,
    FE9_OP_DEV_CREATE_CUBE_TEXTURE,
    FE9_OP_DEV_CREATE_RENDER_TARGET,
    FE9_OP_DEV_CREATE_DEPTH_STENCIL,
    FE9_OP_DEV_CREATE_OFFSCREEN,
    FE9_OP_DEV_CREATE_VERTEX_DECL,
    FE9_OP_DEV_CREATE_VERTEX_SHADER,
    FE9_OP_DEV_CREATE_PIXEL_SHADER,
    FE9_OP_DEV_CREATE_QUERY,
    FE9_OP_DEV_CREATE_STATE_BLOCK,
    FE9_OP_DEV_BEGIN_STATE_BLOCK,
    FE9_OP_DEV_END_STATE_BLOCK,

    FE9_OP_DEV_SET_STREAM_SOURCE,
    FE9_OP_DEV_SET_STREAM_SOURCE_FREQ,
    FE9_OP_DEV_SET_INDICES,
    FE9_OP_DEV_SET_TEXTURE,
    FE9_OP_DEV_SET_VERTEX_DECL,
    FE9_OP_DEV_SET_VERTEX_SHADER,
    FE9_OP_DEV_SET_PIXEL_SHADER,
    FE9_OP_DEV_SET_RENDER_TARGET,
    FE9_OP_DEV_SET_DEPTH_STENCIL,
    FE9_OP_DEV_GET_RENDER_TARGET,
    FE9_OP_DEV_GET_DEPTH_STENCIL,
    FE9_OP_DEV_GET_BACK_BUFFER,
    FE9_OP_DEV_GET_RT_DATA,
    FE9_OP_DEV_STRETCH_RECT,
    FE9_OP_DEV_COLOR_FILL,
    FE9_OP_DEV_UPDATE_TEXTURE,
    FE9_OP_DEV_UPDATE_SURFACE,
    FE9_OP_DEV_CLEAR,
    FE9_OP_DEV_PRESENT,

    FE9_OP_DEV_DRAW_PRIMITIVE,
    FE9_OP_DEV_DRAW_INDEXED_PRIMITIVE,
    FE9_OP_DEV_DRAW_INDEXED_PRIM_UP,

    FE9_OP_DEV_SET_VS_CONST_F,
    FE9_OP_DEV_SET_VS_CONST_I,
    FE9_OP_DEV_SET_VS_CONST_B,
    FE9_OP_DEV_SET_PS_CONST_F,
    FE9_OP_DEV_SET_PS_CONST_I,
    FE9_OP_DEV_SET_PS_CONST_B,
    FE9_OP_DEV_GET_VS_CONST_F,
    FE9_OP_DEV_GET_PS_CONST_F,
    FE9_OP_DEV_GET_VS_CONST_I,
    FE9_OP_DEV_GET_VS_CONST_B,
    FE9_OP_DEV_GET_PS_CONST_I,
    FE9_OP_DEV_GET_PS_CONST_B,

    FE9_OP_LOCK,
    FE9_OP_FETCH,
    FE9_OP_STORE,
    FE9_OP_UNLOCK,
    FE9_OP_BUF_GET_DESC,
    FE9_OP_TEX_GET_SURFACE_LEVEL,
    FE9_OP_TEX_GET_LEVEL_COUNT,
    FE9_OP_TEX_SET_LOD,
    FE9_OP_CUBE_GET_SURFACE,
    FE9_OP_SURF_GET_DESC,
    FE9_OP_QUERY_ISSUE,
    FE9_OP_QUERY_GET_DATA,
    FE9_OP_QUERY_GET_DATA_SIZE,
    FE9_OP_SB_CAPTURE,
    FE9_OP_SB_APPLY,
    FE9_OP_TEX_GENERATE_MIPS,
    FE9_OP_TEX_SET_AUTOGEN_FILTER,
    FE9_OP_TEX_GET_AUTOGEN_FILTER,
    FE9_OP_VOL_GET_LEVEL_DESC,
    FE9_OP_DEV_CREATE_VOLUME_TEXTURE,
    FE9_OP_DEV_GET_FRONT_BUFFER_DATA,
    FE9_OP_DEV_CREATE_SWAPCHAIN,
    FE9_OP_SC_PRESENT,
    FE9_OP_SC_GET_BACK_BUFFER,
    FE9_OP_SC_GET_FRONT_BUFFER_DATA,
    FE9_OP_DEV_PROCESS_VERTICES,

    FE9_OP_D3D9_GET_DEVICE_CAPS = 0x100,
    FE9_OP_D3D9_GET_ADAPTER_IDENTIFIER,
    FE9_OP_D3D9_GET_ADAPTER_MODE_COUNT,
    FE9_OP_D3D9_ENUM_ADAPTER_MODES,
    FE9_OP_D3D9_CHECK_DEVICE_TYPE,
    FE9_OP_D3D9_CHECK_DEVICE_FORMAT,
    FE9_OP_D3D9_CHECK_DEVICE_MULTISAMPLE,
    FE9_OP_D3D9_CHECK_DEPTH_STENCIL_MATCH,
    FE9_OP_D3D9_CHECK_DEVICE_FORMAT_CONVERSION,
    FE9_OP_D3D9_GET_ADAPTER_LUID,
    FE9_OP_DEV_SET_PALETTE,
    FE9_OP_DEV_SET_CURRENT_PALETTE,
    FE9_OP_DEV_SET_CLIENT_SIZE,
    FE9_OP_DEV_OPEN_SHARED,
};

enum fe9_unix_funcs
{
    unix_fe9_init,
    unix_fe9_create_d3d9,
    unix_fe9_release,
    unix_fe9_get_adapter_display_mode,
    unix_fe9_create_device,
    unix_fe9_clear,
    unix_fe9_begin_scene,
    unix_fe9_end_scene,
    unix_fe9_present,
    unix_fe9_call,
    unix_fe9_funcs_count
};

#endif
