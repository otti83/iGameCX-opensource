#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <ctype.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <TargetConditionals.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "ntuser.h"
#include "wine/gdi_driver.h"
#include "wine/debug.h"
#include "igamecx_zone.h"
#include "wine/opengl_driver.h"
#include "wine/igamecx_child_frame.h"
#include "wine/igamecx_role_census.h"
#include "igamecx_child_frame_owner.h"
#include "wine/igx_presentation.h"
#include "wine/igx_slot_heap.h"

WINE_DEFAULT_DEBUG_CHANNEL(wgl);

static struct igx_cf_header_v1 *ios_cf;
static int ios_cf_fd = -1;
static uint64_t ios_cf_sequence;
static uint64_t ios_cf_heartbeat;
static uint32_t ios_cf_generation = 1, ios_cf_last_w, ios_cf_last_h;
static int ios_cf_invalid;
static struct igx_cf_owner_state ios_cf_owner;

static int ios_role_census_gate(void)
{
#if TARGET_OS_SIMULATOR
    const char *value = getenv("IGAMECX_SIM_STEAM_ROLE_CENSUS");
    return value && !strcmp(value, "1");
#else
    return 0;
#endif
}

static void ios_role_census_surface( enum igx_role_surface_outcome outcome )
{
    RTL_USER_PROCESS_PARAMETERS *params;
    struct igx_role_metadata metadata;
    unsigned int wine_pid;
    if (!ios_role_census_gate() || !(params = NtCurrentTeb()->Peb->ProcessParameters)) return;
    metadata = igx_role_classify( (const uint16_t *)params->ImagePathName.Buffer,
                                  params->ImagePathName.Length,
                                  (const uint16_t *)params->CommandLine.Buffer,
                                  params->CommandLine.Length );
    wine_pid = (unsigned int)(ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess;
    igx_role_write_surface( stderr, (unsigned int)getpid(), (unsigned int)getppid(), wine_pid,
                            &metadata, outcome );
}

static int ios_cf_gate(void)
{
#if TARGET_OS_SIMULATOR
    const char *value = getenv("IGAMECX_SIM_CHILD_FRAME_PROBE");
    return value && !strcmp(value, "1");
#else
    return 0;
#endif
}

static void ios_cf_detach(void)
{
    if (ios_cf) munmap( ios_cf, IGX_CF_TOTAL_BYTES );
    if (ios_cf_fd >= 0) close( ios_cf_fd );
    ios_cf = NULL; ios_cf_fd = -1;
}

static int ios_cf_attach(void)
{
    const char *name, *epoch_text, *cookie_text;
    uint64_t epoch, cookie;
    uint32_t expected;
    long page_size;
    off_t backing_bytes;
    struct stat st;

    if (!ios_cf_gate() || ios_cf_invalid) return 0;
    if (ios_cf) return 1;
    name = getenv("IGAMECX_CHILD_FRAME_SHM");
    epoch_text = getenv("IGAMECX_CHILD_FRAME_EPOCH");
    cookie_text = getenv("IGAMECX_CHILD_FRAME_COOKIE");
    if (!name || strncmp(name, "/igx.cf.", 8) || !epoch_text || !cookie_text) return 0;
    epoch = strtoull(epoch_text, NULL, 10); cookie = strtoull(cookie_text, NULL, 10);
    if (!epoch || !cookie) return 0;
    ios_cf_fd = shm_open(name, O_RDWR, 0);
    if (ios_cf_fd < 0) return 0;
    if (fcntl(ios_cf_fd, F_SETFD, FD_CLOEXEC) < 0)
    {
        ERR("child-frame producer attach REFUSED stage=cloexec name=%s errno=%d\n", name, errno);
        goto invalid;
    }
    if (fstat(ios_cf_fd, &st))
    {
        ERR("child-frame producer attach REFUSED stage=fstat name=%s errno=%d\n", name, errno);
        goto invalid;
    }
    page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0)
    {
        ERR("child-frame producer attach REFUSED stage=pagesize name=%s value=%ld errno=%d\n",
            name, page_size, errno);
        goto invalid;
    }
    backing_bytes = ((off_t)IGX_CF_TOTAL_BYTES + page_size - 1) / page_size * page_size;
    if (st.st_size != backing_bytes)
    {
        ERR("child-frame producer attach REFUSED stage=length name=%s actual=%lld expected=%lld "
            "logical=%u page=%ld\n", name, (long long)st.st_size, (long long)backing_bytes,
            IGX_CF_TOTAL_BYTES, page_size);
        goto invalid;
    }
    ios_cf = mmap(NULL, IGX_CF_TOTAL_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, ios_cf_fd, 0);
    if (ios_cf == MAP_FAILED)
    {
        ios_cf = NULL;
        ERR("child-frame producer attach REFUSED stage=mmap name=%s errno=%d\n", name, errno);
        goto invalid;
    }
    if (!atomic_is_lock_free(&ios_cf->lifecycle) || !atomic_is_lock_free(&ios_cf->heartbeat) ||
        atomic_load_explicit(&ios_cf->lifecycle, memory_order_acquire) != IGX_CF_LIFE_READY ||
        ios_cf->magic != IGX_CF_MAGIC || ios_cf->version != IGX_CF_VERSION ||
        ios_cf->header_bytes != IGX_CF_HEADER_BYTES || ios_cf->total_bytes != IGX_CF_TOTAL_BYTES ||
        ios_cf->session_epoch != epoch || ios_cf->session_cookie != cookie ||
        ios_cf->slot_count != IGX_CF_SLOT_COUNT || ios_cf->slot_capacity != IGX_CF_SLOT_CAPACITY)
    {
        ERR("child-frame producer attach REFUSED stage=header name=%s lock32=%d lock64=%d life=%u "
            "magic=%08x version=%u header=%u total=%u epoch=%llu/%llu cookie=%llu/%llu "
            "slots=%u/%u capacity=%u/%u\n", name,
            atomic_is_lock_free(&ios_cf->lifecycle), atomic_is_lock_free(&ios_cf->heartbeat),
            atomic_load_explicit(&ios_cf->lifecycle, memory_order_acquire), ios_cf->magic,
            ios_cf->version, ios_cf->header_bytes, ios_cf->total_bytes,
            ios_cf->session_epoch, epoch, ios_cf->session_cookie, cookie,
            ios_cf->slot_count, IGX_CF_SLOT_COUNT, ios_cf->slot_capacity, IGX_CF_SLOT_CAPACITY);
        goto invalid;
    }
    expected = IGX_CF_PRODUCER_NONE;
    if (!atomic_compare_exchange_strong_explicit(&ios_cf->producer_state, &expected,
                                                  IGX_CF_PRODUCER_CLAIMING,
                                                  memory_order_acq_rel, memory_order_acquire))
    {
        ERR("child-frame producer attach REFUSED stage=producer-cas name=%s observed=%u expected=%u\n",
            name, expected, IGX_CF_PRODUCER_NONE);
        goto invalid;
    }
    ios_cf->producer_pid = getpid(); ios_cf->producer_generation = 1;
    ios_cf->producer_cookie = cookie;
    atomic_store_explicit(&ios_cf->producer_state, IGX_CF_PRODUCER_ACTIVE, memory_order_release);
    ERR("child-frame producer ACTIVE pid=%u epoch=%llu cookie=%llu mapping=%s lockfree=1\n",
        ios_cf->producer_pid, epoch, cookie, name);
    return 1;
invalid:
    ios_cf_detach(); ios_cf_invalid = 1; return 0;
}

typedef void *EGLDisplayT;
typedef void *EGLConfigT;
typedef void *EGLSurfaceT;
typedef void *EGLContextT;
typedef void *EGLNativeWindowTypeT;
typedef int   EGLintT;
typedef unsigned int EGLBooleanT;
typedef intptr_t EGLAttribT;

#define EGL_FALSE_                     0
#define EGL_TRUE_                      1
#define EGL_NONE_                      0x3038
#define EGL_NO_DISPLAY_                ((EGLDisplayT)0)
#define EGL_NO_SURFACE_                ((EGLSurfaceT)0)
#define EGL_NO_CONTEXT_                ((EGLContextT)0)
#define EGL_DEFAULT_DISPLAY_           ((void *)0)
#define EGL_OPENGL_ES_API_             0x30A0
#define EGL_OPENGL_ES2_BIT_            0x0004
#define EGL_RENDERABLE_TYPE_           0x3040
#define EGL_SURFACE_TYPE_              0x3033
#define EGL_WINDOW_BIT_                0x0004
#define EGL_PBUFFER_BIT_               0x0001
#define EGL_RED_SIZE_                  0x3024
#define EGL_GREEN_SIZE_                0x3023
#define EGL_BLUE_SIZE_                 0x3022
#define EGL_ALPHA_SIZE_                0x3021
#define EGL_DEPTH_SIZE_                0x3025
#define EGL_STENCIL_SIZE_              0x3026
#define EGL_SAMPLES_                   0x3031
#define EGL_SAMPLE_BUFFERS_            0x3032
#define EGL_WIDTH_                     0x3057
#define EGL_HEIGHT_                    0x3056
#define EGL_CONTEXT_CLIENT_VERSION_    0x3098
#define EGL_PLATFORM_ANGLE_ANGLE_      0x3202
#define EGL_PLATFORM_ANGLE_TYPE_ANGLE_ 0x3203
#define EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE_ 0x3489
#define EGL_DRAW_                      0x3059
#define EGL_READ_                      0x305A

#define WGL_CONTEXT_MAJOR_VERSION_ARB_ 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB_ 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB_  0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB_ 0x00000001

struct egl_api
{
    EGLDisplayT (*GetPlatformDisplayEXT)( EGLintT platform, void *native, const EGLintT *attribs );
    EGLDisplayT (*GetDisplay)( void *native );
    EGLBooleanT (*Initialize)( EGLDisplayT dpy, EGLintT *major, EGLintT *minor );
    EGLBooleanT (*BindAPI)( EGLintT api );
    EGLBooleanT (*ChooseConfig)( EGLDisplayT, const EGLintT *, EGLConfigT *, EGLintT, EGLintT * );
    EGLBooleanT (*GetConfigAttrib)( EGLDisplayT, EGLConfigT, EGLintT attr, EGLintT *value );
    EGLSurfaceT (*CreateWindowSurface)( EGLDisplayT, EGLConfigT, EGLNativeWindowTypeT, const EGLintT * );
    EGLSurfaceT (*CreatePbufferSurface)( EGLDisplayT, EGLConfigT, const EGLintT * );
    EGLBooleanT (*DestroySurface)( EGLDisplayT, EGLSurfaceT );
    EGLContextT (*CreateContext)( EGLDisplayT, EGLConfigT, EGLContextT share, const EGLintT * );
    EGLBooleanT (*DestroyContext)( EGLDisplayT, EGLContextT );
    EGLBooleanT (*MakeCurrent)( EGLDisplayT, EGLSurfaceT draw, EGLSurfaceT read, EGLContextT );
    EGLBooleanT (*SwapBuffers)( EGLDisplayT, EGLSurfaceT );
    EGLBooleanT (*QuerySurface)( EGLDisplayT, EGLSurfaceT, EGLintT attr, EGLintT *value );
    EGLSurfaceT (*GetCurrentSurface)( EGLintT readdraw );
    EGLBooleanT (*SwapInterval)( EGLDisplayT, EGLintT );
    EGLintT     (*GetError)( void );
    const char *(*QueryString)( EGLDisplayT, EGLintT name );
    void       *(*GetProcAddress)( const char * );
};

static struct egl_api egl;
static void *egl_handle, *gles_handle, *gl4es_handle;
static EGLDisplayT egl_display = EGL_NO_DISPLAY_;
static EGLConfigT *egl_configs;
static UINT egl_config_count;
static UINT egl_srgb_first, egl_srgb_end;

struct ios_gl_drawable;

static int ios_live_window_surfaces;

static struct ios_gl_drawable *ios_layer_owner;
static void ios_layer_owner_evict( struct ios_gl_drawable *keep, HWND incoming );
static unsigned int ios_contexts_created;

static void (*p_initialize_gl4es)( void );
static void (*p_gl4es_set_error)( unsigned int error );
static void *(*p_gl4es_GetProcAddress)( const char * );
static BOOL gl4es_ready;

static void *(*p_NewGLState)( void *shared, int es2only );
static void  (*p_DeleteGLState)( void *state );
static void  (*p_ActivateGLState)( void *state );
static EGLContextT (*p_eglGetCurrentContext)( void );
struct ios_core_ctx;
struct ios_gl_state { struct ios_gl_state *next; EGLContextT ctx, share; void *glstate; int format; struct ios_core_ctx *core; struct ios_core_share *core_share; };
static struct ios_gl_state *ios_gl_states;
static pthread_mutex_t ios_gl_states_lock = PTHREAD_MUTEX_INITIALIZER;

static struct ios_gl_state *ios_gl_state_find( EGLContextT ctx )
{
    struct ios_gl_state *s;
    for (s = ios_gl_states; s; s = s->next) if (s->ctx == ctx) return s;
    return NULL;
}

static const struct opengl_drawable_funcs ios_surface_funcs;
static const struct opengl_drawable_funcs ios_pbuffer_funcs;

typedef void *(*ios_get_metal_layer_fn)( void );
typedef void (*ios_set_layer_owner_fn)( int owns );
typedef int (*ios_configure_layer_fn)( void *layer, unsigned int w, unsigned int h );
typedef unsigned long long (*ios_layer_acquire_fn)( int kind, const char *who );
typedef void (*ios_layer_release_fn)( unsigned long long token );
#define IOS_LAYER_OWNER_GL 3

typedef void *(*ios_client_layer_create_fn)( void *parent, unsigned w, unsigned h );
typedef int   (*ios_client_layer_resize_fn)( void *layer, unsigned w, unsigned h );
typedef void  (*ios_client_layer_destroy_fn)( void *layer );

static BOOL ios_use_client_layer(void)
{
    static int cached = -1;
    if (cached < 0)
    {
        const char *v = getenv( "IGAMECX_GL_CLIENT_LAYER" );
        cached = (v && !strcmp( v, "1" )) ? 1 : 0;
        if (cached)
            ERR( "IGAMECX_GL_CLIENT_LAYER=1: the EGL window surface will be a GL-OWNED child "
                 "layer sized to the guest client rect, not the host presentation layer. "
                 "EXPERIMENTAL (P6-173 track 3-B).\n" );
    }
    return cached == 1;
}

static BOOL ios_strict_window_ownership(void)
{
#if TARGET_OS_SIMULATOR
    const char *value = getenv( "IGAMECX_SIM_CHILD_FRAME_WINDOW_OWNERSHIP" );
    return value && !strcmp( value, "1" );
#else
    return FALSE;
#endif
}

static void *ios_client_layer_create( void *parent, unsigned w, unsigned h )
{
    static ios_client_layer_create_fn fn;
    static int tried;
    if (!tried)
    {
        fn = (ios_client_layer_create_fn)dlsym( RTLD_DEFAULT, "igamecx_ios_create_client_layer" );
        tried = 1;
        if (!fn) ERR( "IGAMECX_GL_CLIENT_LAYER=1 but the host has no "
                      "igamecx_ios_create_client_layer -- falling back to the host layer\n" );
    }
    return fn ? fn( parent, w, h ) : NULL;
}

static void ios_client_layer_resize( void *layer, unsigned w, unsigned h )
{
    static ios_client_layer_resize_fn fn;
    static int tried;
    if (!tried) { fn = (ios_client_layer_resize_fn)dlsym( RTLD_DEFAULT, "igamecx_ios_resize_client_layer" ); tried = 1; }
    if (fn && layer) fn( layer, w, h );
}

static void ios_client_layer_destroy( void *layer )
{
    static ios_client_layer_destroy_fn fn;
    static int tried;
    if (!tried) { fn = (ios_client_layer_destroy_fn)dlsym( RTLD_DEFAULT, "igamecx_ios_destroy_client_layer" ); tried = 1; }
    if (fn && layer) fn( layer );
}

static BOOL ios_size_layer_to_client(void)
{
    static int cached = -1;
    const char *v;

    if (cached < 0)
    {
        v = getenv( "IGAMECX_GL_LAYER_SIZE" );
        cached = (v && !strcmp( v, "client" )) ? 1 : 0;
        if (cached)
            ERR( "IGAMECX_GL_LAYER_SIZE=client: sizing the CAMetalLayer to the guest client rect "
                 "(known not to take effect on the macOS lane -- ANGLE recomputes drawableSize "
                 "from bounds x contentsScale)\n" );
    }
    return cached == 1;
}

static ios_configure_layer_fn ios_resolve_configure_layer(void)
{
    static ios_configure_layer_fn fn;
    static int tried;

    if (!tried)
    {
        fn = (ios_configure_layer_fn)dlsym( RTLD_DEFAULT, "igamecx_ios_configure_metal_layer" );
        tried = 1;
        if (!fn) WARN( "host does not export igamecx_ios_configure_metal_layer; "
                       "the GL surface will keep the host's layer size and the guest will "
                       "draw into a sub-rectangle of it\n" );
    }
    return fn;
}

static BOOL ios_client_size( HWND hwnd, UINT *width, UINT *height )
{
    RECT rect = {0};

    if (!hwnd) return FALSE;
    if (!NtUserGetClientRect( hwnd, &rect, NtUserGetDpiForWindow( hwnd ) )) return FALSE;
    if (rect.right <= rect.left || rect.bottom <= rect.top) return FALSE;
    *width  = rect.right - rect.left;
    *height = rect.bottom - rect.top;
    return TRUE;
}

static void ios_signal_gl_owns_layer( int owns )
{
    static ios_set_layer_owner_fn fn;
    static int tried;

    if (!tried)
    {
        fn = (ios_set_layer_owner_fn)dlsym( RTLD_DEFAULT, "igamecx_ios_set_vulkan_owns_layer" );
        tried = 1;
        if (!fn) WARN( "host does not export igamecx_ios_set_vulkan_owns_layer; "
                       "the host framebuffer presenter will compete with GL for the layer\n" );
    }
    if (fn) fn( owns );
}

static unsigned long long ios_layer_lease_acquire( const char *who )
{
    static ios_layer_acquire_fn fn;
    static int tried;

    if (!tried)
    {
        fn = (ios_layer_acquire_fn)dlsym( RTLD_DEFAULT, "igamecx_ios_layer_acquire" );
        tried = 1;
        if (!fn) WARN( "host has no igamecx_ios_layer_acquire (pre-P6-173 host): falling back to "
                       "the Bool, which cannot be released per-surface\n" );
    }
    if (fn) return fn( IOS_LAYER_OWNER_GL, who );
    ios_signal_gl_owns_layer( 1 );
    return 0;
}

