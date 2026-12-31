#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdlib.h>
#include <dlfcn.h>
#include <unistd.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "ntuser.h"
#include "wine/gdi_driver.h"
#include "wine/debug.h"
#include "wine/igx_presentation.h"
#include "igamecx_zone.h"
#include "wine/vulkan.h"
#include "wine/vulkan_driver.h"

WINE_DEFAULT_DEBUG_CHANNEL(vulkan);

#define IGX_PRESENT_PIXEL_SIZED 2
#define IGX_LAYER_OWNER_VULKAN 4

struct ios_client_surface
{
    struct client_surface client;
    UINT64 token;
    UINT64 lease;
    UINT width, height;
    RECT frame;
    BOOL committed;
};

static struct ios_client_surface *impl_from_client_surface( struct client_surface *client )
{
    return CONTAINING_RECORD( client, struct ios_client_surface, client );
}

static const igx_host_presentation_v1 *ios_present_svc(void)
{
    static const igx_host_presentation_v1 *svc;
    static int tried;

    if (!__atomic_load_n( &tried, __ATOMIC_ACQUIRE ))
    {
        igx_host_presentation_get_v1_fn get =
            (igx_host_presentation_get_v1_fn)dlsym( RTLD_DEFAULT, "igx_host_presentation_get_v1" );
        const igx_host_presentation_v1 *t = get ? get() : NULL;
        if (t && (t->version != IGX_PRESENTATION_VERSION || t->struct_size < IGX_PRESENTATION_BASE_SIZE)) t = NULL;
        svc = t;
        __atomic_store_n( &tried, 1, __ATOMIC_RELEASE );
    }
    return svc;
}

static void *ios_view_layer( UINT64 *lease )
{
    void *(*get)(void) = dlsym( RTLD_DEFAULT, "igamecx_ios_get_metal_layer" );
    unsigned long long (*acquire)(int, const char *) = dlsym( RTLD_DEFAULT, "igamecx_ios_layer_acquire" );
    void *layer = NULL;
    int i;

    for (i = 0; get && !(layer = get()) && i < 200; i++) usleep( 10000 );
    if (layer && acquire) *lease = acquire( IGX_LAYER_OWNER_VULKAN, "vulkan-surface" );
    return layer;
}

static void ios_client_size( HWND hwnd, UINT *width, UINT *height )
{
    RECT rect = {0};

    *width = *height = 1;
    if (!NtUserGetClientRect( hwnd, &rect, NtUserGetDpiForWindow( hwnd ) )) return;
    if (rect.right > rect.left) *width = rect.right - rect.left;
    if (rect.bottom > rect.top) *height = rect.bottom - rect.top;
}

static void ios_update_frame( struct ios_client_surface *surface, HWND hwnd )
{
    HWND root = NtUserGetAncestor( hwnd, GA_ROOT );
    UINT root_width, root_height;
    RECT frame = {0};

    if (!IGX_PRESENTATION_HAS( ios_present_svc(), set_frame )) return;
    if (root && root != hwnd)
    {
        NtUserGetClientRect( hwnd, &frame, NtUserGetDpiForWindow( hwnd ) );
        NtUserMapWindowPoints( hwnd, root, (POINT *)&frame, 2, NtUserGetDpiForWindow( hwnd ) );
        ios_client_size( root, &root_width, &root_height );
        if (!frame.left && !frame.top && frame.right == root_width && frame.bottom == root_height) SetRectEmpty( &frame );
    }
    if (EqualRect( &frame, &surface->frame )) return;
    surface->frame = frame;
    ios_present_svc()->set_frame( surface->token, frame.left, frame.top, frame.right - frame.left, frame.bottom - frame.top,
                                  IsRectEmpty( &frame ) ? 0 : root_width, IsRectEmpty( &frame ) ? 0 : root_height );
}

static void ios_release_layer( struct ios_client_surface *surface )
{
    void (*release)(unsigned long long);

    if (surface->token) ios_present_svc()->release_surface( surface->token );
    if (surface->lease && (release = dlsym( RTLD_DEFAULT, "igamecx_ios_layer_release" ))) release( surface->lease );
    surface->token = surface->lease = 0;
    surface->committed = FALSE;
    SetRectEmpty( &surface->frame );
}

static void ios_client_surface_destroy( struct client_surface *client )
{
    ios_release_layer( impl_from_client_surface( client ) );
}

static void ios_client_surface_detach( struct client_surface *client )
{
    ios_release_layer( impl_from_client_surface( client ) );
}

static void ios_client_surface_update( struct client_surface *client )
{
    struct ios_client_surface *surface = impl_from_client_surface( client );
    UINT width, height;

    if (!surface->token || !client->hwnd) return;
    ios_client_size( client->hwnd, &width, &height );
    if (width != surface->width || height != surface->height)
    {
        if (ios_present_svc()->resize_surface( surface->token, width, height ))
            ERR( "the host refused to resize the surface of hwnd %p to %ux%u\n", client->hwnd, width, height );
        surface->width = width;
        surface->height = height;
    }
    ios_update_frame( surface, client->hwnd );
}

