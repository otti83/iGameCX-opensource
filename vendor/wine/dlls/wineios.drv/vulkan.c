#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <dlfcn.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "wine/gdi_driver.h"
#include "wine/debug.h"
#include "igamecx_zone.h"
#include "wine/vulkan.h"
#include "wine/vulkan_driver.h"

WINE_DEFAULT_DEBUG_CHANNEL(vulkan);

typedef void *(*ios_get_metal_layer_fn)(void);
typedef void  (*ios_set_vulkan_owns_layer_fn)(int);
typedef unsigned long long (*ios_layer_acquire_fn)(int kind, const char *who);
typedef void (*ios_layer_release_fn)(unsigned long long token);
#define IOS_LAYER_OWNER_VULKAN 4

static void ios_signal_vulkan_owns_layer(int owns)
{
    static ios_set_vulkan_owns_layer_fn fn = NULL;
    static int tried = 0;
    if (!tried) {
        fn = (ios_set_vulkan_owns_layer_fn)dlsym(RTLD_DEFAULT,
                                                 "igamecx_ios_set_vulkan_owns_layer");
        tried = 1;
        if (!fn) WARN("igamecx_ios_set_vulkan_owns_layer not exported by host (single-writer model degraded)\n");
    }
    if (fn) fn(owns);
}

static unsigned long long ios_layer_lease_acquire(const char *who)
{
    static ios_layer_acquire_fn fn = NULL;
    static int tried = 0;
    if (!tried) {
        fn = (ios_layer_acquire_fn)dlsym(RTLD_DEFAULT, "igamecx_ios_layer_acquire");
        tried = 1;
        if (!fn) WARN("host has no igamecx_ios_layer_acquire (pre-P6-173 host): falling back to the Bool\n");
    }
    if (fn) return fn(IOS_LAYER_OWNER_VULKAN, who);
    ios_signal_vulkan_owns_layer(1);
    return 0;
}

static void ios_layer_lease_release(unsigned long long token)
{
    static ios_layer_release_fn fn = NULL;
    static int tried = 0;
    if (!tried) {
        fn = (ios_layer_release_fn)dlsym(RTLD_DEFAULT, "igamecx_ios_layer_release");
        tried = 1;
    }
    if (fn && token) fn(token);
}

static void *ios_resolve_metal_layer(void)
{
    static ios_get_metal_layer_fn fn = NULL;
    static int tried = 0;
    void *layer;
    int i;

    if (!tried) {
        fn = (ios_get_metal_layer_fn)dlsym(RTLD_DEFAULT, "igamecx_ios_get_metal_layer");
        tried = 1;
        if (!fn) ERR("igamecx_ios_get_metal_layer not exported by host app\n");
    }
    if (!fn) return NULL;

    for (i = 0; i < 200; ++i) {
        layer = fn();
        if (layer) return layer;
        usleep(10000);
    }
    return NULL;
}

struct ios_client_surface
{
    struct client_surface client;
    HWND hwnd;
    unsigned long long layer_lease;
};

static void ios_client_surface_destroy(struct client_surface *client)
{
    struct ios_client_surface *surface = CONTAINING_RECORD(client, struct ios_client_surface, client);
    {
        const char *trace = getenv("IGAMECX_STEAM_PRESENT_OWNER_TRACE");
        if (trace && trace[0] == '1' && !trace[1])
            fprintf(stderr, "[iGameCX PRESENT-OWNER] pid=%u vk-surface-destroy surface=%p token=%llu hwnd=%p\n",
                    (unsigned int)getpid(), surface, surface->layer_lease, surface->hwnd);
    }
    ios_layer_lease_release(surface->layer_lease);
    surface->layer_lease = 0;
}
static void ios_client_surface_detach(struct client_surface *client) { }
static void ios_client_surface_update(struct client_surface *client) { }
static void ios_client_surface_present(struct client_surface *client, HDC hdc) { }

static const struct client_surface_funcs ios_client_surface_funcs =
{
    .size    = sizeof(struct ios_client_surface),
    .destroy = ios_client_surface_destroy,
    .detach  = ios_client_surface_detach,
    .update  = ios_client_surface_update,
    .present = ios_client_surface_present,
};