static void ios_layer_lease_release( unsigned long long token )
{
    static ios_layer_release_fn fn;
    static int tried;

    if (!tried)
    {
        fn = (ios_layer_release_fn)dlsym( RTLD_DEFAULT, "igamecx_ios_layer_release" );
        tried = 1;
    }
    if (fn && token) fn( token );
}

#define IOS_OWNED_CONTEXT ((UINT_PTR)1 << 62)

static void ios_retire_surface( void *surface )
{
    egl.DestroySurface( egl_display, surface );
}

static EGLSurfaceT ios_own_surface( EGLSurfaceT surface )
{
    if (surface) igx_slot_own( surface, IGX_SLOT_OBJECT, ios_retire_surface );
    return surface;
}

static EGLSurfaceT ios_create_window_surface( EGLConfigT config, EGLNativeWindowTypeT window, const EGLintT *attribs )
{
    return ios_own_surface( egl.CreateWindowSurface( egl_display, config, window, attribs ) );
}

static void ios_destroy_surface( EGLSurfaceT surface )
{
    igx_slot_disown( (UINT_PTR)surface );
    egl.DestroySurface( egl_display, surface );
}

struct ios_gl_drawable
{
    struct opengl_drawable base;
    EGLSurfaceT surface;
    uint64_t last_swap;
    BOOL is_window;
    unsigned long long layer_lease;
    void *client_layer;
    void *native_layer;
    UINT  client_w, client_h;
    UINT64 present_token;
};

static const igx_host_presentation_v1 *ios_present_svc(void)
{
    static const igx_host_presentation_v1 *svc;
    static int resolved;
    if (!resolved)
    {
        igx_host_presentation_get_v1_fn get =
            (igx_host_presentation_get_v1_fn)dlsym( RTLD_DEFAULT, "igx_host_presentation_get_v1" );
        const igx_host_presentation_v1 *t = get ? get() : NULL;
        if (t && t->version >= 1 && t->struct_size >= IGX_PRESENTATION_BASE_SIZE) svc = t;
        resolved = 1;
    }
    return svc;
}

static struct ios_gl_drawable *impl_from_opengl_drawable( struct opengl_drawable *base )
{
    return CONTAINING_RECORD( base, struct ios_gl_drawable, base );
}

static const char *ios_executable_dir(void)
{
    static char dir[1024];
    static int tried;

    if (!tried)
    {
        uint32_t size = sizeof(dir);
        char *slash;

        tried = 1;
        if (_NSGetExecutablePath( dir, &size )) dir[0] = 0;
        else if ((slash = strrchr( dir, '/' ))) *slash = 0;
        else dir[0] = 0;
    }
    return dir[0] ? dir : NULL;
}

static void *ios_dlopen_any( const char *env_name, const char *const *names )
{
    const char *override = getenv( env_name );
    char path[1200];
    void *handle;
    int i;

    if (override && *override)
    {
        if ((handle = dlopen( override, RTLD_NOW | RTLD_GLOBAL ))) return handle;
        ERR( "%s=%s could not be loaded: %s\n", env_name, override, dlerror() );
        return NULL;
    }
    for (i = 0; names[i]; i++)
    {
        const char *name = names[i];

        if (!strncmp( name, "@bundle/", 8 ))
        {
            const char *dir = ios_executable_dir();

            if (!dir) continue;
            snprintf( path, sizeof(path), "%s/%s", dir, name + 8 );
            name = path;
        }
        if ((handle = dlopen( name, RTLD_NOW | RTLD_GLOBAL ))) return handle;
    }
    return NULL;
}

