#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"

#include "wine/debug.h"
#include "fe9_unixlib.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d9);

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

extern uint32_t igx_fe9_native_load( char *err, size_t errlen );
extern void igx_fe9_op_create_d3d9( struct fe9_create_d3d9_params * );
extern void igx_fe9_op_release( struct fe9_release_params * );
extern void igx_fe9_op_get_adapter_display_mode( struct fe9_display_mode_params * );
extern void igx_fe9_op_create_device( struct fe9_create_device_params * );
extern void igx_fe9_op_clear( struct fe9_clear_params * );
extern void igx_fe9_op_begin_scene( struct fe9_scene_params * );
extern void igx_fe9_op_end_scene( struct fe9_scene_params * );
extern void igx_fe9_op_present( struct fe9_present_params * );
extern void igx_fe9_op_call( struct fe9_call_params * );

static NTSTATUS fe9_unix_init( void *args )
{
    struct fe9_init_params *params = args;
    void *pool;

    params->err[0] = 0;

    if (params->magic != FE9_ABI_MAGIC || params->abi_version != FE9_ABI_VERSION ||
        params->table_count != unix_fe9_funcs_count)
    {
        ERR( "ABI handshake mismatch: magic %#x/%#x version %u/%u table %u/%u\n",
             params->magic, FE9_ABI_MAGIC, params->abi_version, FE9_ABI_VERSION,
             params->table_count, (unsigned int)unix_fe9_funcs_count );
        snprintf( params->err, sizeof(params->err),
                  "ABI handshake mismatch (PE magic %#x ver %u table %u, unix ver %u table %u)",
                  params->magic, params->abi_version, params->table_count,
                  FE9_ABI_VERSION, (unsigned int)unix_fe9_funcs_count );
        params->hr = 0x80004005;
        return STATUS_SUCCESS;
    }

    pool = objc_autoreleasePoolPush();
    params->hr = igx_fe9_native_load( params->err, sizeof(params->err) );
    objc_autoreleasePoolPop( pool );

    fprintf( stderr, "[iGameCX d3d9.so] init: native load hr=%#x %s\n",
             params->hr, params->err[0] ? params->err : "(ok)" );
    return STATUS_SUCCESS;
}

#define FE9_ENTRY( name, op, type )                       \
    static NTSTATUS name( void *args )                    \
    {                                                     \
        void *pool = objc_autoreleasePoolPush();          \
        op( (struct type *)args );                        \
        objc_autoreleasePoolPop( pool );                  \
        return STATUS_SUCCESS;                            \
    }

FE9_ENTRY( fe9_unix_create_d3d9, igx_fe9_op_create_d3d9, fe9_create_d3d9_params )
FE9_ENTRY( fe9_unix_release, igx_fe9_op_release, fe9_release_params )
FE9_ENTRY( fe9_unix_display_mode, igx_fe9_op_get_adapter_display_mode, fe9_display_mode_params )
FE9_ENTRY( fe9_unix_create_device, igx_fe9_op_create_device, fe9_create_device_params )
FE9_ENTRY( fe9_unix_clear, igx_fe9_op_clear, fe9_clear_params )
FE9_ENTRY( fe9_unix_begin_scene, igx_fe9_op_begin_scene, fe9_scene_params )
FE9_ENTRY( fe9_unix_end_scene, igx_fe9_op_end_scene, fe9_scene_params )
FE9_ENTRY( fe9_unix_present, igx_fe9_op_present, fe9_present_params )
FE9_ENTRY( fe9_unix_call, igx_fe9_op_call, fe9_call_params )

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    fe9_unix_init,
    fe9_unix_create_d3d9,
    fe9_unix_release,
    fe9_unix_display_mode,
    fe9_unix_create_device,
    fe9_unix_clear,
    fe9_unix_begin_scene,
    fe9_unix_end_scene,
    fe9_unix_present,
    fe9_unix_call,
};

C_ASSERT( ARRAY_SIZE(__wine_unix_call_funcs) == unix_fe9_funcs_count );

#ifdef _WIN64
C_ASSERT( sizeof(struct fe9_init_params)         == 4 + 4 + 4 + 4 + 256 );
C_ASSERT( sizeof(struct fe9_create_d3d9_params)  == 16 );
C_ASSERT( sizeof(struct fe9_release_params)      == 8 );
C_ASSERT( sizeof(struct fe9_display_mode_params) == 48 );
C_ASSERT( sizeof(struct fe9_clear_params)        == 32 );
C_ASSERT( sizeof(struct fe9_scene_params)        == 16 );
C_ASSERT( sizeof(struct fe9_present_params)      == 16 );
C_ASSERT( offsetof(struct fe9_create_device_params, device) == 72 );
C_ASSERT( offsetof(struct fe9_create_device_params, hwnd) == 344 );
C_ASSERT( sizeof(struct fe9_create_device_params) == 384 );
C_ASSERT( sizeof(struct fe9_call_params)         == 80 );
C_ASSERT( offsetof(struct fe9_call_params, ret)  == 56 );
C_ASSERT( sizeof(struct fe9_call_params) % 8     == 0 );

const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
    fe9_unix_init,
    fe9_unix_create_d3d9,
    fe9_unix_release,
    fe9_unix_display_mode,
    fe9_unix_create_device,
    fe9_unix_clear,
    fe9_unix_begin_scene,
    fe9_unix_end_scene,
    fe9_unix_present,
    fe9_unix_call,
};

C_ASSERT( ARRAY_SIZE(__wine_unix_call_wow64_funcs) == unix_fe9_funcs_count );
#endif
