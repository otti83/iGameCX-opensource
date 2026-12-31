#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <pthread.h>
#include "igamecx_framebuffer.h"

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "ntuser.h"
#include "wine/gdi_driver.h"
#include "wine/debug.h"
#include "wine/server.h"
#include "wine/igamecx_shared_map.h"

#include "unixlib.h"
#include "igamecx_zone.h"

WINE_DEFAULT_DEBUG_CHANNEL(wineios);

static unsigned int screen_width  = 800;
static unsigned int screen_height = 600;
static const unsigned int screen_bpp = 32;

__attribute__((visibility("default"))) void          *igamecx_ios_framebuffer_base   = NULL;
__attribute__((visibility("default"))) unsigned int   igamecx_ios_framebuffer_width  = 0;
__attribute__((visibility("default"))) unsigned int   igamecx_ios_framebuffer_height = 0;
__attribute__((visibility("default"))) unsigned int   igamecx_ios_framebuffer_stride = 0;
static pthread_mutex_t                                igamecx_ios_framebuffer_lock   = PTHREAD_MUTEX_INITIALIZER;
__attribute__((visibility("default"))) pthread_mutex_t *igamecx_ios_framebuffer_lock_ptr = &igamecx_ios_framebuffer_lock;
__attribute__((visibility("default"))) unsigned int   igamecx_ios_surface_flush_count = 0;
static struct igx_fb_transport shared_frame = IGX_FB_INITIALIZER;
extern void igx_cursor_close(void);
extern void igx_windows_ended(void);
__attribute__((visibility("default"))) void igx_slot_image_teardown(void)
{
    igx_windows_ended();
    igx_fb_close(&shared_frame);
    igx_cursor_close();
}
static int process_private_frame;
static DWORD empty_frame_fill;

int igamecx_ios_framebuffer_fill(DWORD *fill)
{
    *fill = empty_frame_fill;
    return process_private_frame;
}

int igamecx_ios_framebuffer_begin_write(void) { return igx_fb_begin_write(&shared_frame); }
void igamecx_ios_framebuffer_end_write(void) { igx_fb_end_write(&shared_frame); }
void igamecx_ios_framebuffer_end_write_paint(void)
{
    igx_fb_note_paint(&shared_frame);
    igx_fb_end_write(&shared_frame);
}

__attribute__((visibility("default")))
int igamecx_ios_framebuffer_counters(uint32_t *commits, uint32_t *paints, uint32_t *width, uint32_t *height)
{
    if (!commits || !paints || !width || !height) return 0;
    return igx_fb_counters(&shared_frame, commits, paints, width, height);
}

__attribute__((visibility("default")))
void *igamecx_ios_copy_framebuffer(uint32_t *width, uint32_t *height, uint32_t *stride, uint32_t *count)
{
    void *copy;
    if (width) *width = 0;
    if (height) *height = 0;
    if (stride) *stride = 0;
    if (count) *count = 0;
    if (!width || !height || !stride || !count) return NULL;
    copy = igx_fb_snapshot(&shared_frame, count);
    if (copy) { *width = shared_frame.width; *height = shared_frame.height; *stride = shared_frame.stride; }
    return copy;
}

#define IGX_FB_SHM_NAME "/com.igamecx.fb"

__attribute__((visibility("default")))
void *igamecx_shared_map( const char *shm_name, const char *file_leaf,
                          size_t bytes, int *first_time )
{
    return igamecx_shared_map_impl(shm_name, file_leaf, bytes, first_time);
}

