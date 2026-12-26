#ifndef __IGXMT_BACKEND_H
#define __IGXMT_BACKEND_H

#include <dlfcn.h>
#ifdef __APPLE__
# include "wine/igx_fw.h"
#else
# define igx_dlopen dlopen
#endif
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define IGXMT_CORE_LEAF "libd12mt.dylib"

static int igxmt_file_ident( const char *path, dev_t *dev, ino_t *ino )
{
    char resolved[4096];
    struct stat st;
    if (!realpath( path, resolved )) return -1;
    if (stat( resolved, &st )) return -1;
    *dev = st.st_dev;
    *ino = st.st_ino;
    return 0;
}


static void igxmt_register_present_stats( void *handle, const char *core_leaf, const char *core_override_env )
{
    const void *(*stats_get)( void ) = NULL;
    void (*capture)( void ) = NULL;
    void (*register_stats)( const void * );
    void (*register_capture)( const void * );

    if (!handle) return;
    *(void **)&stats_get = dlsym( handle, "d12mt_present_stats_get" );
    if (!stats_get && core_leaf)
    {
        const char *override = core_override_env ? getenv( core_override_env ) : NULL;
        const char *candidates[3];
        char rpath[256];
        unsigned int i, count = 0;
        void *core = NULL;

        if (override && override[0]) candidates[count++] = override;
        candidates[count++] = core_leaf;
        snprintf( rpath, sizeof(rpath), "@rpath/%s", core_leaf );
        candidates[count++] = rpath;
        for (i = 0; i < count && !core; i++) core = igx_dlopen( candidates[i], RTLD_NOW | RTLD_LOCAL );
        if (core) handle = core;
        *(void **)&stats_get = dlsym( handle, "d12mt_present_stats_get" );
    }
    *(void **)&capture = dlsym( handle, "d12mt_present_capture" );
    *(void **)&register_stats = dlsym( RTLD_DEFAULT, "igamecx_host_present_stats_register" );
    *(void **)&register_capture = dlsym( RTLD_DEFAULT, "igamecx_host_present_capture_register" );
    if (stats_get && register_stats) register_stats( stats_get() );
    if (capture && register_capture) register_capture( (const void *)capture );
    fprintf( stderr, "[igxmt] present statistics: %s (host %s)\n", stats_get ? "found" : "not exported by this libd12mt",
             register_stats ? "listening" : "has no listener" );
}

static int igxmt_backend_open( const char *core_leaf, const char *api_leaf,
        const char *override_env, void **out_handle, char *err, size_t errlen )
{
    const char *dir = getenv( "IGAMECX_D12MT_DIR" );
    const char *tag = api_leaf;
    void *handle = NULL;

    *out_handle = NULL;

    if (dir && dir[0])
    {
        char core_path[4096], api_path[4096];
        dev_t want_dev = 0;
        ino_t want_ino = 0;
        const char *legacy = override_env ? getenv( override_env ) : NULL;
        void *core_handle;

        if (legacy && legacy[0])
        {
            snprintf( err, errlen, "%s: IGAMECX_D12MT_DIR and %s both set (config error)",
                      tag, override_env );
            return -1;
        }

        snprintf( core_path, sizeof(core_path), "%s/%s", dir, core_leaf );
        snprintf( api_path, sizeof(api_path), "%s/%s", dir, api_leaf );

        if (igxmt_file_ident( core_path, &want_dev, &want_ino ))
        {
            snprintf( err, errlen, "%s: canonical core %s not found", tag, core_path );
            return -1;
        }

        core_handle = igx_dlopen( core_path, RTLD_NOW | RTLD_LOCAL );
        if (!core_handle)
        {
            const char *de = dlerror();
            snprintf( err, errlen, "%s: dlopen core %s failed: %s", tag, core_path, de ? de : "?" );
            return -1;
        }

        if (strcmp( api_leaf, core_leaf ) == 0)
            handle = core_handle;
        else
        {
            handle = igx_dlopen( api_path, RTLD_NOW | RTLD_LOCAL );
            if (!handle)
            {
                const char *de = dlerror();
                snprintf( err, errlen, "%s: dlopen %s failed: %s", tag, api_path, de ? de : "?" );
                return -1;
            }
        }

        (void)want_dev; (void)want_ino;
        fprintf( stderr, "[igxmt] %s: canonical backend OK (dir=%s, core-first pinned pair)\n", tag, dir );
        igxmt_register_present_stats( core_handle, NULL, NULL );
        *out_handle = handle;
        return 0;
    }

    {
        const char *override = override_env ? getenv( override_env ) : NULL;
        const char *candidates[3];
        char rpath[256];
        unsigned int i, count = 0;

        if (override && override[0]) candidates[count++] = override;
        candidates[count++] = api_leaf;
        snprintf( rpath, sizeof(rpath), "@rpath/%s", api_leaf );
        candidates[count++] = rpath;

        for (i = 0; i < count && !handle; i++)
        {
            handle = igx_dlopen( candidates[i], RTLD_NOW | RTLD_LOCAL );
            if (handle)
                fprintf( stderr, "[igxmt] %s: loaded via \"%s\" (legacy mode)\n", tag, candidates[i] );
        }
        if (!handle)
        {
            const char *de = dlerror();
            snprintf( err, errlen, "%s: dlopen %s failed: %s", tag, api_leaf, de ? de : "?" );
            return -1;
        }
        igxmt_register_present_stats( handle, core_leaf, "IGAMECX_D12MT_PATH" );
        *out_handle = handle;
        return 0;
    }
}

#endif
