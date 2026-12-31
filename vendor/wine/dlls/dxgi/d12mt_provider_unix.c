#if 0
#pragma makedep unix
#endif

#include "config.h"
#include <dlfcn.h>
#ifdef __APPLE__
# include "wine/igx_fw.h"
#else
# define igx_dlopen dlopen
#endif
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"
#include "wine/debug.h"
#include "wine/unixlib.h"
#include "d12mt_provider.h"

WINE_DEFAULT_DEBUG_CHANNEL(dxgi);

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

static pthread_once_t provider_once = PTHREAD_ONCE_INIT;
static int (*provider_get_snapshot)(struct dxgi_d12mt_snapshot *);
static char provider_error[128];
static float (*provider_headroom)(void);

static void provider_init(void)
{
    const char *path = getenv("IGAMECX_D12MT_PATH");
    const char *error;
    void *library;

    if (!path || !*path) path = "libd12mt.dylib";
    if ((library = igx_dlopen(path, RTLD_NOW | RTLD_LOCAL)))
        provider_headroom = dlsym(library, "d12mt_display_headroom");
    if (!library ||
        !(provider_get_snapshot = dlsym(library, "d12mt_get_default_adapter_snapshot")))
    {
        error = dlerror();
        snprintf(provider_error, sizeof(provider_error), "d12mt snapshot export unavailable: %s",
                error ? error : "unknown dynamic-loader error");
    }
}

static NTSTATUS d12mt_get_snapshot(void *args)
{
    struct dxgi_d12mt_snapshot_params *params = args;
    void *pool;

    params->error[0] = 0;
    pthread_once(&provider_once, provider_init);
    if (!provider_get_snapshot)
    {
        snprintf(params->error, sizeof(params->error), "%s", provider_error);
        params->result = 1;
        return STATUS_SUCCESS;
    }

    memset(&params->snapshot, 0, sizeof(params->snapshot));
    params->snapshot.size = sizeof(params->snapshot);
    params->snapshot.version = DXGI_D12MT_SNAPSHOT_VERSION;
    pool = objc_autoreleasePoolPush();
    params->result = provider_get_snapshot(&params->snapshot);
    params->snapshot.reserved = provider_headroom ? (uint32_t)(provider_headroom() * 1000.0f) : 1000;
    objc_autoreleasePoolPop(pool);
    params->snapshot.name_utf8[ARRAY_SIZE(params->snapshot.name_utf8) - 1] = 0;
    if (params->result)
    {
        snprintf(params->error, sizeof(params->error), "native snapshot returned %u", params->result);
        return STATUS_SUCCESS;
    }
    return STATUS_SUCCESS;
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    d12mt_get_snapshot,
};

C_ASSERT(ARRAY_SIZE(__wine_unix_call_funcs) == unix_dxgi_d12mt_func_count);

const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
    d12mt_get_snapshot,
};

C_ASSERT(ARRAY_SIZE(__wine_unix_call_wow64_funcs) == unix_dxgi_d12mt_func_count);
C_ASSERT(sizeof(struct dxgi_d12mt_snapshot) == 184);
C_ASSERT(offsetof(struct dxgi_d12mt_snapshot_params, result) == 184);
C_ASSERT(offsetof(struct dxgi_d12mt_snapshot_params, error) == 188);