struct client_surface *IOS_CreateClientSurface(HWND hwnd, int format, BOOL raw)
{
    struct ios_client_surface *s = client_surface_create(&ios_client_surface_funcs,
                                                         hwnd, format, raw);
    if (!s) return NULL;
    s->hwnd = hwnd;
    return &s->client;
}

static VkResult ios_vulkan_surface_create(struct client_surface *client,
                                          const struct vulkan_instance *instance, VkSurfaceKHR *handle)
{
    struct ios_client_surface *surface = CONTAINING_RECORD(client, struct ios_client_surface, client);
    VkMetalSurfaceCreateInfoEXT create_info_host = {0};
    void *layer;
    VkResult res;

    TRACE("%s %p %p\n", debugstr_client_surface(client), instance, handle);

    if (!(layer = ios_resolve_metal_layer()))
    {
        ERR("No CAMetalLayer available from MetalView yet\n");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (!instance->p_vkCreateMetalSurfaceEXT)
    {
        ERR("MoltenVK lacks vkCreateMetalSurfaceEXT\n");
        return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    create_info_host.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
    create_info_host.pLayer = layer;
    res = instance->p_vkCreateMetalSurfaceEXT(instance->host.instance, &create_info_host,
                                              NULL , handle);
    if (res != VK_SUCCESS)
    {
        ERR("vkCreateMetalSurfaceEXT failed res=%d\n", res);
        return res;
    }

    surface->layer_lease = ios_layer_lease_acquire("vulkan-surface");
    {
        const char *trace = getenv("IGAMECX_STEAM_PRESENT_OWNER_TRACE");
        if (trace && trace[0] == '1' && !trace[1])
            fprintf(stderr, "[iGameCX PRESENT-OWNER] pid=%u vk-surface-acquire surface=%p token=%llu hwnd=%p\n",
                    (unsigned int)getpid(), surface, surface->layer_lease, surface->hwnd);
    }

    return VK_SUCCESS;
}

static VkBool32 ios_get_physical_device_presentation_support(struct vulkan_physical_device *physical_device,
                                                             uint32_t index)
{
    TRACE("%p %u\n", physical_device, index);
    return VK_TRUE;
}

static void ios_map_instance_extensions(struct vulkan_instance_extensions *extensions)
{
    if (extensions->has_VK_KHR_win32_surface) extensions->has_VK_EXT_metal_surface = 1;
    if (extensions->has_VK_EXT_metal_surface) extensions->has_VK_KHR_win32_surface = 1;
}

static void ios_map_device_extensions(struct vulkan_device_extensions *extensions)
{
}

static const struct vulkan_driver_funcs ios_vulkan_driver_funcs =
{
    .p_vulkan_surface_create = ios_vulkan_surface_create,
    .p_get_physical_device_presentation_support = ios_get_physical_device_presentation_support,
    .p_map_instance_extensions = ios_map_instance_extensions,
    .p_map_device_extensions = ios_map_device_extensions,
};

UINT IOS_VulkanInit(UINT version, void *vulkan_handle, const struct vulkan_driver_funcs **driver_funcs)
{
    if (version != WINE_VULKAN_DRIVER_VERSION)
    {
        ERR("version mismatch, win32u wants %u but driver has %u\n", version, WINE_VULKAN_DRIVER_VERSION);
        return STATUS_INVALID_PARAMETER;
    }
    {
        const char *e = getenv("IGAMECX_HEADLESS_SURFACE");
        if (e && e[0] == '1' && e[1] == 0)
        {
            ERR("IGAMECX_HEADLESS_SURFACE=1: declining metal driver, win32u will use headless nulldrv\n");
            return STATUS_NOT_IMPLEMENTED;
        }
    }
    if (!dlsym(vulkan_handle, "vkCreateMetalSurfaceEXT"))
    {
        ERR("Loaded MoltenVK does not export vkCreateMetalSurfaceEXT\n");
        return STATUS_NOT_SUPPORTED;
    }
    *driver_funcs = &ios_vulkan_driver_funcs;
    return STATUS_SUCCESS;
}