__attribute__((constructor))
static void ios_framebuffer_setup(void)
{
    {
        const char *we = getenv( "IGAMECX_IOS_SCREEN_W" );
        const char *he = getenv( "IGAMECX_IOS_SCREEN_H" );
        if (we && he)
        {
            unsigned int wv = (unsigned int)atoi( we );
            unsigned int hv = (unsigned int)atoi( he );
            if (wv >= 320 && wv <= 4096 && hv >= 240 && hv <= 4096)
            {
                screen_width  = wv;
                screen_height = hv;
            }
        }
    }

    const unsigned int w      = screen_width;
    const unsigned int h      = screen_height;
    const unsigned int stride = w * 4;
    char path[PATH_MAX];
    const char *directory = getenv("IGAMECX_WINE_RUNTIME_DIR");
    const char *env = getenv("IGAMECX_FB_STARTER_FILL");
    unsigned int fill = 0xff000000;
    int length, private_frame = 0;
    if (env && *env) {
        char *end; unsigned long value = strtoul(env, &end, 16);
        if (*end || value > UINT32_MAX) { fprintf(stderr, "wineios: invalid framebuffer starter fill\n"); return; }
        fill = value;
    }
    if (!directory || directory[0] != '/') { fprintf(stderr, "wineios: scoped framebuffer runtime directory required\n"); return; }
#if defined(__APPLE__) && defined(IGAMECX_MACOS_NATIVE)
    {
        const char *rehost = getenv("IGAMECX_MACOS_CHILD_REHOST");
        if (rehost && !strcmp(rehost, "1"))
        {
            const char *nonce = getenv("IGAMECX_INPUT_INCARNATION");
            unsigned int i;
            if (!nonce || strlen(nonce) != 32) {
                fprintf(stderr, "wineios: macOS framebuffer identity unavailable\n"); return;
            }
            for (i = 0; i < 32; ++i)
                if (!((nonce[i] >= '0' && nonce[i] <= '9') ||
                      (nonce[i] >= 'a' && nonce[i] <= 'f'))) {
                    fprintf(stderr, "wineios: invalid macOS framebuffer identity\n"); return;
                }
            length = snprintf(path, sizeof(path), "%s/igamecx-fb-v1-%ld-%s",
                              directory, (long)getpid(), nonce);
            private_frame = 1;
        }
        else length = snprintf(path, sizeof(path), "%s/igamecx-fb-v1", directory);
    }
#else
    length = snprintf(path, sizeof(path), "%s/igamecx-fb-v1", directory);
#endif
    if (length < 0 || length >= sizeof(path) || !igx_fb_open(&shared_frame, path, w, h, fill)) {
        fprintf(stderr, "wineios: shared framebuffer initialization refused\n"); return;
    }
    process_private_frame = private_frame;
    empty_frame_fill = fill;
    igamecx_ios_framebuffer_base   = shared_frame.pixels;
    igamecx_ios_framebuffer_width  = w;
    igamecx_ios_framebuffer_height = h;
    igamecx_ios_framebuffer_stride = stride;
}

static RECT virtual_screen_rect;
static RECT monitor_rc_work;

static void IOS_SetDesktopWindow( HWND hwnd )
{
    BOOL empty = FALSE;

    SERVER_START_REQ( get_window_rectangles )
    {
        req->handle = wine_server_user_handle( hwnd );
        req->relative = COORDS_SCREEN;
        if (!wine_server_call( req ))
            empty = reply->window.left == reply->window.right &&
                    reply->window.top == reply->window.bottom;
    }
    SERVER_END_REQ;

    if (!empty) return;

    SERVER_START_REQ( set_window_pos )
    {
        req->handle = wine_server_user_handle( hwnd );
        req->swp_flags = SWP_NOZORDER | SWP_NOACTIVATE;
        req->window.left = virtual_screen_rect.left;
        req->window.top = virtual_screen_rect.top;
        req->window.right = virtual_screen_rect.right;
        req->window.bottom = virtual_screen_rect.bottom;
        req->client = req->window;
        if (wine_server_call( req ))
            ERR( "failed to initialize desktop geometry for %p\n", hwnd );
    }
    SERVER_END_REQ;
}

typedef struct
{
    struct gdi_physdev dev;
} IOS_PDEVICE;

static const struct user_driver_funcs ios_drv_funcs;

UINT IOS_VulkanInit(UINT version, void *vulkan_handle, const struct vulkan_driver_funcs **driver_funcs);

static IOS_PDEVICE *create_ios_physdev(void)
{
    IOS_PDEVICE *physdev = calloc( 1, sizeof(*physdev) );
    return physdev;
}

static BOOL IOS_CreateDC( PHYSDEV *pdev, LPCWSTR device, LPCWSTR output, const DEVMODEW *initData )
{
    IOS_PDEVICE *physdev = create_ios_physdev();
    if (!physdev) return FALSE;
    push_dc_driver( pdev, &physdev->dev, &ios_drv_funcs.dc_funcs );
    return TRUE;
}

static BOOL IOS_CreateCompatibleDC( PHYSDEV orig, PHYSDEV *pdev )
{
    IOS_PDEVICE *physdev = create_ios_physdev();
    if (!physdev) return FALSE;
    push_dc_driver( pdev, &physdev->dev, &ios_drv_funcs.dc_funcs );
    return TRUE;
}

static BOOL IOS_DeleteDC( PHYSDEV dev )
{
    free( dev );
    return TRUE;
}

static LONG IOS_ChangeDisplaySettings( LPDEVMODEW displays, LPCWSTR primary_name, HWND hwnd, DWORD flags, LPVOID lpvoid )
{
    FIXME( "(%p,%s,%p,0x%08x,%p) — P4-1 stub\n", displays, debugstr_w(primary_name), hwnd, (unsigned int)flags, lpvoid );
    return DISP_CHANGE_SUCCESSFUL;
}