static BOOL ios_load_backend(void)
{
    static const char *const egl_names[] =
    {
        "libEGL.dylib", "@rpath/libEGL.dylib",
        "@bundle/Frameworks/libEGL.framework/libEGL",
        "@bundle/Frameworks/libEGL.dylib",
        "libEGL.framework/libEGL", "@rpath/libEGL.framework/libEGL",
        NULL
    };
    static const char *const gles_names[] =
    {
        "libGLESv2.dylib", "@rpath/libGLESv2.dylib",
        "@bundle/Frameworks/libGLESv2.framework/libGLESv2",
        "@bundle/Frameworks/libGLESv2.dylib",
        "libGLESv2.framework/libGLESv2", "@rpath/libGLESv2.framework/libGLESv2",
        NULL
    };
    static const char *const gl4es_names[] =
    {
        "libgl4es.dylib", "@rpath/libgl4es.dylib",
        "@bundle/Frameworks/libgl4es.dylib",
        "@bundle/Frameworks/gl4es.framework/gl4es",
        "libGL.dylib", NULL
    };

    if (!(egl_handle = ios_dlopen_any( "IGAMECX_ANGLE_EGL", egl_names )))
    {
        WARN( "no ANGLE libEGL on this lane: %s\n", dlerror() );
        return FALSE;
    }
    if (!(gles_handle = ios_dlopen_any( "IGAMECX_ANGLE_GLESV2", gles_names )))
        WARN( "no ANGLE libGLESv2 by name; relying on libEGL to have loaded it\n" );

    if (!(gl4es_handle = ios_dlopen_any( "IGAMECX_GL4ES", gl4es_names )))
    {
        WARN( "no gl4es on this lane: %s -- desktop GL cannot be provided over ES\n", dlerror() );
        return FALSE;
    }
    p_initialize_gl4es     = dlsym( gl4es_handle, "initialize_gl4es" );
    p_gl4es_set_error = dlsym( gl4es_handle, "gl4es_igx_set_error" );
    p_gl4es_GetProcAddress = dlsym( gl4es_handle, "gl4es_GetProcAddress" );
    p_NewGLState      = dlsym( gl4es_handle, "NewGLState" );
    p_DeleteGLState   = dlsym( gl4es_handle, "DeleteGLState" );
    p_ActivateGLState = dlsym( gl4es_handle, "ActivateGLState" );
    if (!p_NewGLState || !p_DeleteGLState || !p_ActivateGLState)
    {
        ERR( "gl4es does not export NewGLState/DeleteGLState/ActivateGLState: every GL context of this process "
             "shares one gl4es state (a second context or thread will see the first one's state)\n" );
        p_NewGLState = NULL;
    }
    if (!p_initialize_gl4es || !p_gl4es_GetProcAddress)
    {
        ERR( "gl4es is loaded but does not export initialize_gl4es/gl4es_GetProcAddress\n" );
        return FALSE;
    }

#define EGL_SYM(name) \
    do { \
        if (!(egl.name = dlsym( egl_handle, "egl" #name ))) \
        { ERR( "libEGL has no egl%s\n", #name ); return FALSE; } \
    } while (0)
    EGL_SYM(GetDisplay);        EGL_SYM(Initialize);    EGL_SYM(BindAPI);
    EGL_SYM(ChooseConfig);      EGL_SYM(GetConfigAttrib);
    EGL_SYM(CreateWindowSurface); EGL_SYM(CreatePbufferSurface); EGL_SYM(DestroySurface);
    EGL_SYM(CreateContext);     EGL_SYM(DestroyContext); EGL_SYM(MakeCurrent);
    EGL_SYM(SwapBuffers);       EGL_SYM(SwapInterval);
    EGL_SYM(QuerySurface);      EGL_SYM(GetCurrentSurface);
    EGL_SYM(GetError);          EGL_SYM(QueryString);   EGL_SYM(GetProcAddress);
#undef EGL_SYM
    egl.GetPlatformDisplayEXT = dlsym( egl_handle, "eglGetPlatformDisplayEXT" );
    p_eglGetCurrentContext = dlsym( egl_handle, "eglGetCurrentContext" );
    return TRUE;
}

static BOOL ios_open_display(void)
{
    EGLintT major = 0, minor = 0;

    {
        const char *features[3] = { NULL };
        void *(*get_platform_display)( unsigned int, void *, const intptr_t * ) = dlsym( egl_handle, "eglGetPlatformDisplay" );
        const char *knob = getenv( "IGAMECX_ANGLE_RUNTIME_COMPARE" );
        const char *swizzle = getenv( "IGAMECX_ANGLE_SWIZZLE" );
        int count = 0;

        if (!(knob && knob[0] == '0')) features[count++] = "allowRuntimeSamplerCompareMode";
        if (!(swizzle && swizzle[0] == '0')) features[count++] = "hasTextureSwizzle";
        if (get_platform_display && count)
        {
            intptr_t attrs[] = { EGL_PLATFORM_ANGLE_TYPE_ANGLE_, EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE_,
                                 0x3466 , (intptr_t)features, EGL_NONE_ };
            egl_display = get_platform_display( EGL_PLATFORM_ANGLE_ANGLE_, EGL_DEFAULT_DISPLAY_, attrs );
            if (egl_display == EGL_NO_DISPLAY_) WARN( "eglGetPlatformDisplay with feature overrides failed, egl error %#x\n", egl.GetError() );
        }
    }
    if (egl_display == EGL_NO_DISPLAY_ && egl.GetPlatformDisplayEXT)
    {
        EGLintT attrs[] = { EGL_PLATFORM_ANGLE_TYPE_ANGLE_, EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE_, EGL_NONE_ };
        egl_display = egl.GetPlatformDisplayEXT( EGL_PLATFORM_ANGLE_ANGLE_, EGL_DEFAULT_DISPLAY_, attrs );
    }
    if (egl_display == EGL_NO_DISPLAY_)
    {
        WARN( "eglGetPlatformDisplayEXT(METAL) unavailable, falling back to eglGetDisplay\n" );
        egl_display = egl.GetDisplay( EGL_DEFAULT_DISPLAY_ );
    }
    if (egl_display == EGL_NO_DISPLAY_) { ERR( "no EGL display\n" ); return FALSE; }
    if (!egl.Initialize( egl_display, &major, &minor ))
    {
        ERR( "eglInitialize failed, egl error %#x\n", egl.GetError() );
        return FALSE;
    }
    if (!egl.BindAPI( EGL_OPENGL_ES_API_ ))
        WARN( "eglBindAPI(ES) failed, egl error %#x\n", egl.GetError() );

    TRACE( "EGL %d.%d, vendor %s, version %s\n", major, minor,
           debugstr_a(egl.QueryString( egl_display, 0x3053 )),
           debugstr_a(egl.QueryString( egl_display, 0x3054 )) );
    return TRUE;
}

static BOOL ios_collect_configs(void)
{
    EGLintT attrs[] =
    {
        EGL_RENDERABLE_TYPE_, EGL_OPENGL_ES2_BIT_,
        EGL_SURFACE_TYPE_, EGL_WINDOW_BIT_ | EGL_PBUFFER_BIT_,
        EGL_NONE_
    };
    EGLintT count = 0;

    if (!egl.ChooseConfig( egl_display, attrs, NULL, 0, &count ) || count <= 0)
    {
        ERR( "no ES2 window+pbuffer EGL configs, egl error %#x\n", egl.GetError() );
        return FALSE;
    }
    {
        EGLintT any[] = { EGL_RENDERABLE_TYPE_, EGL_OPENGL_ES2_BIT_, EGL_SURFACE_TYPE_, EGL_WINDOW_BIT_ | EGL_PBUFFER_BIT_,
                          0x3339 , -1 , EGL_NONE_ };
        EGLintT all_count = 0, i, n = 0, pass;
        const char *extensions = egl.QueryString( egl_display, 0x3055 );
        BOOL srgb = extensions && strstr( extensions, "EGL_KHR_gl_colorspace" );
        EGLConfigT *all;

        if (!extensions || !strstr( extensions, "EGL_EXT_pixel_format_float" )) any[4] = EGL_NONE_;
        if (!egl.ChooseConfig( egl_display, any, NULL, 0, &all_count ) || all_count <= 0) return FALSE;
        if (!(all = calloc( all_count, sizeof(*all) ))) return FALSE;
        if (!(egl_configs = calloc( 2 * all_count, sizeof(*egl_configs) )) ||
            !egl.ChooseConfig( egl_display, any, all, all_count, &all_count ) || all_count <= 0)
        {
            free( all );
            free( egl_configs );
            egl_configs = NULL;
            return FALSE;
        }
        for (pass = 0; pass < 3; pass++)
        {
            if (pass == 1) egl_srgb_first = n;
            for (i = 0; i < all_count; i++)
            {
                EGLintT red = 0;
                egl.GetConfigAttrib( egl_display, all[i], EGL_RED_SIZE_, &red );
                if (pass == 0 ? red <= 8 : pass == 1 ? (srgb && red == 8) : red > 8) egl_configs[n++] = all[i];
            }
            if (pass == 1) egl_srgb_end = n;
        }
        free( all );
        count = n;
    }
    egl_config_count = count;
    TRACE( "%u EGL configs usable as pixel formats\n", egl_config_count );
    return TRUE;
}

static const EGLintT *srgb_attribs_for_format( int format )
{
    static const EGLintT srgb[] = { 0x309D , 0x3089 , EGL_NONE_ };
    return format > egl_srgb_first && format <= egl_srgb_end ? srgb : NULL;
}

static EGLConfigT config_for_format( int format )
{
    if (format < 1 || (UINT)format > egl_config_count) return NULL;
    return egl_configs[format - 1];
}

static struct ios_gl_census
{
    unsigned int clear, draw_arrays, draw_elements, bind_fbo, use_program, link_program;
    unsigned int reported_clear, reported_draw_arrays, reported_draw_elements;
    unsigned int clear_fbo0, draws_fbo0, reported_clear_fbo0, reported_draws_fbo0;
    unsigned int frame_draws, frame_draws_fbo0, frame_clears;
    GLuint current_fbo;
    GLuint last_nonzero_draw_fbo;
    struct { GLuint fbo; unsigned int draws; } dest[16];
    unsigned int dest_overflow;
    unsigned int uniform1i_high, limit_queries, activetex_high;
    GLuint last_fbo, last_program;
    struct
    {
        GLuint program;
        GLuint tex[32];
        GLint  active_texture;
        GLint  viewport[4], scissor[4];
        GLint  blend, depth_test, cull_face, scissor_test;
        GLint  blend_src_rgb, blend_dst_rgb;
        GLint  colour_mask;
        GLenum mode;
        GLsizei count;
        GLint  link_status, validate_status, active_attribs, active_uniforms;
        GLint  array_buffer, element_buffer;
        GLuint attrib_enabled_mask;
        GLint  a0_size, a0_type, a0_stride, a0_buffer;
        GLfloat generic[8][4];
    } window_draw[7];
    unsigned int window_draws_seen;
    unsigned int scene_draws_seen;
    GLuint scene_fbo;
    GLfloat clear_color[4];
    GLint scissor[4];
    int scissor_enabled;
} ios_census;

static void (*real_glClear)( GLbitfield );
static void (*real_glClearColor)( GLfloat, GLfloat, GLfloat, GLfloat );
static void (*real_glDrawArrays)( GLenum, GLint, GLsizei );
static void (*real_glDrawElements)( GLenum, GLsizei, GLenum, const void * );
static void (*real_glBindFramebuffer)( GLenum, GLuint );
static void (*real_glUseProgram)( GLuint );
static void (*real_glLinkProgram)( GLuint );
static void (*real_glScissor)( GLint, GLint, GLsizei, GLsizei );
static void (*real_glEnable)( GLenum );
static void (*real_glDisable)( GLenum );
static void (*real_glUniform1i)( GLint, GLint );
static void (*real_glGetIntegerv)( GLenum, GLint * );
static void (*real_glActiveTexture)( GLenum );

#ifndef GL_SCISSOR_TEST
#define GL_SCISSOR_TEST 0x0C11
#endif

#ifndef GL_CURRENT_PROGRAM
#define GL_CURRENT_PROGRAM      0x8B8D
#endif
#define IOS_GL_ACTIVE_TEXTURE   0x84E0
#define IOS_GL_TEXTURE0         0x84C0
#define IOS_GL_TEXTURE_BINDING_2D 0x8069
#define IOS_GL_BLEND            0x0BE2
#define IOS_GL_DEPTH_TEST       0x0B71
#define IOS_GL_CULL_FACE        0x0B44
#define IOS_GL_BLEND_SRC_RGB    0x80C9
#define IOS_GL_BLEND_DST_RGB    0x80C8
#define IOS_GL_COLOR_WRITEMASK  0x0C23
#define IOS_GL_TEXTURE_INTERNAL_FORMAT 0x1003
#define IOS_GL_LINK_STATUS      0x8B82
#define IOS_GL_VALIDATE_STATUS  0x8B83
#define IOS_GL_ACTIVE_UNIFORMS  0x8B86
#define IOS_GL_ACTIVE_ATTRIBUTES 0x8B89
#define IOS_GL_ARRAY_BUFFER_BINDING 0x8894
#define IOS_GL_ELEMENT_ARRAY_BUFFER_BINDING 0x8895
#define IOS_GL_VAA_ENABLED      0x8622
#define IOS_GL_VAA_SIZE         0x8623
#define IOS_GL_VAA_STRIDE       0x8624
#define IOS_GL_VAA_TYPE         0x8625
#define IOS_GL_VAA_BUFFER_BINDING 0x889F
#define IOS_GL_CURRENT_VERTEX_ATTRIB 0x8626

static void (*p_census_getintegerv)( GLenum, GLint * );
static void (*p_census_getbooleanv)( GLenum, unsigned char * );
static void (*p_census_activetexture)( GLenum );
static void (*p_census_getprogramiv)( GLuint, GLenum, GLint * );
static void (*p_census_getvaa)( GLuint, GLenum, GLint * );
static void (*p_census_getvaafv)( GLuint, GLenum, GLfloat * );

static void ios_census_dest( GLuint fbo )
{
    unsigned int k;
    for (k = 0; k < 16; k++)
    {
        if (ios_census.dest[k].fbo == fbo && ios_census.dest[k].draws) { ios_census.dest[k].draws++; return; }
        if (!ios_census.dest[k].draws) { ios_census.dest[k].fbo = fbo; ios_census.dest[k].draws = 1; return; }
    }
    ios_census.dest_overflow++;
}

static void ios_census_capture( unsigned int i, GLenum mode, GLsizei count );

static void ios_census_scene_draw( GLuint fbo, GLenum mode, GLsizei count )
{
    if (fbo != ios_census.scene_fbo) return;
    if (ios_census.scene_draws_seen < 3)
        ios_census_capture( 4 + ios_census.scene_draws_seen, mode, count );
    ios_census.scene_draws_seen++;
}

static void ios_census_window_draw( GLenum mode, GLsizei count )
{
    unsigned int i = ios_census.window_draws_seen;

    if (i >= 4 || !p_census_getintegerv) { ios_census.window_draws_seen++; return; }
    ios_census.window_draws_seen++;
    ios_census_capture( i, mode, count );
}

static void ios_census_capture( unsigned int i, GLenum mode, GLsizei count )
{
    GLint prev_active = IOS_GL_TEXTURE0;
    unsigned char mask[4] = {0,0,0,0};

    if (i >= 7 || !p_census_getintegerv) return;

    p_census_getintegerv( GL_CURRENT_PROGRAM, (GLint *)&ios_census.window_draw[i].program );
    p_census_getintegerv( IOS_GL_ACTIVE_TEXTURE, &prev_active );
    ios_census.window_draw[i].active_texture = prev_active;
    if (p_census_activetexture)
    {
        unsigned int u;
        for (u = 0; u < 32; u++)
        {
            p_census_activetexture( IOS_GL_TEXTURE0 + u );
            p_census_getintegerv( IOS_GL_TEXTURE_BINDING_2D, (GLint *)&ios_census.window_draw[i].tex[u] );
        }
        p_census_activetexture( (GLenum)prev_active );
    }
    else p_census_getintegerv( IOS_GL_TEXTURE_BINDING_2D, (GLint *)&ios_census.window_draw[i].tex[0] );
    p_census_getintegerv( GL_VIEWPORT, ios_census.window_draw[i].viewport );
    p_census_getintegerv( GL_SCISSOR_BOX, ios_census.window_draw[i].scissor );
    p_census_getintegerv( IOS_GL_BLEND_SRC_RGB, &ios_census.window_draw[i].blend_src_rgb );
    p_census_getintegerv( IOS_GL_BLEND_DST_RGB, &ios_census.window_draw[i].blend_dst_rgb );
    if (p_census_getbooleanv)
    {
        unsigned char b = 0;
        p_census_getbooleanv( IOS_GL_BLEND, &b );      ios_census.window_draw[i].blend = b;
        p_census_getbooleanv( IOS_GL_DEPTH_TEST, &b ); ios_census.window_draw[i].depth_test = b;
        p_census_getbooleanv( IOS_GL_CULL_FACE, &b );  ios_census.window_draw[i].cull_face = b;
        p_census_getbooleanv( GL_SCISSOR_TEST, &b );   ios_census.window_draw[i].scissor_test = b;
        p_census_getbooleanv( IOS_GL_COLOR_WRITEMASK, mask );
    }
    ios_census.window_draw[i].colour_mask =
        (mask[0] ? 8 : 0) | (mask[1] ? 4 : 0) | (mask[2] ? 2 : 0) | (mask[3] ? 1 : 0);
    ios_census.window_draw[i].mode  = mode;
    ios_census.window_draw[i].count = count;

    if (p_census_getprogramiv)
    {
        GLuint prog = ios_census.window_draw[i].program;
        p_census_getprogramiv( prog, IOS_GL_LINK_STATUS, &ios_census.window_draw[i].link_status );
        p_census_getprogramiv( prog, IOS_GL_VALIDATE_STATUS, &ios_census.window_draw[i].validate_status );
        p_census_getprogramiv( prog, IOS_GL_ACTIVE_ATTRIBUTES, &ios_census.window_draw[i].active_attribs );
        p_census_getprogramiv( prog, IOS_GL_ACTIVE_UNIFORMS, &ios_census.window_draw[i].active_uniforms );
    }
    p_census_getintegerv( IOS_GL_ARRAY_BUFFER_BINDING, &ios_census.window_draw[i].array_buffer );
    p_census_getintegerv( IOS_GL_ELEMENT_ARRAY_BUFFER_BINDING, &ios_census.window_draw[i].element_buffer );
    if (p_census_getvaa)
    {
        unsigned int a;
        int first = -1;
        ios_census.window_draw[i].attrib_enabled_mask = 0;
        for (a = 0; a < 8; a++)
        {
            GLint on = 0;
            p_census_getvaa( a, IOS_GL_VAA_ENABLED, &on );
            if (on) { ios_census.window_draw[i].attrib_enabled_mask |= 1u << a; if (first < 0) first = (int)a; }
        }
        if (p_census_getvaafv)
            for (a = 0; a < 8; a++)
                p_census_getvaafv( a, IOS_GL_CURRENT_VERTEX_ATTRIB, ios_census.window_draw[i].generic[a] );
        if (first >= 0)
        {
            p_census_getvaa( (GLuint)first, IOS_GL_VAA_SIZE, &ios_census.window_draw[i].a0_size );
            p_census_getvaa( (GLuint)first, IOS_GL_VAA_TYPE, &ios_census.window_draw[i].a0_type );
            p_census_getvaa( (GLuint)first, IOS_GL_VAA_STRIDE, &ios_census.window_draw[i].a0_stride );
            p_census_getvaa( (GLuint)first, IOS_GL_VAA_BUFFER_BINDING, &ios_census.window_draw[i].a0_buffer );
        }
    }
}

static void ios_census_glClear( GLbitfield mask )
{
    ios_census.clear++; ios_census.frame_clears++;
    if (!ios_census.current_fbo) ios_census.clear_fbo0++;
    real_glClear( mask );
}
static void ios_census_glClearColor( GLfloat r, GLfloat g, GLfloat b, GLfloat a )
{
    ios_census.clear_color[0] = r; ios_census.clear_color[1] = g;
    ios_census.clear_color[2] = b; ios_census.clear_color[3] = a;
    real_glClearColor( r, g, b, a );
}
static void ios_census_glDrawArrays( GLenum mode, GLint first, GLsizei count )
{
    ios_census.draw_arrays++; ios_census.frame_draws++;
    if (!ios_census.current_fbo)
    {
        ios_census.draws_fbo0++; ios_census.frame_draws_fbo0++;
        ios_census_window_draw( mode, count );
    }
    else
    {
        ios_census.last_nonzero_draw_fbo = ios_census.current_fbo;
        ios_census_dest( ios_census.current_fbo );
        ios_census_scene_draw( ios_census.current_fbo, mode, count );
    }
    real_glDrawArrays( mode, first, count );
}
static void ios_census_glDrawElements( GLenum mode, GLsizei count, GLenum type, const void *indices )
{
    ios_census.draw_elements++; ios_census.frame_draws++;
    if (!ios_census.current_fbo)
    {
        ios_census.draws_fbo0++; ios_census.frame_draws_fbo0++;
        ios_census_window_draw( mode, count );
    }
    else
    {
        ios_census.last_nonzero_draw_fbo = ios_census.current_fbo;
        ios_census_dest( ios_census.current_fbo );
        ios_census_scene_draw( ios_census.current_fbo, mode, count );
    }
    real_glDrawElements( mode, count, type, indices );
}
static void ios_census_glBindFramebuffer( GLenum target, GLuint fb )
{
    ios_census.bind_fbo++;
    ios_census.last_fbo = fb;
    if (target == 0x8D40 || target == 0x8CA9) ios_census.current_fbo = fb;
    real_glBindFramebuffer( target, fb );
}
static void ios_census_glUniform1i( GLint location, GLint v0 )
{
    if (v0 >= 16 && ios_census.uniform1i_high < 16)
    {
        ios_census.uniform1i_high++;
        ERR( "🔴 guest set glUniform1i(location %d, %d) -- program %u. A sampler pointing past "
             "MAX_TEXTURE_IMAGE_UNITS cannot sample anything\n",
             location, v0, ios_census.last_program );
    }
    real_glUniform1i( location, v0 );
}

static void ios_census_glGetIntegerv( GLenum pname, GLint *params )
{
    real_glGetIntegerv( pname, params );
    if (!params) return;
    if (pname == 0x8872 || pname == 0x8B4D || pname == 0x8B4C)
    {
        if (ios_census.limit_queries < 12)
        {
            ios_census.limit_queries++;
            ERR( "guest asked for %s and was told %d\n",
                 pname == 0x8872 ? "GL_MAX_TEXTURE_IMAGE_UNITS" :
                 pname == 0x8B4D ? "GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS" :
                                   "GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS", *params );
        }
    }
}

static void ios_census_glActiveTexture( GLenum texture )
{
    unsigned int u = (unsigned int)(texture - 0x84C0);

    real_glActiveTexture( texture );
    if (u >= 16 && ios_census.activetex_high < 16)
    {
        GLint back = -1;
        ios_census.activetex_high++;
        if (real_glGetIntegerv) real_glGetIntegerv( IOS_GL_ACTIVE_TEXTURE, &back );
        ERR( "🔴 guest asked for texture unit %u; the active unit afterwards is %d%s\n",
             u, back < 0 ? -1 : back - 0x84C0,
             (back >= 0 && (unsigned int)(back - 0x84C0) != u)
                 ? "  -- THE REQUEST WAS DROPPED" : "" );
    }
}

static void ios_census_glUseProgram( GLuint p )
{ ios_census.use_program++; ios_census.last_program = p; real_glUseProgram( p ); }
static void ios_census_glLinkProgram( GLuint p )
{ ios_census.link_program++; real_glLinkProgram( p ); }
static void ios_census_glScissor( GLint x, GLint y, GLsizei w, GLsizei h )
{
    ios_census.scissor[0] = x; ios_census.scissor[1] = y;
    ios_census.scissor[2] = w; ios_census.scissor[3] = h;
    real_glScissor( x, y, w, h );
}
static void ios_census_glEnable( GLenum cap )
{ if (cap == GL_SCISSOR_TEST) ios_census.scissor_enabled = 1; real_glEnable( cap ); }
static void ios_census_glDisable( GLenum cap )
{ if (cap == GL_SCISSOR_TEST) ios_census.scissor_enabled = 0; real_glDisable( cap ); }

static BOOL ios_census_armed(void)
{
    static int cached = -1;
    const char *v;

    if (cached < 0)
    {
        v = getenv( "IGAMECX_GL_CALL_CENSUS" );
        cached = (v && v[0] == '1' && v[1] == 0) ? 1 : 0;
        if (cached) ERR( "IGAMECX_GL_CALL_CENSUS=1: counting clears, draws, program and "
                         "framebuffer binds at the driver seam\n" );
    }
    return cached == 1;
}

static void *ios_census_wrap( const char *name, void *real )
{
    if (!real) return NULL;
#define CENSUS(n) if (!strcmp( name, #n )) { real_##n = real; return ios_census_##n; }
    CENSUS(glClear) CENSUS(glClearColor) CENSUS(glDrawArrays) CENSUS(glDrawElements)
    CENSUS(glBindFramebuffer) CENSUS(glUseProgram) CENSUS(glLinkProgram)
    CENSUS(glScissor) CENSUS(glEnable) CENSUS(glDisable)
    CENSUS(glUniform1i) CENSUS(glGetIntegerv) CENSUS(glActiveTexture)
#undef CENSUS
    return NULL;
}

#include "opengl_core.h"
#include "gl_dispatch.h"

static void *ios_gl_get_proc_address( const char *name )
{
    void *proc = p_gl4es_GetProcAddress ? p_gl4es_GetProcAddress( name ) : NULL;
    void *core = NULL;
    unsigned int lo = 0, hi = ARRAY_SIZE(gl_dispatch_table);

    if (!proc && egl.GetProcAddress && !ios_core_enabled()) proc = egl.GetProcAddress( name );
    if (proc && ios_census_armed())
    {
        void *wrapper = ios_census_wrap( name, proc );
        if (wrapper) proc = wrapper;
    }
    if (!ios_core_enabled()) return proc;

    while (lo < hi)
    {
        unsigned int mid = (lo + hi) / 2;
        int cmp = strcmp( name, gl_dispatch_table[mid].name );
        if (!cmp)
        {
            const struct gl_dispatch_entry *entry = &gl_dispatch_table[mid];
            core = ios_core_resolve( name );
            *entry->compat = proc ? proc : entry->none;
            *entry->core = core ? core : entry->none;
            return entry->entry;
        }
        if (cmp < 0) hi = mid; else lo = mid + 1;
    }
    return proc;
}

static UINT ios_init_pixel_formats( UINT *onscreen_count )
{
    *onscreen_count = egl_config_count;
    return egl_config_count;
}

static BOOL ios_core_accum_provided(void)
{
    const char *env = getenv( "IGAMECX_GL_LEGACY" );
    return ios_core_enabled() && !(env && !strcmp( env, "gl4es" ));
}

static BOOL ios_describe_pixel_format( int format, struct wgl_pixel_format *desc )
{
    EGLConfigT config = config_for_format( format );
    EGLintT red = 0, green = 0, blue = 0, alpha = 0, depth = 0, stencil = 0, samples = 0, sample_buffers = 0;
    PIXELFORMATDESCRIPTOR *pfd = &desc->pfd;

    if (!config) return FALSE;
    memset( desc, 0, sizeof(*desc) );

    egl.GetConfigAttrib( egl_display, config, EGL_RED_SIZE_, &red );
    egl.GetConfigAttrib( egl_display, config, EGL_GREEN_SIZE_, &green );
    egl.GetConfigAttrib( egl_display, config, EGL_BLUE_SIZE_, &blue );
    egl.GetConfigAttrib( egl_display, config, EGL_ALPHA_SIZE_, &alpha );
    egl.GetConfigAttrib( egl_display, config, EGL_DEPTH_SIZE_, &depth );
    egl.GetConfigAttrib( egl_display, config, EGL_STENCIL_SIZE_, &stencil );
    egl.GetConfigAttrib( egl_display, config, EGL_SAMPLES_, &samples );
    egl.GetConfigAttrib( egl_display, config, EGL_SAMPLE_BUFFERS_, &sample_buffers );

    pfd->nSize    = sizeof(*pfd);
    pfd->nVersion = 1;
    pfd->dwFlags  = PFD_SUPPORT_OPENGL | PFD_DRAW_TO_WINDOW | PFD_DOUBLEBUFFER | PFD_SWAP_EXCHANGE;
    pfd->iPixelType   = PFD_TYPE_RGBA;
    pfd->cColorBits   = red + green + blue;
    pfd->cRedBits     = red;
    pfd->cGreenBits   = green;
    pfd->cBlueBits    = blue;
    pfd->cAlphaBits   = alpha;
    pfd->cRedShift    = green + blue;
    pfd->cGreenShift  = blue;
    pfd->cBlueShift   = 0;
    pfd->cAlphaShift  = alpha ? red + green + blue : 0;
    pfd->cDepthBits   = depth;
    pfd->cStencilBits = stencil;
    pfd->iLayerType   = PFD_MAIN_PLANE;
    if (ios_core_accum_provided())
    {
        pfd->cAccumBits = 64;
        pfd->cAccumRedBits = pfd->cAccumGreenBits = pfd->cAccumBlueBits = pfd->cAccumAlphaBits = 16;
    }

    desc->swap_method     = WGL_SWAP_EXCHANGE_ARB;
    desc->pixel_type      = WGL_TYPE_RGBA_ARB;
    desc->draw_to_pbuffer = TRUE;
    desc->bind_to_texture_rgb = desc->bind_to_texture_rectangle_rgb = TRUE;
    desc->bind_to_texture_rgba = desc->bind_to_texture_rectangle_rgba = alpha != 0;
    desc->framebuffer_srgb_capable = srgb_attribs_for_format( format ) != NULL;
    if (red == 16)
    {
        desc->pixel_type = 0x21A0;
        desc->float_components = TRUE;
    }
    desc->max_pbuffer_pixels = 16384 * 16384;
    desc->max_pbuffer_width  = 16384;
    desc->max_pbuffer_height = 16384;
    desc->sample_buffers  = sample_buffers;
    desc->samples         = samples;
    desc->transparent     = FALSE;
    return TRUE;
}

static void ios_init_extensions( struct opengl_funcs *funcs, BOOLEAN extensions[GL_EXTENSION_COUNT] )
{
    (void)funcs;
    if (ios_core_enabled()) extensions[WGL_EXT_create_context_es2_profile] = TRUE;
}

static void *ios_resolve_metal_layer(void)
{
    static ios_get_metal_layer_fn fn;
    static int tried;

    if (!tried)
    {
        const char *probe = getenv( "IGAMECX_SIM_CHILD_SURFACE_PROBE" );
        int diagnose = probe && !strcmp( probe, "1" );
        const char *error;
        char error_copy[512];

        dlerror();
        fn = (ios_get_metal_layer_fn)dlsym( RTLD_DEFAULT, "igamecx_ios_get_metal_layer" );
        error = dlerror();
        snprintf( error_copy, sizeof(error_copy), "%s", error ? error : "-" );
        tried = 1;
        if (diagnose)
        {
            char executable[4096] = "-";
            uint32_t executable_size = sizeof(executable);
            Dl_info resolver_info = {0};
            Dl_info getter_info = {0};
            int resolver_owned = dladdr( (const void *)ios_resolve_metal_layer, &resolver_info );
            int getter_owned = fn ? dladdr( (const void *)fn, &getter_info ) : 0;

            if (_NSGetExecutablePath( executable, &executable_size ))
                snprintf( executable, sizeof(executable), "<path-too-long:%u>", executable_size );
            ERR( "child-surface lookup pid=%d executable=%s resolver-image=%s resolver-base=%p "
                 "RTLD_DEFAULT=%p error=%s owner=%s\n", getpid(), executable,
                 resolver_owned && resolver_info.dli_fname ? resolver_info.dli_fname : "-",
                 resolver_owned ? resolver_info.dli_fbase : NULL, fn, error_copy,
                 getter_owned && getter_info.dli_fname ? getter_info.dli_fname : "-" );
            if (!fn)
            {
#ifdef RTLD_MAIN_ONLY
                void *main_getter;
                const char *main_error;
                char main_error_copy[512];
                Dl_info main_info = {0};
                int main_owned;

                dlerror();
                main_getter = dlsym( RTLD_MAIN_ONLY, "igamecx_ios_get_metal_layer" );
                main_error = dlerror();
                snprintf( main_error_copy, sizeof(main_error_copy), "%s", main_error ? main_error : "-" );
                main_owned = main_getter ? dladdr( main_getter, &main_info ) : 0;
                ERR( "child-surface compare RTLD_MAIN_ONLY=%p error=%s owner=%s (diagnostic only)\n",
                     main_getter, main_error_copy,
                     main_owned && main_info.dli_fname ? main_info.dli_fname : "-" );
#else
                ERR( "child-surface compare RTLD_MAIN_ONLY unavailable at build time\n" );
#endif
            }
        }
        if (!fn) ERR( "igamecx_ios_get_metal_layer not exported by the host\n" );
    }
    return fn ? fn() : NULL;
}

static BOOL ios_gl_surface_create( struct client_surface *client, int format,
                                   struct opengl_drawable **drawable )
{
    HWND hwnd = client->hwnd;
    EGLConfigT config = config_for_format( format );
    struct opengl_drawable *previous;
    struct ios_gl_drawable *gl;
    UINT64 present_token = 0;
    void *layer;

    TRACE( "hwnd %p, format %d\n", hwnd, format );

    if (!config) { ios_role_census_surface( IGX_ROLE_SURFACE_NOT_ATTEMPTED ); return FALSE; }
    if ((previous = *drawable) && previous->format == format)
    {
        ios_role_census_surface( IGX_ROLE_SURFACE_REUSED );
        return TRUE;
    }

    layer = NULL;
    if (ios_present_svc() && !ios_use_client_layer())
    {
        UINT cw = 1, ch = 1;
        HWND root = NtUserGetAncestor( hwnd, GA_ROOT );
        ios_client_size( hwnd, &cw, &ch );
        present_token = ios_present_svc()->prepare_surface( igx_self_slot(),
                HandleToULong( NtCurrentTeb()->ClientId.UniqueProcess ), (UINT_PTR)hwnd,
                (UINT_PTR)(root ? root : hwnd), 2 , cw, ch, &layer );
        if (!present_token || !layer)
        {
            ERR( "the host presentation service refused a %ux%u surface for hwnd %p; using the shared layer\n", cw, ch, hwnd );
            if (present_token) ios_present_svc()->cancel_surface( present_token );
            present_token = 0;
            layer = NULL;
        }
    }
    if (!layer && !(layer = ios_resolve_metal_layer()))
    {
        ERR( "no CAMetalLayer from the host; cannot create a window surface\n" );
        ios_role_census_surface( IGX_ROLE_SURFACE_NO_HOST_LAYER );
        return FALSE;
    }
    {
        ios_configure_layer_fn configure = ios_size_layer_to_client() ? ios_resolve_configure_layer() : NULL;
        UINT cw, ch;

        if (configure && ios_client_size( hwnd, &cw, &ch ))
        {
            if (configure( layer, cw, ch ))
                ERR( "host refused to size the layer to the client rect %ux%u\n", cw, ch );
            else
                TRACE( "layer %p sized to the guest client rect %ux%u\n", layer, cw, ch );
        }
    }

    gl = opengl_drawable_create( &ios_surface_funcs, format, client, NULL );
    if (!gl)
    {
        if (present_token) ios_present_svc()->cancel_surface( present_token );
        ios_role_census_surface( IGX_ROLE_SURFACE_NOT_ATTEMPTED );
        return FALSE;
    }
    gl->present_token = present_token;
    if (present_token) ios_client_size( hwnd, &gl->client_w, &gl->client_h );

    gl->base.buffer_map[0] = GL_BACK_LEFT;
    gl->base.buffer_map[1] = GL_BACK_RIGHT;
    gl->base.buffer_map[GL_FRONT - GL_FRONT_LEFT] = GL_BACK;
    gl->base.buffer_map[GL_FRONT_AND_BACK - GL_FRONT_LEFT] = GL_BACK;

    if (ios_strict_window_ownership() && !ios_use_client_layer())
    {
        ERR( "ownership arm requires IGAMECX_GL_CLIENT_LAYER=1 -- refusing root-layer fallback\n" );
        ios_role_census_surface( IGX_ROLE_SURFACE_CLIENT_LAYER_REFUSED );
        opengl_drawable_release( &gl->base );
        return FALSE;
    }
    if (ios_use_client_layer())
    {
        UINT cw, ch;
        if (!ios_client_size( hwnd, &cw, &ch ) || !cw || !ch)
        {
            ERR( "IGAMECX_GL_CLIENT_LAYER=1 but hwnd %p has no usable client rect -- "
                 "using the host presentation layer for this surface\n", hwnd );
            if (ios_strict_window_ownership())
            {
                ERR( "ownership arm REFUSED hwnd %p: client extent unavailable\n", hwnd );
                ios_role_census_surface( IGX_ROLE_SURFACE_CLIENT_LAYER_REFUSED );
                opengl_drawable_release( &gl->base );
                return FALSE;
            }
        }
        else if (!(gl->client_layer = ios_client_layer_create( layer, cw, ch )))
        {
            ERR( "IGAMECX_GL_CLIENT_LAYER=1 but the host refused a %ux%u client layer -- "
                 "using the host presentation layer for this surface\n", cw, ch );
            if (ios_strict_window_ownership())
            {
                ERR( "ownership arm REFUSED hwnd %p: distinct client layer unavailable\n", hwnd );
                ios_role_census_surface( IGX_ROLE_SURFACE_CLIENT_LAYER_REFUSED );
                opengl_drawable_release( &gl->base );
                return FALSE;
            }
        }
        else
        {
            gl->client_w = cw;
            gl->client_h = ch;
            layer = gl->client_layer;
            TRACE( "client layer %p is the native window for hwnd %p (%ux%u)\n", layer, hwnd, cw, ch );
        }
    }

    gl->native_layer = layer;
    gl->surface = ios_create_window_surface( config,
                                           (EGLNativeWindowTypeT)layer, srgb_attribs_for_format( format ) );

    if (!gl->surface)
    {
        EGLintT err = egl.GetError();

        if (err == 0x3003 && ios_layer_owner && ios_layer_owner != gl &&
            layer && ios_layer_owner->native_layer == layer)
        {
            ios_layer_owner_evict( gl, hwnd );
            gl->surface = ios_create_window_surface( config,
                                                   (EGLNativeWindowTypeT)layer, srgb_attribs_for_format( format ) );
            if (!gl->surface)
                ERR( "eglCreateWindowSurface still failed after taking the layer, egl error %#x\n",
                     egl.GetError() );
        }
        else if (err == 0x3003 && ios_layer_owner && ios_layer_owner != gl)
            ERR( "eglCreateWindowSurface BAD_ALLOC but destructive retry REFUSED: incoming native "
                 "layer %p differs from owner native layer %p\n", layer,
                 ios_layer_owner->native_layer );
        if (!gl->surface)
        {
            ERR( "eglCreateWindowSurface failed, egl error %#x\n", err );
            ios_role_census_surface( err == 0x3003 ? IGX_ROLE_SURFACE_EGL_BAD_ALLOC :
                                                     IGX_ROLE_SURFACE_EGL_OTHER );
            gl->native_layer = NULL;
            if (gl->client_layer)
            {
                ios_client_layer_destroy( gl->client_layer );
                gl->client_layer = NULL;
                gl->client_w = gl->client_h = 0;
            }
            opengl_drawable_release( &gl->base );
            return FALSE;
        }
    }

    gl->is_window = TRUE;
    ios_role_census_surface( IGX_ROLE_SURFACE_CREATED );
    ios_layer_owner = gl;
    __atomic_add_fetch( &ios_live_window_surfaces, 1, __ATOMIC_RELAXED );
    if (gl->present_token) ios_present_svc()->commit_surface( gl->present_token, gl->surface );
    else gl->layer_lease = ios_layer_lease_acquire( "gl-window-surface" );
    if (getenv("IGAMECX_SIM_CHILD_FRAME_WINDOW_OWNERSHIP") &&
        !strcmp(getenv("IGAMECX_SIM_CHILD_FRAME_WINDOW_OWNERSHIP"), "1"))
        ERR("child-frame OWNERSHIP surface CREATED drawable=%p hwnd=%p surface=%p native-layer=%p "
            "client-layer=%p tid=%u\n", gl, hwnd, gl->surface, gl->native_layer,
            gl->client_layer, (unsigned int)GetCurrentThreadId());

    if (__atomic_load_n( &ios_live_window_surfaces, __ATOMIC_RELAXED ) > 1)
    {
        if (gl->client_layer)
            ERR( "%d live window surfaces; newest hwnd %p uses distinct client layer %p\n",
                 ios_live_window_surfaces, hwnd, gl->native_layer );
        else
            ERR( "%d live window surfaces on one CAMetalLayer (hwnd %p): the layer can only show one of them\n",
                 ios_live_window_surfaces, hwnd );
    }

    TRACE( "created %s with egl surface %p on layer %p (GL now owns the layer)\n",
           debugstr_opengl_drawable( &gl->base ), gl->surface, layer );

    if (previous) opengl_drawable_release( previous );
    *drawable = &gl->base;
    return TRUE;
}

static void ios_retire_context( void *ctx );

static EGLContextT ios_create_context( EGLConfigT config, EGLContextT share, const EGLintT *attribs )
{
    static int no_config = -1;

    if (no_config < 0)
    {
        const char *extensions = egl.QueryString( egl_display, 0x3055 );
        no_config = extensions && strstr( extensions, "EGL_KHR_no_config_context" );
    }
    return egl.CreateContext( egl_display, no_config ? (EGLConfigT)0 : config, share, attribs );
}

static struct opengl_context *ios_context_create( const struct opengl_context_attrs *attrs, struct opengl_context *share )
{
    int format = attrs->format;
    EGLConfigT config = config_for_format( format );
    EGLintT ctx_attribs[] = { EGL_CONTEXT_CLIENT_VERSION_, 2, EGL_NONE_ };
    int major = attrs->major == -1 ? 1 : attrs->major, minor = attrs->minor == -1 ? 1 : attrs->minor;
    int profile_mask = attrs->profile;
    struct opengl_context *context;
    EGLContextT ctx;
    BOOL compat, gles = !!(profile_mask & 4 );

    if (!config) return NULL;

    if (gles)
    {
        if (!ios_core_enabled() || !(major == 2 || (major == 3 && !minor)))
        {
            ERR( "REFUSED OpenGL ES %d.%d: OpenGL ES 2.0 and 3.0 are provided\n", major, minor );
            return NULL;
        }
        major = 3;
        minor = 0;
        profile_mask = 1;
    }
    {
        const char *env = getenv( "IGAMECX_GL_LEGACY" );
        compat = ios_core_enabled() && !(profile_mask & 1 ) && !(attrs->flags & 2 ) &&
                 (((profile_mask & 2) && (major == 3 || (major == 4 && minor <= 1))) ||
                  (major < 3 && !(env && !strcmp( env, "gl4es" ))));
        if (compat && major < 3) { major = 4; minor = 1; }
    }
    if (ios_core_enabled() && (compat || gles || (!(profile_mask & 2) &&
        ((major == 3 && minor <= 3 && (minor >= 2 || (attrs->flags & 2 ))) ||
         (major == 4 && (minor <= 1 || (minor == 2 && ios_core_load() && cs_available())))))))
    {
        struct ios_gl_state *share_state = NULL, *state;
        struct ios_core_share *group = NULL;
        struct ios_core_ctx *core;

        if (!ios_core_load()) { ERR( "REFUSED OpenGL %d.%d core: the core implementation is not usable on this lane\n", major, minor ); return NULL; }
        pthread_mutex_lock( &ios_gl_states_lock );
        if (share && (share_state = ios_gl_state_find( share->host_context )))
        {
            if (share_state->core) group = share_state->core->share;
            else
            {
                if (!share_state->core_share && (share_state->core_share = ios_core_share_create()))
                    share_state->core_share->refs = 1;
                group = share_state->core_share;
            }
            if (group) __atomic_add_fetch( &group->refs, 1, __ATOMIC_SEQ_CST );
        }
        pthread_mutex_unlock( &ios_gl_states_lock );
        if (!group && (group = ios_core_share_create())) group->refs = 1;
        if (!group) return NULL;
        ctx_attribs[1] = 3;
        if (!(ctx = ios_create_context( config, share ? share->host_context : EGL_NO_CONTEXT_, ctx_attribs )))
        {
            ERR( "eglCreateContext (OpenGL ES 3.0, for OpenGL %d.%d core) failed, egl error %#x\n", major, minor, egl.GetError() );
            ios_core_share_release( group );
            return NULL;
        }
        context = calloc( 1, sizeof(*context) );
        state = calloc( 1, sizeof(*state) );
        core = ios_core_create( major, minor, attrs->flags & 3, group );
        if (core) core->gles = gles;
        ios_core_share_release( group );
        if (!context || !state || !core)
        {
            egl.DestroyContext( egl_display, ctx );
            free( context ); free( state ); ios_core_destroy( core );
            return NULL;
        }
        if (compat && (!cf_load() || !(core->compat = cf_create())))
        {
            egl.DestroyContext( egl_display, ctx );
            free( context ); free( state ); ios_core_destroy( core );
            return NULL;
        }
        context->host_context = ctx;
        igx_slot_own( (void *)((UINT_PTR)ctx | IOS_OWNED_CONTEXT), IGX_SLOT_GL_CONTEXT, ios_retire_context );
        state->ctx = ctx;
        state->share = share ? share->host_context : NULL;
        state->format = format;
        state->core = core;
        pthread_mutex_lock( &ios_gl_states_lock );
        state->next = ios_gl_states;
        ios_gl_states = state;
        pthread_mutex_unlock( &ios_gl_states_lock );
        ios_contexts_created++;
        return context;
    }
    if (major > 2 || (major == 2 && minor > 1))
    {
        ERR( "REFUSED a request for OpenGL %d.%d: this backend is gl4es on ES2 and provides 2.1. "
             "The title will fall back to whatever context it already has.\n", major, minor );
        return NULL;
    }
    if ((profile_mask & WGL_CONTEXT_CORE_PROFILE_BIT_ARB_) && major >= 3)
    {
        ERR( "REFUSED a core-profile context (requested GL %d.%d): gl4es implements the "
             "compatibility profile. The title will fall back.\n", major, minor );
        return NULL;
    }

    if (!(ctx = ios_create_context( config, share ? share->host_context : EGL_NO_CONTEXT_, ctx_attribs )))
    {
        ERR( "eglCreateContext failed, egl error %#x\n", egl.GetError() );
        return NULL;
    }
    if (!(context = calloc( 1, sizeof(*context) )))
    {
        egl.DestroyContext( egl_display, ctx );
        return NULL;
    }

    if (!ios_contexts_created++)
        ERR( "first GL context: ES2, format %d, requested GL %d.%d, profile_mask %#x\n",
             format, major, minor, profile_mask );
    TRACE( "created ES2 context %p for format %d (requested GL %d.%d)\n", ctx, format, major, minor );
    context->host_context = ctx;
    igx_slot_own( (void *)((UINT_PTR)ctx | IOS_OWNED_CONTEXT), IGX_SLOT_GL_CONTEXT, ios_retire_context );
    if (p_NewGLState)
    {
        struct ios_gl_state *state = calloc( 1, sizeof(*state) );
        if (state)
        {
            state->ctx = ctx;
            state->share = share ? share->host_context : NULL;
            state->format = format;
            pthread_mutex_lock( &ios_gl_states_lock );
            state->next = ios_gl_states;
            ios_gl_states = state;
            pthread_mutex_unlock( &ios_gl_states_lock );
        }
    }
    return context;
}

static EGLSurfaceT ios_get_null_surface( int format );

static void ios_destroy_host_context( EGLContextT ctx )
{
    if (p_NewGLState)
    {
        struct ios_gl_state *state, **link;
        void *glstate = NULL;
        int format = 0;

        pthread_mutex_lock( &ios_gl_states_lock );
        for (link = &ios_gl_states; (state = *link); link = &state->next)
            if (state->ctx == ctx) { *link = state->next; break; }
        pthread_mutex_unlock( &ios_gl_states_lock );
        if (state)
        {
            glstate = state->glstate;
            format = state->format;
            if (state->core)
            {
                if (ios_core == state->core) ios_core = NULL;
                ios_core_destroy( state->core );
            }
            ios_core_share_release( state->core_share );
            free( state );
        }
        if (glstate)
        {
            EGLContextT prev = p_eglGetCurrentContext ? p_eglGetCurrentContext() : EGL_NO_CONTEXT_;
            EGLSurfaceT prev_draw = egl.GetCurrentSurface( EGL_DRAW_ ), prev_read = egl.GetCurrentSurface( EGL_READ_ );
            EGLSurfaceT null_surface = ios_get_null_surface( format );
            struct ios_gl_state *prev_state;

            if (prev == ctx ||
                egl.MakeCurrent( egl_display, null_surface, null_surface, ctx ))
            {
                p_ActivateGLState( glstate );
                p_DeleteGLState( glstate );
            }
            else ERR( "could not make context %p current to free its gl4es state (egl error %#x); the state leaks\n",
                      ctx, egl.GetError() );
            if (prev && prev != ctx)
            {
                egl.MakeCurrent( egl_display, prev_draw, prev_read, prev );
                pthread_mutex_lock( &ios_gl_states_lock );
                prev_state = ios_gl_state_find( prev );
                glstate = prev_state ? prev_state->glstate : NULL;
                pthread_mutex_unlock( &ios_gl_states_lock );
                p_ActivateGLState( glstate );
            }
            else
            {
                egl.MakeCurrent( egl_display, EGL_NO_SURFACE_, EGL_NO_SURFACE_, EGL_NO_CONTEXT_ );
                p_ActivateGLState( NULL );
            }
        }
    }
    egl.DestroyContext( egl_display, ctx );
}

static BOOL ios_context_destroy( struct opengl_context *context )
{
    TRACE( "context %p\n", context );
    if (context && context->host_context)
    {
        igx_slot_disown( (UINT_PTR)context->host_context | IOS_OWNED_CONTEXT );
        ios_destroy_host_context( context->host_context );
    }
    free( context );
    return TRUE;
}

static void ios_thread_gl_exit( void *arg );
static pthread_key_t ios_thread_gl_key;

static void ios_retire_context( void *ctx )
{
    void *tgl;
    ios_destroy_host_context( (EGLContextT)((UINT_PTR)ctx & ~IOS_OWNED_CONTEXT) );
    if (p_NewGLState && (tgl = pthread_getspecific( ios_thread_gl_key )))
    {
        pthread_setspecific( ios_thread_gl_key, NULL );
        ios_thread_gl_exit( tgl );
    }
}

struct ios_thread_gl { EGLSurfaceT null_surface; int null_format; };
static pthread_once_t ios_thread_gl_once = PTHREAD_ONCE_INIT;

static void ios_thread_gl_exit( void *arg )
{
    struct ios_thread_gl *tgl = arg;

    egl.MakeCurrent( egl_display, EGL_NO_SURFACE_, EGL_NO_SURFACE_, EGL_NO_CONTEXT_ );
    if (p_ActivateGLState && gl4es_ready) p_ActivateGLState( NULL );
    if (tgl->null_surface) ios_destroy_surface( tgl->null_surface );
    free( tgl );
}

static void ios_thread_gl_init(void)
{
    pthread_key_create( &ios_thread_gl_key, ios_thread_gl_exit );
}

static struct ios_thread_gl *ios_get_thread_gl(void)
{
    struct ios_thread_gl *tgl;

    pthread_once( &ios_thread_gl_once, ios_thread_gl_init );
    if (!(tgl = pthread_getspecific( ios_thread_gl_key )) && (tgl = calloc( 1, sizeof(*tgl) )))
        pthread_setspecific( ios_thread_gl_key, tgl );
    return tgl;
}

static EGLSurfaceT ios_get_null_surface( int format )
{
    struct ios_thread_gl *tgl;
    EGLConfigT config;
    EGLintT attribs[] = { EGL_WIDTH_, 1, EGL_HEIGHT_, 1, EGL_NONE_ };

    if (!(tgl = ios_get_thread_gl())) return EGL_NO_SURFACE_;
    if (tgl->null_surface && tgl->null_format == format) return tgl->null_surface;
    if (!(config = config_for_format( format ))) return EGL_NO_SURFACE_;
    if (tgl->null_surface)
    {
        ios_destroy_surface( tgl->null_surface );
        tgl->null_surface = EGL_NO_SURFACE_;
    }
    if (!(tgl->null_surface = ios_own_surface( egl.CreatePbufferSurface( egl_display, config, attribs ) )))
    {
        ERR( "eglCreatePbufferSurface (null surface) failed, egl error %#x\n", egl.GetError() );
        return EGL_NO_SURFACE_;
    }
    tgl->null_format = format;
    return tgl->null_surface;
}

static BOOL ios_context_activate( struct opengl_context *context, struct opengl_drawable *draw,
                                  struct opengl_drawable *read )
{
    void *private = context ? context->host_context : NULL;
    EGLSurfaceT draw_surface = draw ? impl_from_opengl_drawable( draw )->surface : EGL_NO_SURFACE_;
    EGLSurfaceT read_surface = read ? impl_from_opengl_drawable( read )->surface : EGL_NO_SURFACE_;

    if (context) ios_get_thread_gl();
    if (context && !draw && !read) draw_surface = read_surface = ios_get_null_surface( context->attrs.format );

    TRACE( "context %p, draw %s, read %s\n", context, debugstr_opengl_drawable( draw ),
           debugstr_opengl_drawable( read ) );

    if (!egl.MakeCurrent( egl_display, draw_surface, read_surface, private ? private : EGL_NO_CONTEXT_ ))
    {
        ERR( "eglMakeCurrent(context %p, draw %p, read %p) failed, egl error %#x\n", private, draw_surface, read_surface,
             egl.GetError() );
        return FALSE;
    }

    {
        struct ios_gl_state *core_state = NULL;
        if (private)
        {
            pthread_mutex_lock( &ios_gl_states_lock );
            core_state = ios_gl_state_find( private );
            pthread_mutex_unlock( &ios_gl_states_lock );
        }
        if (core_state && core_state->core)
        {
            if (gl4es_ready && p_NewGLState) p_ActivateGLState( NULL );
            ios_core_activated( core_state->core );
            return TRUE;
        }
        ios_core = NULL;
    }

    if (gl4es_ready && p_NewGLState)
    {
        struct ios_gl_state *state, *share_state;
        void *glstate = NULL, *share_glstate = NULL;
        EGLContextT share = NULL;

        if (!private) { p_ActivateGLState( NULL ); return TRUE; }
        pthread_mutex_lock( &ios_gl_states_lock );
        if ((state = ios_gl_state_find( private )))
        {
            glstate = state->glstate;
            if (!glstate && state->share && (share_state = ios_gl_state_find( state->share )))
            {
                share = state->share;
                share_glstate = share_state->glstate;
            }
        }
        pthread_mutex_unlock( &ios_gl_states_lock );
        if (state && !glstate)
        {
            if (share && !share_glstate)
            {
                EGLSurfaceT null_surface = ios_get_null_surface( context->attrs.format );
                if (egl.MakeCurrent( egl_display, null_surface, null_surface, share ))
                {
                    p_ActivateGLState( NULL );
                    share_glstate = p_NewGLState( NULL, 0 );
                }
                egl.MakeCurrent( egl_display, draw_surface, read_surface, private );
                pthread_mutex_lock( &ios_gl_states_lock );
                if ((share_state = ios_gl_state_find( share )))
                {
                    if (!share_state->glstate) share_state->glstate = share_glstate;
                    else share_glstate = share_state->glstate;
                }
                pthread_mutex_unlock( &ios_gl_states_lock );
            }
            p_ActivateGLState( NULL );
            glstate = p_NewGLState( share_glstate, 0 );
            pthread_mutex_lock( &ios_gl_states_lock );
            if ((state = ios_gl_state_find( private ))) state->glstate = glstate;
            pthread_mutex_unlock( &ios_gl_states_lock );
        }
        if (glstate) p_ActivateGLState( glstate );
    }
    return TRUE;
}

static BOOL ios_pbuffer_create( HDC hdc, int format, SIZE size, BOOL largest, GLenum texture_format,
                                GLenum texture_target, GLint max_level, struct opengl_drawable **drawable )
{
    EGLConfigT config = config_for_format( format );
    EGLintT attribs[] = { EGL_WIDTH_, size.cx, EGL_HEIGHT_, size.cy, EGL_NONE_, EGL_NONE_, EGL_NONE_ };
    struct ios_gl_drawable *gl;

    TRACE( "hdc %p, format %d, size %s\n", hdc, format, debugstr_size( &size ) );

    if (!config) return FALSE;
    if (srgb_attribs_for_format( format )) memcpy( attribs + 4, srgb_attribs_for_format( format ), 3 * sizeof(*attribs) );
    if (!(gl = opengl_drawable_create( &ios_pbuffer_funcs, format, NULL, &size ))) return FALSE;
    if (!(gl->surface = ios_own_surface( egl.CreatePbufferSurface( egl_display, config, attribs ) )))
    {
        ERR( "eglCreatePbufferSurface failed, egl error %#x\n", egl.GetError() );
        opengl_drawable_release( &gl->base );
        return FALSE;
    }
    *drawable = &gl->base;
    return TRUE;
}

static void ios_drawable_destroy( struct opengl_drawable *base )
{
    struct ios_gl_drawable *gl = impl_from_opengl_drawable( base );

    if (gl->is_window && ios_cf &&
        atomic_load_explicit(&ios_cf->producer_state, memory_order_acquire) == IGX_CF_PRODUCER_ACTIVE &&
        ios_cf->producer_pid == (uint32_t)getpid())
    {
        const char *hold_all = getenv("IGAMECX_SIM_CHILD_FRAME_HOLD_ALL_READING");
        const char *race = getenv("IGAMECX_SIM_CHILD_FRAME_END_DURING_READING");
        enum igx_cf_owner_result owner_result = igx_cf_owner_destroy(&ios_cf_owner, gl);
        if (owner_result == IGX_CF_OWNER_UNRELATED_DESTROY)
        {
            ERR("child-frame OWNERSHIP unrelated destroy IGNORED drawable=%p owner=%p hwnd=%p "
                "surface=%p life=%u producer=%u tid=%u\n", gl, ios_cf_owner.drawable,
                gl->base.client ? gl->base.client->hwnd : NULL, gl->surface,
                atomic_load_explicit(&ios_cf->lifecycle, memory_order_acquire),
                atomic_load_explicit(&ios_cf->producer_state, memory_order_acquire),
                (unsigned int)GetCurrentThreadId());
            goto skip_cf_end;
        }
        if (owner_result == IGX_CF_OWNER_TERMINAL)
        {
            ERR("child-frame OWNERSHIP terminal destroy IGNORED drawable=%p\n", gl);
            goto skip_cf_end;
        }
        if (owner_result == IGX_CF_OWNER_ENDED_OWNER)
        {
            ERR("child-frame OWNERSHIP owner destroy drawable=%p hwnd=%p surface=%p tid=%u\n",
                gl, gl->base.client ? gl->base.client->hwnd : NULL, gl->surface,
                (unsigned int)GetCurrentThreadId());
        }
        if (race && !strcmp(race, "1"))
        {
            unsigned int attempt, found = 0;
            for (attempt = 0; attempt < 400 && !found; ++attempt)
            {
                uint32_t i;
                for (i = 0; i < IGX_CF_SLOT_COUNT; ++i)
                    if (atomic_load_explicit(&igx_cf_slot(ios_cf, i)->state,
                                             memory_order_acquire) == IGX_CF_SLOT_READING)
                    { found = 1; break; }
                if (!found) usleep(5000);
            }
            ERR("child-frame END race %s READING after %ums\n",
                found ? "OBSERVED" : "MISSED", attempt * 5);
        }
        if (hold_all && !strcmp(hold_all, "1"))
            ERR("child-frame END slot-states=%u,%u,%u (expect READING=3,3,3)\n",
                atomic_load_explicit(&igx_cf_slot(ios_cf, 0)->state, memory_order_acquire),
                atomic_load_explicit(&igx_cf_slot(ios_cf, 1)->state, memory_order_acquire),
                atomic_load_explicit(&igx_cf_slot(ios_cf, 2)->state, memory_order_acquire));
        atomic_store_explicit(&ios_cf->lifecycle, IGX_CF_LIFE_END, memory_order_release);
        atomic_store_explicit(&ios_cf->producer_state, IGX_CF_PRODUCER_ENDED, memory_order_release);
        ERR("child-frame END pid=%u produced=%llu consumed=%llu dropped=%llu rejected=%llu failed-swap=%llu\n",
            ios_cf->producer_pid, atomic_load_explicit(&ios_cf->produced, memory_order_relaxed),
            atomic_load_explicit(&ios_cf->consumed, memory_order_relaxed),
            atomic_load_explicit(&ios_cf->dropped, memory_order_relaxed),
            atomic_load_explicit(&ios_cf->rejected, memory_order_relaxed),
            atomic_load_explicit(&ios_cf->failed_swap, memory_order_relaxed));
    }
skip_cf_end:

    TRACE( "%s -> eglDestroySurface %p\n", debugstr_opengl_drawable( base ), gl->surface );
    if (gl->surface) ios_destroy_surface( gl->surface );
    gl->surface = NULL;
    gl->native_layer = NULL;
    if (ios_layer_owner == gl) ios_layer_owner = NULL;
    if (gl->is_window)
    {
        gl->is_window = FALSE;
        __atomic_sub_fetch( &ios_live_window_surfaces, 1, __ATOMIC_RELAXED );
        if (gl->client_layer)
        {
            ios_client_layer_destroy( gl->client_layer );
            gl->client_layer = NULL;
            gl->client_w = gl->client_h = 0;
        }
        if (gl->layer_lease) ios_layer_lease_release( gl->layer_lease );
        gl->layer_lease = 0;
    }
    if (gl->present_token)
    {
        ios_present_svc()->release_surface( gl->present_token );
        gl->present_token = 0;
    }
    TRACE( "%s destroyed\n", debugstr_opengl_drawable( base ) );
}

static void ios_layer_owner_evict( struct ios_gl_drawable *keep, HWND incoming )
{
    struct ios_gl_drawable *old = ios_layer_owner;

    if (!old || old == keep) return;

    if (ios_cf &&
        atomic_load_explicit(&ios_cf->lifecycle, memory_order_acquire) == IGX_CF_LIFE_READY &&
        igx_cf_owner_evict(&ios_cf_owner, old) == IGX_CF_OWNER_EVICTED_OWNER)
    {
        ERR("child-frame OWNERSHIP FAIL owner EVICTED drawable=%p incoming=%p owner-surface=%p "
            "incoming-hwnd=%p\n", old, keep, old->surface, incoming);
        atomic_store_explicit(&ios_cf->lifecycle, IGX_CF_LIFE_END, memory_order_release);
        atomic_store_explicit(&ios_cf->producer_state, IGX_CF_PRODUCER_ENDED, memory_order_release);
    }

    ERR( "hwnd %p is taking the one CAMetalLayer from the surface of hwnd %p, whose EGL "
         "surface is destroyed now. There is one layer on this host and ANGLE refuses a "
         "second window surface on it (EGL_BAD_ALLOC); a toolkit's throwaway probe window "
         "would otherwise lock the real window out for the life of the process.\n",
         incoming, old->base.client ? old->base.client->hwnd : NULL );

    if (old->surface)
    {
        ios_destroy_surface( old->surface );
        old->surface = NULL;
    }
    old->native_layer = NULL;
    if (old->is_window)
    {
        old->is_window = FALSE;
        __atomic_sub_fetch( &ios_live_window_surfaces, 1, __ATOMIC_RELAXED );
    }
    if (old->client_layer)
    {
        ios_client_layer_destroy( old->client_layer );
        old->client_layer = NULL;
        old->client_w = old->client_h = 0;
    }
    ios_layer_lease_release( old->layer_lease );
    old->layer_lease = 0;
    ios_layer_owner = NULL;
}

static void ios_drawable_flush( struct opengl_drawable *base, UINT flags )
{
    struct ios_gl_drawable *gl = impl_from_opengl_drawable( base );

    TRACE( "%s, flags %#x\n", debugstr_opengl_drawable( base ), flags );
    if (flags & GL_FLUSH_INTERVAL) egl.SwapInterval( egl_display, abs( base->interval ) );

    if ((flags & GL_FLUSH_UPDATED) && gl->is_window && gl->client_layer)
    {
        UINT cw, ch;
        EGLintT surf_w = 0, surf_h = 0;

        if (base->client && ios_client_size( base->client->hwnd, &cw, &ch ) && cw && ch &&
            (cw != gl->client_w || ch != gl->client_h))
        {
            ios_client_layer_resize( gl->client_layer, cw, ch );
            gl->client_w = cw;
            gl->client_h = ch;
            egl.QuerySurface( egl_display, gl->surface, EGL_WIDTH_, &surf_w );
            egl.QuerySurface( egl_display, gl->surface, EGL_HEIGHT_, &surf_h );
            if ((UINT)surf_w != cw || (UINT)surf_h != ch)
                ERR( "client layer resized to %ux%u but the EGL surface is still %dx%d: "
                     "ANGLE did not follow the child layer\n", cw, ch, surf_w, surf_h );
            else
                TRACE( "client layer and surface both followed the window to %ux%u\n", cw, ch );
        }
    }
    else if ((flags & GL_FLUSH_UPDATED) && gl->is_window && gl->present_token)
    {
        EGLintT surf_w = 0, surf_h = 0;
        UINT cw, ch;

        if (base->client && ios_client_size( base->client->hwnd, &cw, &ch ) && cw && ch &&
            (cw != gl->client_w || ch != gl->client_h))
        {
            if (ios_present_svc()->resize_surface( gl->present_token, cw, ch ))
                ERR( "the host presentation service refused to resize the surface of hwnd %p to %ux%u\n",
                     base->client->hwnd, cw, ch );
            else
            {
                gl->client_w = cw;
                gl->client_h = ch;
                egl.QuerySurface( egl_display, gl->surface, EGL_WIDTH_, &surf_w );
                egl.QuerySurface( egl_display, gl->surface, EGL_HEIGHT_, &surf_h );
                if ((UINT)surf_w != cw || (UINT)surf_h != ch)
                    WARN( "window resized to %ux%u; the EGL surface reports %dx%d until its next frame\n",
                          cw, ch, surf_w, surf_h );
            }
        }
    }
    else if ((flags & GL_FLUSH_UPDATED) && gl->is_window)
    {
        ios_configure_layer_fn configure = ios_size_layer_to_client() ? ios_resolve_configure_layer() : NULL;
        EGLintT surf_w = 0, surf_h = 0;
        UINT cw, ch;

        if (configure && base->client && ios_client_size( base->client->hwnd, &cw, &ch ))
        {
            egl.QuerySurface( egl_display, gl->surface, EGL_WIDTH_, &surf_w );
            egl.QuerySurface( egl_display, gl->surface, EGL_HEIGHT_, &surf_h );
            if ((UINT)surf_w != cw || (UINT)surf_h != ch)
            {
                void *layer = ios_resolve_metal_layer();

                if (layer) configure( layer, cw, ch );
                egl.QuerySurface( egl_display, gl->surface, EGL_WIDTH_, &surf_w );
                egl.QuerySurface( egl_display, gl->surface, EGL_HEIGHT_, &surf_h );
                if ((UINT)surf_w != cw || (UINT)surf_h != ch)
                    ERR( "window resized to %ux%u but the EGL surface is still %dx%d: "
                         "ANGLE did not follow the layer\n", cw, ch, surf_w, surf_h );
                else
                    TRACE( "surface followed the window to %ux%u\n", cw, ch );
            }
        }
    }
}

#ifndef GL_VIEWPORT
#define GL_VIEWPORT             0x0BA2
#endif
#ifndef GL_SCISSOR_BOX
#define GL_SCISSOR_BOX          0x0C10
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING  0x8CA6
#endif
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER          0x8D40
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER     0x8CA8
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER     0x8CA9
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif
#ifndef GL_DRAW_FRAMEBUFFER_BINDING
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_READ_BUFFER
#define GL_READ_BUFFER          0x0C02
#endif
#ifndef GL_BACK
#define GL_BACK                 0x0405
#endif
#ifndef GL_COLOR_CLEAR_VALUE
#define GL_COLOR_CLEAR_VALUE    0x0C22
#endif

#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0    0x8CE0
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE
#define GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE 0x8CD0
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME
#define GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME 0x8CD1
#endif
#ifndef GL_RENDERBUFFER
#define GL_RENDERBUFFER         0x8D41
#endif
#ifndef GL_RENDERBUFFER_BINDING
#define GL_RENDERBUFFER_BINDING 0x8CA7
#endif
#ifndef GL_RENDERBUFFER_WIDTH
#define GL_RENDERBUFFER_WIDTH   0x8D42
#endif
#ifndef GL_RENDERBUFFER_HEIGHT
#define GL_RENDERBUFFER_HEIGHT  0x8D43
#endif
#ifndef GL_TEXTURE
#define GL_TEXTURE              0x1702
#endif
#ifndef GL_TEXTURE_2D
#define GL_TEXTURE_2D           0x0DE1
#endif
#ifndef GL_TEXTURE_WIDTH
#define GL_TEXTURE_WIDTH        0x1000
#endif
#ifndef GL_TEXTURE_HEIGHT
#define GL_TEXTURE_HEIGHT       0x1001
#endif

#define IOS_MAP_COLS 8
#define IOS_MAP_ROWS 6

static int ios_swap_probe_interval(void)
{
    static int cached = -1;
    const char *s;
    char *end;
    long v;

    if (cached >= 0) return cached;

    s = getenv( "IGAMECX_GL_SWAP_PROBE" );
    v = (s && *s) ? strtol( s, &end, 10 ) : 0;
    if (!s || !*s || *end || v <= 0 || v > 1000000) cached = 0;
    else cached = (int)v;

    if (cached)
        ERR( "IGAMECX_GL_SWAP_PROBE=%d: reading the presentable framebuffer back every %d swaps\n",
             cached, cached );
    return cached;
}

static int ios_probe_gate( const char *name )
{
    const char *v = getenv( name );
    return (v && v[0] == '1' && v[1] == 0) ? 1 : 0;
}

static int ios_probe_sync(void)
{
    static int cached = -1;
    if (cached < 0)
    {
        cached = ios_probe_gate( "IGAMECX_GL_SWAP_PROBE_SYNC" );
        if (cached) ERR( "IGAMECX_GL_SWAP_PROBE_SYNC=1: glFinish before every probe read-back\n" );
    }
    return cached;
}

static int ios_probe_nowin(void)
{
    static int cached = -1;
    if (cached < 0)
    {
        cached = ios_probe_gate( "IGAMECX_GL_SWAP_PROBE_NOWIN" );
        if (cached) ERR( "IGAMECX_GL_SWAP_PROBE_NOWIN=1: the window read-back is skipped; "
                         "only the render target is read\n" );
    }
    return cached;
}

static int ios_probe_twice(void)
{
    static int cached = -1;
    if (cached < 0)
    {
        cached = ios_probe_gate( "IGAMECX_GL_SWAP_PROBE_TWICE" );
        if (cached) ERR( "IGAMECX_GL_SWAP_PROBE_TWICE=1: reading the render target twice per probe\n" );
    }
    return cached;
}

static void ios_probe_texture( unsigned int ordinal, const char *role, GLuint tex )
{
    static void (*p_get_tex_image)( GLenum, GLint, GLenum, GLenum, void * );
    static void (*p_get_tex_level_iv)( GLenum, GLint, GLenum, GLint * );
    static void (*p_bind_tex)( GLenum, GLuint );
    static void (*p_get_iv)( GLenum, GLint * );
    static unsigned char *buf;
    static size_t buf_size;
    static int tried;
    GLint w = 0, h = 0, fmt = 0, prev = 0;
    size_t need, n, nonblack = 0, sentinel = 0, opaque = 0;
    UINT centre = 0;

    if (!tex) return;
    if (!tried)
    {
        tried = 1;
        p_get_tex_image    = ios_gl_get_proc_address( "glGetTexImage" );
        p_get_tex_level_iv = ios_gl_get_proc_address( "glGetTexLevelParameteriv" );
        p_bind_tex         = ios_gl_get_proc_address( "glBindTexture" );
        p_get_iv           = ios_gl_get_proc_address( "glGetIntegerv" );
        if (!p_get_tex_image || !p_get_tex_level_iv)
            ERR( "texture probe: this backend has no glGetTexImage/glGetTexLevelParameteriv; "
                 "the source textures cannot be read\n" );
    }
    if (!p_get_tex_image || !p_get_tex_level_iv || !p_bind_tex || !p_get_iv) return;

    p_get_iv( IOS_GL_TEXTURE_BINDING_2D, &prev );
    p_bind_tex( GL_TEXTURE_2D, tex );
    p_get_tex_level_iv( GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w );
    p_get_tex_level_iv( GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h );
    p_get_tex_level_iv( GL_TEXTURE_2D, 0, IOS_GL_TEXTURE_INTERNAL_FORMAT, &fmt );
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384)
    {
        ERR( "swap probe #%u %s texture %u: level 0 reports %dx%d -- nothing to read\n",
             ordinal, role, tex, w, h );
        p_bind_tex( GL_TEXTURE_2D, (GLuint)prev );
        return;
    }
    need = (size_t)w * (size_t)h * 4;
    if (need > buf_size)
    {
        free( buf );
        buf = malloc( need );
        buf_size = buf ? need : 0;
    }
    if (!buf) { p_bind_tex( GL_TEXTURE_2D, (GLuint)prev ); return; }
    memset( buf, 0xCD, need );
    p_get_tex_image( GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf );
    p_bind_tex( GL_TEXTURE_2D, (GLuint)prev );

    for (n = 0; n < need; n += 4)
    {
        if (buf[n] == 0xCD && buf[n+1] == 0xCD && buf[n+2] == 0xCD && buf[n+3] == 0xCD) sentinel++;
        else
        {
            if (buf[n] | buf[n+1] | buf[n+2]) nonblack++;
            if (buf[n+3]) opaque++;
        }
    }
    n = ((size_t)(h / 2) * (size_t)w + (size_t)(w / 2)) * 4;
    if (n + 3 < need)
        centre = (buf[n] << 24) | (buf[n+1] << 16) | (buf[n+2] << 8) | buf[n+3];

    ERR( "swap probe #%u %s texture %u: %dx%d internalformat %#x nonblack %zu/%zu "
         "any_alpha %zu UNWRITTEN %zu centre %08x%s\n",
         ordinal, role, tex, w, h, fmt, nonblack, need / 4, opaque, sentinel, centre,
         sentinel == need / 4 ? "  🔴 glGetTexImage WROTE NOTHING" : "" );

    {
        const char *dir = getenv( "IGAMECX_GL_TEX_DUMP" );
        if (dir && *dir && sentinel != need / 4)
        {
            char path[1024];
            FILE *f;
            snprintf( path, sizeof(path), "%s/tex-%06u-%s-%u.ppm", dir, ordinal, role, tex );
            if ((f = fopen( path, "wb" )))
            {
                int y;
                fprintf( f, "P6\n%d %d\n255\n", w, h );
                for (y = 0; y < h; y++)
                {
                    const unsigned char *row = buf + (size_t)y * (size_t)w * 4;
                    int x;
                    for (x = 0; x < w; x++) fwrite( row + (size_t)x * 4, 1, 3, f );
                }
                fclose( f );
            }
        }
    }
}

static void ios_probe_uniforms( unsigned int ordinal, GLuint prog )
{
    static void (*p_get_active_uniform)( GLuint, GLuint, GLsizei, GLsizei *, GLint *, GLenum *, char * );
    static void (*p_get_uniform_location)( void );
    static GLint (*p_get_uniform_loc)( GLuint, const char * );
    static void (*p_get_uniformfv)( GLuint, GLint, GLfloat * );
    static void (*p_get_uniformiv)( GLuint, GLint, GLint * );
    static int tried;
    GLint count = 0, i;

    if (!prog || !p_census_getprogramiv) return;
    if (!tried)
    {
        tried = 1;
        p_get_active_uniform  = ios_gl_get_proc_address( "glGetActiveUniform" );
        p_get_uniform_loc     = ios_gl_get_proc_address( "glGetUniformLocation" );
        p_get_uniformfv       = ios_gl_get_proc_address( "glGetUniformfv" );
        p_get_uniformiv       = ios_gl_get_proc_address( "glGetUniformiv" );
        (void)p_get_uniform_location;
    }
    if (!p_get_active_uniform || !p_get_uniform_loc || !p_get_uniformfv) return;

    p_census_getprogramiv( prog, IOS_GL_ACTIVE_UNIFORMS, &count );
    for (i = 0; i < count && i < 24; i++)
    {
        char name[128] = {0}, text[512];
        GLsizei len = 0;
        GLint size = 0, loc;
        GLenum type = 0;
        int off = 0;

        p_get_active_uniform( prog, (GLuint)i, sizeof(name) - 1, &len, &size, &type, name );
        loc = p_get_uniform_loc( prog, name );
        if (loc < 0) { ERR( "swap probe #%u uniform[%d] %s type %#x size %d: NOT ACTIVE\n",
                            ordinal, i, name, type, size ); continue; }
        if (type == 0x1404 || type == 0x8B56 || type == 0x8B5E || type == 0x8B60)
        {
            GLint v = -1;
            if (p_get_uniformiv) p_get_uniformiv( prog, loc, &v );
            ERR( "swap probe #%u uniform[%d] %s loc %d type %#x = %d\n",
                 ordinal, i, name, loc, type, v );
        }
        else
        {
            GLfloat v[16] = {0};
            int n = (type == 0x8B5C) ? 16 : (type == 0x8B5B) ? 9 :
                    (type == 0x8B52) ? 4 : (type == 0x8B51) ? 3 : (type == 0x8B50) ? 2 : 1;
            int k;
            p_get_uniformfv( prog, loc, v );
            for (k = 0; k < n && off < 400; k++)
                off += snprintf( text + off, sizeof(text) - off, "%s%.4f", k ? "," : "", v[k] );
            ERR( "swap probe #%u uniform[%d] %s loc %d type %#x size %d = [%s]\n",
                 ordinal, i, name, loc, type, size, text );
        }
    }
}

static const char *ios_units_text( unsigned int i )
{
    static char buf[512];
    unsigned int u;
    int off = 0;

    buf[0] = 0;
    for (u = 0; u < 32 && off < 460; u++)
        if (ios_census.window_draw[i].tex[u])
            off += snprintf( buf + off, sizeof(buf) - off, "%s%u=%u",
                             off ? "," : "", u, ios_census.window_draw[i].tex[u] );
    return off ? buf : "(nothing bound on any of 32 units)";
}

static void ios_swap_probe( struct ios_gl_drawable *gl, unsigned int ordinal )
{
    static void (*p_glGetIntegerv)( GLenum, GLint * );
    static void (*p_glBindFramebuffer)( GLenum, GLuint );
    static void (*p_glReadPixels)( GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void * );
    static void (*p_glFinish)( void );
    static void (*p_fb_attach_iv)( GLenum, GLenum, GLenum, GLint * );
    static void (*p_rb_param_iv)( GLenum, GLenum, GLint * );
    static void (*p_bind_rb)( GLenum, GLuint );
    static void (*p_tex_level_iv)( GLenum, GLint, GLenum, GLint * );
    static void (*p_bind_texture)( GLenum, GLuint );
    static unsigned char *pixels;
    static size_t pixels_size;
    EGLintT surf_w = 0, surf_h = 0;
    GLint viewport[4] = {0}, scissor[4] = {0}, fbo = 0;
    EGLSurfaceT current_draw, current_read;
    HWND hwnd = gl->base.client ? gl->base.client->hwnd : NULL;
    RECT client = {0};
    size_t need, i, nonblack = 0, opaque = 0;
    UINT centre = 0;
    char map_text[IOS_MAP_ROWS * (IOS_MAP_COLS + 1) + 1] = "(not read)";

    if (!p_glGetIntegerv)
    {
        p_glGetIntegerv    = ios_gl_get_proc_address( "glGetIntegerv" );
        p_glBindFramebuffer = ios_gl_get_proc_address( "glBindFramebuffer" );
        p_glReadPixels     = ios_gl_get_proc_address( "glReadPixels" );
        p_glFinish         = ios_gl_get_proc_address( "glFinish" );
        p_census_getintegerv  = ios_gl_get_proc_address( "glGetIntegerv" );
        p_census_getbooleanv  = ios_gl_get_proc_address( "glGetBooleanv" );
        p_census_activetexture = ios_gl_get_proc_address( "glActiveTexture" );
        p_census_getprogramiv = ios_gl_get_proc_address( "glGetProgramiv" );
        p_census_getvaa       = ios_gl_get_proc_address( "glGetVertexAttribiv" );
        p_census_getvaafv     = ios_gl_get_proc_address( "glGetVertexAttribfv" );
        p_fb_attach_iv     = ios_gl_get_proc_address( "glGetFramebufferAttachmentParameteriv" );
        p_rb_param_iv      = ios_gl_get_proc_address( "glGetRenderbufferParameteriv" );
        p_bind_rb          = ios_gl_get_proc_address( "glBindRenderbuffer" );
        p_tex_level_iv     = ios_gl_get_proc_address( "glGetTexLevelParameteriv" );
        p_bind_texture     = ios_gl_get_proc_address( "glBindTexture" );
    }
    if (ios_probe_sync() && p_glFinish) p_glFinish();
    if (!p_glGetIntegerv || !p_glReadPixels)
    {
        ERR( "swap probe: no glGetIntegerv/glReadPixels from this backend; cannot read back\n" );
        return;
    }

    current_draw = egl.GetCurrentSurface( EGL_DRAW_ );
    current_read = egl.GetCurrentSurface( EGL_READ_ );
    egl.QuerySurface( egl_display, gl->surface, EGL_WIDTH_, &surf_w );
    egl.QuerySurface( egl_display, gl->surface, EGL_HEIGHT_, &surf_h );
    if (hwnd) NtUserGetClientRect( hwnd, &client, NtUserGetDpiForWindow( hwnd ) );

    p_glGetIntegerv( GL_VIEWPORT, viewport );
    p_glGetIntegerv( GL_SCISSOR_BOX, scissor );
    p_glGetIntegerv( GL_FRAMEBUFFER_BINDING, &fbo );

    if (surf_w > 0 && surf_h > 0)
    {
        need = (size_t)surf_w * (size_t)surf_h * 4;
        if (need > pixels_size)
        {
            free( pixels );
            pixels = malloc( need );
            pixels_size = pixels ? need : 0;
        }
        if (pixels && !ios_probe_nowin())
        {
            if (fbo && p_glBindFramebuffer) p_glBindFramebuffer( GL_FRAMEBUFFER, 0 );
            p_glReadPixels( 0, 0, surf_w, surf_h, GL_RGBA, GL_UNSIGNED_BYTE, pixels );
            if (fbo && p_glBindFramebuffer) p_glBindFramebuffer( GL_FRAMEBUFFER, (GLuint)fbo );

            for (i = 0; i < need; i += 4)
            {
                if (pixels[i] | pixels[i+1] | pixels[i+2]) nonblack++;
                if (pixels[i+3] == 0xff) opaque++;
            }
            i = ((size_t)(surf_h / 2) * (size_t)surf_w + (size_t)(surf_w / 2)) * 4;
            if (i + 3 < need)
                centre = (pixels[i] << 24) | (pixels[i+1] << 16) | (pixels[i+2] << 8) | pixels[i+3];
        }
    }

    if (pixels && surf_w > 0 && surf_h > 0 && !ios_probe_nowin())
    {
        char map[IOS_MAP_ROWS * (IOS_MAP_COLS + 1) + 1];
        int col, row, k = 0;

        for (row = IOS_MAP_ROWS - 1; row >= 0; row--)
        {
            for (col = 0; col < IOS_MAP_COLS; col++)
            {
                size_t x0 = (size_t)surf_w * col / IOS_MAP_COLS, x1 = (size_t)surf_w * (col + 1) / IOS_MAP_COLS;
                size_t y0 = (size_t)surf_h * row / IOS_MAP_ROWS, y1 = (size_t)surf_h * (row + 1) / IOS_MAP_ROWS;
                size_t x, y, hit = 0, total = (x1 - x0) * (y1 - y0);

                for (y = y0; y < y1; y++)
                    for (x = x0; x < x1; x++)
                    {
                        size_t o = (y * (size_t)surf_w + x) * 4;
                        if (pixels[o] | pixels[o+1] | pixels[o+2]) hit++;
                    }
                if (!total)      map[k++] = '?';
                else if (!hit)   map[k++] = '.';
                else if (hit == total) map[k++] = '#';
                else             map[k++] = (char)('0' + (hit * 10 / total));
            }
            map[k++] = (row ? '/' : 0);
        }
        map[sizeof(map) - 1] = 0;
        strcpy( map_text, map );
    }

    ERR( "swap probe #%u hwnd %p drawable %p surface %p current_draw %p current_read %p "
         "live_window_surfaces %d egl %dx%d client %dx%d viewport %d,%d %dx%d scissor %d,%d %dx%d "
         "fbo_binding %d win32u_draw_fbo %u win32u_read_fbo %u nonblack %zu/%zu opaque_alpha %zu "
         "centre %08x map[top..bottom] %s%s\n",
         ordinal, hwnd, gl, gl->surface, current_draw, current_read,
         ios_live_window_surfaces, surf_w, surf_h,
         (int)(client.right - client.left), (int)(client.bottom - client.top),
         viewport[0], viewport[1], viewport[2], viewport[3],
         scissor[0], scissor[1], scissor[2], scissor[3],
         fbo, gl->base.draw_fbo, gl->base.read_fbo,
         nonblack, pixels_size ? pixels_size / 4 : (size_t)0, opaque, centre, map_text,
         current_draw == gl->surface ? "" : "  🔴 CURRENT DRAW SURFACE IS NOT THE ONE BEING SWAPPED" );

    if (ios_census_armed() && ios_census.last_nonzero_draw_fbo && p_glBindFramebuffer)
    {
        static unsigned char *rt_pixels;
        static size_t rt_pixels_size;
        UINT cw = 0, ch = 0;
        size_t rt_nonblack = 0, sentinel = 0, n, want;
        UINT rt_centre = 0;
        GLint rt_attach_type = 0;
        GLuint rt_attach_name = 0;
        int rt_size_from_attachment = 0;

        p_glBindFramebuffer( GL_FRAMEBUFFER, ios_census.last_nonzero_draw_fbo );
        if (p_fb_attach_iv)
        {
            GLint type = 0, name = 0, w = 0, h = 0;

            p_fb_attach_iv( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type );
            p_fb_attach_iv( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name );
            if (type == GL_RENDERBUFFER && p_rb_param_iv && p_bind_rb)
            {
                GLint prev = 0;
                if (p_glGetIntegerv) p_glGetIntegerv( GL_RENDERBUFFER_BINDING, &prev );
                p_bind_rb( GL_RENDERBUFFER, (GLuint)name );
                p_rb_param_iv( GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &w );
                p_rb_param_iv( GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &h );
                p_bind_rb( GL_RENDERBUFFER, (GLuint)prev );
            }
            else if (type == GL_TEXTURE && p_tex_level_iv && p_bind_texture)
            {
                GLint prev = 0;
                if (p_glGetIntegerv) p_glGetIntegerv( IOS_GL_TEXTURE_BINDING_2D, &prev );
                p_bind_texture( GL_TEXTURE_2D, (GLuint)name );
                p_tex_level_iv( GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w );
                p_tex_level_iv( GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h );
                p_bind_texture( GL_TEXTURE_2D, (GLuint)prev );
            }
            rt_attach_type = type; rt_attach_name = (GLuint)name;
            if (w > 0 && h > 0) { cw = (UINT)w; ch = (UINT)h; rt_size_from_attachment = 1; }
        }
        p_glBindFramebuffer( GL_FRAMEBUFFER, (GLuint)fbo );
        if (!rt_size_from_attachment && !ios_client_size( hwnd, &cw, &ch )) { cw = 0; ch = 0; }
        want = (size_t)cw * ch * 4;
        if (want > rt_pixels_size)
        {
            free( rt_pixels );
            rt_pixels = malloc( want );
            rt_pixels_size = rt_pixels ? want : 0;
        }
        if (cw && ch && rt_pixels && want <= rt_pixels_size)
        {
            memset( rt_pixels, 0xCD, want );
            p_glBindFramebuffer( GL_FRAMEBUFFER, ios_census.last_nonzero_draw_fbo );
            p_glReadPixels( 0, 0, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, rt_pixels );
            p_glBindFramebuffer( GL_FRAMEBUFFER, (GLuint)fbo );
            for (n = 0; n < want; n += 4)
            {
                if (rt_pixels[n] == 0xCD && rt_pixels[n+1] == 0xCD &&
                    rt_pixels[n+2] == 0xCD && rt_pixels[n+3] == 0xCD) sentinel++;
                else if (rt_pixels[n] | rt_pixels[n+1] | rt_pixels[n+2]) rt_nonblack++;
            }
            n = ((size_t)(ch / 2) * cw + cw / 2) * 4;
            if (n + 3 < want)
                rt_centre = (rt_pixels[n] << 24) | (rt_pixels[n+1] << 16) | (rt_pixels[n+2] << 8) | rt_pixels[n+3];
            {
                const char *rtdir = getenv( "IGAMECX_GL_SWAP_RT_DUMP" );
                if (rtdir && *rtdir)
                {
                    char rtpath[1024];
                    FILE *rf;
                    snprintf( rtpath, sizeof(rtpath), "%s/rt-%06u.ppm", rtdir, ordinal );
                    if ((rf = fopen( rtpath, "wb" )))
                    {
                        int yy;
                        fprintf( rf, "P6\n%u %u\n255\n", cw, ch );
                        for (yy = (int)ch - 1; yy >= 0; yy--)
                        {
                            const unsigned char *row = rt_pixels + (size_t)yy * (size_t)cw * 4;
                            UINT xx;
                            for (xx = 0; xx < cw; xx++) fwrite( row + (size_t)xx * 4, 1, 3, rf );
                        }
                        fclose( rf );
                    }
                }
            }
            if (ios_probe_twice())
            {
                size_t rt_nonblack2 = 0;

                p_glBindFramebuffer( GL_FRAMEBUFFER, ios_census.last_nonzero_draw_fbo );
                memset( rt_pixels, 0xCD, want );
                p_glReadPixels( 0, 0, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, rt_pixels );
                p_glBindFramebuffer( GL_FRAMEBUFFER, (GLuint)fbo );
                for (n = 0; n < want; n += 4)
                    if (rt_pixels[n] != 0xCD && (rt_pixels[n] | rt_pixels[n+1] | rt_pixels[n+2]))
                        rt_nonblack2++;
                ERR( "swap probe #%u render target SECOND read: nonblack %zu/%zu (first said %zu)%s\n",
                     ordinal, rt_nonblack2, want / 4, rt_nonblack,
                     rt_nonblack2 == rt_nonblack ? "" : "  🔴 THE TWO READS DISAGREE" );
            }
            ERR( "swap probe #%u render target fbo %u attachment %s %u read back at %ux%u (%s): "
                 "nonblack %zu/%zu UNWRITTEN %zu centre %08x "
                 "THIS FRAME draws %u (%u to window) clears %u\n",
                 ordinal, ios_census.last_nonzero_draw_fbo,
                 rt_attach_type == GL_RENDERBUFFER ? "renderbuffer" :
                 rt_attach_type == GL_TEXTURE ? "texture" : "?",
                 rt_attach_name, cw, ch,
                 rt_size_from_attachment ? "size FROM THE ATTACHMENT" : "🔴 size from the CLIENT RECT",
                 rt_nonblack, want / 4, sentinel, rt_centre,
                 ios_census.frame_draws, ios_census.frame_draws_fbo0, ios_census.frame_clears );
        }
        else ERR( "swap probe #%u render target fbo %u: no usable client size to read it at\n",
                  ordinal, ios_census.last_nonzero_draw_fbo );
    }

    if (ios_census_armed())
    {
        ERR( "swap probe #%u census since last probe: clears %u (%u to fbo0) draw_arrays %u "
             "draw_elements %u DRAWS-TO-FBO0 %u "
             "(totals %u/%u/%u) binds_fbo %u last_fbo %u use_program %u last_program %u "
             "link_program %u clear_colour %.3f,%.3f,%.3f,%.3f scissor %d,%d %dx%d test=%s\n",
             ordinal,
             ios_census.clear - ios_census.reported_clear,
             ios_census.clear_fbo0 - ios_census.reported_clear_fbo0,
             ios_census.draw_arrays - ios_census.reported_draw_arrays,
             ios_census.draw_elements - ios_census.reported_draw_elements,
             ios_census.draws_fbo0 - ios_census.reported_draws_fbo0,
             ios_census.clear, ios_census.draw_arrays, ios_census.draw_elements,
             ios_census.bind_fbo, ios_census.last_fbo,
             ios_census.use_program, ios_census.last_program, ios_census.link_program,
             ios_census.clear_color[0], ios_census.clear_color[1],
             ios_census.clear_color[2], ios_census.clear_color[3],
             ios_census.scissor[0], ios_census.scissor[1], ios_census.scissor[2], ios_census.scissor[3],
             ios_census.scissor_enabled ? "on" : "off" );
        ios_census.reported_clear = ios_census.clear;
        ios_census.reported_clear_fbo0 = ios_census.clear_fbo0;
        ios_census.reported_draw_arrays = ios_census.draw_arrays;
        ios_census.reported_draw_elements = ios_census.draw_elements;
        ios_census.reported_draws_fbo0 = ios_census.draws_fbo0;

        {
            char dests[512]; int k, off = 0;
            for (k = 0; k < 16 && ios_census.dest[k].draws; k++)
                off += snprintf( dests + off, sizeof(dests) - off, "%sfbo%u=%u",
                                 off ? " " : "", ios_census.dest[k].fbo, ios_census.dest[k].draws );
            if (!off) snprintf( dests, sizeof(dests), "(none)" );
            ERR( "swap probe #%u draws by destination framebuffer (run total): %s%s\n",
                 ordinal, dests, ios_census.dest_overflow ? "  🔴 MORE THAN 16 DESTINATIONS" : "" );
        }

        if (ios_probe_gate( "IGAMECX_GL_UNIFORM_PROBE" ))
        {
            static int limits_said;
            if (!limits_said && p_glGetIntegerv)
            {
                GLint tiu = 0, ctiu = 0, vtiu = 0;
                limits_said = 1;
                p_glGetIntegerv( 0x8872 , &tiu );
                p_glGetIntegerv( 0x8B4D , &ctiu );
                p_glGetIntegerv( 0x8B4C , &vtiu );
                ERR( "swap probe #%u limits: MAX_TEXTURE_IMAGE_UNITS %d "
                     "MAX_COMBINED_TEXTURE_IMAGE_UNITS %d MAX_VERTEX_TEXTURE_IMAGE_UNITS %d\n",
                     ordinal, tiu, ctiu, vtiu );
            }
            ERR( "swap probe #%u ---- uniforms of the SCENE program %u (fbo %u) ----\n",
                 ordinal, ios_census.window_draw[4].program, ios_census.scene_fbo );
            ios_probe_uniforms( ordinal, ios_census.window_draw[4].program );
            ERR( "swap probe #%u ---- uniforms of the COMPOSITE program %u (window) ----\n",
                 ordinal, ios_census.window_draw[0].program );
            ios_probe_uniforms( ordinal, ios_census.window_draw[0].program );
        }

        if (ios_probe_gate( "IGAMECX_GL_TEX_PROBE" ))
        {
            GLuint seen[8]; unsigned int n_seen = 0, i2, k2;

            for (i2 = 0; i2 < 7; i2++)
            {
                GLuint t = ios_census.window_draw[i2].tex[0];
                unsigned int uu;
                if (!t) for (uu = 0; uu < 32; uu++) if (ios_census.window_draw[i2].tex[uu]) { t = ios_census.window_draw[i2].tex[uu]; break; }
                if (!t || !ios_census.window_draw[i2].count) continue;
                for (k2 = 0; k2 < n_seen; k2++) if (seen[k2] == t) break;
                if (k2 < n_seen || n_seen >= 8) continue;
                seen[n_seen++] = t;
                ios_probe_texture( ordinal, i2 < 4 ? "COMPOSITE-SOURCE" : "SCENE-SOURCE", t );
            }
        }

        {
            unsigned int i, n_shown = ios_census.window_draws_seen < 4 ? ios_census.window_draws_seen : 4;

            ios_census.scene_fbo = ios_census.last_nonzero_draw_fbo;
            for (i = 4; i < 4 + 3; i++)
                if (ios_census.window_draw[i].count)
                    ERR( "swap probe #%u SCENE DRAW %u into fbo %u: mode %#x count %d program %u "
                         "bound %s viewport %d,%d %dx%d scissor %d,%d %dx%d "
                         "blend %s (%#x,%#x) depth %s cull %s scissor_test %s colour_mask %c%c%c%c "
                         "| link %d validate %d attribs %d uniforms %d "
                         "arraybuf %d elembuf %d attrib_enabled %#x a0(size %d type %#x stride %d buf %d)\n",
                         ordinal, i - 3, ios_census.scene_fbo,
                         ios_census.window_draw[i].mode, ios_census.window_draw[i].count,
                         ios_census.window_draw[i].program,
                         ios_units_text( i ),
                         ios_census.window_draw[i].viewport[0], ios_census.window_draw[i].viewport[1],
                         ios_census.window_draw[i].viewport[2], ios_census.window_draw[i].viewport[3],
                         ios_census.window_draw[i].scissor[0], ios_census.window_draw[i].scissor[1],
                         ios_census.window_draw[i].scissor[2], ios_census.window_draw[i].scissor[3],
                         ios_census.window_draw[i].blend ? "on" : "off",
                         ios_census.window_draw[i].blend_src_rgb, ios_census.window_draw[i].blend_dst_rgb,
                         ios_census.window_draw[i].depth_test ? "on" : "off",
                         ios_census.window_draw[i].cull_face ? "on" : "off",
                         ios_census.window_draw[i].scissor_test ? "on" : "off",
                         (ios_census.window_draw[i].colour_mask & 8) ? 'R' : '-',
                         (ios_census.window_draw[i].colour_mask & 4) ? 'G' : '-',
                         (ios_census.window_draw[i].colour_mask & 2) ? 'B' : '-',
                         (ios_census.window_draw[i].colour_mask & 1) ? 'A' : '-',
                         ios_census.window_draw[i].link_status, ios_census.window_draw[i].validate_status,
                         ios_census.window_draw[i].active_attribs, ios_census.window_draw[i].active_uniforms,
                         ios_census.window_draw[i].array_buffer, ios_census.window_draw[i].element_buffer,
                         ios_census.window_draw[i].attrib_enabled_mask,
                         ios_census.window_draw[i].a0_size, ios_census.window_draw[i].a0_type,
                         ios_census.window_draw[i].a0_stride, ios_census.window_draw[i].a0_buffer );
            for (i = 4; i < 4 + 3; i++)
            {
                unsigned int a;
                char g[256]; int off = 0;
                if (!ios_census.window_draw[i].count) continue;
                for (a = 0; a < 8; a++)
                {
                    if (ios_census.window_draw[i].attrib_enabled_mask & (1u << a)) continue;
                    off += snprintf( g + off, sizeof(g) - off, "%sa%u=(%.3f,%.3f,%.3f,%.3f)",
                                     off ? " " : "", a,
                                     ios_census.window_draw[i].generic[a][0],
                                     ios_census.window_draw[i].generic[a][1],
                                     ios_census.window_draw[i].generic[a][2],
                                     ios_census.window_draw[i].generic[a][3] );
                    if (off > 180) break;
                }
                ERR( "swap probe #%u SCENE DRAW %u CONSTANT attribs (array disabled): %s\n",
                     ordinal, i - 3, off ? g : "(none disabled)" );
            }
            for (i = 0; i < n_shown; i++)
                ERR( "swap probe #%u WINDOW DRAW %u/%u: mode %#x count %d program %u "
                     "bound %s active_tex %#x viewport %d,%d %dx%d scissor %d,%d %dx%d "
                     "blend %s (%#x,%#x) depth %s cull %s scissor_test %s colour_mask %c%c%c%c "
                     "| link %d validate %d attribs %d uniforms %d "
                     "arraybuf %d elembuf %d attrib_enabled %#x a0(size %d type %#x stride %d buf %d)\n",
                     ordinal, i + 1, ios_census.window_draws_seen,
                     ios_census.window_draw[i].mode, ios_census.window_draw[i].count,
                     ios_census.window_draw[i].program,
                     ios_units_text( i ),
                     ios_census.window_draw[i].active_texture,
                     ios_census.window_draw[i].viewport[0], ios_census.window_draw[i].viewport[1],
                     ios_census.window_draw[i].viewport[2], ios_census.window_draw[i].viewport[3],
                     ios_census.window_draw[i].scissor[0], ios_census.window_draw[i].scissor[1],
                     ios_census.window_draw[i].scissor[2], ios_census.window_draw[i].scissor[3],
                     ios_census.window_draw[i].blend ? "on" : "off",
                     ios_census.window_draw[i].blend_src_rgb, ios_census.window_draw[i].blend_dst_rgb,
                     ios_census.window_draw[i].depth_test ? "on" : "off",
                     ios_census.window_draw[i].cull_face ? "on" : "off",
                     ios_census.window_draw[i].scissor_test ? "on" : "off",
                     (ios_census.window_draw[i].colour_mask & 8) ? 'R' : '-',
                     (ios_census.window_draw[i].colour_mask & 4) ? 'G' : '-',
                     (ios_census.window_draw[i].colour_mask & 2) ? 'B' : '-',
                     (ios_census.window_draw[i].colour_mask & 1) ? 'A' : '-',
                     ios_census.window_draw[i].link_status, ios_census.window_draw[i].validate_status,
                     ios_census.window_draw[i].active_attribs, ios_census.window_draw[i].active_uniforms,
                     ios_census.window_draw[i].array_buffer, ios_census.window_draw[i].element_buffer,
                     ios_census.window_draw[i].attrib_enabled_mask,
                     ios_census.window_draw[i].a0_size, ios_census.window_draw[i].a0_type,
                     ios_census.window_draw[i].a0_stride, ios_census.window_draw[i].a0_buffer );
        }
    }

    if (pixels && surf_w > 0 && surf_h > 0)
    {
        const char *dir = getenv( "IGAMECX_GL_SWAP_DUMP" );
        if (dir && *dir)
        {
            char path[1024];
            FILE *f;
            snprintf( path, sizeof(path), "%s/swap-%06u.ppm", dir, ordinal );
            if ((f = fopen( path, "wb" )))
            {
                int y;
                fprintf( f, "P6\n%d %d\n255\n", surf_w, surf_h );
                for (y = surf_h - 1; y >= 0; y--)
                {
                    const unsigned char *row = pixels + (size_t)y * (size_t)surf_w * 4;
                    int x;
                    for (x = 0; x < surf_w; x++) fwrite( row + (size_t)x * 4, 1, 3, f );
                }
                fclose( f );
                ERR( "swap probe #%u wrote %s\n", ordinal, path );
            }
            else ERR( "swap probe #%u could not write %s\n", ordinal, path );
        }
    }
}

struct ios_cf_pending
{
    struct igx_cf_slot_v1 *slot;
    uint64_t sequence;
};

static struct ios_cf_pending ios_cf_prepare( struct ios_gl_drawable *gl )
{
    static void (*p_get_int)( GLenum, GLint * );
    static void (*p_bind_fbo)( GLenum, GLuint );
    static void (*p_read_pixels)( GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void * );
    static void (*p_finish)( void );
    static void (*p_pixel_store)( GLenum, GLint );
    static void (*p_bind_buffer)( GLenum, GLuint );
    static void (*p_read_buffer)( GLenum );
    struct ios_cf_pending pending = {0};
    struct igx_cf_slot_v1 *slot = NULL;
    unsigned char *rgba = NULL, *payload;
    EGLintT width = 0, height = 0;
    GLint read_fbo = 0, draw_fbo = 0, read_buffer = GL_BACK, default_read_buffer = GL_BACK;
    GLint pack_align = 4, row_length = 0, skip_rows = 0, skip_pixels = 0, pbo = 0;
    uint32_t i, expected;
    size_t bytes, x, y;
    HWND hwnd;
    RECT client = {0};

    if (!ios_cf_attach() ||
        atomic_load_explicit(&ios_cf->lifecycle, memory_order_acquire) != IGX_CF_LIFE_READY ||
        atomic_load_explicit(&ios_cf->producer_state, memory_order_acquire) != IGX_CF_PRODUCER_ACTIVE ||
        !gl->is_window || !gl->surface ||
        egl.GetCurrentSurface(EGL_DRAW_) != gl->surface) return pending;
    switch (igx_cf_owner_capture(&ios_cf_owner, gl, GetCurrentThreadId()))
    {
    case IGX_CF_OWNER_REFUSED_DRAWABLE:
        atomic_fetch_add_explicit(&ios_cf->rejected, 1, memory_order_relaxed);
        ERR("child-frame OWNERSHIP capture REFUSED drawable=%p owner=%p hwnd=%p surface=%p\n",
            gl, ios_cf_owner.drawable, gl->base.client ? gl->base.client->hwnd : NULL, gl->surface);
        return pending;
    case IGX_CF_OWNER_REFUSED_THREAD:
        atomic_fetch_add_explicit(&ios_cf->rejected, 1, memory_order_relaxed);
        ERR("child-frame OWNERSHIP capture REFUSED thread=%u owner-thread=%u drawable=%p\n",
            (unsigned int)GetCurrentThreadId(), (unsigned int)ios_cf_owner.thread_id, gl);
        return pending;
    case IGX_CF_OWNER_TERMINAL:
        return pending;
    default:
        break;
    }
    if (!egl.QuerySurface(egl_display, gl->surface, EGL_WIDTH_, &width) ||
        !egl.QuerySurface(egl_display, gl->surface, EGL_HEIGHT_, &height) ||
        width <= 0 || height <= 0 || width > (EGLintT)ios_cf->cap_width || height > (EGLintT)ios_cf->cap_height)
    {
        atomic_fetch_add_explicit(&ios_cf->rejected, 1, memory_order_relaxed);
        ERR("child-frame extent REFUSED %dx%d cap=%ux%u\n", width, height, ios_cf->cap_width, ios_cf->cap_height);
        return pending;
    }
    for (i = 0; i < IGX_CF_SLOT_COUNT && !slot; ++i)
    {
        struct igx_cf_slot_v1 *candidate = igx_cf_slot(ios_cf, i);
        expected = IGX_CF_SLOT_FREE;
        if (atomic_compare_exchange_strong_explicit(&candidate->state, &expected, IGX_CF_SLOT_WRITING,
                                                     memory_order_acq_rel, memory_order_acquire)) slot = candidate;
    }
    for (i = 0; i < IGX_CF_SLOT_COUNT && !slot; ++i)
    {
        struct igx_cf_slot_v1 *candidate = igx_cf_slot(ios_cf, i);
        expected = IGX_CF_SLOT_READY;
        if (atomic_compare_exchange_strong_explicit(&candidate->state, &expected, IGX_CF_SLOT_WRITING,
                                                     memory_order_acq_rel, memory_order_acquire))
        { slot = candidate; atomic_fetch_add_explicit(&ios_cf->dropped, 1, memory_order_relaxed); }
    }
    if (!slot)
    {
        atomic_fetch_add_explicit(&ios_cf->dropped, 1, memory_order_relaxed);
        if (getenv("IGAMECX_SIM_CHILD_FRAME_HOLD_ALL_READING") &&
            !strcmp(getenv("IGAMECX_SIM_CHILD_FRAME_HOLD_ALL_READING"), "1"))
            ERR("child-frame slot-full DROP states=%u,%u,%u\n",
                atomic_load_explicit(&igx_cf_slot(ios_cf, 0)->state, memory_order_acquire),
                atomic_load_explicit(&igx_cf_slot(ios_cf, 1)->state, memory_order_acquire),
                atomic_load_explicit(&igx_cf_slot(ios_cf, 2)->state, memory_order_acquire));
        return pending;
    }

    if (!p_get_int)
    {
        p_get_int = ios_gl_get_proc_address("glGetIntegerv");
        p_bind_fbo = ios_gl_get_proc_address("glBindFramebuffer");
        p_read_pixels = ios_gl_get_proc_address("glReadPixels");
        p_finish = ios_gl_get_proc_address("glFinish");
        p_pixel_store = ios_gl_get_proc_address("glPixelStorei");
        p_bind_buffer = ios_gl_get_proc_address("glBindBuffer");
        p_read_buffer = ios_gl_get_proc_address("glReadBuffer");
    }
    if (!p_get_int || !p_bind_fbo || !p_read_pixels || !p_finish || !p_pixel_store ||
        !p_bind_buffer || !p_read_buffer)
    {
        ERR("child-frame required GL state/readback entry point absent\n");
        atomic_store_explicit(&slot->state, IGX_CF_SLOT_FREE, memory_order_release);
        return pending;
    }
    bytes = (size_t)width * (size_t)height * 4;
    rgba = malloc(bytes);
    if (!rgba) { atomic_store_explicit(&slot->state, IGX_CF_SLOT_FREE, memory_order_release); return pending; }

    p_get_int(GL_READ_FRAMEBUFFER_BINDING, &read_fbo);
    p_get_int(GL_DRAW_FRAMEBUFFER_BINDING, &draw_fbo);
    p_get_int(GL_READ_BUFFER, &read_buffer);
    p_get_int(GL_PACK_ALIGNMENT, &pack_align);
    p_get_int(GL_PACK_ROW_LENGTH, &row_length);
    p_get_int(GL_PACK_SKIP_ROWS, &skip_rows);
    p_get_int(GL_PACK_SKIP_PIXELS, &skip_pixels);
    p_get_int(GL_PIXEL_PACK_BUFFER_BINDING, &pbo);
    p_bind_fbo(GL_READ_FRAMEBUFFER, 0);
    p_get_int(GL_READ_BUFFER, &default_read_buffer);
    p_read_buffer(GL_BACK);
    p_bind_buffer(GL_PIXEL_PACK_BUFFER, 0);
    p_pixel_store(GL_PACK_ALIGNMENT, 1);
    p_pixel_store(GL_PACK_ROW_LENGTH, 0);
    p_pixel_store(GL_PACK_SKIP_ROWS, 0);
    p_pixel_store(GL_PACK_SKIP_PIXELS, 0);
    p_finish();
    p_read_pixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    p_pixel_store(GL_PACK_SKIP_PIXELS, skip_pixels);
    p_pixel_store(GL_PACK_SKIP_ROWS, skip_rows);
    p_pixel_store(GL_PACK_ROW_LENGTH, row_length);
    p_pixel_store(GL_PACK_ALIGNMENT, pack_align);
    p_bind_buffer(GL_PIXEL_PACK_BUFFER, (GLuint)pbo);
    p_read_buffer((GLenum)default_read_buffer);
    p_bind_fbo(GL_READ_FRAMEBUFFER, (GLuint)read_fbo);
    p_read_buffer((GLenum)read_buffer);
    (void)draw_fbo;

    payload = (unsigned char *)ios_cf + slot->payload_offset;
    for (y = 0; y < (size_t)height; ++y)
        for (x = 0; x < (size_t)width; ++x)
        {
            const unsigned char *src = rgba + (((size_t)height - 1 - y) * (size_t)width + x) * 4;
            unsigned char *dst = payload + (y * (size_t)width + x) * 4;
            dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = 0xff;
        }
    free(rgba);
    if ((uint32_t)width != ios_cf_last_w || (uint32_t)height != ios_cf_last_h)
    {
        ios_cf_generation++; ios_cf_last_w = width; ios_cf_last_h = height;
    }
    hwnd = gl->base.client ? gl->base.client->hwnd : NULL;
    if (hwnd) NtUserGetClientRect(hwnd, &client, NtUserGetDpiForWindow(hwnd));
    pending.sequence = ++ios_cf_sequence;
    slot->descriptor_bytes = IGX_CF_SLOT_BYTES; slot->session_epoch = ios_cf->session_epoch;
    slot->producer_cookie = ios_cf->producer_cookie; slot->sequence = pending.sequence;
    slot->producer_pid = ios_cf->producer_pid; slot->producer_generation = ios_cf->producer_generation;
    slot->frame_generation = ios_cf_generation; slot->window_handle = HandleToULong(hwnd);
    slot->width = width; slot->height = height; slot->row_bytes = width * 4;
    slot->payload_bytes = bytes; slot->format = IGX_CF_FORMAT_BGRA8_UNORM;
    slot->color_space = IGX_CF_COLOR_SRGB; slot->alpha_mode = IGX_CF_ALPHA_OPAQUE;
    slot->orientation = IGX_CF_ORIENTATION_TOP_LEFT;
    slot->client_width = client.right - client.left; slot->client_height = client.bottom - client.top;
    slot->crc32 = igx_cf_crc32(payload, bytes);
    atomic_store_explicit(&slot->advertised_sequence, pending.sequence, memory_order_relaxed);
    pending.slot = slot;
    return pending;
}

static BOOL ios_drawable_swap( struct opengl_drawable *base )
{
    struct ios_gl_drawable *gl = impl_from_opengl_drawable( base );
    struct ios_cf_pending pending;
    enum igx_cf_owner_result owner_result;
    BOOL result;
    static unsigned int swaps;
    int interval = ios_swap_probe_interval();

    TRACE( "%s\n", debugstr_opengl_drawable( base ) );
    if (base->client) client_surface_present( base->client );
    ++swaps;
    if (interval && (swaps % (unsigned int)interval) == 0) ios_swap_probe( gl, swaps );
    if (base->interval != INT_MIN && base->interval)
    {
        uint64_t step = (uint64_t)abs( base->interval ) * 16666667u, now = clock_gettime_nsec_np( CLOCK_UPTIME_RAW );
        uint64_t due = gl->last_swap + step;

        if (gl->last_swap && now < due)
        {
            usleep( (due - now) / 1000 );
            gl->last_swap = due;
        }
        else gl->last_swap = gl->last_swap && now - due < step ? due : now;
    }
    pending = ios_cf_prepare(gl);
    result = egl.SwapBuffers( egl_display, gl->surface ) ? TRUE : FALSE;
    if (result && gl->present_token && IGX_PRESENTATION_HAS( ios_present_svc(), presented ))
        ios_present_svc()->presented( gl->present_token );
    owner_result = pending.slot ? igx_cf_owner_commit(&ios_cf_owner, gl,
                                                      GetCurrentThreadId(), result) :
                                  IGX_CF_OWNER_UNCHANGED;
    if (result && ios_cf &&
        atomic_load_explicit(&ios_cf->lifecycle, memory_order_acquire) == IGX_CF_LIFE_READY &&
        atomic_load_explicit(&ios_cf->producer_state, memory_order_acquire) == IGX_CF_PRODUCER_ACTIVE)
        atomic_store_explicit(&ios_cf->heartbeat, ++ios_cf_heartbeat, memory_order_relaxed);
    if (pending.slot)
    {
        if (result)
        {
            if (owner_result == IGX_CF_OWNER_CLAIMED)
            {
                ERR("child-frame OWNERSHIP owner CLAIM drawable=%p hwnd=%p surface=%p tid=%u "
                    "before READY seq=%llu\n", gl,
                    gl->base.client ? gl->base.client->hwnd : NULL, gl->surface,
                    (unsigned int)ios_cf_owner.thread_id, pending.sequence);
            }
            else if (owner_result != IGX_CF_OWNER_ACCEPTED)
            {
                ERR("child-frame OWNERSHIP FAIL commit identity drawable=%p/%p tid=%u/%u\n",
                    gl, ios_cf_owner.drawable, (unsigned int)GetCurrentThreadId(),
                    (unsigned int)ios_cf_owner.thread_id);
                atomic_fetch_add_explicit(&ios_cf->rejected, 1, memory_order_relaxed);
                atomic_store_explicit(&pending.slot->state, IGX_CF_SLOT_FREE, memory_order_release);
                pending.slot = NULL;
                goto cf_commit_done;
            }
            atomic_store_explicit(&pending.slot->state, IGX_CF_SLOT_READY, memory_order_release);
            atomic_fetch_add_explicit(&ios_cf->produced, 1, memory_order_relaxed);
            ERR("child-frame READY seq=%llu gen=%u extent=%ux%u crc=%08x\n", pending.sequence,
                pending.slot->frame_generation, pending.slot->width, pending.slot->height, pending.slot->crc32);
            if (pending.sequence == 1)
            {
                const char *race = getenv("IGAMECX_SIM_CHILD_FRAME_END_DURING_READING");
                if (race && !strcmp(race, "1"))
                {
                    unsigned int attempt;
                    for (attempt = 0; attempt < 400; ++attempt)
                    {
                        if (atomic_load_explicit(&pending.slot->state, memory_order_acquire) ==
                            IGX_CF_SLOT_READING) break;
                        usleep(5000);
                    }
                    if (attempt < 400)
                    {
                        igx_cf_owner_evict(&ios_cf_owner, gl);
                        atomic_store_explicit(&ios_cf->lifecycle, IGX_CF_LIFE_END, memory_order_release);
                        atomic_store_explicit(&ios_cf->producer_state, IGX_CF_PRODUCER_ENDED,
                                              memory_order_release);
                        ERR("child-frame END race OBSERVED READING seq=1 after %ums\n", attempt * 5);
                    }
                    else ERR("child-frame END race MISSED READING seq=1 after 2000ms\n");
                }
                else
                {
                    const char *end_inflight = getenv("IGAMECX_SIM_CHILD_FRAME_END_INFLIGHT");
                    if (end_inflight && !strcmp(end_inflight, "1"))
                    {
                        unsigned int attempt;
                        for (attempt = 0; attempt < 400; ++attempt)
                        {
                            if (atomic_load_explicit(&ios_cf->consumed, memory_order_acquire) >= 1) break;
                            usleep(5000);
                        }
                        if (attempt < 400)
                        {
                            usleep(50000);
                            igx_cf_owner_evict(&ios_cf_owner, gl);
                            atomic_store_explicit(&ios_cf->lifecycle, IGX_CF_LIFE_END,
                                                  memory_order_release);
                            atomic_store_explicit(&ios_cf->producer_state, IGX_CF_PRODUCER_ENDED,
                                                  memory_order_release);
                            ERR("child-frame END in-flight after consumed=1 wait=%ums grace=50ms\n",
                                attempt * 5);
                        }
                        else ERR("child-frame END in-flight MISSED consumed=1 after 2000ms\n");
                    }
                }
            }
        }
        else
        {
            atomic_fetch_add_explicit(&ios_cf->failed_swap, 1, memory_order_relaxed);
            atomic_store_explicit(&pending.slot->state, IGX_CF_SLOT_FREE, memory_order_release);
        }
    }
cf_commit_done:
    ios_census.frame_draws = ios_census.frame_draws_fbo0 = ios_census.frame_clears = 0;
    ios_census.window_draws_seen = ios_census.scene_draws_seen = 0;
    return result;
}

static const struct opengl_drawable_funcs ios_surface_funcs =
{
    .size    = sizeof(struct ios_gl_drawable),
    .destroy = ios_drawable_destroy,
    .flush   = ios_drawable_flush,
    .swap    = ios_drawable_swap,
};

static const struct opengl_drawable_funcs ios_pbuffer_funcs =
{
    .size    = sizeof(struct ios_gl_drawable),
    .destroy = ios_drawable_destroy,
};

static const struct opengl_driver_funcs ios_opengl_driver_funcs =
{
    .p_get_proc_address      = ios_gl_get_proc_address,
    .p_init_pixel_formats    = ios_init_pixel_formats,
    .p_describe_pixel_format = ios_describe_pixel_format,
    .p_init_extensions       = ios_init_extensions,
    .p_surface_create        = ios_gl_surface_create,
    .p_context_create        = ios_context_create,
    .p_context_destroy       = ios_context_destroy,
    .p_context_activate      = ios_context_activate,
    .p_pbuffer_create        = ios_pbuffer_create,
    .context_format          = TRUE,
    .bind_in_context         = TRUE,
};

static BOOL ios_init_gl4es(void)
{
    EGLintT ctx_attribs[] = { EGL_CONTEXT_CLIENT_VERSION_, 2, EGL_NONE_ };
    EGLintT surf_attribs[] = { EGL_WIDTH_, 1, EGL_HEIGHT_, 1, EGL_NONE_ };
    EGLContextT ctx, prev = p_eglGetCurrentContext ? p_eglGetCurrentContext() : EGL_NO_CONTEXT_;
    EGLSurfaceT prev_draw = egl.GetCurrentSurface( EGL_DRAW_ ), prev_read = egl.GetCurrentSurface( EGL_READ_ ), surface;
    const char *lie1, *lie2, *ver;
    const GLubyte *(*get_string)( GLenum );
    EGLConfigT config = config_for_format( 1 );
    BOOL ok = FALSE;

    if (!(ctx = egl.CreateContext( egl_display, config, EGL_NO_CONTEXT_, ctx_attribs )))
    {
        ERR( "eglCreateContext (gl4es initialisation) failed, egl error %#x\n", egl.GetError() );
        return FALSE;
    }
    surface = egl.CreatePbufferSurface( egl_display, config, surf_attribs );
    if (surface && egl.MakeCurrent( egl_display, surface, surface, ctx ))
    {
        p_initialize_gl4es();
        if (p_ActivateGLState) p_ActivateGLState( NULL );
        gl4es_ready = ok = TRUE;

        if ((lie1 = getenv( "LIBGL_GL" )))
            ERR( "LIBGL_GL=%s is set. gl4es changes only the GL_VERSION string for it; the implementation stays 2.1\n", lie1 );
        if ((lie2 = getenv( "LIBGL_VERSION" )))
            ERR( "LIBGL_VERSION=%s is set -- same defect as LIBGL_GL above.\n", lie2 );
        if ((get_string = (void *)p_gl4es_GetProcAddress( "glGetString" )) &&
            (ver = (const char *)get_string( GL_VERSION )) && strncmp( ver, "2.1", 3 ))
            ERR( "gl4es reports GL_VERSION \"%s\", which does not begin with 2.1\n", ver );
        egl.MakeCurrent( egl_display, prev_draw, prev_read, prev );
    }
    else ERR( "no surface for the gl4es initialisation, egl error %#x\n", egl.GetError() );
    if (surface) egl.DestroySurface( egl_display, surface );
    egl.DestroyContext( egl_display, ctx );
    return ok;
}

UINT IOS_OpenGLInit( UINT version, const struct opengl_funcs *opengl_funcs,
                     const struct opengl_driver_funcs **driver_funcs )
{
    const char *disable;

    if (version != WINE_OPENGL_DRIVER_VERSION)
    {
        ERR( "version mismatch, win32u wants %u but driver has %u\n", version, WINE_OPENGL_DRIVER_VERSION );
        return STATUS_INVALID_PARAMETER;
    }

    disable = getenv( "IGAMECX_DISABLE_OPENGL" );
    if (disable && disable[0] == '1' && disable[1] == 0)
    {
        ERR( "IGAMECX_DISABLE_OPENGL=1: declining, win32u will use its nulldrv\n" );
        return STATUS_NOT_IMPLEMENTED;
    }

    if (!ios_load_backend() || !ios_open_display() || !ios_collect_configs() || !ios_init_gl4es())
    {
        ERR( "desktop OpenGL backend unavailable on this lane; falling back to the null driver\n" );
        return STATUS_NOT_SUPPORTED;
    }

    ERR( "iGameCX desktop OpenGL: gl4es on ANGLE-Metal, %u pixel formats\n", egl_config_count );

    *driver_funcs = &ios_opengl_driver_funcs;
    return STATUS_SUCCESS;
}