static void ios_client_surface_present( struct client_surface *client, HDC hdc )
{
    struct ios_client_surface *surface = impl_from_client_surface( client );

    if (!surface->token) return;
    if (!surface->committed)
    {
        ios_present_svc()->commit_surface( surface->token, NULL );
        surface->committed = TRUE;
    }
    if (IGX_PRESENTATION_HAS( ios_present_svc(), presented )) ios_present_svc()->presented( surface->token );
}

static const struct client_surface_funcs ios_client_surface_funcs =
{
    .size    = sizeof(struct ios_client_surface),
    .destroy = ios_client_surface_destroy,
    .detach  = ios_client_surface_detach,
    .update  = ios_client_surface_update,
    .present = ios_client_surface_present,
};

struct client_surface *IOS_CreateClientSurface( HWND hwnd, int format, BOOL raw )
{
    return client_surface_create( &ios_client_surface_funcs, hwnd, format, raw );
}

static VkResult ios_vulkan_surface_create( struct client_surface *client, const struct vulkan_instance *instance,
                                           VkSurfaceKHR *handle )
{
    struct ios_client_surface *surface = impl_from_client_surface( client );
    VkMetalSurfaceCreateInfoEXT info = { .sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT };
    void *layer = NULL;
    VkResult res;

    TRACE( "%s %p %p\n", debugstr_client_surface( client ), instance, handle );

    if (!instance->p_vkCreateMetalSurfaceEXT) return VK_ERROR_EXTENSION_NOT_PRESENT;
    ios_release_layer( surface );

    if (ios_present_svc())
    {
        HWND root = NtUserGetAncestor( client->hwnd, GA_ROOT );

        ios_client_size( client->hwnd, &surface->width, &surface->height );
        surface->token = ios_present_svc()->prepare_surface( igx_self_slot(),
                HandleToULong( NtCurrentTeb()->ClientId.UniqueProcess ), (UINT_PTR)client->hwnd,
                (UINT_PTR)(root ? root : client->hwnd), IGX_PRESENT_PIXEL_SIZED, surface->width, surface->height, &layer );
        if (!surface->token) ERR( "the host refused a surface for hwnd %p\n", client->hwnd );
    }
    else layer = ios_view_layer( &surface->lease );

    if (!layer)
    {
        ERR( "no CAMetalLayer for hwnd %p\n", client->hwnd );
        ios_release_layer( surface );
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    info.pLayer = layer;
    if ((res = instance->p_vkCreateMetalSurfaceEXT( instance->host.instance, &info, NULL, handle )))
    {
        ERR( "vkCreateMetalSurfaceEXT failed, res %d\n", res );
        ios_release_layer( surface );
    }
    else if (surface->token) ios_update_frame( surface, client->hwnd );
    return res;
}

static void ios_vulkan_surface_destroy( struct client_surface *client )
{
    ios_release_layer( impl_from_client_surface( client ) );
}

static VkBool32 ios_get_physical_device_presentation_support( struct vulkan_physical_device *physical_device, uint32_t index )
{
    return VK_TRUE;
}

static void ios_map_instance_extensions( struct vulkan_instance_extensions *extensions )
{
    if (extensions->has_VK_KHR_win32_surface) extensions->has_VK_EXT_metal_surface = 1;
    if (extensions->has_VK_EXT_metal_surface) extensions->has_VK_KHR_win32_surface = 1;
}

static void ios_map_device_extensions( struct vulkan_device_extensions *extensions )
{
}

static const struct vulkan_driver_funcs ios_vulkan_driver_funcs =
{
    .p_vulkan_surface_create = ios_vulkan_surface_create,
    .p_vulkan_surface_destroy = ios_vulkan_surface_destroy,
    .p_get_physical_device_presentation_support = ios_get_physical_device_presentation_support,
    .p_map_instance_extensions = ios_map_instance_extensions,
    .p_map_device_extensions = ios_map_device_extensions,
};

UINT IOS_VulkanInit( UINT version, void *vulkan_handle, const struct vulkan_driver_funcs **driver_funcs )
{
    if (version != WINE_VULKAN_DRIVER_VERSION)
    {
        ERR( "version mismatch, win32u wants %u but driver has %u\n", version, WINE_VULKAN_DRIVER_VERSION );
        return STATUS_INVALID_PARAMETER;
    }
    if (!dlsym( vulkan_handle, "vkCreateMetalSurfaceEXT" ))
    {
        ERR( "the Vulkan library has no vkCreateMetalSurfaceEXT\n" );
        return STATUS_NOT_SUPPORTED;
    }
    *driver_funcs = &ios_vulkan_driver_funcs;
    return STATUS_SUCCESS;
}