static UINT IOS_UpdateDisplayDevices( const struct gdi_device_manager *device_manager, void *param )
{
    static const DWORD source_flags = DISPLAY_DEVICE_ATTACHED_TO_DESKTOP |
                                      DISPLAY_DEVICE_PRIMARY_DEVICE |
                                      DISPLAY_DEVICE_VGA_COMPATIBLE;
    struct pci_id pci_id = { 0 };
    struct gdi_monitor monitor = {
        .rc_monitor = virtual_screen_rect,
        .rc_work    = monitor_rc_work,
    };
    const DEVMODEW mode = {
        .dmSize          = sizeof(mode),
        .dmFields        = DM_DISPLAYORIENTATION | DM_PELSWIDTH | DM_PELSHEIGHT |
                           DM_BITSPERPEL | DM_DISPLAYFLAGS | DM_DISPLAYFREQUENCY,
        .dmBitsPerPel    = screen_bpp,
        .dmPelsWidth     = screen_width,
        .dmPelsHeight    = screen_height,
        .dmDisplayFrequency = 60,
    };
    UINT dpi = NtUserGetSystemDpiForProcess( NULL );
    DEVMODEW current = mode;

    device_manager->add_gpu( NULL, &pci_id, NULL, param );
    device_manager->add_source( "Default", source_flags, dpi, param );
    device_manager->add_monitor( &monitor, param );
    current.dmFields |= DM_POSITION;
    device_manager->add_modes( &current, 1, &mode, param );
    return STATUS_SUCCESS;
}

extern BOOL ios_drain_mouse_events( void );
extern LRESULT IOS_WindowMessage( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam );

static BOOL IOS_ProcessEvents( DWORD mask )
{
    ios_drain_mouse_events();

    return TRUE;
}

BOOL IOS_CreateWindow( HWND hwnd );
void IOS_DestroyWindow( HWND hwnd );
void IOS_ActivateWindow( HWND hwnd, HWND previous );
BOOL IOS_WindowPosChanging( HWND hwnd, UINT swp_flags, BOOL shaped, const struct window_rects *rects );
void IOS_WindowPosChanged( HWND hwnd, HWND insert_after, HWND owner_hint, UINT swp_flags,
                           const struct window_rects *new_rects, struct window_surface *surface );
BOOL IOS_CreateWindowSurface( HWND hwnd, BOOL layered, const RECT *surface_rect, struct window_surface **surface );
struct client_surface *IOS_CreateClientSurface( HWND hwnd, int format, BOOL raw );
UINT IOS_OpenGLInit( UINT version, const struct opengl_funcs *opengl_funcs,
                     const struct opengl_driver_funcs **driver_funcs );

extern void IOS_SetCursor( HWND hwnd, HCURSOR handle );
extern BOOL IOS_SetCursorPos( INT x, INT y );

static const struct user_driver_funcs ios_drv_funcs =
{
    .dc_funcs.pCreateCompatibleDC = IOS_CreateCompatibleDC,
    .dc_funcs.pCreateDC           = IOS_CreateDC,
    .dc_funcs.pDeleteDC           = IOS_DeleteDC,
    .dc_funcs.priority            = GDI_PRIORITY_GRAPHICS_DRV,

    .pChangeDisplaySettings = IOS_ChangeDisplaySettings,
    .pUpdateDisplayDevices  = IOS_UpdateDisplayDevices,
    .pProcessEvents         = IOS_ProcessEvents,
    .pWindowMessage         = IOS_WindowMessage,
    .pSetDesktopWindow      = IOS_SetDesktopWindow,
    .pSetCursor             = IOS_SetCursor,
    .pSetCursorPos          = IOS_SetCursorPos,

    .pCreateWindow          = IOS_CreateWindow,
    .pDestroyWindow         = IOS_DestroyWindow,
    .pActivateWindow        = IOS_ActivateWindow,
    .pWindowPosChanging     = IOS_WindowPosChanging,
    .pWindowPosChanged      = IOS_WindowPosChanged,
    .pCreateClientSurface   = IOS_CreateClientSurface,
    .pCreateWindowSurface   = IOS_CreateWindowSurface,

    .pVulkanInit            = IOS_VulkanInit,

    .pOpenGLInit            = IOS_OpenGLInit,
};

static NTSTATUS ios_init( void *arg )
{
    virtual_screen_rect.left   = 0;
    virtual_screen_rect.top    = 0;
    virtual_screen_rect.right  = screen_width;
    virtual_screen_rect.bottom = screen_height;
    monitor_rc_work = virtual_screen_rect;

    TRACE( "wineios.drv P4-1 init: %ux%u@%ubpp\n", screen_width, screen_height, screen_bpp );

    __wine_set_user_driver( &ios_drv_funcs, WINE_GDI_DRIVER_VERSION );
    return STATUS_SUCCESS;
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    ios_init,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_funcs) == unix_funcs_count );
