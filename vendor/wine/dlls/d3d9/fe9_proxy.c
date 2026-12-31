#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "d3d9.h"
#include "d3d11.h"

#include "wine/debug.h"
#include "wine/unixlib.h"
#include "fe9_unixlib.h"
#include "fe9_proxy.h"
#include "igx_covered_window.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d9);

static CRITICAL_SECTION fe9_cs = { NULL, -1, 0, 0, 0, 0 };
static BOOL fe9_multithreaded;

BOOL fe9_enter( void )
{
    if (!fe9_multithreaded) return FALSE;
    if (fe9_cs.OwningThread == ULongToHandle( GetCurrentThreadId() )) return FALSE;
    EnterCriticalSection( &fe9_cs );
    return TRUE;
}

void fe9_leave( BOOL entered )
{
    if (entered) LeaveCriticalSection( &fe9_cs );
}

#define FE9_CALL( func, params )                                \
    do {                                                        \
        BOOL entered = fe9_enter();                             \
        WINE_UNIX_CALL( unix_fe9_##func, (params) );            \
        fe9_leave( entered );                                   \
    } while (0)

#define FE9_INLINE_STACK 1280

HRESULT fe9_invoke( uint64_t obj, unsigned int op,
                           const uint64_t *args, unsigned int nargs,
                           const void *in, unsigned int in_size,
                           void *out, unsigned int out_size,
                           uint64_t *ret )
{
    unsigned char stack_buf[sizeof(struct fe9_call_params) + FE9_INLINE_STACK];
    unsigned char *buf = stack_buf;
    struct fe9_call_params *p;
    size_t total = sizeof(*p) + in_size + out_size;
    unsigned int i;
    HRESULT hr;

    if (total > sizeof(stack_buf) && !(buf = malloc( total ))) return E_OUTOFMEMORY;

    p = (struct fe9_call_params *)buf;
    memset( p, 0, sizeof(*p) );
    p->obj = obj;
    p->op = op;
    p->in_size = in_size;
    p->out_size = out_size;
    for (i = 0; i < nargs && i < FE9_MAX_ARGS; i++) p->args[i] = args[i];
    if (in_size) memcpy( buf + sizeof(*p), in, in_size );
    if (out_size) memset( buf + sizeof(*p) + in_size, 0, out_size );

    FE9_CALL( call, p );

    hr = (HRESULT)p->hr;
    if (ret) *ret = p->ret;
    if (out_size) memcpy( out, buf + sizeof(*p) + in_size, out_size );
    if (buf != stack_buf) free( buf );
    return hr;
}

static HRESULT fe9_get_dword( uint64_t obj, unsigned int op, const uint64_t *args,
                              unsigned int nargs, DWORD *out )
{
    uint64_t ret = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    hr = fe9_invoke( obj, op, args, nargs, NULL, 0, NULL, 0, &ret );
    *out = (DWORD)ret;
    return hr;
}

struct fe9_d3d9
{
    IDirect3D9Ex IDirect3D9_iface;
    LONG         refcount;
    BOOL         extended;
    uint64_t     native;
};

struct fe9_fullscreen
{
    BOOL                   on;
    UINT                   width, height;
    struct covered_window *window;
    HANDLE                 thread;
};

struct fe9_device
{
    IDirect3DDevice9Ex IDirect3DDevice9_iface;
    LONG             refcount;
    BOOL             extended;
    uint64_t         native;
    struct fe9_d3d9 *parent;
    D3DDEVICE_CREATION_PARAMETERS creation;
    HWND             present_window;
    struct fe9_fullscreen fullscreen;
    D3DGAMMARAMP    *gamma;
    UINT             picture_width, picture_height;

    struct fe9_bindings          b;
    struct fe9_block            *recording;
    struct { DWORD fvf; IDirect3DVertexDeclaration9 *decl; } *fvf_decls;
    unsigned int                 fvf_decl_count;
    IDirect3DSurface9           *rt[4];
    IDirect3DSurface9           *ds;
    IDirect3DSurface9           *backbuffer[4], *auto_ds;
    IDirect3DSwapChain9Ex        swapchain_iface;
    LONG                         swapchain_refcount;
    D3DPRESENT_PARAMETERS        pp;
    UINT                         present_count;
    UINT                         frame_latency;
    INT                          gpu_priority;

    float                        npatch;
    D3DCLIPSTATUS9               clip_status;
    UINT                         palette;
    struct fe9_palette          *palettes;
    HCURSOR                      cursor;
    BOOL                         cursor_visible;

    BOOL             lost;
    BOOL             quick;
    unsigned int     sf_frame;
    LONGLONG         sf_last_qpc;
    double           sf_ms[2];
    unsigned int     sf_frames[2];
    unsigned char    rs_valid[256];
    DWORD            rs[256];
    unsigned char    ss_valid[20][16];
    DWORD            ss[20][16];
    unsigned char    tss_valid[8][33];
    DWORD            tss[8][33];
    unsigned int     freq_valid;
    UINT             freq[16];
    unsigned int     sf_dropped, sf_forwarded;

    unsigned char   *wire;
    size_t           wire_size;

    LONG             chains;
    struct { HWND window; uint64_t native; UINT width, height; } over[4];
    BOOL             framed;
};

static int igx_fe9_state_filter( void )
{
    static int c = -1;
    if (c < 0)
    {
        const char *e = getenv( "IGAMECX_D9THIN_STATE_FILTER" );
        c = (e && *e == '0') ? 0 : 1;
        if (!c)
        {
            fprintf( stderr, "[fe9] redundant-state filter DISABLED by"
                     " IGAMECX_D9THIN_STATE_FILTER=0 (pre-M28 behaviour)\n" );
            fflush( stderr );
        }
    }
    return c;
}

static int fe9_ss_slot( DWORD sampler )
{
    if (sampler < 16) return (int)sampler;
    if (sampler >= 257 && sampler <= 260) return 16 + (int)(sampler - 257);
    return -1;
}

static unsigned int igx_fe9_state_filter_every( void )
{
    static int n = -1;
    if (n < 0)
    {
        const char *e = getenv( "IGAMECX_D9THIN_STATE_FILTER_EVERY" );
        n = (e && atoi( e ) >= 2) ? atoi( e ) : 0;
    }
    return (unsigned int)n;
}

static int fe9_state_filter_shadowed( const struct fe9_device *device )
{
    return !device->recording && !device->lost && igx_fe9_state_filter();
}

static BOOL fe9_bindings_trusted( const struct fe9_device *device )
{
    return !device->recording && !device->lost;
}

static void fe9_quick_update( struct fe9_device *device )
{
    if (device->creation.BehaviorFlags & D3DCREATE_MULTITHREADED) return;
    device->quick = !device->recording && !device->lost && igx_fe9_state_filter() && !igx_fe9_state_filter_every();
}

static void fe9_forget_states( struct fe9_device *device )
{
    memset( device->rs_valid, 0, sizeof(device->rs_valid) );
    memset( device->ss_valid, 0, sizeof(device->ss_valid) );
    memset( device->tss_valid, 0, sizeof(device->tss_valid) );
    device->freq_valid = 0;
}

static int fe9_state_filter_active( const struct fe9_device *device )
{
    unsigned int every;
    if (!fe9_state_filter_shadowed( device )) return 0;
    every = igx_fe9_state_filter_every();
    if (!every) return 1;
    return (device->sf_frame % every) == 0;
}

static void fe9_state_filter_tick( struct fe9_device *device )
{
    LARGE_INTEGER now;
    static LARGE_INTEGER freq;
    unsigned int report;
    int bucket;

    if (!freq.QuadPart && !QueryPerformanceFrequency( &freq )) return;
    if (!QueryPerformanceCounter( &now )) return;

    bucket = fe9_state_filter_active( device ) ? 0 : 1;
    if (device->sf_last_qpc)
    {
        device->sf_ms[bucket] += (double)(now.QuadPart - device->sf_last_qpc)
                                 * 1000.0 / (double)freq.QuadPart;
        device->sf_frames[bucket]++;
    }
    device->sf_last_qpc = now.QuadPart;
    device->sf_frame++;

    {
        const char *e = getenv( "IGAMECX_D9THIN_STATE_FILTER_REPORT" );
        report = (e && atoi( e ) > 0) ? (unsigned int)atoi( e ) : 300;
    }
    if (device->sf_frames[0] + device->sf_frames[1] < report) return;
    if (device->sf_frames[0] && device->sf_frames[1])
    {
        const double on = device->sf_ms[0] / device->sf_frames[0];
        const double off = device->sf_ms[1] / device->sf_frames[1];
        fprintf( stderr, "[fe9 state filter] paired: filtered %.2f ms (n=%u)  unfiltered %.2f ms"
                 " (n=%u)  -> %+.1f%% frame time, dropped %u forwarded %u\n",
                 on, device->sf_frames[0], off, device->sf_frames[1],
                 off > 0 ? 100.0 * (on - off) / off : 0.0,
                 device->sf_dropped, device->sf_forwarded );
        fflush( stderr );
    }
    device->sf_ms[0] = device->sf_ms[1] = 0.0;
    device->sf_frames[0] = device->sf_frames[1] = 0;
}

static struct fe9_d3d9 *impl_from_IDirect3D9( IDirect3D9 *iface )
{
    return CONTAINING_RECORD( (IDirect3D9Ex *)iface, struct fe9_d3d9, IDirect3D9_iface );
}

static struct fe9_device *impl_from_IDirect3DDevice9( IDirect3DDevice9 *iface )
{
    return CONTAINING_RECORD( (IDirect3DDevice9Ex *)iface, struct fe9_device, IDirect3DDevice9_iface );
}

static struct fe9_device *impl_from_IDirect3DDevice9Ex( IDirect3DDevice9Ex *iface )
{
    return CONTAINING_RECORD( iface, struct fe9_device, IDirect3DDevice9_iface );
}

IDirect3DDevice9 *fe9_device_iface( struct fe9_device *device )
{
    return (IDirect3DDevice9 *)&device->IDirect3DDevice9_iface;
}

static IDirect3D9 *fe9_d3d9_iface( struct fe9_d3d9 *d3d9 )
{
    return (IDirect3D9 *)&d3d9->IDirect3D9_iface;
}

void fe9_release_native( uint64_t handle )
{
    struct fe9_release_params params = { .handle = handle };
    if (handle) FE9_CALL( release, &params );
}

void fe9_unimplemented( const char *name )
{
    static const char *seen[256];
    static unsigned int seen_count;
    unsigned int i;

    for (i = 0; i < seen_count; i++) if (seen[i] == name) return;
    if (seen_count < ARRAY_SIZE(seen)) seen[seen_count++] = name;
    ERR( "iGameCX d3d9 thin proxy: %s is NOT IMPLEMENTED (fail-loud, no wined3d fallback)\n", name );
}

static void fe9_p6156_report( const char *why );

#define FE9_STUB_HR( ret, name, proto, args )                                   \
    static ret WINAPI fe9_##name proto                                          \
    {                                                                           \
        (void)iface; args;                                                      \
        fe9_unimplemented( #name );                                             \
        return D3DERR_INVALIDCALL;                                              \
    }

struct fe9_qi_seen
{
    GUID         guid;
    const char  *what;
    unsigned int count;
};
static struct fe9_qi_seen fe9_qi_tab[64];
static unsigned int fe9_qi_tab_count;
static unsigned int fe9_qi_total;
static unsigned int fe9_qi_overflow;

static const char *fe9_qi_name( const GUID *riid )
{
    static const struct { const GUID *guid; const char *name; } known[] =
    {
        { &IID_IDirect3D9Ex,             "IDirect3D9Ex" },
        { &IID_IDirect3DDevice9Ex,       "IDirect3DDevice9Ex" },
        { &IID_IDirect3DSwapChain9,      "IDirect3DSwapChain9" },
        { &IID_IDirect3DSwapChain9Ex,    "IDirect3DSwapChain9Ex" },
        { &IID_IDirect3DVolume9,         "IDirect3DVolume9" },
        { &IID_IDirect3DVolumeTexture9,  "IDirect3DVolumeTexture9" },
        { &IID_IDirect3DResource9,       "IDirect3DResource9" },
        { &IID_IDirect3DBaseTexture9,    "IDirect3DBaseTexture9" },
        { &IID_IDirect3DSurface9,        "IDirect3DSurface9" },
        { &IID_IDirect3DTexture9,        "IDirect3DTexture9" },
        { &IID_IDirect3DCubeTexture9,    "IDirect3DCubeTexture9" },
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(known); i++)
        if (IsEqualGUID( riid, known[i].guid )) return known[i].name;
    return "unknown";
}

static void fe9_qi_tally( void )
{
    unsigned int i;

    for (i = 0; i < fe9_qi_tab_count; i++)
        fprintf( stderr, "[fe9]   QI refused %s <- %s %s: %u\n",
                 fe9_qi_tab[i].what, fe9_qi_name( &fe9_qi_tab[i].guid ),
                 debugstr_guid( &fe9_qi_tab[i].guid ), fe9_qi_tab[i].count );
    fprintf( stderr, "[fe9] QI census: %u refusals, %u distinct pairs%s\n",
             fe9_qi_total, fe9_qi_tab_count,
             fe9_qi_overflow ? " (TABLE OVERFLOWED -- list is truncated)" : "" );
    fflush( stderr );
}

void fe9_qi_refused( const char *what, const GUID *riid )
{
    unsigned int i;

    if (++fe9_qi_total % 4096 == 0) fe9_qi_tally();
    for (i = 0; i < fe9_qi_tab_count; i++)
    {
        if (fe9_qi_tab[i].what == what && IsEqualGUID( &fe9_qi_tab[i].guid, riid ))
        {
            fe9_qi_tab[i].count++;
            return;
        }
    }
    if (fe9_qi_tab_count >= ARRAY_SIZE(fe9_qi_tab))
    {
        if (!fe9_qi_overflow++)
            ERR( "iGameCX d3d9 thin proxy: QI census table full (%u distinct pairs) --"
                 " further distinct GUIDs are counted in the total only\n",
                 (unsigned int)ARRAY_SIZE(fe9_qi_tab) );
        return;
    }
    fe9_qi_tab[fe9_qi_tab_count].guid  = *riid;
    fe9_qi_tab[fe9_qi_tab_count].what  = what;
    fe9_qi_tab[fe9_qi_tab_count].count = 1;
    fe9_qi_tab_count++;

    ERR( "iGameCX d3d9 thin proxy: %s::QueryInterface REFUSED %s %s"
         " (E_NOINTERFACE; %u distinct so far, %u refusals total)\n",
         what, fe9_qi_name( riid ), debugstr_guid( riid ),
         fe9_qi_tab_count, fe9_qi_total );
}

static HRESULT WINAPI fe9_device_QueryInterface( IDirect3DDevice9 *iface, REFIID riid, void **out )
{
    if (IsEqualGUID( riid, &IID_IDirect3DDevice9 ) || IsEqualGUID( riid, &IID_IUnknown ) ||
        (IsEqualGUID( riid, &IID_IDirect3DDevice9Ex ) && impl_from_IDirect3DDevice9( iface )->extended))
    {
        IDirect3DDevice9_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3DDevice9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI fe9_device_AddRef( IDirect3DDevice9 *iface )
{
    return InterlockedIncrement( &impl_from_IDirect3DDevice9( iface )->refcount );
}

static void fe9_fullscreen_leave( struct fe9_fullscreen *fs )
{
    if (!fs->on) return;
    fs->on = FALSE;
    ChangeDisplaySettingsExW( NULL, NULL, NULL, 0, NULL );
    if (fs->window)
    {
        if (IsWindow( fs->window->window )) covered_window_change( fs->window, &fs->thread, FALSE, NULL );
        covered_window_release( fs->window );
        fs->window = NULL;
    }
    if (fs->thread) CloseHandle( fs->thread );
    fs->thread = NULL;
}

static HRESULT fe9_fullscreen_enter( struct fe9_fullscreen *fs, HWND window, HWND focus, DWORD behavior,
                                     const D3DPRESENT_PARAMETERS *pp, const D3DDISPLAYMODEEX *display )
{
    UINT width = display ? display->Width : pp->BackBufferWidth, height = display ? display->Height : pp->BackBufferHeight;
    DEVMODEW mode = { .dmSize = sizeof(mode) }, current = { .dmSize = sizeof(current) };
    RECT rect = { 0, 0, width, height };
    LONG ret;

    if (!pp->BackBufferWidth || !pp->BackBufferHeight || pp->BackBufferFormat == D3DFMT_UNKNOWN || !IsWindow( window ))
        return D3DERR_INVALIDCALL;
    if (fs->on && fs->window && fs->window->window != window) fe9_fullscreen_leave( fs );
    if (!EnumDisplaySettingsW( NULL, ENUM_CURRENT_SETTINGS, &current ) ||
        current.dmPelsWidth != width || current.dmPelsHeight != height)
    {
        mode.dmFields     = DM_PELSWIDTH | DM_PELSHEIGHT;
        mode.dmPelsWidth  = width;
        mode.dmPelsHeight = height;
        if ((ret = ChangeDisplaySettingsExW( NULL, &mode, NULL, CDS_FULLSCREEN, NULL )))
        {
            ERR( "iGameCX d3d9 thin proxy: the display has no %ux%u mode (%ld)\n", width, height, ret );
            return D3DERR_INVALIDCALL;
        }
    }
    fs->on = TRUE;
    fs->width = width;
    fs->height = height;
    if (!fs->window && !(fs->window = covered_window_create( window )))
    {
        fe9_fullscreen_leave( fs );
        return E_OUTOFMEMORY;
    }
    fs->window->keep_rect = TRUE;
    fs->window->no_zorder = !!(behavior & D3DCREATE_NOWINDOWCHANGES);
    fs->window->quiet = !focus || focus == window;
    if (!focus) focus = window;
    if (GetForegroundWindow() != focus) SetForegroundWindow( focus );
    return covered_window_change( fs->window, &fs->thread, TRUE, &rect );
}

static void fe9_bindings_clear( struct fe9_bindings *b )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(b->stream); i++) FE9_REBIND( b->stream[i], NULL );
    for (i = 0; i < ARRAY_SIZE(b->texture); i++) FE9_REBIND( b->texture[i], NULL );
    FE9_REBIND( b->indices, NULL );
    FE9_REBIND( b->decl, NULL );
    FE9_REBIND( b->vs, NULL );
    FE9_REBIND( b->ps, NULL );
    memset( b->stream_offset, 0, sizeof(b->stream_offset) );
    memset( b->stream_stride, 0, sizeof(b->stream_stride) );
    b->fvf = 0;
}

static void fe9_forget_surfaces( struct fe9_device *device )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(device->rt); i++) FE9_REBIND( device->rt[i], NULL );
    for (i = 0; i < ARRAY_SIZE(device->backbuffer); i++) FE9_REBIND( device->backbuffer[i], NULL );
    FE9_REBIND( device->ds, NULL );
    FE9_REBIND( device->auto_ds, NULL );
}

static struct fe9_block *fe9_block_create( D3DSTATEBLOCKTYPE type )
{
    struct fe9_block *block = calloc( 1, sizeof(*block) );

    if (!block) return NULL;
    if (type == D3DSBT_ALL)
    {
        block->streams = (1u << ARRAY_SIZE(block->b.stream)) - 1;
        block->textures = (1u << ARRAY_SIZE(block->b.texture)) - 1;
        block->indices = TRUE;
    }
    if (type == D3DSBT_ALL || type == D3DSBT_VERTEXSTATE) block->decl = block->vs = TRUE;
    if (type == D3DSBT_ALL || type == D3DSBT_PIXELSTATE) block->ps = TRUE;
    return block;
}

static void fe9_block_copy( const struct fe9_block *block, struct fe9_bindings *dst, const struct fe9_bindings *src, BOOL apply )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(dst->stream); i++)
    {
        if (!(block->streams & (1u << i))) continue;
        FE9_REBIND( dst->stream[i], src->stream[i] );
        dst->stream_offset[i] = src->stream_offset[i];
        dst->stream_stride[i] = src->stream_stride[i];
    }
    for (i = 0; i < ARRAY_SIZE(dst->texture); i++)
        if (block->textures & (1u << i)) FE9_REBIND( dst->texture[i], src->texture[i] );
    if (block->indices) FE9_REBIND( dst->indices, src->indices );
    if (block->decl && (!apply || src->decl || src->fvf))
    {
        FE9_REBIND( dst->decl, src->decl );
        dst->fvf = src->fvf;
    }
    if (block->vs) FE9_REBIND( dst->vs, src->vs );
    if (block->ps) FE9_REBIND( dst->ps, src->ps );
}

void fe9_block_capture( struct fe9_device *device, struct fe9_block *block )
{
    fe9_block_copy( block, &block->b, &device->b, FALSE );
}

void fe9_block_apply( struct fe9_device *device, const struct fe9_block *block )
{
    fe9_block_copy( block, &device->b, &block->b, TRUE );
    fe9_forget_states( device );
}

void fe9_block_free( struct fe9_block *block )
{
    if (!block) return;
    fe9_bindings_clear( &block->b );
    free( block );
}

struct fe9_palette
{
    struct fe9_palette *next;
    UINT                number;
    PALETTEENTRY        entries[256];
};

static void fe9_drop_override_chains( struct fe9_device *device );

static ULONG WINAPI fe9_device_Release( IDirect3DDevice9 *iface )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    ULONG refcount = InterlockedDecrement( &device->refcount );

    if (!refcount)
    {
        struct fe9_release_params params = { .handle = device->native };
        struct fe9_palette *palette;
        unsigned int i;

        fe9_block_free( device->recording );
        fe9_bindings_clear( &device->b );
        fe9_forget_surfaces( device );
        fe9_drop_override_chains( device );
        for (i = 0; i < device->fvf_decl_count; i++) FE9_REBIND( device->fvf_decls[i].decl, NULL );
        free( device->fvf_decls );
        free( device->wire );
        free( device->gamma );
        while ((palette = device->palettes))
        {
            device->palettes = palette->next;
            free( palette );
        }
        if (device->cursor) DestroyCursor( device->cursor );

        FE9_CALL( release, &params );
        fe9_fullscreen_leave( &device->fullscreen );
        if (device->parent) IDirect3D9_Release( fe9_d3d9_iface( device->parent ) );
        free( device );
    }
    return refcount;
}

static HRESULT WINAPI fe9_device_Clear( IDirect3DDevice9 *iface, DWORD count, const D3DRECT *rects,
                                        DWORD flags, D3DCOLOR color, float z, DWORD stencil )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint32_t zbits;

    if (!count && !rects)
    {
        struct fe9_clear_params params =
        {
            .device = device->native, .count = 0, .flags = flags,
            .color = color, .z = z, .stencil = stencil,
        };
        FE9_CALL( clear, &params );
        return params.hr;
    }
    if (!count || !rects) return D3DERR_INVALIDCALL;
    memcpy( &zbits, &z, sizeof(zbits) );
    return fe9_invoke( device->native, FE9_OP_DEV_CLEAR,
                       FE9_ARGS( count, flags, color, zbits, stencil ), 5,
                       rects, count * sizeof(D3DRECT), NULL, 0, NULL );
}

static HRESULT WINAPI fe9_device_BeginScene( IDirect3DDevice9 *iface )
{
    FE9_GUARD;
    struct fe9_scene_params params = { .device = impl_from_IDirect3DDevice9( iface )->native };
    FE9_CALL( begin_scene, &params );
    return params.hr;
}

static HRESULT WINAPI fe9_device_EndScene( IDirect3DDevice9 *iface )
{
    FE9_GUARD;
    struct fe9_scene_params params = { .device = impl_from_IDirect3DDevice9( iface )->native };
    FE9_CALL( end_scene, &params );
    return params.hr;
}

static HRESULT fe9_present( struct fe9_device *device )
{
    struct fe9_present_params params = { .device = device->native };
    FE9_GUARD;

    FE9_CALL( present, &params );
    if (SUCCEEDED((HRESULT)params.hr)) device->present_count++;
    return params.hr;
}

static void fe9_client_size( HWND window, uint32_t *w, uint32_t *h );

static void fe9_window_frame( HWND window, uint64_t frame[3] )
{
    HWND root = window ? GetAncestor( window, GA_ROOT ) : NULL;
    RECT part, whole;

    memset( frame, 0, 3 * sizeof(*frame) );
    if (!root || root == window || !GetClientRect( window, &part ) || !GetClientRect( root, &whole )) return;
    MapWindowPoints( window, root, (POINT *)&part, 2 );
    if (part.right <= part.left || part.bottom <= part.top || whole.right <= 0 || whole.bottom <= 0) return;
    if (part.left <= 0 && part.top <= 0 && part.right >= whole.right && part.bottom >= whole.bottom) return;
    frame[0] = (uint32_t)part.left | (uint64_t)(uint32_t)part.top << 32;
    frame[1] = (uint32_t)(part.right - part.left) | (uint64_t)(uint32_t)(part.bottom - part.top) << 32;
    frame[2] = (uint32_t)whole.right | (uint64_t)(uint32_t)whole.bottom << 32;
}

static HRESULT fe9_present_call( uint64_t obj, unsigned int op, const RECT *src, const RECT *dst, const uint64_t *frame )
{
    RECT payload[2];
    uint64_t args[4] = { 0 };
    unsigned int n = 0;

    if (src) { payload[n++] = *src; args[0] |= FE9_HAS_SRC_RECT; }
    if (dst) { payload[n++] = *dst; args[0] |= FE9_HAS_DST_RECT; }
    if (frame)
    {
        args[0] |= FE9_HAS_FRAME;
        memcpy( args + 1, frame, 3 * sizeof(*frame) );
    }
    return fe9_invoke( obj, op, args, 4, n ? payload : NULL, n * sizeof(RECT), NULL, 0, NULL );
}

static void fe9_drop_override_chains( struct fe9_device *device )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(device->over); i++)
    {
        if (device->over[i].native) fe9_release_native( device->over[i].native );
        memset( &device->over[i], 0, sizeof(device->over[i]) );
    }
}

static HRESULT fe9_present_into( struct fe9_device *device, uint64_t from, UINT from_width, UINT from_height, HWND window,
                                 const RECT *src, const RECT *dst )
{
    struct fe9_swapchain_desc in = { { 0 } };
    struct fe9_present_desc out = { 0 };
    uint32_t width, height;
    uint64_t back = 0, frame[3];
    RECT rects[2];
    unsigned int i;
    HRESULT hr;

    fe9_client_size( window, &width, &height );
    if (!width || !height) return D3D_OK;
    for (i = 0; i < ARRAY_SIZE(device->over) && device->over[i].window != window; i++) {}
    if (i == ARRAY_SIZE(device->over))
    {
        for (i = 0; i < ARRAY_SIZE(device->over) && device->over[i].native && IsWindow( device->over[i].window ); i++) {}
        if (i == ARRAY_SIZE(device->over)) i = 0;
    }
    if (device->over[i].native && (device->over[i].window != window || device->over[i].width != width ||
                                   device->over[i].height != height))
    {
        fe9_release_native( device->over[i].native );
        device->over[i].native = 0;
    }
    if (!device->over[i].native)
    {
        in.pp.back_buffer_width = in.pp.client_width = width;
        in.pp.back_buffer_height = in.pp.client_height = height;
        in.pp.back_buffer_format = D3DFMT_X8R8G8B8;
        in.pp.back_buffer_count = 1;
        in.pp.swap_effect = D3DSWAPEFFECT_COPY;
        in.pp.windowed = 1;
        in.pp.presentation_interval = device->pp.PresentationInterval;
        in.hwnd = (UINT64)(ULONG_PTR)window;
        in.root_hwnd = (UINT64)(ULONG_PTR)GetAncestor( window, GA_ROOT );
        in.pid = GetCurrentProcessId();
        fe9_window_frame( window, in.frame );
        hr = fe9_invoke( device->native, FE9_OP_DEV_CREATE_SWAPCHAIN, NULL, 0, &in, sizeof(in), &out, sizeof(out),
                         &device->over[i].native );
        if (FAILED(hr) || !device->over[i].native) return FAILED(hr) ? hr : D3DERR_INVALIDCALL;
        device->over[i].window = window;
        device->over[i].width = width;
        device->over[i].height = height;
    }
    hr = FE9_SCALAR_RET( device->over[i].native, FE9_OP_SC_GET_BACK_BUFFER, &back, 0 );
    if (FAILED(hr) || !back) return FAILED(hr) ? hr : D3DERR_INVALIDCALL;
    if (src) rects[0] = *src;
    else SetRect( &rects[0], 0, 0, from_width, from_height );
    if (dst) rects[1] = *dst;
    else SetRect( &rects[1], 0, 0, width, height );
    hr = fe9_invoke( device->native, FE9_OP_DEV_STRETCH_RECT, FE9_ARGS( from, back, D3DTEXF_LINEAR ), 3,
                     rects, sizeof(rects), NULL, 0, NULL );
    fe9_release_native( back );
    if (FAILED(hr)) return hr;
    fe9_window_frame( window, frame );
    return fe9_present_call( device->over[i].native, FE9_OP_SC_PRESENT, NULL, NULL, frame );
}


static void fe9_follow_window( struct fe9_device *device )
{
    uint32_t w = 0, h = 0;

    if (device->fullscreen.on) return;
    fe9_client_size( device->present_window, &w, &h );
    if (!w || !h || (w == device->picture_width && h == device->picture_height)) return;
    {
        FE9_GUARD;
        fe9_invoke( device->native, FE9_OP_DEV_SET_CLIENT_SIZE, FE9_ARGS( w, h ), 2, NULL, 0, NULL, 0, NULL );
        device->picture_width = w;
        device->picture_height = h;
    }
}

static HRESULT WINAPI fe9_device_Present( IDirect3DDevice9 *iface, const RECT *src, const RECT *dst,
                                          HWND override, const RGNDATA *dirty )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    HRESULT hr;

    if (igx_fe9_state_filter() && igx_fe9_state_filter_every())
        fe9_state_filter_tick( device );
    if (fe9_texres_on()) fe9_texres_present();
    {
        static unsigned int frames;
        if (++frames % 600 == 0) fe9_p6156_report( "per 600 frames" );
    }

    fe9_follow_window( device );
    if (override && override != device->present_window && override != device->creation.hFocusWindow)
    {
        uint64_t back = 0;

        hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_GET_BACK_BUFFER, &back, 0, 0, D3DBACKBUFFER_TYPE_MONO );
        if (FAILED(hr) || !back) return FAILED(hr) ? hr : D3DERR_INVALIDCALL;
        {
            FE9_GUARD;
            hr = fe9_present_into( device, back, device->pp.BackBufferWidth, device->pp.BackBufferHeight, override, src, dst );
        }
        fe9_release_native( back );
    }
    else
    {
        if (dirty) fe9_unimplemented( "device_Present dirty region (ignored, as D3D9 permits)" );
        if (device->chains || device->framed)
        {
            uint64_t frame[3] = { 0 };

            FE9_GUARD;
            if (device->chains) fe9_window_frame( device->present_window, frame );
            device->framed = frame[1] != 0;
            hr = fe9_present_call( device->native, FE9_OP_DEV_PRESENT, src, dst, frame );
        }
        else if (!src && !dst) return fe9_present( device );
        else
        {
            FE9_GUARD;
            hr = fe9_present_call( device->native, FE9_OP_DEV_PRESENT, src, dst, NULL );
        }
    }
    if (SUCCEEDED(hr)) device->present_count++;
    return hr;
}

static HRESULT WINAPI fe9_device_TestCooperativeLevel( IDirect3DDevice9 *iface )
{
    (void)iface;
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_GetDirect3D( IDirect3DDevice9 *iface, IDirect3D9 **out )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (!out) return D3DERR_INVALIDCALL;
    if (!device->parent) { *out = NULL; return D3DERR_INVALIDCALL; }
    *out = fe9_d3d9_iface( device->parent );
    IDirect3D9_AddRef( *out );
    return D3D_OK;
}

static void fe9_texres_draw( struct fe9_device *device )
{
    if (fe9_texres_on())
        fe9_texres_check_draw( device->b.texture, ARRAY_SIZE(device->b.texture) );
}

static struct
{
    unsigned int clipplane_sets, clipplane_gapped, clipplane_worst;
    unsigned int blend_both;
    unsigned int rt_total, rt_lockable;
} fe9_p6156;

static void fe9_p6156_report( const char *why )
{
    fprintf( stderr, "[fe9] P6-156 drawing candidates (%s): "
             "CLIPPLANEENABLE %u sets / %u GAPPED (worst mask %#x) | "
             "BOTHSRCALPHA-family %u sets | CreateRenderTarget lockable %u of %u\n",
             why, fe9_p6156.clipplane_sets, fe9_p6156.clipplane_gapped,
             fe9_p6156.clipplane_worst, fe9_p6156.blend_both,
             fe9_p6156.rt_lockable, fe9_p6156.rt_total );
    fflush( stderr );
}

static void fe9_p6156_note_rs( DWORD state, DWORD value )
{
    switch (state)
    {
    case 152:
        fe9_p6156.clipplane_sets++;
        if (value && (value & (value + 1)))
        {
            if (!fe9_p6156.clipplane_gapped++)
                fprintf( stderr, "[fe9] P6-156: D3DRS_CLIPPLANEENABLE=%#x has a GAP -- the front "
                                 "end enables a consecutive run from plane 0, so this mask "
                                 "selects the wrong planes\n", (unsigned int)value );
            if (value > fe9_p6156.clipplane_worst) fe9_p6156.clipplane_worst = (unsigned int)value;
        }
        break;
    case 19:
    case 20:
        if (value == 12 || value == 13 )
        {
            if (!fe9_p6156.blend_both++)
                fprintf( stderr, "[fe9] P6-156: D3DRS_%s = D3DBLEND_BOTH%sSRCALPHA -- the front end "
                                 "falls through to D3D12_BLEND_ONE, which is a different picture\n",
                         state == 19 ? "SRCBLEND" : "DESTBLEND", value == 13 ? "INV" : "" );
        }
        break;
    default: break;
    }
    if ((fe9_p6156.clipplane_sets + fe9_p6156.blend_both) % 65536 == 65535)
        fe9_p6156_report( "periodic" );
}

static DECLSPEC_NOINLINE HRESULT set_render_state( struct fe9_device *device, D3DRENDERSTATETYPE state, DWORD value )
{
    FE9_GUARD;
    HRESULT hr;

    fe9_p6156_note_rs( (DWORD)state, value );
    if (fe9_state_filter_shadowed( device ) && state < 256)
    {
        if (fe9_state_filter_active( device ) && device->rs_valid[state]
            && device->rs[state] == value)
        {
            device->sf_dropped++;
            return D3D_OK;
        }
        hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_RENDER_STATE, state, value );
        device->sf_forwarded++;
        if (SUCCEEDED( hr )) { device->rs_valid[state] = 1; device->rs[state] = value; }
        return hr;
    }
    return FE9_SCALAR( device->native, FE9_OP_DEV_SET_RENDER_STATE, state, value );
}

static HRESULT WINAPI fe9_device_SetRenderState( IDirect3DDevice9 *iface, D3DRENDERSTATETYPE state, DWORD value )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (device->quick && state < 256 && device->rs_valid[state] && device->rs[state] == value) return D3D_OK;
    return set_render_state( device, state, value );
}

static HRESULT WINAPI fe9_device_GetRenderState( IDirect3DDevice9 *iface, D3DRENDERSTATETYPE state,
                                                 DWORD *value )
{
    FE9_GUARD;
    return fe9_get_dword( impl_from_IDirect3DDevice9( iface )->native,
                          FE9_OP_DEV_GET_RENDER_STATE, FE9_ARGS( state ), 1, value );
}

static DECLSPEC_NOINLINE HRESULT set_texture_stage_state( struct fe9_device *device, DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value )
{
    FE9_GUARD;
    HRESULT hr;

    if (!fe9_state_filter_shadowed( device ) || stage >= ARRAY_SIZE(device->tss) || type >= ARRAY_SIZE(device->tss[0]))
        return FE9_SCALAR( device->native, FE9_OP_DEV_SET_TEXTURE_STAGE_STATE, stage, type, value );
    if (fe9_state_filter_active( device ) && device->tss_valid[stage][type] && device->tss[stage][type] == value)
    {
        device->sf_dropped++;
        return D3D_OK;
    }
    hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_TEXTURE_STAGE_STATE, stage, type, value );
    device->sf_forwarded++;
    if (SUCCEEDED( hr )) { device->tss_valid[stage][type] = 1; device->tss[stage][type] = value; }
    return hr;
}

static HRESULT WINAPI fe9_device_SetTextureStageState( IDirect3DDevice9 *iface, DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (device->quick && stage < ARRAY_SIZE(device->tss) && type < ARRAY_SIZE(device->tss[0]) &&
        device->tss_valid[stage][type] && device->tss[stage][type] == value) return D3D_OK;
    return set_texture_stage_state( device, stage, type, value );
}

static HRESULT WINAPI fe9_device_GetTextureStageState( IDirect3DDevice9 *iface, DWORD stage,
                                                       D3DTEXTURESTAGESTATETYPE type, DWORD *value )
{
    FE9_GUARD;
    return fe9_get_dword( impl_from_IDirect3DDevice9( iface )->native,
                          FE9_OP_DEV_GET_TEXTURE_STAGE_STATE, FE9_ARGS( stage, type ), 2, value );
}

static DECLSPEC_NOINLINE HRESULT set_sampler_state( struct fe9_device *device, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value )
{
    FE9_GUARD;
    int slot;
    HRESULT hr;

    if (fe9_state_filter_shadowed( device ) && type < 16
        && (slot = fe9_ss_slot( sampler )) >= 0)
    {
        if (fe9_state_filter_active( device ) && device->ss_valid[slot][type]
            && device->ss[slot][type] == value)
        {
            device->sf_dropped++;
            return D3D_OK;
        }
        hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_SAMPLER_STATE, sampler, type, value );
        device->sf_forwarded++;
        if (SUCCEEDED( hr )) { device->ss_valid[slot][type] = 1; device->ss[slot][type] = value; }
        return hr;
    }
    return FE9_SCALAR( device->native, FE9_OP_DEV_SET_SAMPLER_STATE, sampler, type, value );
}

static HRESULT WINAPI fe9_device_SetSamplerState( IDirect3DDevice9 *iface, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (device->quick && sampler < 16 && type < 16 && device->ss_valid[sampler][type] && device->ss[sampler][type] == value) return D3D_OK;
    return set_sampler_state( device, sampler, type, value );
}

static HRESULT WINAPI fe9_device_GetSamplerState( IDirect3DDevice9 *iface, DWORD sampler,
                                                  D3DSAMPLERSTATETYPE type, DWORD *value )
{
    FE9_GUARD;
    return fe9_get_dword( impl_from_IDirect3DDevice9( iface )->native,
                          FE9_OP_DEV_GET_SAMPLER_STATE, FE9_ARGS( sampler, type ), 2, value );
}

static HRESULT WINAPI fe9_device_SetFVF( IDirect3DDevice9 *iface, DWORD fvf )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    struct fe9_block *rec = device->recording;
    struct fe9_bindings *b = rec ? &rec->b : &device->b;
    HRESULT hr;

    if (!fvf) return D3D_OK;
    if (fe9_bindings_trusted( device ) && device->b.fvf == fvf) return D3D_OK;
    if (FAILED(hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_FVF, fvf ))) return hr;
    FE9_REBIND( b->decl, NULL );
    b->fvf = fvf;
    if (rec) rec->decl = TRUE;
    return hr;
}

static HRESULT WINAPI fe9_device_GetFVF( IDirect3DDevice9 *iface, DWORD *fvf )
{
    FE9_GUARD;
    if (!fvf) return D3DERR_INVALIDCALL;
    *fvf = impl_from_IDirect3DDevice9( iface )->b.fvf;
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_SetSoftwareVertexProcessing( IDirect3DDevice9 *iface, BOOL software )
{
    FE9_GUARD;
    return FE9_SCALAR( impl_from_IDirect3DDevice9( iface )->native,
                       FE9_OP_DEV_SET_SOFTWARE_VP, software ? 1 : 0 );
}

static HRESULT WINAPI fe9_device_ValidateDevice( IDirect3DDevice9 *iface, DWORD *num_passes )
{
    FE9_GUARD;
    return fe9_get_dword( impl_from_IDirect3DDevice9( iface )->native,
                          FE9_OP_DEV_VALIDATE_DEVICE, NULL, 0, num_passes );
}

static HRESULT WINAPI fe9_device_SetTransform( IDirect3DDevice9 *iface, D3DTRANSFORMSTATETYPE state,
                                               const D3DMATRIX *matrix )
{
    FE9_GUARD;
    if (!matrix) return D3DERR_INVALIDCALL;
    return FE9_PUT( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_SET_TRANSFORM,
                    matrix, state );
}

static HRESULT WINAPI fe9_device_MultiplyTransform( IDirect3DDevice9 *iface,
                                                    D3DTRANSFORMSTATETYPE state,
                                                    const D3DMATRIX *matrix )
{
    FE9_GUARD;
    if (!matrix) return D3DERR_INVALIDCALL;
    return FE9_PUT( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_MULTIPLY_TRANSFORM,
                    matrix, state );
}

static HRESULT WINAPI fe9_device_GetTransform( IDirect3DDevice9 *iface, D3DTRANSFORMSTATETYPE state,
                                               D3DMATRIX *matrix )
{
    FE9_GUARD;
    if (!matrix) return D3DERR_INVALIDCALL;
    return FE9_GET( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_TRANSFORM,
                    matrix, state );
}

static HRESULT WINAPI fe9_device_SetViewport( IDirect3DDevice9 *iface, const D3DVIEWPORT9 *viewport )
{
    FE9_GUARD;
    if (!viewport) return D3DERR_INVALIDCALL;
    return FE9_PUT0( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_SET_VIEWPORT, viewport );
}

static HRESULT WINAPI fe9_device_GetViewport( IDirect3DDevice9 *iface, D3DVIEWPORT9 *viewport )
{
    FE9_GUARD;
    if (!viewport) return D3DERR_INVALIDCALL;
    return FE9_GET0( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_VIEWPORT, viewport );
}

static HRESULT WINAPI fe9_device_SetMaterial( IDirect3DDevice9 *iface, const D3DMATERIAL9 *material )
{
    FE9_GUARD;
    if (!material) return D3DERR_INVALIDCALL;
    return FE9_PUT0( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_SET_MATERIAL, material );
}

static HRESULT WINAPI fe9_device_GetMaterial( IDirect3DDevice9 *iface, D3DMATERIAL9 *material )
{
    FE9_GUARD;
    if (!material) return D3DERR_INVALIDCALL;
    return FE9_GET0( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_MATERIAL, material );
}

static HRESULT WINAPI fe9_device_SetLight( IDirect3DDevice9 *iface, DWORD index,
                                           const D3DLIGHT9 *light )
{
    FE9_GUARD;
    if (!light) return D3DERR_INVALIDCALL;
    return FE9_PUT( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_SET_LIGHT, light, index );
}

static HRESULT WINAPI fe9_device_GetLight( IDirect3DDevice9 *iface, DWORD index, D3DLIGHT9 *light )
{
    FE9_GUARD;
    if (!light) return D3DERR_INVALIDCALL;
    return FE9_GET( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_LIGHT, light, index );
}

static HRESULT WINAPI fe9_device_LightEnable( IDirect3DDevice9 *iface, DWORD index, BOOL enable )
{
    FE9_GUARD;
    return FE9_SCALAR( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_LIGHT_ENABLE,
                       index, enable ? 1 : 0 );
}

static HRESULT WINAPI fe9_device_GetLightEnable( IDirect3DDevice9 *iface, DWORD index, BOOL *enable )
{
    FE9_GUARD;
    uint64_t ret = 0;
    HRESULT hr;

    if (!enable) return D3DERR_INVALIDCALL;
    hr = FE9_SCALAR_RET( impl_from_IDirect3DDevice9( iface )->native,
                         FE9_OP_DEV_GET_LIGHT_ENABLE, &ret, index );
    *enable = ret ? TRUE : FALSE;
    return hr;
}

static HRESULT WINAPI fe9_device_SetScissorRect( IDirect3DDevice9 *iface, const RECT *rect )
{
    FE9_GUARD;
    if (!rect) return D3DERR_INVALIDCALL;
    return FE9_PUT0( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_SET_SCISSOR_RECT, rect );
}

static HRESULT WINAPI fe9_device_GetScissorRect( IDirect3DDevice9 *iface, RECT *rect )
{
    FE9_GUARD;
    if (!rect) return D3DERR_INVALIDCALL;
    return FE9_GET0( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_SCISSOR_RECT, rect );
}

static HRESULT WINAPI fe9_device_GetDeviceCaps( IDirect3DDevice9 *iface, D3DCAPS9 *caps )
{
    FE9_GUARD;
    if (!caps) return D3DERR_INVALIDCALL;
    return FE9_GET0( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_DEVICE_CAPS, caps );
}

static HRESULT WINAPI fe9_device_GetCreationParameters( IDirect3DDevice9 *iface,
                                                        D3DDEVICE_CREATION_PARAMETERS *params )
{
    FE9_GUARD;
    if (!params) return D3DERR_INVALIDCALL;
    *params = impl_from_IDirect3DDevice9( iface )->creation;
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_GetDisplayMode( IDirect3DDevice9 *iface, UINT swapchain,
                                                 D3DDISPLAYMODE *mode )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    HRESULT hr;

    if (!mode) return D3DERR_INVALIDCALL;
    hr = FE9_GET( device->native, FE9_OP_DEV_GET_DISPLAY_MODE, mode, swapchain );
    if (SUCCEEDED(hr) && device->fullscreen.on) mode->Format = device->pp.BackBufferFormat;
    return hr;
}

static UINT fe9_vertex_count( D3DPRIMITIVETYPE type, UINT primitive_count )
{
    switch (type)
    {
    case D3DPT_POINTLIST:     return primitive_count;
    case D3DPT_LINELIST:      return primitive_count * 2;
    case D3DPT_LINESTRIP:     return primitive_count + 1;
    case D3DPT_TRIANGLELIST:  return primitive_count * 3;
    case D3DPT_TRIANGLESTRIP: return primitive_count + 2;
    case D3DPT_TRIANGLEFAN:   return primitive_count + 2;
    default:                  return 0;
    }
}

static HRESULT fe9_draw_up( struct fe9_device *device, unsigned int op, const uint64_t *args, unsigned int nargs,
                            const void *first, ULONGLONG first_size, const void *second, ULONGLONG second_size )
{
    const size_t keep = 1024 * 1024;
    const ULONGLONG total = sizeof(struct fe9_call_params) + first_size + second_size;
    size_t size = device->wire ? device->wire_size : 0;
    struct fe9_call_params *p = (struct fe9_call_params *)device->wire;
    HRESULT hr;

    if (total > 0x7fffffff) return E_OUTOFMEMORY;
    device->wire = NULL;
    if (total > size)
    {
        free( p );
        size = max( total, 4096 );
        if (total <= keep) for (size = 4096; size < total; ) size *= 2;
        if (!(p = malloc( size ))) return E_OUTOFMEMORY;
    }
    memset( p, 0, sizeof(*p) );
    p->obj = device->native;
    p->op = op;
    p->in_size = first_size + second_size;
    memcpy( p->args, args, nargs * sizeof(*args) );
    memcpy( p + 1, first, first_size );
    if (second_size) memcpy( (unsigned char *)(p + 1) + first_size, second, second_size );
    FE9_CALL( call, p );
    hr = (HRESULT)p->hr;
    if (size > keep || device->wire) free( p );
    else
    {
        device->wire = (unsigned char *)p;
        device->wire_size = size;
    }
    return hr;
}

static HRESULT WINAPI fe9_device_DrawPrimitiveUP( IDirect3DDevice9 *iface, D3DPRIMITIVETYPE type,
                                                  UINT primitive_count, const void *data,
                                                  UINT stride )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    UINT vertices = primitive_count > 0x10000000 ? 0 : fe9_vertex_count( type, primitive_count );
    ULONGLONG size;
    HRESULT hr;

    if (!data || !stride || !primitive_count || !vertices)
    {
        if (!vertices && primitive_count)
            fe9_unimplemented( "device_DrawPrimitiveUP with an unknown primitive type" );
        return D3DERR_INVALIDCALL;
    }
    size = (ULONGLONG)vertices * stride;
    fe9_texres_draw( device );
    hr = fe9_draw_up( device, FE9_OP_DEV_DRAW_PRIMITIVE_UP, FE9_ARGS( type, primitive_count, stride ), 3, data, size, NULL, 0 );
    if (SUCCEEDED(hr))
    {
        FE9_REBIND( device->b.stream[0], NULL );
        device->b.stream_offset[0] = device->b.stream_stride[0] = 0;
    }
    return hr;
}

static HRESULT fe9_check_create( const struct fe9_device *device, const HANDLE *shared, D3DPOOL pool )
{
    if (shared)
    {
        if (device->extended) fe9_unimplemented( "creating a shared resource (D3D9Ex pSharedHandle)" );
        return E_NOTIMPL;
    }
    return device->extended && pool == D3DPOOL_MANAGED ? D3DERR_INVALIDCALL : D3D_OK;
}

typedef HRESULT (WINAPI *share_surface_fn)( ID3D11Device *, UINT, UINT, UINT, UINT, UINT *, ID3D11Texture2D **, UINT * );
static const GUID fe9_guid_shared = { 0x6b1f3c92, 0x2a41, 0x4f0e, { 0x9a, 0x37, 0x5d, 0x11, 0x84, 0xc6, 0x0b, 0x7e } };

static UINT fe9_shared_dxgi_format( D3DFORMAT format )
{
    switch (format)
    {
    case D3DFMT_A8R8G8B8: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case D3DFMT_X8R8G8B8: return DXGI_FORMAT_B8G8R8X8_UNORM;
    case D3DFMT_A8B8G8R8: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case D3DFMT_A2B10G10R10: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case D3DFMT_A16B16G16R16F: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case D3DFMT_A32B32G32R32F: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case D3DFMT_G32R32F: return DXGI_FORMAT_R32G32_FLOAT;
    case D3DFMT_R32F: return DXGI_FORMAT_R32_FLOAT;
    case D3DFMT_G16R16F: return DXGI_FORMAT_R16G16_FLOAT;
    case D3DFMT_R16F: return DXGI_FORMAT_R16_FLOAT;
    default: return 0;
    }
}

static HRESULT fe9_open_shared( struct fe9_device *device, UINT width, UINT height, DWORD usage, D3DFORMAT format,
                                BOOL surface, void **out, HANDLE *shared )
{
    static HRESULT (WINAPI *create_device)( IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *,
            UINT, UINT, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext ** );
    static share_surface_fn share;
    const UINT dxgi = fe9_shared_dxgi_format( format );
    ID3D11Device *d3d11_device = NULL;
    ID3D11Texture2D *texture = NULL;
    IDirect3DTexture9 *wrapped = NULL;
    UINT token = 0, port = 0;
    uint64_t native = 0;
    HMODULE module;
    HRESULT hr;

    if (!dxgi || !width || !height)
    {
        fe9_unimplemented( "sharing a resource of this format" );
        return D3DERR_INVALIDCALL;
    }
    if (!share)
    {
        if (!(module = LoadLibraryW( L"d3d11.dll" ))) return D3DERR_NOTAVAILABLE;
        create_device = (void *)GetProcAddress( module, "D3D11CreateDevice" );
        share = (share_surface_fn)GetProcAddress( module, "igamecx_d11_share_surface" );
        if (!create_device || !share) return D3DERR_NOTAVAILABLE;
    }
    if (FAILED(create_device( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
            &d3d11_device, NULL, NULL )))
        return D3DERR_NOTAVAILABLE;
    hr = share( d3d11_device, (UINT)(UINT_PTR)*shared, dxgi, width, height, &token, &texture, &port );
    ID3D11Device_Release( d3d11_device );
    if (FAILED(hr)) return D3DERR_INVALIDCALL;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_OPEN_SHARED, &native, width, height, format, port, usage, surface );
    if (SUCCEEDED(hr) && !native) hr = E_FAIL;
    if (SUCCEEDED(hr))
    {
        *out = surface ? (void *)fe9_surface_create( device, native )
                : (void *)fe9_texture_create( device, native, usage, D3DPOOL_DEFAULT );
        if (!*out)
        {
            fe9_release_native( native );
            hr = E_OUTOFMEMORY;
        }
    }
    if (SUCCEEDED(hr))
    {
        if (surface)
            hr = IDirect3DSurface9_SetPrivateData( (IDirect3DSurface9 *)*out, &fe9_guid_shared, texture,
                    sizeof(IUnknown *), D3DSPD_IUNKNOWN );
        else
        {
            wrapped = *out;
            hr = IDirect3DTexture9_SetPrivateData( wrapped, &fe9_guid_shared, texture, sizeof(IUnknown *),
                    D3DSPD_IUNKNOWN );
        }
        if (SUCCEEDED(hr)) *shared = (HANDLE)(ULONG_PTR)token;
    }
    ID3D11Texture2D_Release( texture );
    return hr;
}

#define FE9_WRAP( wrapper_call )                                                  \
    do {                                                                          \
        if (FAILED(hr) || !native) return FAILED(hr) ? hr : E_FAIL;                \
        if (!(*out = (wrapper_call))) { fe9_release_native( native ); return E_OUTOFMEMORY; } \
        return D3D_OK;                                                            \
    } while (0)

static HRESULT WINAPI fe9_device_CreateVertexBuffer( IDirect3DDevice9 *iface, UINT length,
                                                     DWORD usage, DWORD fvf, D3DPOOL pool,
                                                     IDirect3DVertexBuffer9 **out, HANDLE *shared )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (FAILED(hr = fe9_check_create( device, shared, pool ))) return hr;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_CREATE_VERTEX_BUFFER, &native,
                         length, usage, fvf, pool );
    FE9_WRAP( fe9_vertexbuffer_create( device, native, length, fvf, usage, pool ) );
}

static HRESULT WINAPI fe9_device_CreateIndexBuffer( IDirect3DDevice9 *iface, UINT length,
                                                    DWORD usage, D3DFORMAT format, D3DPOOL pool,
                                                    IDirect3DIndexBuffer9 **out, HANDLE *shared )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (FAILED(hr = fe9_check_create( device, shared, pool ))) return hr;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_CREATE_INDEX_BUFFER, &native,
                         length, usage, format, pool );
    FE9_WRAP( fe9_indexbuffer_create( device, native, length, format, usage, pool ) );
}

static HRESULT WINAPI fe9_device_CreateTexture( IDirect3DDevice9 *iface, UINT width, UINT height,
                                                UINT levels, DWORD usage, D3DFORMAT format,
                                                D3DPOOL pool, IDirect3DTexture9 **out, HANDLE *shared )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (shared && device->extended)
    {
        if (pool != D3DPOOL_DEFAULT || levels != 1) return D3DERR_INVALIDCALL;
        return fe9_open_shared( device, width, height, usage, format, FALSE, (void **)out, shared );
    }
    if (FAILED(hr = fe9_check_create( device, shared, pool ))) return hr;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_CREATE_TEXTURE, &native,
                         width, height, levels, usage, format, pool );
    if (FAILED(hr) || !native) return FAILED(hr) ? hr : E_FAIL;
    if (!(*out = fe9_texture_create( device, native, usage, pool ))) { fe9_release_native( native ); return E_OUTOFMEMORY; }
    if (fe9_texres_on())
        fe9_texres_note_create( *out, width, height, levels, usage, format, pool );
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_CreateCubeTexture( IDirect3DDevice9 *iface, UINT edge_length,
                                                    UINT levels, DWORD usage, D3DFORMAT format,
                                                    D3DPOOL pool, IDirect3DCubeTexture9 **out,
                                                    HANDLE *shared )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (FAILED(hr = fe9_check_create( device, shared, pool ))) return hr;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_CREATE_CUBE_TEXTURE, &native,
                         edge_length, levels, usage, format, pool );
    if (FAILED(hr) || !native) return FAILED(hr) ? hr : E_FAIL;
    if (!(*out = fe9_cubetexture_create( device, native, usage, pool ))) { fe9_release_native( native ); return E_OUTOFMEMORY; }
    if (fe9_texres_on())
        fe9_texres_note_create_cube( *out, edge_length, levels, usage, format, pool );
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_CreateVolumeTexture( IDirect3DDevice9 *iface, UINT width, UINT height, UINT depth,
                                                      UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool,
                                                      IDirect3DVolumeTexture9 **out, HANDLE *shared )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (FAILED(hr = fe9_check_create( device, shared, pool ))) return hr;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_CREATE_VOLUME_TEXTURE, &native,
                         width, height, depth, levels, usage, format, pool );
    FE9_WRAP( fe9_volumetexture_create( device, native, usage, pool ) );
}

static HRESULT WINAPI fe9_device_CreateRenderTarget( IDirect3DDevice9 *iface, UINT width, UINT height,
                                                     D3DFORMAT format, D3DMULTISAMPLE_TYPE ms,
                                                     DWORD ms_quality, BOOL lockable,
                                                     IDirect3DSurface9 **out, HANDLE *shared )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (shared && device->extended)
    {
        if (ms != D3DMULTISAMPLE_NONE) return D3DERR_INVALIDCALL;
        return fe9_open_shared( device, width, height, D3DUSAGE_RENDERTARGET, format, TRUE, (void **)out, shared );
    }
    if (FAILED(hr = fe9_check_create( device, shared, D3DPOOL_DEFAULT ))) return hr;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_CREATE_RENDER_TARGET, &native,
                         width, height, format, ms, ms_quality, lockable ? 1 : 0 );
    FE9_WRAP( fe9_surface_create( device, native ) );
}

static HRESULT WINAPI fe9_device_CreateDepthStencilSurface( IDirect3DDevice9 *iface, UINT width,
                                                            UINT height, D3DFORMAT format,
                                                            D3DMULTISAMPLE_TYPE ms, DWORD ms_quality,
                                                            BOOL discard, IDirect3DSurface9 **out,
                                                            HANDLE *shared )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (FAILED(hr = fe9_check_create( device, shared, D3DPOOL_DEFAULT ))) return hr;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_CREATE_DEPTH_STENCIL, &native,
                         width, height, format, ms, ms_quality, discard ? 1 : 0 );
    FE9_WRAP( fe9_surface_create( device, native ) );
}

static HRESULT WINAPI fe9_device_CreateOffscreenPlainSurface( IDirect3DDevice9 *iface, UINT width,
                                                              UINT height, D3DFORMAT format,
                                                              D3DPOOL pool, IDirect3DSurface9 **out,
                                                              HANDLE *shared )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (FAILED(hr = fe9_check_create( device, shared, pool ))) return hr;
    if (pool == D3DPOOL_MANAGED) return D3DERR_INVALIDCALL;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_CREATE_OFFSCREEN, &native,
                         width, height, format, pool );
    FE9_WRAP( fe9_surface_create( device, native ) );
}

static HRESULT WINAPI fe9_device_CreateVertexDeclaration( IDirect3DDevice9 *iface,
                                                          const D3DVERTEXELEMENT9 *elements,
                                                          IDirect3DVertexDeclaration9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    unsigned int count = 0;
    uint64_t native = 0;
    HRESULT hr;

    if (!out || !elements) return D3DERR_INVALIDCALL;
    *out = NULL;
    while (elements[count].Stream != 0xff && count < 128) count++;
    if (count >= 128) { fe9_unimplemented( "vertex declaration with no D3DDECL_END()" ); return D3DERR_INVALIDCALL; }
    count++;
    hr = fe9_invoke( device->native, FE9_OP_DEV_CREATE_VERTEX_DECL, NULL, 0,
                     elements, count * sizeof(*elements), NULL, 0, &native );
    if (FAILED(hr))
    {
        static unsigned int seen;
        if (seen < 4)
        {
            unsigned int i;
            ERR( "iGameCX d3d9 thin proxy: CreateVertexDeclaration REFUSED hr=%#lx, %u elements "
                 "(#%u):\n", (unsigned long)hr, count, ++seen );
            for (i = 0; i < count; i++)
                ERR( "    [%u] stream=%u offset=%u type=%u method=%u usage=%u usage_index=%u\n",
                     i, elements[i].Stream, elements[i].Offset, elements[i].Type,
                     elements[i].Method, elements[i].Usage, elements[i].UsageIndex );
        }
    }
    FE9_WRAP( fe9_vertexdecl_create( device, native, elements, count * sizeof(*elements) ) );
}

static unsigned int fe9_shader_size( const DWORD *code )
{
    unsigned int n = 0;

    if (!code) return 0;
    while (n < 65536 && code[n] != 0x0000ffff) n++;
    return n < 65536 ? (n + 1) * sizeof(DWORD) : 0;
}

static HRESULT WINAPI fe9_device_CreateVertexShader( IDirect3DDevice9 *iface, const DWORD *code,
                                                     IDirect3DVertexShader9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    unsigned int size = fe9_shader_size( code );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (!size) { fe9_unimplemented( "CreateVertexShader with no 0x0000ffff end token" ); return D3DERR_INVALIDCALL; }
    hr = fe9_invoke( device->native, FE9_OP_DEV_CREATE_VERTEX_SHADER, NULL, 0,
                     code, size, NULL, 0, &native );
    FE9_WRAP( fe9_vertexshader_create( device, native, code, size ) );
}

static HRESULT WINAPI fe9_device_CreatePixelShader( IDirect3DDevice9 *iface, const DWORD *code,
                                                    IDirect3DPixelShader9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    unsigned int size = fe9_shader_size( code );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (!size) { fe9_unimplemented( "CreatePixelShader with no 0x0000ffff end token" ); return D3DERR_INVALIDCALL; }
    hr = fe9_invoke( device->native, FE9_OP_DEV_CREATE_PIXEL_SHADER, NULL, 0,
                     code, size, NULL, 0, &native );
    FE9_WRAP( fe9_pixelshader_create( device, native, code, size ) );
}

static HRESULT WINAPI fe9_device_CreateQuery( IDirect3DDevice9 *iface, D3DQUERYTYPE type,
                                              IDirect3DQuery9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_CREATE_QUERY, &native, type );
    if (!out)
    {
        if (SUCCEEDED(hr) && native) fe9_release_native( native );
        return hr;
    }
    *out = NULL;
    FE9_WRAP( fe9_query_create( device, native, type ) );
}

#define FE9_BIND( field, flag, value )                                                  \
    do {                                                                                \
        if (!device->recording) FE9_REBIND( device->b.field, value );                   \
        else { FE9_REBIND( device->recording->b.field, value ); device->recording->flag; } \
    } while (0)

static DECLSPEC_NOINLINE HRESULT set_stream_source( struct fe9_device *device, UINT stream, IDirect3DVertexBuffer9 *buffer, UINT offset,
                                                  UINT stride )
{
    FE9_GUARD;
    struct fe9_bindings *b;
    HRESULT hr;

    if (stream >= ARRAY_SIZE(device->b.stream)) return D3DERR_INVALIDCALL;
    if (fe9_bindings_trusted( device ) && device->b.stream[stream] == buffer &&
        device->b.stream_offset[stream] == offset && device->b.stream_stride[stream] == stride)
        return D3D_OK;
    hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_STREAM_SOURCE,
                     stream, fe9_native_of_vertexbuffer( buffer ), offset, stride );
    if (FAILED(hr)) return hr;
    FE9_BIND( stream[stream], streams |= 1u << stream, buffer );
    b = device->recording ? &device->recording->b : &device->b;
    b->stream_offset[stream] = offset;
    b->stream_stride[stream] = stride;
    return hr;
}

static HRESULT WINAPI fe9_device_SetStreamSource( IDirect3DDevice9 *iface, UINT stream, IDirect3DVertexBuffer9 *buffer, UINT offset,
                                                  UINT stride )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (device->quick && stream < ARRAY_SIZE(device->b.stream) && device->b.stream[stream] == buffer &&
        device->b.stream_offset[stream] == offset && device->b.stream_stride[stream] == stride) return D3D_OK;
    return set_stream_source( device, stream, buffer, offset, stride );
}

static HRESULT WINAPI fe9_device_GetStreamSource( IDirect3DDevice9 *iface, UINT stream,
                                                  IDirect3DVertexBuffer9 **buffer, UINT *offset,
                                                  UINT *stride )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (stream >= ARRAY_SIZE(device->b.stream) || !buffer) return D3DERR_INVALIDCALL;
    if ((*buffer = device->b.stream[stream])) IDirect3DVertexBuffer9_AddRef( *buffer );
    if (offset) *offset = device->b.stream_offset[stream];
    if (stride) *stride = device->b.stream_stride[stream];
    return D3D_OK;
}

static DECLSPEC_NOINLINE HRESULT set_stream_source_freq( struct fe9_device *device, UINT stream, UINT divider )
{
    FE9_GUARD;
    HRESULT hr;

    if (!fe9_state_filter_shadowed( device ) || stream >= ARRAY_SIZE(device->freq))
        return FE9_SCALAR( device->native, FE9_OP_DEV_SET_STREAM_SOURCE_FREQ, stream, divider );
    if (fe9_state_filter_active( device ) && (device->freq_valid & (1u << stream)) && device->freq[stream] == divider) return D3D_OK;
    hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_STREAM_SOURCE_FREQ, stream, divider );
    if (SUCCEEDED( hr )) { device->freq[stream] = divider; device->freq_valid |= 1u << stream; }
    return hr;
}

static HRESULT WINAPI fe9_device_SetStreamSourceFreq( IDirect3DDevice9 *iface, UINT stream, UINT divider )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (device->quick && stream < ARRAY_SIZE(device->freq) && (device->freq_valid & (1u << stream)) && device->freq[stream] == divider) return D3D_OK;
    return set_stream_source_freq( device, stream, divider );
}

static DECLSPEC_NOINLINE HRESULT set_indices( struct fe9_device *device, IDirect3DIndexBuffer9 *buffer )
{
    FE9_GUARD;
    HRESULT hr;

    if (fe9_bindings_trusted( device ) && device->b.indices == buffer) return D3D_OK;
    hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_INDICES, fe9_native_of_indexbuffer( buffer ) );
    if (SUCCEEDED(hr)) FE9_BIND( indices, indices = TRUE, buffer );
    return hr;
}

static HRESULT WINAPI fe9_device_SetIndices( IDirect3DDevice9 *iface, IDirect3DIndexBuffer9 *buffer )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (device->quick && device->b.indices == buffer) return D3D_OK;
    return set_indices( device, buffer );
}

static HRESULT WINAPI fe9_device_GetIndices( IDirect3DDevice9 *iface, IDirect3DIndexBuffer9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (!out) return D3DERR_INVALIDCALL;
    if ((*out = device->b.indices)) IDirect3DIndexBuffer9_AddRef( *out );
    return D3D_OK;
}

static unsigned int fe9_hi_stage_null, fe9_hi_stage_bound;
static unsigned int fe9_hi_stage_hist[20];

static int igx_fe9_texstage_legacy(void)
{
    static int c = -1;
    if (c < 0)
    {
        const char *e = getenv( "IGAMECX_D9THIN_TEXSTAGE_LEGACY" );
        c = (e && *e && *e != '0') ? 1 : 0;
        if (c)
            fprintf( stderr, "[fe9] IGAMECX_D9THIN_TEXSTAGE_LEGACY=1 -- SetTexture refuses"
                             " every stage >= 8 again (the pre-M34 behaviour)\n" );
    }
    return c;
}

static void fe9_hi_stage_note( DWORD stage, int bound, int slot )
{
    if (bound)
    {
        if (slot >= 0 && slot < (int)ARRAY_SIZE(fe9_hi_stage_hist)) fe9_hi_stage_hist[slot]++;
        if (!fe9_hi_stage_bound++)
            fprintf( stderr, "[fe9] SetTexture: stage %u carries a real texture -- before "
                             "M34 the proxy refused every stage >= 8 without a word\n",
                     (unsigned)stage );
    }
    else fe9_hi_stage_null++;
    if ((fe9_hi_stage_bound + fe9_hi_stage_null) % 8192 == 0)
    {
        unsigned i;
        char hist[256]; size_t at = 0;
        for (i = 8; i < ARRAY_SIZE(fe9_hi_stage_hist) && at + 24 < sizeof(hist); i++)
            if (fe9_hi_stage_hist[i])
                at += (size_t)snprintf( hist + at, sizeof(hist) - at, " %u:%u",
                                        i < 16 ? i : 257 + (i - 16), fe9_hi_stage_hist[i] );
        fprintf( stderr, "[fe9] SetTexture stage>=8: %u bindings, %u NULL clears, by stage%s\n",
                 fe9_hi_stage_bound, fe9_hi_stage_null, at ? hist : " (none)" );
        fflush( stderr );
    }
}

static DECLSPEC_NOINLINE HRESULT set_texture( struct fe9_device *device, DWORD stage, IDirect3DBaseTexture9 *texture )
{
    FE9_GUARD;
    int slot = fe9_ss_slot( stage );
    HRESULT hr;

    if (slot < 0) return D3DERR_INVALIDCALL;
    if (stage >= 8)
    {
        fe9_hi_stage_note( stage, texture != NULL, slot );
        if (igx_fe9_texstage_legacy()) return D3DERR_INVALIDCALL;
    }
    if (fe9_bindings_trusted( device ) && device->b.texture[slot] == texture) return D3D_OK;
    hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_TEXTURE, stage,
                     fe9_native_of_basetexture( texture ) );
    if (SUCCEEDED(hr)) FE9_BIND( texture[slot], textures |= 1u << slot, texture );
    return hr;
}

static HRESULT WINAPI fe9_device_SetTexture( IDirect3DDevice9 *iface, DWORD stage, IDirect3DBaseTexture9 *texture )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (device->quick && stage < 8 && device->b.texture[stage] == texture) return D3D_OK;
    return set_texture( device, stage, texture );
}

static HRESULT WINAPI fe9_device_GetTexture( IDirect3DDevice9 *iface, DWORD stage,
                                             IDirect3DBaseTexture9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    int slot = fe9_ss_slot( stage );

    if (slot < 0 || !out) return D3DERR_INVALIDCALL;
    if ((*out = device->b.texture[slot])) IDirect3DBaseTexture9_AddRef( *out );
    return D3D_OK;
}

static DECLSPEC_NOINLINE HRESULT set_vertex_declaration( struct fe9_device *device, IDirect3DVertexDeclaration9 *decl )
{
    FE9_GUARD;
    HRESULT hr;

    if (decl && *fe9_vertexdecl_fvf( decl )) return fe9_device_SetFVF( fe9_device_iface( device ), *fe9_vertexdecl_fvf( decl ) );
    if (fe9_bindings_trusted( device ) && device->b.decl == decl && !device->b.fvf) return D3D_OK;
    hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_VERTEX_DECL, fe9_native_of_vertexdecl( decl ) );
    if (SUCCEEDED(hr))
    {
        FE9_BIND( decl, decl = TRUE, decl );
        (device->recording ? &device->recording->b : &device->b)->fvf = 0;
    }
    return hr;
}

static HRESULT WINAPI fe9_device_SetVertexDeclaration( IDirect3DDevice9 *iface, IDirect3DVertexDeclaration9 *decl )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (device->quick && decl && device->b.decl == decl && !device->b.fvf) return D3D_OK;
    return set_vertex_declaration( device, decl );
}

static IDirect3DVertexDeclaration9 *fe9_fvf_decl( struct fe9_device *device, DWORD fvf )
{
    IDirect3DVertexDeclaration9 *decl;
    D3DVERTEXELEMENT9 *elements;
    unsigned int i;
    void *list;

    for (i = 0; i < device->fvf_decl_count; i++) if (device->fvf_decls[i].fvf == fvf) return device->fvf_decls[i].decl;
    if (!(list = realloc( device->fvf_decls, (i + 1) * sizeof(*device->fvf_decls) ))) return NULL;
    device->fvf_decls = list;
    if (FAILED(vdecl_convert_fvf( fvf, &elements ))) return NULL;
    if (FAILED(IDirect3DDevice9_CreateVertexDeclaration( fe9_device_iface( device ), elements, &decl ))) decl = NULL;
    free( elements );
    if (!decl) return NULL;
    *fe9_vertexdecl_fvf( decl ) = fvf;
    device->fvf_decls[i].fvf = fvf;
    device->fvf_decls[i].decl = NULL;
    FE9_REBIND( device->fvf_decls[i].decl, decl );
    device->fvf_decl_count++;
    IDirect3DVertexDeclaration9_Release( decl );
    return decl;
}

static HRESULT WINAPI fe9_device_GetVertexDeclaration( IDirect3DDevice9 *iface,
                                                       IDirect3DVertexDeclaration9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (!out) return D3DERR_INVALIDCALL;
    if (!(*out = device->b.decl) && device->b.fvf) *out = fe9_fvf_decl( device, device->b.fvf );
    if (*out) IDirect3DVertexDeclaration9_AddRef( *out );
    return D3D_OK;
}

static DECLSPEC_NOINLINE HRESULT set_vertex_shader( struct fe9_device *device, IDirect3DVertexShader9 *shader )
{
    FE9_GUARD;
    HRESULT hr;

    if (fe9_bindings_trusted( device ) && device->b.vs == shader) return D3D_OK;
    hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_VERTEX_SHADER, fe9_native_of_vertexshader( shader ) );
    if (SUCCEEDED(hr)) FE9_BIND( vs, vs = TRUE, shader );
    return hr;
}

static HRESULT WINAPI fe9_device_SetVertexShader( IDirect3DDevice9 *iface, IDirect3DVertexShader9 *shader )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (device->quick && device->b.vs == shader) return D3D_OK;
    return set_vertex_shader( device, shader );
}

static HRESULT WINAPI fe9_device_GetVertexShader( IDirect3DDevice9 *iface,
                                                  IDirect3DVertexShader9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (!out) return D3DERR_INVALIDCALL;
    if ((*out = device->b.vs)) IDirect3DVertexShader9_AddRef( *out );
    return D3D_OK;
}

static DECLSPEC_NOINLINE HRESULT set_pixel_shader( struct fe9_device *device, IDirect3DPixelShader9 *shader )
{
    FE9_GUARD;
    HRESULT hr;

    if (fe9_bindings_trusted( device ) && device->b.ps == shader) return D3D_OK;
    hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_PIXEL_SHADER, fe9_native_of_pixelshader( shader ) );
    if (SUCCEEDED(hr)) FE9_BIND( ps, ps = TRUE, shader );
    return hr;
}

static HRESULT WINAPI fe9_device_SetPixelShader( IDirect3DDevice9 *iface, IDirect3DPixelShader9 *shader )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (device->quick && device->b.ps == shader) return D3D_OK;
    return set_pixel_shader( device, shader );
}

static HRESULT WINAPI fe9_device_GetPixelShader( IDirect3DDevice9 *iface,
                                                 IDirect3DPixelShader9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (!out) return D3DERR_INVALIDCALL;
    if ((*out = device->b.ps)) IDirect3DPixelShader9_AddRef( *out );
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_SetRenderTarget( IDirect3DDevice9 *iface, DWORD index,
                                                  IDirect3DSurface9 *surface )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    HRESULT hr;

    if (index >= ARRAY_SIZE(device->rt) || (!index && !surface)) return D3DERR_INVALIDCALL;
    hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_RENDER_TARGET, index,
                     fe9_native_of_surface( surface ) );
    if (SUCCEEDED(hr)) FE9_REBIND( device->rt[index], surface );
    return hr;
}

static HRESULT fe9_surface_out( struct fe9_device *device, IDirect3DSurface9 **slot, IUnknown *container,
                                uint64_t native, IDirect3DSurface9 **out )
{
    *out = NULL;
    if (!native) return D3DERR_INVALIDCALL;
    if (*slot && fe9_native_of_surface( *slot ) == native)
    {
        fe9_release_native( native );
        IDirect3DSurface9_AddRef( *slot );
        *out = *slot;
        return D3D_OK;
    }
    if (!(*out = fe9_surface_create( device, native )))
    {
        fe9_release_native( native );
        return E_OUTOFMEMORY;
    }
    fe9_surface_set_container( *out, container );
    FE9_REBIND( *slot, *out );
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_GetRenderTarget( IDirect3DDevice9 *iface, DWORD index,
                                                  IDirect3DSurface9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (index >= ARRAY_SIZE(device->rt) || !out) return D3DERR_INVALIDCALL;
    if (!(*out = device->rt[index]))
        return index ? D3DERR_NOTFOUND : IDirect3DDevice9_GetBackBuffer( iface, 0, 0, D3DBACKBUFFER_TYPE_MONO, out );
    IDirect3DSurface9_AddRef( *out );
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_SetDepthStencilSurface( IDirect3DDevice9 *iface,
                                                         IDirect3DSurface9 *surface )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    HRESULT hr = FE9_SCALAR( device->native, FE9_OP_DEV_SET_DEPTH_STENCIL,
                             fe9_native_of_surface( surface ) );

    if (SUCCEEDED(hr)) FE9_REBIND( device->ds, surface );
    return hr;
}

static HRESULT WINAPI fe9_device_GetDepthStencilSurface( IDirect3DDevice9 *iface,
                                                         IDirect3DSurface9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (device->ds) { IDirect3DSurface9_AddRef( device->ds ); *out = device->ds; return D3D_OK; }
    hr = FE9_SCALAR_RET0( device->native, FE9_OP_DEV_GET_DEPTH_STENCIL, &native );
    if (FAILED(hr) || !native) return D3DERR_NOTFOUND;
    return fe9_surface_out( device, &device->auto_ds, NULL, native, out );
}

static HRESULT WINAPI fe9_device_GetBackBuffer( IDirect3DDevice9 *iface, UINT swapchain, UINT index,
                                                D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_GET_BACK_BUFFER, &native,
                         swapchain, index, type );
    if (FAILED(hr) || !native) return FAILED(hr) ? hr : D3DERR_INVALIDCALL;
    if (swapchain == 0 && index < ARRAY_SIZE(device->backbuffer))
        return fe9_surface_out( device, &device->backbuffer[index], (IUnknown *)&device->swapchain_iface, native, out );
    if (!(*out = fe9_surface_create( device, native ))) { fe9_release_native( native ); return E_OUTOFMEMORY; }
    return D3D_OK;
}
#undef FE9_BIND

static HRESULT WINAPI fe9_device_GetRenderTargetData( IDirect3DDevice9 *iface,
                                                      IDirect3DSurface9 *src,
                                                      IDirect3DSurface9 *dst )
{
    FE9_GUARD;
    return FE9_SCALAR( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_RT_DATA,
                       fe9_native_of_surface( src ), fe9_native_of_surface( dst ) );
}

static HRESULT WINAPI fe9_device_StretchRect( IDirect3DDevice9 *iface, IDirect3DSurface9 *src,
                                              const RECT *src_rect, IDirect3DSurface9 *dst,
                                              const RECT *dst_rect, D3DTEXTUREFILTERTYPE filter )
{
    FE9_GUARD;
    BOOL whole = !src_rect && !dst_rect;
    D3DSURFACE_DESC desc;
    RECT rects[2];
    HRESULT hr;

    if (!src || !dst) return D3DERR_INVALIDCALL;
    if (!whole)
    {
        if (src_rect) rects[0] = *src_rect;
        else
        {
            if (FAILED(hr = IDirect3DSurface9_GetDesc( src, &desc ))) return hr;
            SetRect( &rects[0], 0, 0, desc.Width, desc.Height );
        }
        if (dst_rect) rects[1] = *dst_rect;
        else
        {
            if (FAILED(hr = IDirect3DSurface9_GetDesc( dst, &desc ))) return hr;
            SetRect( &rects[1], 0, 0, desc.Width, desc.Height );
        }
    }
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_STRETCH_RECT,
                       FE9_ARGS( fe9_native_of_surface( src ), fe9_native_of_surface( dst ), filter ), 3,
                       whole ? NULL : rects, whole ? 0 : sizeof(rects), NULL, 0, NULL );
}

static HRESULT WINAPI fe9_device_ColorFill( IDirect3DDevice9 *iface, IDirect3DSurface9 *surface,
                                            const RECT *rect, D3DCOLOR color )
{
    FE9_GUARD;
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_COLOR_FILL,
                       FE9_ARGS( fe9_native_of_surface( surface ), color ), 2,
                       rect, rect ? sizeof(*rect) : 0, NULL, 0, NULL );
}

static HRESULT WINAPI fe9_device_UpdateTexture( IDirect3DDevice9 *iface,
                                                IDirect3DBaseTexture9 *src,
                                                IDirect3DBaseTexture9 *dst )
{
    FE9_GUARD;
    HRESULT hr = FE9_SCALAR( impl_from_IDirect3DDevice9( iface )->native,
                             FE9_OP_DEV_UPDATE_TEXTURE,
                             fe9_native_of_basetexture( src ),
                             fe9_native_of_basetexture( dst ) );
    if (SUCCEEDED(hr) && fe9_texres_on()) fe9_texres_wrote_whole_texture( dst );
    return hr;
}

static HRESULT WINAPI fe9_device_DrawPrimitive( IDirect3DDevice9 *iface, D3DPRIMITIVETYPE type,
                                                UINT start_vertex, UINT primitive_count )
{
    FE9_GUARD;
    fe9_texres_draw( impl_from_IDirect3DDevice9( iface ) );
    return FE9_SCALAR( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_DRAW_PRIMITIVE,
                       type, start_vertex, primitive_count );
}

static HRESULT WINAPI fe9_device_DrawIndexedPrimitive( IDirect3DDevice9 *iface, D3DPRIMITIVETYPE type,
                                                       INT base_vertex, UINT min_index,
                                                       UINT vertex_count, UINT start_index,
                                                       UINT primitive_count )
{
    FE9_GUARD;
    fe9_texres_draw( impl_from_IDirect3DDevice9( iface ) );
    return FE9_SCALAR( impl_from_IDirect3DDevice9( iface )->native,
                       FE9_OP_DEV_DRAW_INDEXED_PRIMITIVE,
                       type, (uint64_t)(uint32_t)base_vertex, min_index, vertex_count,
                       start_index, primitive_count );
}

static HRESULT WINAPI fe9_device_DrawIndexedPrimitiveUP( IDirect3DDevice9 *iface,
                                                         D3DPRIMITIVETYPE type, UINT min_index,
                                                         UINT vertex_count, UINT primitive_count,
                                                         const void *index_data,
                                                         D3DFORMAT index_format,
                                                         const void *vertex_data, UINT stride )
{
    FE9_GUARD;
    UINT indices = primitive_count > 0x10000000 ? 0 : fe9_vertex_count( type, primitive_count );
    UINT index_size = index_format == D3DFMT_INDEX16 ? 2 : 4;
    ULONGLONG index_bytes, vertex_bytes;
    HRESULT hr;

    if (!index_data || !vertex_data || !stride || !indices ||
        (index_format != D3DFMT_INDEX16 && index_format != D3DFMT_INDEX32))
    {
        fe9_unimplemented( "DrawIndexedPrimitiveUP with an unsupported index format or topology" );
        return D3DERR_INVALIDCALL;
    }
    index_bytes  = (ULONGLONG)indices * index_size;
    vertex_bytes = ((ULONGLONG)min_index + vertex_count) * stride;
    fe9_texres_draw( impl_from_IDirect3DDevice9( iface ) );

    hr = fe9_draw_up( impl_from_IDirect3DDevice9( iface ), FE9_OP_DEV_DRAW_INDEXED_PRIM_UP,
                      FE9_ARGS( type, min_index, vertex_count, primitive_count,
                                (uint64_t)index_format | ((uint64_t)stride << 32), index_bytes ), 6,
                      index_data, index_bytes, vertex_data, vertex_bytes );
    if (SUCCEEDED(hr))
    {
        struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
        FE9_REBIND( device->b.stream[0], NULL );
        FE9_REBIND( device->b.indices, NULL );
        device->b.stream_offset[0] = device->b.stream_stride[0] = 0;
    }
    return hr;
}

#define FE9_CONST_SET( name, op, ctype, per_reg )                                          \
    static HRESULT WINAPI fe9_device_##name( IDirect3DDevice9 *iface, UINT start,           \
                                             const ctype *data, UINT count )                \
    {                                                                                       \
        if (!data) return D3DERR_INVALIDCALL;                                               \
        if (!count) return D3D_OK;                                                          \
        return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, (op),                \
                           FE9_ARGS( start, count ), 2,                                      \
                           data, count * (per_reg) * sizeof(ctype), NULL, 0, NULL );         \
    }

FE9_CONST_SET( SetVertexShaderConstantF, FE9_OP_DEV_SET_VS_CONST_F, float, 4 )
FE9_CONST_SET( SetVertexShaderConstantI, FE9_OP_DEV_SET_VS_CONST_I, int,   4 )
FE9_CONST_SET( SetVertexShaderConstantB, FE9_OP_DEV_SET_VS_CONST_B, BOOL,  1 )
FE9_CONST_SET( SetPixelShaderConstantF,  FE9_OP_DEV_SET_PS_CONST_F, float, 4 )
FE9_CONST_SET( SetPixelShaderConstantI,  FE9_OP_DEV_SET_PS_CONST_I, int,   4 )
FE9_CONST_SET( SetPixelShaderConstantB,  FE9_OP_DEV_SET_PS_CONST_B, BOOL,  1 )
#undef FE9_CONST_SET

static HRESULT WINAPI fe9_device_GetVertexShaderConstantF( IDirect3DDevice9 *iface, UINT start,
                                                           float *data, UINT count )
{
    FE9_GUARD;
    if (!data) return D3DERR_INVALIDCALL;
    if (!count) return D3D_OK;
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_VS_CONST_F,
                       FE9_ARGS( start, count ), 2, NULL, 0, data, count * 4 * sizeof(float), NULL );
}

static HRESULT WINAPI fe9_device_GetPixelShaderConstantF( IDirect3DDevice9 *iface, UINT start,
                                                          float *data, UINT count )
{
    FE9_GUARD;
    if (!data) return D3DERR_INVALIDCALL;
    if (!count) return D3D_OK;
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_PS_CONST_F,
                       FE9_ARGS( start, count ), 2, NULL, 0, data, count * 4 * sizeof(float), NULL );
}

static HRESULT WINAPI fe9_device_SetClipPlane( IDirect3DDevice9 *iface, DWORD index,
                                               const float *plane )
{
    FE9_GUARD;
    if (!plane) return D3DERR_INVALIDCALL;
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_SET_CLIP_PLANE,
                       FE9_ARGS( index ), 1, plane, 4 * sizeof(float), NULL, 0, NULL );
}

static HRESULT WINAPI fe9_device_GetClipPlane( IDirect3DDevice9 *iface, DWORD index, float *plane )
{
    FE9_GUARD;
    if (!plane) return D3DERR_INVALIDCALL;
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_CLIP_PLANE,
                       FE9_ARGS( index ), 1, NULL, 0, plane, 4 * sizeof(float), NULL );
}

static void fe9_send_gamma( struct fe9_device *device )
{
    D3DGAMMARAMP identity, *ramp = device->gamma;
    unsigned int i;

    if (!ramp) return;
    if (!device->fullscreen.on)
    {
        for (i = 0; i < 256; i++) identity.red[i] = identity.green[i] = identity.blue[i] = i * 257;
        ramp = &identity;
    }
    fe9_invoke( device->native, FE9_OP_DEV_SET_GAMMA_RAMP, FE9_ARGS( 0, 0 ), 2, ramp, sizeof(*ramp), NULL, 0, NULL );
}

static void WINAPI fe9_device_SetGammaRamp( IDirect3DDevice9 *iface, UINT swapchain, DWORD flags,
                                            const D3DGAMMARAMP *ramp )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (!ramp || swapchain) return;
    if (!device->gamma && !(device->gamma = malloc( sizeof(*ramp) ))) return;
    *device->gamma = *ramp;
    fe9_send_gamma( device );
}

static void WINAPI fe9_device_GetGammaRamp( IDirect3DDevice9 *iface, UINT swapchain,
                                            D3DGAMMARAMP *ramp )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (!ramp) return;
    if (!swapchain && device->gamma)
    {
        *ramp = *device->gamma;
        return;
    }
    fe9_invoke( device->native, FE9_OP_DEV_GET_GAMMA_RAMP,
                FE9_ARGS( swapchain ), 1, NULL, 0, ramp, sizeof(*ramp), NULL );
}

static HRESULT WINAPI fe9_device_UpdateSurface( IDirect3DDevice9 *iface, IDirect3DSurface9 *src,
                                                const RECT *src_rect, IDirect3DSurface9 *dst,
                                                const POINT *dst_point )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    unsigned char payload[sizeof(RECT) + sizeof(POINT)];
    uint64_t has = 0;
    unsigned int n = 0;

    if (!src || !dst) return D3DERR_INVALIDCALL;
    if (src_rect) { memcpy( payload, src_rect, sizeof(*src_rect) ); n = sizeof(*src_rect); has |= FE9_HAS_SRC_RECT; }
    if (dst_point) { memcpy( payload + n, dst_point, sizeof(*dst_point) ); n += sizeof(*dst_point); has |= FE9_HAS_DST_POINT; }
    {
        HRESULT hr = fe9_invoke( device->native, FE9_OP_DEV_UPDATE_SURFACE,
                                 FE9_ARGS( fe9_native_of_surface( src ),
                                           fe9_native_of_surface( dst ), has ), 3,
                                 payload, n, NULL, 0, NULL );
        if (SUCCEEDED(hr) && fe9_texres_on()) fe9_texres_wrote_surface_level( dst );
        return hr;
    }
}

static HRESULT WINAPI fe9_device_GetStreamSourceFreq( IDirect3DDevice9 *iface, UINT stream,
                                                      UINT *divider )
{
    FE9_GUARD;
    DWORD dw = 0;
    HRESULT hr = fe9_get_dword( impl_from_IDirect3DDevice9( iface )->native,
                                FE9_OP_DEV_GET_STREAM_SOURCE_FREQ, FE9_ARGS( stream ), 1, &dw );
    if (divider) *divider = dw;
    return hr;
}

static HRESULT WINAPI fe9_device_GetVertexShaderConstantI( IDirect3DDevice9 *iface, UINT start,
                                                           int *data, UINT count )
{
    FE9_GUARD;
    if (!data) return D3DERR_INVALIDCALL;
    if (!count) return D3D_OK;
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_VS_CONST_I,
                       FE9_ARGS( start, count ), 2, NULL, 0, data, count * 4 * sizeof(int), NULL );
}

static HRESULT WINAPI fe9_device_GetVertexShaderConstantB( IDirect3DDevice9 *iface, UINT start,
                                                           BOOL *data, UINT count )
{
    FE9_GUARD;
    if (!data) return D3DERR_INVALIDCALL;
    if (!count) return D3D_OK;
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_VS_CONST_B,
                       FE9_ARGS( start, count ), 2, NULL, 0, data, count * sizeof(BOOL), NULL );
}

static HRESULT WINAPI fe9_device_GetPixelShaderConstantI( IDirect3DDevice9 *iface, UINT start,
                                                          int *data, UINT count )
{
    FE9_GUARD;
    if (!data) return D3DERR_INVALIDCALL;
    if (!count) return D3D_OK;
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_PS_CONST_I,
                       FE9_ARGS( start, count ), 2, NULL, 0, data, count * 4 * sizeof(int), NULL );
}

static HRESULT WINAPI fe9_device_GetPixelShaderConstantB( IDirect3DDevice9 *iface, UINT start,
                                                          BOOL *data, UINT count )
{
    FE9_GUARD;
    if (!data) return D3DERR_INVALIDCALL;
    if (!count) return D3D_OK;
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_GET_PS_CONST_B,
                       FE9_ARGS( start, count ), 2, NULL, 0, data, count * sizeof(BOOL), NULL );
}

static HRESULT WINAPI fe9_device_CreateStateBlock( IDirect3DDevice9 *iface, D3DSTATEBLOCKTYPE type,
                                                   IDirect3DStateBlock9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    struct fe9_block *block;
    uint64_t native = 0;
    HRESULT hr;

    if (!out || device->recording) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (type != D3DSBT_ALL && type != D3DSBT_PIXELSTATE && type != D3DSBT_VERTEXSTATE) return D3DERR_INVALIDCALL;
    hr = FE9_SCALAR_RET( device->native, FE9_OP_DEV_CREATE_STATE_BLOCK, &native, type );
    if (FAILED(hr) || !native) return FAILED(hr) ? hr : E_FAIL;
    if ((block = fe9_block_create( type )))
    {
        fe9_block_capture( device, block );
        if ((*out = fe9_stateblock_create( device, native, block ))) return D3D_OK;
        fe9_block_free( block );
    }
    fe9_release_native( native );
    return E_OUTOFMEMORY;
}

static HRESULT WINAPI fe9_device_BeginStateBlock( IDirect3DDevice9 *iface )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    HRESULT hr;

    if (device->recording) return D3DERR_INVALIDCALL;
    if (!(device->recording = fe9_block_create( 0 ))) return E_OUTOFMEMORY;
    fe9_quick_update( device );
    if (FAILED(hr = FE9_SCALAR( device->native, FE9_OP_DEV_BEGIN_STATE_BLOCK, 0 )))
    {
        fe9_block_free( device->recording );
        device->recording = NULL;
        fe9_quick_update( device );
    }
    return hr;
}

static HRESULT WINAPI fe9_device_EndStateBlock( IDirect3DDevice9 *iface,
                                                IDirect3DStateBlock9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    struct fe9_block *block = device->recording;
    uint64_t native = 0;
    HRESULT hr;

    if (!out || !block) return D3DERR_INVALIDCALL;
    *out = NULL;
    hr = FE9_SCALAR_RET0( device->native, FE9_OP_DEV_END_STATE_BLOCK, &native );
    device->recording = NULL;
    fe9_quick_update( device );
    if (FAILED(hr) || !native)
    {
        fe9_block_free( block );
        return FAILED(hr) ? hr : E_FAIL;
    }
    if ((*out = fe9_stateblock_create( device, native, block ))) return D3D_OK;
    fe9_block_free( block );
    fe9_release_native( native );
    return E_OUTOFMEMORY;
}

static void fe9_sync_display_mode( struct fe9_d3d9 *d3d9 );

static void fe9_client_size( HWND window, uint32_t *w, uint32_t *h )
{
    RECT rc;

    *w = *h = 0;
    if (window && GetClientRect( window, &rc ) && rc.right > rc.left && rc.bottom > rc.top)
    {
        *w = rc.right - rc.left;
        *h = rc.bottom - rc.top;
    }
}

static void fe9_target_size( const struct fe9_fullscreen *fs, HWND window, uint32_t *w, uint32_t *h )
{
    if (fs->on)
    {
        *w = fs->width;
        *h = fs->height;
    }
    else fe9_client_size( window, w, h );
}

static BOOL fe9_check_present_parameters( const D3DPRESENT_PARAMETERS *pp, BOOL extended )
{
    if (pp->SwapEffect == D3DSWAPEFFECT_FLIPEX) return extended && pp->BackBufferCount <= 30;
    return pp->SwapEffect >= D3DSWAPEFFECT_DISCARD && pp->SwapEffect <= D3DSWAPEFFECT_COPY &&
           pp->BackBufferCount <= (pp->SwapEffect == D3DSWAPEFFECT_COPY ? 1 : extended ? 30 : 3);
}

static uint32_t fe9_swap_effect( D3DSWAPEFFECT effect )
{
    return effect == D3DSWAPEFFECT_FLIPEX ? D3DSWAPEFFECT_FLIP : effect;
}

static void fe9_complete_present_parameters( struct fe9_device *device, D3DPRESENT_PARAMETERS *pp )
{
    IDirect3DSurface9 *back;
    D3DSURFACE_DESC desc;

    if (!pp->BackBufferCount) pp->BackBufferCount = 1;
    if (pp->BackBufferFormat == D3DFMT_UNKNOWN &&
        SUCCEEDED(IDirect3DDevice9_GetBackBuffer( fe9_device_iface( device ), 0, 0, D3DBACKBUFFER_TYPE_MONO, &back )))
    {
        if (SUCCEEDED(IDirect3DSurface9_GetDesc( back, &desc ))) pp->BackBufferFormat = desc.Format;
        IDirect3DSurface9_Release( back );
    }
    device->pp = *pp;
}

static HRESULT fe9_reset_device( struct fe9_device *device, D3DPRESENT_PARAMETERS *pp )
{
    FE9_GUARD;
    struct fe9_present_desc in = { 0 }, out;
    HRESULT hr;

    if (device->recording)
    {
        uint64_t native = 0;

        if (SUCCEEDED(FE9_SCALAR_RET0( device->native, FE9_OP_DEV_END_STATE_BLOCK, &native )) && native) fe9_release_native( native );
        fe9_block_free( device->recording );
        device->recording = NULL;
    }
    fe9_forget_states( device );
    device->lost = TRUE;
    fe9_quick_update( device );
    if (!device->extended) fe9_bindings_clear( &device->b );
    fe9_forget_surfaces( device );
    fe9_drop_override_chains( device );
    fe9_sync_display_mode( device->parent );
    fe9_target_size( &device->fullscreen, device->present_window, &in.client_width, &in.client_height );
    device->picture_width     = in.client_width;
    device->picture_height    = in.client_height;
    in.back_buffer_width      = pp->BackBufferWidth ? pp->BackBufferWidth : in.client_width;
    in.back_buffer_height     = pp->BackBufferHeight ? pp->BackBufferHeight : in.client_height;
    in.back_buffer_format     = pp->BackBufferFormat;
    in.back_buffer_count      = pp->BackBufferCount;
    in.swap_effect            = fe9_swap_effect( pp->SwapEffect );
    in.windowed               = 1;
    in.enable_auto_depth      = pp->EnableAutoDepthStencil ? 1 : 0;
    in.auto_depth_format      = pp->AutoDepthStencilFormat;
    in.presentation_interval  = pp->PresentationInterval;
    in.flags                  = pp->Flags;
    in.multisample_type       = pp->MultiSampleType;
    in.multisample_quality    = pp->MultiSampleQuality;
    memset( &out, 0, sizeof(out) );
    hr = fe9_invoke( device->native, FE9_OP_DEV_RESET, FE9_ARGS( device->extended ), 1,
                     &in, sizeof(in), &out, sizeof(out), NULL );
    if (FAILED(hr)) return hr;
    device->lost = FALSE;
    fe9_quick_update( device );
    pp->BackBufferWidth  = out.back_buffer_width;
    pp->BackBufferHeight = out.back_buffer_height;
    pp->BackBufferFormat = (D3DFORMAT)out.back_buffer_format;
    fe9_complete_present_parameters( device, pp );
    fe9_send_gamma( device );
    return hr;
}

static HRESULT fe9_reset( struct fe9_device *device, D3DPRESENT_PARAMETERS *pp, const D3DDISPLAYMODEEX *display )
{
    HRESULT hr;

    if (!pp || !fe9_check_present_parameters( pp, device->extended )) return D3DERR_INVALIDCALL;
    if (device->chains && !device->extended) return D3DERR_INVALIDCALL;
    if (pp->hDeviceWindow) device->present_window = pp->hDeviceWindow;
    if (pp->Windowed) fe9_fullscreen_leave( &device->fullscreen );
    else if (FAILED(hr = fe9_fullscreen_enter( &device->fullscreen, device->present_window, device->creation.hFocusWindow,
                                               device->creation.BehaviorFlags, pp, display )))
        return hr;
    return fe9_reset_device( device, pp );
}

static HRESULT WINAPI fe9_device_Reset( IDirect3DDevice9 *iface, D3DPRESENT_PARAMETERS *pp )
{
    return fe9_reset( impl_from_IDirect3DDevice9( iface ), pp, NULL );
}

#undef FE9_WRAP

static HRESULT WINAPI fe9_swapchain_GetPresentStats( IDirect3DSwapChain9Ex *iface, D3DPRESENTSTATS *stats );

static HRESULT WINAPI fe9_chain_QueryInterface( IDirect3DSwapChain9 *iface, REFIID riid, void **out )
{
    struct fe9_chain_info *info = fe9_chain_info( iface );

    if (!out) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IDirect3DSwapChain9 ) || IsEqualGUID( riid, &IID_IUnknown ) ||
        (IsEqualGUID( riid, &IID_IDirect3DSwapChain9Ex ) && info->device->extended))
    {
        fe9_chain_addref( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3DSwapChain9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI fe9_chain_AddRef( IDirect3DSwapChain9 *iface )
{
    return fe9_chain_addref( iface );
}

static ULONG WINAPI fe9_chain_Release( IDirect3DSwapChain9 *iface )
{
    return fe9_chain_release( iface );
}

static HRESULT WINAPI fe9_chain_Present( IDirect3DSwapChain9 *iface, const RECT *src, const RECT *dst,
        HWND override, const RGNDATA *dirty, DWORD flags )
{
    struct fe9_chain_info *info = fe9_chain_info( iface );
    uint64_t frame[3];
    HRESULT hr;

    (void)dirty; (void)flags;
    if (override && override != info->window)
    {
        IDirect3DSurface9 *back;

        if (FAILED(hr = fe9_chain_back_buffer( iface, 0, &back ))) return hr;
        {
            FE9_GUARD;
            hr = fe9_present_into( info->device, fe9_native_of_surface( back ), info->pp.BackBufferWidth,
                                   info->pp.BackBufferHeight, override, src, dst );
        }
        IDirect3DSurface9_Release( back );
    }
    else
    {
        FE9_GUARD;
        fe9_window_frame( info->window, frame );
        hr = fe9_present_call( info->native, FE9_OP_SC_PRESENT, src, dst, frame );
    }
    if (SUCCEEDED(hr)) info->present_count++;
    return hr;
}

static HRESULT WINAPI fe9_chain_GetFrontBufferData( IDirect3DSwapChain9 *iface, IDirect3DSurface9 *surface )
{
    FE9_GUARD;
    if (!surface) return D3DERR_INVALIDCALL;
    return FE9_SCALAR( fe9_chain_info( iface )->native, FE9_OP_SC_GET_FRONT_BUFFER_DATA, fe9_native_of_surface( surface ) );
}

static HRESULT WINAPI fe9_chain_GetBackBuffer( IDirect3DSwapChain9 *iface, UINT index,
        D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **out )
{
    FE9_GUARD;
    if (type != D3DBACKBUFFER_TYPE_MONO) return D3DERR_INVALIDCALL;
    return fe9_chain_back_buffer( iface, index, out );
}

static HRESULT WINAPI fe9_chain_GetRasterStatus( IDirect3DSwapChain9 *iface, D3DRASTER_STATUS *status )
{
    return IDirect3DDevice9_GetRasterStatus( fe9_device_iface( fe9_chain_info( iface )->device ), 0, status );
}

static HRESULT WINAPI fe9_chain_GetDisplayMode( IDirect3DSwapChain9 *iface, D3DDISPLAYMODE *mode )
{
    return IDirect3DDevice9_GetDisplayMode( fe9_device_iface( fe9_chain_info( iface )->device ), 0, mode );
}

static HRESULT WINAPI fe9_chain_GetDevice( IDirect3DSwapChain9 *iface, IDirect3DDevice9 **out )
{
    if (!out) return D3DERR_INVALIDCALL;
    *out = fe9_device_iface( fe9_chain_info( iface )->device );
    IDirect3DDevice9_AddRef( *out );
    return D3D_OK;
}

static HRESULT WINAPI fe9_chain_GetPresentParameters( IDirect3DSwapChain9 *iface, D3DPRESENT_PARAMETERS *pp )
{
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = fe9_chain_info( iface )->pp;
    return D3D_OK;
}

static HRESULT WINAPI fe9_chain_GetLastPresentCount( IDirect3DSwapChain9Ex *iface, UINT *count )
{
    if (!count) return D3DERR_INVALIDCALL;
    *count = fe9_chain_info( (IDirect3DSwapChain9 *)iface )->present_count;
    return D3D_OK;
}

static HRESULT WINAPI fe9_chain_GetDisplayModeEx( IDirect3DSwapChain9Ex *iface, D3DDISPLAYMODEEX *mode,
                                                  D3DDISPLAYROTATION *rotation )
{
    struct fe9_device *device = fe9_chain_info( (IDirect3DSwapChain9 *)iface )->device;

    return IDirect3DDevice9Ex_GetDisplayModeEx( &device->IDirect3DDevice9_iface, 0, mode, rotation );
}

static const struct
{
    IDirect3DSwapChain9Vtbl base;
    HRESULT (WINAPI *GetLastPresentCount)( IDirect3DSwapChain9Ex *, UINT * );
    HRESULT (WINAPI *GetPresentStats)( IDirect3DSwapChain9Ex *, D3DPRESENTSTATS * );
    HRESULT (WINAPI *GetDisplayModeEx)( IDirect3DSwapChain9Ex *, D3DDISPLAYMODEEX *, D3DDISPLAYROTATION * );
} fe9_chain_vtbl =
{
    {
        fe9_chain_QueryInterface,
        fe9_chain_AddRef,
        fe9_chain_Release,
        fe9_chain_Present,
        fe9_chain_GetFrontBufferData,
        fe9_chain_GetBackBuffer,
        fe9_chain_GetRasterStatus,
        fe9_chain_GetDisplayMode,
        fe9_chain_GetDevice,
        fe9_chain_GetPresentParameters,
    },
    fe9_chain_GetLastPresentCount,
    fe9_swapchain_GetPresentStats,
    fe9_chain_GetDisplayModeEx,
};

void fe9_chain_ended( struct fe9_device *device )
{
    InterlockedDecrement( &device->chains );
}

static HRESULT WINAPI fe9_device_CreateAdditionalSwapChain( IDirect3DDevice9 *iface, D3DPRESENT_PARAMETERS *pp,
                                                            IDirect3DSwapChain9 **out )
{
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    struct fe9_swapchain_desc in = { { 0 } };
    struct fe9_present_desc got = { 0 };
    IDirect3DSwapChain9Ex *chain;
    struct fe9_chain_info *info;
    IDirect3DSurface9 *back;
    D3DSURFACE_DESC desc;
    HWND window;
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (!pp || !fe9_check_present_parameters( pp, device->extended ) || !pp->Windowed || device->fullscreen.on)
        return D3DERR_INVALIDCALL;
    if (!(window = pp->hDeviceWindow ? pp->hDeviceWindow : device->creation.hFocusWindow) || !IsWindow( window ))
        return D3DERR_INVALIDCALL;

    fe9_client_size( window, &in.pp.client_width, &in.pp.client_height );
    in.pp.back_buffer_width     = pp->BackBufferWidth ? pp->BackBufferWidth : in.pp.client_width;
    in.pp.back_buffer_height    = pp->BackBufferHeight ? pp->BackBufferHeight : in.pp.client_height;
    in.pp.back_buffer_format    = pp->BackBufferFormat;
    in.pp.back_buffer_count     = pp->BackBufferCount;
    in.pp.swap_effect           = fe9_swap_effect( pp->SwapEffect );
    in.pp.windowed              = 1;
    in.pp.presentation_interval = pp->PresentationInterval;
    in.pp.flags                 = pp->Flags;
    in.pp.multisample_type      = pp->MultiSampleType;
    in.pp.multisample_quality   = pp->MultiSampleQuality;
    in.hwnd = (UINT64)(ULONG_PTR)window;
    in.root_hwnd = (UINT64)(ULONG_PTR)GetAncestor( window, GA_ROOT );
    in.pid = GetCurrentProcessId();
    fe9_window_frame( window, in.frame );

    FE9_GUARD;
    hr = fe9_invoke( device->native, FE9_OP_DEV_CREATE_SWAPCHAIN, NULL, 0, &in, sizeof(in), &got, sizeof(got), &native );
    if (FAILED(hr) || !native) return FAILED(hr) ? hr : D3DERR_INVALIDCALL;
    if (!(chain = fe9_chain_create( device, native, &fe9_chain_vtbl )))
    {
        fe9_release_native( native );
        return E_OUTOFMEMORY;
    }
    InterlockedIncrement( &device->chains );
    info = fe9_chain_info( (IDirect3DSwapChain9 *)chain );
    info->window = window;
    pp->BackBufferWidth = got.back_buffer_width;
    pp->BackBufferHeight = got.back_buffer_height;
    if (!pp->BackBufferCount) pp->BackBufferCount = 1;
    if (pp->BackBufferFormat == D3DFMT_UNKNOWN &&
        SUCCEEDED(fe9_chain_back_buffer( (IDirect3DSwapChain9 *)chain, 0, &back )))
    {
        if (SUCCEEDED(IDirect3DSurface9_GetDesc( back, &desc ))) pp->BackBufferFormat = desc.Format;
        IDirect3DSurface9_Release( back );
    }
    info->pp = *pp;
    info->pp.hDeviceWindow = window;
    *out = (IDirect3DSwapChain9 *)chain;
    return D3D_OK;
}

#define S(name, ret, proto, argexpr) FE9_STUB_HR( ret, name, proto, argexpr )


static HRESULT WINAPI fe9_device_ProcessVertices( IDirect3DDevice9 *iface, UINT src_start, UINT dst_index, UINT count,
        IDirect3DVertexBuffer9 *dst, IDirect3DVertexDeclaration9 *decl, DWORD flags )
{
    FE9_GUARD;
    if (!dst) return D3DERR_INVALIDCALL;
    return FE9_SCALAR( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_PROCESS_VERTICES, src_start, dst_index, count,
                       fe9_native_of_vertexbuffer( dst ), decl ? fe9_native_of_vertexdecl( decl ) : 0, flags );
}

S( device_DrawRectPatch,         HRESULT, ( IDirect3DDevice9 *iface, UINT a, const float *b, const D3DRECTPATCH_INFO *c ), (void)a; (void)b; (void)c )
S( device_DrawTriPatch,          HRESULT, ( IDirect3DDevice9 *iface, UINT a, const float *b, const D3DTRIPATCH_INFO *c ), (void)a; (void)b; (void)c )
S( device_DeletePatch,           HRESULT, ( IDirect3DDevice9 *iface, UINT a ), (void)a )

static HRESULT WINAPI fe9_device_SetDialogBoxMode( IDirect3DDevice9 *iface, BOOL enable )
{
    FE9_GUARD;
    (void)iface; (void)enable;
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_SetNPatchMode( IDirect3DDevice9 *iface, float segments )
{
    FE9_GUARD;
    impl_from_IDirect3DDevice9( iface )->npatch = segments;
    return D3D_OK;
}

static float WINAPI fe9_device_GetNPatchMode( IDirect3DDevice9 *iface )
{
    FE9_GUARD;
    return impl_from_IDirect3DDevice9( iface )->npatch;
}

static HRESULT WINAPI fe9_device_SetClipStatus( IDirect3DDevice9 *iface, const D3DCLIPSTATUS9 *status )
{
    FE9_GUARD;
    if (!status) return D3DERR_INVALIDCALL;
    impl_from_IDirect3DDevice9( iface )->clip_status = *status;
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_GetClipStatus( IDirect3DDevice9 *iface, D3DCLIPSTATUS9 *status )
{
    FE9_GUARD;
    if (!status) return D3DERR_INVALIDCALL;
    *status = impl_from_IDirect3DDevice9( iface )->clip_status;
    return D3D_OK;
}

static struct fe9_palette *fe9_palette( struct fe9_device *device, UINT number, BOOL create )
{
    struct fe9_palette *palette;

    for (palette = device->palettes; palette; palette = palette->next) if (palette->number == number) return palette;
    if (!create || !(palette = calloc( 1, sizeof(*palette) ))) return NULL;
    palette->number = number;
    palette->next = device->palettes;
    return device->palettes = palette;
}

static HRESULT WINAPI fe9_device_SetPaletteEntries( IDirect3DDevice9 *iface, UINT number, const PALETTEENTRY *entries )
{
    FE9_GUARD;
    struct fe9_palette *palette;

    if (!entries || number > 0xffff) return D3DERR_INVALIDCALL;
    if (!(palette = fe9_palette( impl_from_IDirect3DDevice9( iface ), number, TRUE ))) return E_OUTOFMEMORY;
    memcpy( palette->entries, entries, sizeof(palette->entries) );
    return fe9_invoke( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_SET_PALETTE, FE9_ARGS( number ), 1,
                       palette->entries, sizeof(palette->entries), NULL, 0, NULL );
}

static HRESULT WINAPI fe9_device_GetPaletteEntries( IDirect3DDevice9 *iface, UINT number, PALETTEENTRY *entries )
{
    FE9_GUARD;
    struct fe9_palette *palette = fe9_palette( impl_from_IDirect3DDevice9( iface ), number, FALSE );

    if (!entries || !palette) return D3DERR_INVALIDCALL;
    memcpy( entries, palette->entries, sizeof(palette->entries) );
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_SetCurrentTexturePalette( IDirect3DDevice9 *iface, UINT number )
{
    FE9_GUARD;
    if (number > 0xffff) return D3DERR_INVALIDCALL;
    impl_from_IDirect3DDevice9( iface )->palette = number;
    return FE9_SCALAR( impl_from_IDirect3DDevice9( iface )->native, FE9_OP_DEV_SET_CURRENT_PALETTE, number );
}

static HRESULT WINAPI fe9_device_GetCurrentTexturePalette( IDirect3DDevice9 *iface, UINT *number )
{
    FE9_GUARD;
    if (!number) return D3DERR_INVALIDCALL;
    *number = impl_from_IDirect3DDevice9( iface )->palette;
    return D3D_OK;
}

static BOOL fe9_raster( D3DRASTER_STATUS *status, LONGLONG *to_blank, LONGLONG *frequency )
{
    DEVMODEW dm = { .dmSize = sizeof(dm) };
    LARGE_INTEGER now, freq;
    LONGLONG frame, line;

    if (!EnumDisplaySettingsW( NULL, ENUM_CURRENT_SETTINGS, &dm ) || !dm.dmPelsHeight) return FALSE;
    if (!QueryPerformanceCounter( &now ) || !QueryPerformanceFrequency( &freq )) return FALSE;
    frame = freq.QuadPart / (dm.dmDisplayFrequency > 1 ? dm.dmDisplayFrequency : 60);
    line = frame / (dm.dmPelsHeight + 20);
    if (!line) return FALSE;
    now.QuadPart %= frame;
    status->ScanLine = now.QuadPart / line;
    status->InVBlank = status->ScanLine >= dm.dmPelsHeight;
    if (to_blank) *to_blank = status->InVBlank ? frame - now.QuadPart + dm.dmPelsHeight * line
                                               : dm.dmPelsHeight * line - now.QuadPart;
    if (frequency) *frequency = freq.QuadPart;
    if (status->InVBlank) status->ScanLine = 0;
    return TRUE;
}

static HRESULT WINAPI fe9_device_GetRasterStatus( IDirect3DDevice9 *iface, UINT swapchain, D3DRASTER_STATUS *status )
{
    (void)iface;
    if (swapchain || !status || !fe9_raster( status, NULL, NULL )) return D3DERR_INVALIDCALL;
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_GetFrontBufferData( IDirect3DDevice9 *iface, UINT swapchain, IDirect3DSurface9 *surface )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    UINT width = device->picture_width ? device->picture_width : device->pp.BackBufferWidth, x, y;
    UINT height = device->picture_height ? device->picture_height : device->pp.BackBufferHeight;
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT lock;
    POINT origin = { 0, 0 };
    DWORD *copy;
    HRESULT hr;

    if (!surface || FAILED(IDirect3DSurface9_GetDesc( surface, &desc )) || desc.Pool != D3DPOOL_SYSTEMMEM)
        return D3DERR_INVALIDCALL;
    if (FAILED(hr = FE9_SCALAR( device->native, FE9_OP_DEV_GET_FRONT_BUFFER_DATA, swapchain, fe9_native_of_surface( surface ) )))
        return hr;
    if (device->fullscreen.on || !ClientToScreen( device->present_window, &origin ) || (!origin.x && !origin.y)) return hr;
    width = min( width, desc.Width );
    height = min( height, desc.Height );
    if (!(copy = malloc( width * height * sizeof(*copy) ))) return E_OUTOFMEMORY;
    if (SUCCEEDED(hr = IDirect3DSurface9_LockRect( surface, &lock, NULL, 0 )))
    {
        for (y = 0; y < height; y++) memcpy( copy + y * width, (char *)lock.pBits + y * lock.Pitch, width * sizeof(*copy) );
        for (y = 0; y < desc.Height; y++) memset( (char *)lock.pBits + y * lock.Pitch, 0, desc.Width * sizeof(*copy) );
        for (y = 0; y < height; y++)
        {
            if ((LONG)y + origin.y < 0 || (LONG)y + origin.y >= (LONG)desc.Height) continue;
            for (x = 0; x < width; x++)
                if ((LONG)x + origin.x >= 0 && (LONG)x + origin.x < (LONG)desc.Width)
                    ((DWORD *)((char *)lock.pBits + (y + origin.y) * lock.Pitch))[x + origin.x] = copy[y * width + x];
        }
        hr = IDirect3DSurface9_UnlockRect( surface );
    }
    free( copy );
    return hr;
}

static HRESULT WINAPI fe9_device_SetCursorProperties( IDirect3DDevice9 *iface, UINT x, UINT y, IDirect3DSurface9 *surface )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    ICONINFO info = { .fIcon = FALSE, .xHotspot = x, .yHotspot = y };
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT lock;
    HCURSOR cursor = NULL;
    DWORD *bits;
    void *mask;
    HRESULT hr;
    UINT row;

    if (!surface) return D3DERR_INVALIDCALL;
    if (FAILED(hr = IDirect3DSurface9_GetDesc( surface, &desc ))) return hr;
    if (desc.Format != D3DFMT_A8R8G8B8 || (desc.Width & (desc.Width - 1)) || (desc.Height & (desc.Height - 1)) ||
        x >= desc.Width || y >= desc.Height)
        return D3DERR_INVALIDCALL;
    bits = malloc( desc.Width * desc.Height * sizeof(*bits) );
    mask = malloc( (desc.Width + 15) / 16 * 2 * desc.Height );
    if (bits && mask && SUCCEEDED(hr = IDirect3DSurface9_LockRect( surface, &lock, NULL, D3DLOCK_READONLY )))
    {
        for (row = 0; row < desc.Height; row++)
            memcpy( bits + row * desc.Width, (char *)lock.pBits + row * lock.Pitch, desc.Width * sizeof(*bits) );
        IDirect3DSurface9_UnlockRect( surface );
        memset( mask, 0xff, (desc.Width + 15) / 16 * 2 * desc.Height );
        info.hbmMask = CreateBitmap( desc.Width, desc.Height, 1, 1, mask );
        info.hbmColor = CreateBitmap( desc.Width, desc.Height, 1, 32, bits );
        cursor = CreateIconIndirect( &info );
        if (info.hbmMask) DeleteObject( info.hbmMask );
        if (info.hbmColor) DeleteObject( info.hbmColor );
        if (!cursor) hr = E_OUTOFMEMORY;
    }
    else if (SUCCEEDED(hr)) hr = E_OUTOFMEMORY;
    free( bits );
    free( mask );
    if (!cursor) return hr;
    if (device->cursor_visible) SetCursor( cursor );
    if (device->cursor) DestroyCursor( device->cursor );
    device->cursor = cursor;
    return D3D_OK;
}

static void WINAPI fe9_device_SetCursorPosition( IDirect3DDevice9 *iface, int x, int y, DWORD flags )
{
    FE9_GUARD;
    POINT pos;

    (void)flags;
    if (impl_from_IDirect3DDevice9( iface )->cursor && (!GetCursorPos( &pos ) || pos.x != x || pos.y != y)) SetCursorPos( x, y );
}

static BOOL WINAPI fe9_device_ShowCursor( IDirect3DDevice9 *iface, BOOL show )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );
    BOOL visible = device->cursor_visible;

    if (!device->cursor) return visible;
    device->cursor_visible = !!show;
    if (visible != device->cursor_visible) SetCursor( show ? device->cursor : NULL );
    return visible;
}

static inline struct fe9_device *impl_from_IDirect3DSwapChain9( IDirect3DSwapChain9 *iface )
{
    return CONTAINING_RECORD( (IDirect3DSwapChain9Ex *)iface, struct fe9_device, swapchain_iface );
}

static HRESULT WINAPI fe9_swapchain_QueryInterface( IDirect3DSwapChain9 *iface, REFIID riid, void **out )
{
    if (!out) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IDirect3DSwapChain9 ) || IsEqualGUID( riid, &IID_IUnknown ) ||
        (IsEqualGUID( riid, &IID_IDirect3DSwapChain9Ex ) && impl_from_IDirect3DSwapChain9( iface )->extended))
    {
        IDirect3DSwapChain9_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3DSwapChain9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI fe9_swapchain_AddRef( IDirect3DSwapChain9 *iface )
{
    struct fe9_device *device = impl_from_IDirect3DSwapChain9( iface );
    ULONG refcount = InterlockedIncrement( &device->swapchain_refcount );

    if (refcount == 1) IDirect3DDevice9_AddRef( fe9_device_iface( device ) );
    return refcount;
}

static ULONG WINAPI fe9_swapchain_Release( IDirect3DSwapChain9 *iface )
{
    struct fe9_device *device = impl_from_IDirect3DSwapChain9( iface );
    LONG refcount = device->swapchain_refcount;

    if (!refcount) return 0;
    if (!(refcount = InterlockedDecrement( &device->swapchain_refcount ))) IDirect3DDevice9_Release( fe9_device_iface( device ) );
    return refcount;
}

static HRESULT WINAPI fe9_swapchain_Present( IDirect3DSwapChain9 *iface, const RECT *src, const RECT *dst,
        HWND window, const RGNDATA *dirty, DWORD flags )
{
    (void)flags;
    return IDirect3DDevice9_Present( fe9_device_iface( impl_from_IDirect3DSwapChain9( iface ) ), src, dst, window, dirty );
}

static HRESULT WINAPI fe9_swapchain_GetFrontBufferData( IDirect3DSwapChain9 *iface, IDirect3DSurface9 *surface )
{
    FE9_GUARD;
    return IDirect3DDevice9_GetFrontBufferData( fe9_device_iface( impl_from_IDirect3DSwapChain9( iface ) ), 0, surface );
}

static HRESULT WINAPI fe9_swapchain_GetBackBuffer( IDirect3DSwapChain9 *iface, UINT index,
        D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **out )
{
    FE9_GUARD;
    return IDirect3DDevice9_GetBackBuffer( fe9_device_iface( impl_from_IDirect3DSwapChain9( iface ) ), 0, index, type, out );
}

static HRESULT WINAPI fe9_swapchain_GetRasterStatus( IDirect3DSwapChain9 *iface, D3DRASTER_STATUS *status )
{
    return IDirect3DDevice9_GetRasterStatus( fe9_device_iface( impl_from_IDirect3DSwapChain9( iface ) ), 0, status );
}

static HRESULT WINAPI fe9_swapchain_GetDisplayMode( IDirect3DSwapChain9 *iface, D3DDISPLAYMODE *mode )
{
    FE9_GUARD;
    return IDirect3DDevice9_GetDisplayMode( fe9_device_iface( impl_from_IDirect3DSwapChain9( iface ) ), 0, mode );
}

static HRESULT WINAPI fe9_swapchain_GetDevice( IDirect3DSwapChain9 *iface, IDirect3DDevice9 **out )
{
    struct fe9_device *device = impl_from_IDirect3DSwapChain9( iface );

    if (!out) return D3DERR_INVALIDCALL;
    *out = fe9_device_iface( device );
    IDirect3DDevice9_AddRef( *out );
    return D3D_OK;
}

static HRESULT WINAPI fe9_swapchain_GetPresentParameters( IDirect3DSwapChain9 *iface, D3DPRESENT_PARAMETERS *pp )
{
    FE9_GUARD;
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = impl_from_IDirect3DSwapChain9( iface )->pp;
    return D3D_OK;
}

static HRESULT WINAPI fe9_swapchain_GetLastPresentCount( IDirect3DSwapChain9Ex *iface, UINT *count )
{
    FE9_GUARD;
    if (!count) return D3DERR_INVALIDCALL;
    *count = impl_from_IDirect3DSwapChain9( (IDirect3DSwapChain9 *)iface )->present_count;
    return D3D_OK;
}

static HRESULT WINAPI fe9_swapchain_GetPresentStats( IDirect3DSwapChain9Ex *iface, D3DPRESENTSTATS *stats )
{
    FE9_GUARD;
    (void)iface; (void)stats;
    fe9_unimplemented( "swapchain_GetPresentStats (when a frame reached the display is not known)" );
    return E_NOTIMPL;
}

static HRESULT WINAPI fe9_swapchain_GetDisplayModeEx( IDirect3DSwapChain9Ex *iface, D3DDISPLAYMODEEX *mode,
                                                      D3DDISPLAYROTATION *rotation )
{
    FE9_GUARD;
    return IDirect3DDevice9Ex_GetDisplayModeEx( &impl_from_IDirect3DSwapChain9( (IDirect3DSwapChain9 *)iface )->IDirect3DDevice9_iface,
                                                0, mode, rotation );
}

static const struct
{
    IDirect3DSwapChain9Vtbl base;
    HRESULT (WINAPI *GetLastPresentCount)( IDirect3DSwapChain9Ex *, UINT * );
    HRESULT (WINAPI *GetPresentStats)( IDirect3DSwapChain9Ex *, D3DPRESENTSTATS * );
    HRESULT (WINAPI *GetDisplayModeEx)( IDirect3DSwapChain9Ex *, D3DDISPLAYMODEEX *, D3DDISPLAYROTATION * );
} fe9_swapchain_vtbl =
{
    {
        fe9_swapchain_QueryInterface,
        fe9_swapchain_AddRef,
        fe9_swapchain_Release,
        fe9_swapchain_Present,
        fe9_swapchain_GetFrontBufferData,
        fe9_swapchain_GetBackBuffer,
        fe9_swapchain_GetRasterStatus,
        fe9_swapchain_GetDisplayMode,
        fe9_swapchain_GetDevice,
        fe9_swapchain_GetPresentParameters,
    },
    fe9_swapchain_GetLastPresentCount,
    fe9_swapchain_GetPresentStats,
    fe9_swapchain_GetDisplayModeEx,
};
C_ASSERT( sizeof(fe9_swapchain_vtbl) == sizeof(IDirect3DSwapChain9ExVtbl) );

static HRESULT WINAPI fe9_device_GetSwapChain( IDirect3DDevice9 *iface, UINT index, IDirect3DSwapChain9 **out )
{
    FE9_GUARD;
    struct fe9_device *device = impl_from_IDirect3DDevice9( iface );

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (index != 0) return D3DERR_INVALIDCALL;
    *out = (IDirect3DSwapChain9 *)&device->swapchain_iface;
    IDirect3DSwapChain9_AddRef( *out );
    return D3D_OK;
}

static UINT WINAPI fe9_device_GetNumberOfSwapChains( IDirect3DDevice9 *iface )
{
    FE9_GUARD;
    (void)iface;
    return 1;
}

static UINT WINAPI fe9_device_GetAvailableTextureMem( IDirect3DDevice9 *iface )
{
    FE9_GUARD;
    uint64_t ret = 0;

    FE9_SCALAR_RET0( impl_from_IDirect3DDevice9( iface )->native,
                     FE9_OP_DEV_GET_AVAILABLE_TEX_MEM, &ret );
    return (UINT)ret;
}

static HRESULT WINAPI fe9_device_EvictManagedResources( IDirect3DDevice9 *iface )
{
    FE9_GUARD;
    (void)iface;
    return D3D_OK;
}

static BOOL WINAPI fe9_device_GetSoftwareVertexProcessing( IDirect3DDevice9 *iface )
{
    FE9_GUARD;
    uint64_t ret = 0;

    FE9_SCALAR_RET0( impl_from_IDirect3DDevice9( iface )->native,
                     FE9_OP_DEV_GET_SOFTWARE_VP, &ret );
    return ret ? TRUE : FALSE;
}

static HRESULT WINAPI fe9_device_SetConvolutionMonoKernel( IDirect3DDevice9Ex *iface, UINT width, UINT height,
                                                           float *rows, float *columns )
{
    FE9_GUARD;
    (void)iface; (void)width; (void)height; (void)rows; (void)columns;
    fe9_unimplemented( "device_SetConvolutionMonoKernel (D3DTEXF_CONVOLUTIONMONO is not offered)" );
    return D3DERR_INVALIDCALL;
}

static HRESULT WINAPI fe9_device_ComposeRects( IDirect3DDevice9Ex *iface, IDirect3DSurface9 *src, IDirect3DSurface9 *dst,
                                               IDirect3DVertexBuffer9 *src_descs, UINT count, IDirect3DVertexBuffer9 *dst_descs,
                                               D3DCOMPOSERECTSOP operation, INT x, INT y )
{
    FE9_GUARD;
    (void)iface; (void)src; (void)dst; (void)src_descs; (void)count; (void)dst_descs; (void)operation; (void)x; (void)y;
    fe9_unimplemented( "device_ComposeRects (one-bit glyph composition, D3DFMT_A1 is not offered)" );
    return D3DERR_INVALIDCALL;
}

static HRESULT WINAPI fe9_device_PresentEx( IDirect3DDevice9Ex *iface, const RECT *src, const RECT *dst, HWND window,
                                            const RGNDATA *dirty, DWORD flags )
{
    (void)flags;
    return fe9_device_Present( (IDirect3DDevice9 *)iface, src, dst, window, dirty );
}

static HRESULT WINAPI fe9_device_GetGPUThreadPriority( IDirect3DDevice9Ex *iface, INT *priority )
{
    FE9_GUARD;
    if (!priority) return D3DERR_INVALIDCALL;
    *priority = impl_from_IDirect3DDevice9Ex( iface )->gpu_priority;
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_SetGPUThreadPriority( IDirect3DDevice9Ex *iface, INT priority )
{
    FE9_GUARD;
    if (priority < -7 || priority > 7) return D3DERR_INVALIDCALL;
    impl_from_IDirect3DDevice9Ex( iface )->gpu_priority = priority;
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_WaitForVBlank( IDirect3DDevice9Ex *iface, UINT swapchain )
{
    D3DRASTER_STATUS status;
    LONGLONG rest, frequency;

    (void)iface;
    if (swapchain || !fe9_raster( &status, &rest, &frequency )) return D3DERR_INVALIDCALL;
    Sleep( rest * 1000 / frequency + 1 );
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_CheckResourceResidency( IDirect3DDevice9Ex *iface, IDirect3DResource9 **resources, UINT32 count )
{
    FE9_GUARD;
    (void)iface;
    return count && !resources ? D3DERR_INVALIDCALL : S_OK;
}

static HRESULT WINAPI fe9_device_SetMaximumFrameLatency( IDirect3DDevice9Ex *iface, UINT latency )
{
    FE9_GUARD;
    if (latency > 30) return D3DERR_INVALIDCALL;
    impl_from_IDirect3DDevice9Ex( iface )->frame_latency = latency ? latency : 3;
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_GetMaximumFrameLatency( IDirect3DDevice9Ex *iface, UINT *latency )
{
    FE9_GUARD;
    if (!latency) return D3DERR_INVALIDCALL;
    *latency = impl_from_IDirect3DDevice9Ex( iface )->frame_latency;
    return D3D_OK;
}

static HRESULT WINAPI fe9_device_CheckDeviceState( IDirect3DDevice9Ex *iface, HWND window )
{
    if (!window) window = impl_from_IDirect3DDevice9Ex( iface )->present_window;
    return window && IsIconic( window ) ? S_PRESENT_OCCLUDED : D3D_OK;
}

static HRESULT fe9_check_usage( DWORD usage )
{
    if (!usage) return D3D_OK;
    if (usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) return D3DERR_INVALIDCALL;
    fe9_unimplemented( "a surface with restricted content (D3DUSAGE_RESTRICTED_CONTENT and its like)" );
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI fe9_device_CreateRenderTargetEx( IDirect3DDevice9Ex *iface, UINT width, UINT height, D3DFORMAT format,
                                                       D3DMULTISAMPLE_TYPE ms, DWORD quality, BOOL lockable,
                                                       IDirect3DSurface9 **out, HANDLE *shared, DWORD usage )
{
    FE9_GUARD;
    HRESULT hr = fe9_check_usage( usage );
    return FAILED(hr) ? hr : IDirect3DDevice9Ex_CreateRenderTarget( iface, width, height, format, ms, quality, lockable, out, shared );
}

static HRESULT WINAPI fe9_device_CreateOffscreenPlainSurfaceEx( IDirect3DDevice9Ex *iface, UINT width, UINT height,
                                                                D3DFORMAT format, D3DPOOL pool, IDirect3DSurface9 **out,
                                                                HANDLE *shared, DWORD usage )
{
    FE9_GUARD;
    HRESULT hr = fe9_check_usage( usage );
    return FAILED(hr) ? hr : IDirect3DDevice9Ex_CreateOffscreenPlainSurface( iface, width, height, format, pool, out, shared );
}

static HRESULT WINAPI fe9_device_CreateDepthStencilSurfaceEx( IDirect3DDevice9Ex *iface, UINT width, UINT height, D3DFORMAT format,
                                                              D3DMULTISAMPLE_TYPE ms, DWORD quality, BOOL discard,
                                                              IDirect3DSurface9 **out, HANDLE *shared, DWORD usage )
{
    FE9_GUARD;
    HRESULT hr = fe9_check_usage( usage );
    return FAILED(hr) ? hr : IDirect3DDevice9Ex_CreateDepthStencilSurface( iface, width, height, format, ms, quality, discard,
                                                                          out, shared );
}

static HRESULT WINAPI fe9_device_ResetEx( IDirect3DDevice9Ex *iface, D3DPRESENT_PARAMETERS *pp, D3DDISPLAYMODEEX *mode )
{
    if (!pp || !pp->Windowed == !mode) return D3DERR_INVALIDCALL;
    return fe9_reset( impl_from_IDirect3DDevice9Ex( iface ), pp, mode );
}

static void fe9_fill_mode_ex( const D3DDISPLAYMODE *mode, D3DDISPLAYMODEEX *out, D3DDISPLAYROTATION *rotation )
{
    if (out)
    {
        out->Size             = sizeof(*out);
        out->Width            = mode->Width;
        out->Height           = mode->Height;
        out->RefreshRate      = mode->RefreshRate;
        out->Format           = mode->Format;
        out->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
    }
    if (rotation) *rotation = D3DDISPLAYROTATION_IDENTITY;
}

static HRESULT WINAPI fe9_device_GetDisplayModeEx( IDirect3DDevice9Ex *iface, UINT swapchain, D3DDISPLAYMODEEX *mode,
                                                   D3DDISPLAYROTATION *rotation )
{
    FE9_GUARD;
    D3DDISPLAYMODE plain;
    HRESULT hr;

    if (mode && mode->Size != sizeof(*mode)) return D3DERR_INVALIDCALL;
    if (FAILED(hr = fe9_device_GetDisplayMode( (IDirect3DDevice9 *)iface, swapchain, &plain ))) return hr;
    fe9_fill_mode_ex( &plain, mode, rotation );
    return D3D_OK;
}

static const struct
{
    IDirect3DDevice9Vtbl base;
    HRESULT (WINAPI *SetConvolutionMonoKernel)( IDirect3DDevice9Ex *, UINT, UINT, float *, float * );
    HRESULT (WINAPI *ComposeRects)( IDirect3DDevice9Ex *, IDirect3DSurface9 *, IDirect3DSurface9 *, IDirect3DVertexBuffer9 *, UINT,
                                     IDirect3DVertexBuffer9 *, D3DCOMPOSERECTSOP, INT, INT );
    HRESULT (WINAPI *PresentEx)( IDirect3DDevice9Ex *, const RECT *, const RECT *, HWND, const RGNDATA *, DWORD );
    HRESULT (WINAPI *GetGPUThreadPriority)( IDirect3DDevice9Ex *, INT * );
    HRESULT (WINAPI *SetGPUThreadPriority)( IDirect3DDevice9Ex *, INT );
    HRESULT (WINAPI *WaitForVBlank)( IDirect3DDevice9Ex *, UINT );
    HRESULT (WINAPI *CheckResourceResidency)( IDirect3DDevice9Ex *, IDirect3DResource9 **, UINT32 );
    HRESULT (WINAPI *SetMaximumFrameLatency)( IDirect3DDevice9Ex *, UINT );
    HRESULT (WINAPI *GetMaximumFrameLatency)( IDirect3DDevice9Ex *, UINT * );
    HRESULT (WINAPI *CheckDeviceState)( IDirect3DDevice9Ex *, HWND );
    HRESULT (WINAPI *CreateRenderTargetEx)( IDirect3DDevice9Ex *, UINT, UINT, D3DFORMAT, D3DMULTISAMPLE_TYPE, DWORD, BOOL,
                                             IDirect3DSurface9 **, HANDLE *, DWORD );
    HRESULT (WINAPI *CreateOffscreenPlainSurfaceEx)( IDirect3DDevice9Ex *, UINT, UINT, D3DFORMAT, D3DPOOL, IDirect3DSurface9 **,
                                                      HANDLE *, DWORD );
    HRESULT (WINAPI *CreateDepthStencilSurfaceEx)( IDirect3DDevice9Ex *, UINT, UINT, D3DFORMAT, D3DMULTISAMPLE_TYPE, DWORD, BOOL,
                                                    IDirect3DSurface9 **, HANDLE *, DWORD );
    HRESULT (WINAPI *ResetEx)( IDirect3DDevice9Ex *, D3DPRESENT_PARAMETERS *, D3DDISPLAYMODEEX * );
    HRESULT (WINAPI *GetDisplayModeEx)( IDirect3DDevice9Ex *, UINT, D3DDISPLAYMODEEX *, D3DDISPLAYROTATION * );
} fe9_device_vtbl =
{
    {
        fe9_device_QueryInterface,
        fe9_device_AddRef,
        fe9_device_Release,
        fe9_device_TestCooperativeLevel,
        fe9_device_GetAvailableTextureMem,
        fe9_device_EvictManagedResources,
        fe9_device_GetDirect3D,
        fe9_device_GetDeviceCaps,
        fe9_device_GetDisplayMode,
        fe9_device_GetCreationParameters,
        fe9_device_SetCursorProperties,
        fe9_device_SetCursorPosition,
        fe9_device_ShowCursor,
        fe9_device_CreateAdditionalSwapChain,
        fe9_device_GetSwapChain,
        fe9_device_GetNumberOfSwapChains,
        fe9_device_Reset,
        fe9_device_Present,
        fe9_device_GetBackBuffer,
        fe9_device_GetRasterStatus,
        fe9_device_SetDialogBoxMode,
        fe9_device_SetGammaRamp,
        fe9_device_GetGammaRamp,
        fe9_device_CreateTexture,
        fe9_device_CreateVolumeTexture,
        fe9_device_CreateCubeTexture,
        fe9_device_CreateVertexBuffer,
        fe9_device_CreateIndexBuffer,
        fe9_device_CreateRenderTarget,
        fe9_device_CreateDepthStencilSurface,
        fe9_device_UpdateSurface,
        fe9_device_UpdateTexture,
        fe9_device_GetRenderTargetData,
        fe9_device_GetFrontBufferData,
        fe9_device_StretchRect,
        fe9_device_ColorFill,
        fe9_device_CreateOffscreenPlainSurface,
        fe9_device_SetRenderTarget,
        fe9_device_GetRenderTarget,
        fe9_device_SetDepthStencilSurface,
        fe9_device_GetDepthStencilSurface,
        fe9_device_BeginScene,
        fe9_device_EndScene,
        fe9_device_Clear,
        fe9_device_SetTransform,
        fe9_device_GetTransform,
        fe9_device_MultiplyTransform,
        fe9_device_SetViewport,
        fe9_device_GetViewport,
        fe9_device_SetMaterial,
        fe9_device_GetMaterial,
        fe9_device_SetLight,
        fe9_device_GetLight,
        fe9_device_LightEnable,
        fe9_device_GetLightEnable,
        fe9_device_SetClipPlane,
        fe9_device_GetClipPlane,
        fe9_device_SetRenderState,
        fe9_device_GetRenderState,
        fe9_device_CreateStateBlock,
        fe9_device_BeginStateBlock,
        fe9_device_EndStateBlock,
        fe9_device_SetClipStatus,
        fe9_device_GetClipStatus,
        fe9_device_GetTexture,
        fe9_device_SetTexture,
        fe9_device_GetTextureStageState,
        fe9_device_SetTextureStageState,
        fe9_device_GetSamplerState,
        fe9_device_SetSamplerState,
        fe9_device_ValidateDevice,
        fe9_device_SetPaletteEntries,
        fe9_device_GetPaletteEntries,
        fe9_device_SetCurrentTexturePalette,
        fe9_device_GetCurrentTexturePalette,
        fe9_device_SetScissorRect,
        fe9_device_GetScissorRect,
        fe9_device_SetSoftwareVertexProcessing,
        fe9_device_GetSoftwareVertexProcessing,
        fe9_device_SetNPatchMode,
        fe9_device_GetNPatchMode,
        fe9_device_DrawPrimitive,
        fe9_device_DrawIndexedPrimitive,
        fe9_device_DrawPrimitiveUP,
        fe9_device_DrawIndexedPrimitiveUP,
        fe9_device_ProcessVertices,
        fe9_device_CreateVertexDeclaration,
        fe9_device_SetVertexDeclaration,
        fe9_device_GetVertexDeclaration,
        fe9_device_SetFVF,
        fe9_device_GetFVF,
        fe9_device_CreateVertexShader,
        fe9_device_SetVertexShader,
        fe9_device_GetVertexShader,
        fe9_device_SetVertexShaderConstantF,
        fe9_device_GetVertexShaderConstantF,
        fe9_device_SetVertexShaderConstantI,
        fe9_device_GetVertexShaderConstantI,
        fe9_device_SetVertexShaderConstantB,
        fe9_device_GetVertexShaderConstantB,
        fe9_device_SetStreamSource,
        fe9_device_GetStreamSource,
        fe9_device_SetStreamSourceFreq,
        fe9_device_GetStreamSourceFreq,
        fe9_device_SetIndices,
        fe9_device_GetIndices,
        fe9_device_CreatePixelShader,
        fe9_device_SetPixelShader,
        fe9_device_GetPixelShader,
        fe9_device_SetPixelShaderConstantF,
        fe9_device_GetPixelShaderConstantF,
        fe9_device_SetPixelShaderConstantI,
        fe9_device_GetPixelShaderConstantI,
        fe9_device_SetPixelShaderConstantB,
        fe9_device_GetPixelShaderConstantB,
        fe9_device_DrawRectPatch,
        fe9_device_DrawTriPatch,
        fe9_device_DeletePatch,
        fe9_device_CreateQuery,
    },
    fe9_device_SetConvolutionMonoKernel,
    fe9_device_ComposeRects,
    fe9_device_PresentEx,
    fe9_device_GetGPUThreadPriority,
    fe9_device_SetGPUThreadPriority,
    fe9_device_WaitForVBlank,
    fe9_device_CheckResourceResidency,
    fe9_device_SetMaximumFrameLatency,
    fe9_device_GetMaximumFrameLatency,
    fe9_device_CheckDeviceState,
    fe9_device_CreateRenderTargetEx,
    fe9_device_CreateOffscreenPlainSurfaceEx,
    fe9_device_CreateDepthStencilSurfaceEx,
    fe9_device_ResetEx,
    fe9_device_GetDisplayModeEx,
};
C_ASSERT( sizeof(fe9_device_vtbl) == sizeof(IDirect3DDevice9ExVtbl) );

static HRESULT WINAPI fe9_d3d9_QueryInterface( IDirect3D9 *iface, REFIID riid, void **out )
{
    if (IsEqualGUID( riid, &IID_IDirect3D9 ) || IsEqualGUID( riid, &IID_IUnknown ) ||
        (IsEqualGUID( riid, &IID_IDirect3D9Ex ) && impl_from_IDirect3D9( iface )->extended))
    {
        IDirect3D9_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3D9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI fe9_d3d9_AddRef( IDirect3D9 *iface )
{
    return InterlockedIncrement( &impl_from_IDirect3D9( iface )->refcount );
}

static ULONG WINAPI fe9_d3d9_Release( IDirect3D9 *iface )
{
    struct fe9_d3d9 *d3d9 = impl_from_IDirect3D9( iface );
    ULONG refcount = InterlockedDecrement( &d3d9->refcount );

    if (!refcount)
    {
        struct fe9_release_params params = { .handle = d3d9->native };
        FE9_CALL( release, &params );
        free( d3d9 );
    }
    return refcount;
}

static void fe9_fill_desktop_mode( struct fe9_display_mode_params *params )
{
    DEVMODEW dm;

    memset( &dm, 0, sizeof(dm) );
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW( NULL, ENUM_CURRENT_SETTINGS, &dm ) && dm.dmPelsWidth && dm.dmPelsHeight)
    {
        params->desktop_width   = dm.dmPelsWidth;
        params->desktop_height  = dm.dmPelsHeight;
        params->desktop_refresh = dm.dmDisplayFrequency;
    }
    else fe9_unimplemented( "display mode: EnumDisplaySettingsW gave no current mode "
                            "(the front end keeps its own value)" );
}

static void fe9_sync_display_mode( struct fe9_d3d9 *d3d9 )
{
    struct fe9_display_mode_params params = { .d3d9 = d3d9->native, .adapter = 0 };

    fe9_fill_desktop_mode( &params );
    FE9_CALL( get_adapter_display_mode, &params );
}

static HRESULT WINAPI fe9_d3d9_GetAdapterDisplayMode( IDirect3D9 *iface, UINT adapter,
                                                      D3DDISPLAYMODE *mode )
{
    struct fe9_d3d9 *d3d9 = impl_from_IDirect3D9( iface );
    struct fe9_display_mode_params params = { .d3d9 = d3d9->native, .adapter = adapter };

    if (!mode) return D3DERR_INVALIDCALL;
    fe9_fill_desktop_mode( &params );
    FE9_CALL( get_adapter_display_mode, &params );
    mode->Width = params.width;
    mode->Height = params.height;
    mode->RefreshRate = params.refresh_rate;
    mode->Format = params.format;
    return params.hr;
}

static UINT WINAPI fe9_d3d9_GetAdapterCount( IDirect3D9 *iface )
{
    (void)iface;
    return 1;
}

static HRESULT fe9_create_device( struct fe9_d3d9 *d3d9, UINT adapter, D3DDEVTYPE device_type,
                                  HWND focus_window, DWORD behavior_flags, D3DPRESENT_PARAMETERS *pp,
                                  const D3DDISPLAYMODEEX *display, IDirect3DDevice9 **out )
{
    HWND window = pp && pp->hDeviceWindow ? pp->hDeviceWindow : focus_window;
    struct fe9_fullscreen fullscreen = { 0 };
    struct fe9_create_device_params params;
    struct fe9_device *device;
    HRESULT hr;

    if (!pp || !out) return D3DERR_INVALIDCALL;
    *out = NULL;

    if (adapter || !fe9_check_present_parameters( pp, d3d9->extended )) return D3DERR_INVALIDCALL;
    if (!pp->Windowed && FAILED(hr = fe9_fullscreen_enter( &fullscreen, window, focus_window, behavior_flags, pp, display )))
        return hr;

    memset( &params, 0, sizeof(params) );
    params.d3d9 = d3d9->native;
    params.adapter = adapter;
    params.device_type = device_type;
    params.behavior_flags = behavior_flags;
    fe9_target_size( &fullscreen, window, &params.client_width, &params.client_height );
    params.back_buffer_width = pp->BackBufferWidth ? pp->BackBufferWidth : params.client_width;
    params.back_buffer_height = pp->BackBufferHeight ? pp->BackBufferHeight : params.client_height;
    params.back_buffer_format = pp->BackBufferFormat;
    params.back_buffer_count = pp->BackBufferCount;
    params.swap_effect = fe9_swap_effect( pp->SwapEffect );
    params.windowed = 1;
    fe9_sync_display_mode( d3d9 );
    params.enable_auto_depth = pp->EnableAutoDepthStencil;
    params.auto_depth_format = pp->AutoDepthStencilFormat;
    params.presentation_interval = pp->PresentationInterval;
    params.multisample_type = pp->MultiSampleType;
    params.multisample_quality = pp->MultiSampleQuality;
    params.present_flags = pp->Flags;
    params.hwnd = (UINT64)(ULONG_PTR)window;
    params.root_hwnd = (UINT64)(ULONG_PTR)(window ? GetAncestor( window, GA_ROOT ) : NULL);
    params.pid = GetCurrentProcessId();
    params.owner_abi = FE9_DEVICE_OWNER_ABI;

    FE9_CALL( create_device, &params );
    if (params.hr || !params.device)
    {
        ERR( "iGameCX d3d9 thin proxy: CreateDevice failed hr=%#x %s\n",
             params.hr, params.err[0] ? params.err : "" );
        fe9_fullscreen_leave( &fullscreen );
        return params.hr ? (HRESULT)params.hr : D3DERR_INVALIDCALL;
    }

    if (!(device = calloc( 1, sizeof(*device) )))
    {
        struct fe9_release_params rel = { .handle = params.device };
        FE9_CALL( release, &rel );
        fe9_fullscreen_leave( &fullscreen );
        return E_OUTOFMEMORY;
    }
    device->fullscreen = fullscreen;
    device->IDirect3DDevice9_iface.lpVtbl = (const IDirect3DDevice9ExVtbl *)&fe9_device_vtbl;
    device->swapchain_iface.lpVtbl = (const IDirect3DSwapChain9ExVtbl *)&fe9_swapchain_vtbl;
    device->extended = d3d9->extended;
    device->frame_latency = 3;
    device->clip_status.ClipIntersection = ~0u;
    device->refcount = 1;
    device->native = params.device;
    device->parent = d3d9;
    device->creation.AdapterOrdinal = adapter;
    device->creation.DeviceType     = device_type;
    device->creation.hFocusWindow   = focus_window;
    device->creation.BehaviorFlags  = behavior_flags;
    device->present_window          = window;
    device->picture_width           = params.client_width;
    device->picture_height          = params.client_height;
    if (behavior_flags & D3DCREATE_MULTITHREADED) fe9_multithreaded = TRUE;
    fe9_quick_update( device );
    IDirect3D9_AddRef( fe9_d3d9_iface( d3d9 ) );

    pp->BackBufferWidth = params.got_width;
    pp->BackBufferHeight = params.got_height;
    device->pp = *pp;
    fe9_complete_present_parameters( device, pp );

    *out = fe9_device_iface( device );
    TRACE( "created thin d3d9 device %p (native %#llx) %ux%u\n",
           device, (unsigned long long)params.device, params.got_width, params.got_height );
    return D3D_OK;
}

static HRESULT WINAPI fe9_d3d9_CreateDevice( IDirect3D9 *iface, UINT adapter, D3DDEVTYPE device_type,
                                             HWND focus_window, DWORD behavior_flags,
                                             D3DPRESENT_PARAMETERS *pp, IDirect3DDevice9 **out )
{
    return fe9_create_device( impl_from_IDirect3D9( iface ), adapter, device_type, focus_window, behavior_flags,
                              pp, NULL, out );
}

S( d3d9_RegisterSoftwareDevice, HRESULT, ( IDirect3D9 *iface, void *a ), (void)a )

static HRESULT WINAPI fe9_d3d9_GetAdapterIdentifier( IDirect3D9 *iface, UINT adapter, DWORD flags,
                                                     D3DADAPTER_IDENTIFIER9 *identifier )
{
    struct fe9_adapter_id w;
    HRESULT hr;

    if (!identifier) return D3DERR_INVALIDCALL;
    hr = fe9_invoke( impl_from_IDirect3D9( iface )->native, FE9_OP_D3D9_GET_ADAPTER_IDENTIFIER,
                     FE9_ARGS( adapter, flags ), 2, NULL, 0, &w, sizeof(w), NULL );
    if (FAILED(hr)) return hr;

    memset( identifier, 0, sizeof(*identifier) );
    identifier->DriverVersion.QuadPart = (LONGLONG)w.driver_version;
    identifier->VendorId   = w.vendor_id;
    identifier->DeviceId   = w.device_id;
    identifier->SubSysId   = w.subsys_id;
    identifier->Revision   = w.revision;
    identifier->WHQLLevel  = w.whql_level;
    memcpy( &identifier->DeviceIdentifier, w.device_identifier, sizeof(w.device_identifier) );
    memcpy( identifier->Driver, w.driver, sizeof(identifier->Driver) );
    memcpy( identifier->Description, w.description, sizeof(identifier->Description) );
    memcpy( identifier->DeviceName, w.device_name, sizeof(identifier->DeviceName) );
    identifier->Driver[sizeof(identifier->Driver) - 1] = 0;
    identifier->Description[sizeof(identifier->Description) - 1] = 0;
    identifier->DeviceName[sizeof(identifier->DeviceName) - 1] = 0;
    return hr;
}

static UINT fe9_find_mode( D3DFORMAT format, UINT index, D3DDISPLAYMODE *out )
{
    DEVMODEW dm = { .dmSize = sizeof(dm) };
    D3DDISPLAYMODE seen[64];
    UINT count = 0, i, n;

    if (format != D3DFMT_X8R8G8B8 && format != D3DFMT_R5G6B5) return 0;
    for (n = 0; count < ARRAY_SIZE(seen) && EnumDisplaySettingsW( NULL, n, &dm ); n++)
    {
        if (dm.dmBitsPerPel != 32) continue;
        for (i = 0; i < count; i++)
            if (seen[i].Width == dm.dmPelsWidth && seen[i].Height == dm.dmPelsHeight &&
                seen[i].RefreshRate == dm.dmDisplayFrequency) break;
        if (i < count) continue;
        seen[count].Width       = dm.dmPelsWidth;
        seen[count].Height      = dm.dmPelsHeight;
        seen[count].RefreshRate = dm.dmDisplayFrequency;
        seen[count].Format      = format;
        if (count++ == index && out)
        {
            *out = seen[index];
            break;
        }
    }
    return count;
}

static HRESULT WINAPI fe9_d3d9_EnumAdapterModes( IDirect3D9 *iface, UINT adapter, D3DFORMAT format,
                                                 UINT mode, D3DDISPLAYMODE *out )
{
    (void)iface;
    if (!out || adapter) return D3DERR_INVALIDCALL;
    return fe9_find_mode( format, mode, out ) > mode ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI fe9_d3d9_CheckDeviceType( IDirect3D9 *iface, UINT adapter, D3DDEVTYPE type,
                                                D3DFORMAT display_format, D3DFORMAT bb_format,
                                                BOOL windowed )
{
    return FE9_SCALAR( impl_from_IDirect3D9( iface )->native, FE9_OP_D3D9_CHECK_DEVICE_TYPE,
                       adapter, type, display_format, bb_format, windowed ? 1 : 0 );
}

static HRESULT WINAPI fe9_d3d9_CheckDeviceFormat( IDirect3D9 *iface, UINT adapter, D3DDEVTYPE type,
                                                  D3DFORMAT adapter_format, DWORD usage,
                                                  D3DRESOURCETYPE rtype, D3DFORMAT check_format )
{
    HRESULT hr = FE9_SCALAR( impl_from_IDirect3D9( iface )->native, FE9_OP_D3D9_CHECK_DEVICE_FORMAT,
                             adapter, type, adapter_format, usage, rtype, check_format );

    if (FAILED( hr ))
    {
        static uint64_t seen[32];
        static unsigned int seen_count, refused;
        uint64_t key = ((uint64_t)usage << 32) | ((uint64_t)rtype << 16) | (uint32_t)check_format;
        unsigned int i;

        refused++;
        for (i = 0; i < seen_count; i++) if (seen[i] == key) break;
        if (i == seen_count && seen_count < ARRAY_SIZE(seen))
        {
            seen[seen_count++] = key;
            ERR( "iGameCX d3d9 thin proxy: CheckDeviceFormat REFUSED usage=%#lx rtype=%u "
                 "format=%c%c%c%c (%#x) adapter_format=%#x -> hr=%#lx  [%u refusals, %u distinct]\n",
                 (unsigned long)usage, (unsigned)rtype,
                 (char)(check_format & 0xff), (char)((check_format >> 8) & 0xff),
                 (char)((check_format >> 16) & 0xff), (char)((check_format >> 24) & 0xff),
                 (unsigned)check_format, (unsigned)adapter_format,
                 (unsigned long)hr, refused, seen_count );
        }
    }
    return hr;
}

static HRESULT WINAPI fe9_d3d9_CheckDeviceMultiSampleType( IDirect3D9 *iface, UINT adapter,
                                                           D3DDEVTYPE type, D3DFORMAT format,
                                                           BOOL windowed, D3DMULTISAMPLE_TYPE ms,
                                                           DWORD *quality_levels )
{
    uint64_t ret = 0;
    HRESULT hr = FE9_SCALAR_RET( impl_from_IDirect3D9( iface )->native,
                                 FE9_OP_D3D9_CHECK_DEVICE_MULTISAMPLE, &ret,
                                 adapter, type, format, windowed ? 1 : 0, ms );

    if (quality_levels) *quality_levels = (DWORD)ret;
    return hr;
}

static HRESULT WINAPI fe9_d3d9_CheckDepthStencilMatch( IDirect3D9 *iface, UINT adapter,
                                                       D3DDEVTYPE type, D3DFORMAT adapter_format,
                                                       D3DFORMAT rt_format, D3DFORMAT ds_format )
{
    return FE9_SCALAR( impl_from_IDirect3D9( iface )->native, FE9_OP_D3D9_CHECK_DEPTH_STENCIL_MATCH,
                       adapter, type, adapter_format, rt_format, ds_format );
}

static HRESULT WINAPI fe9_d3d9_CheckDeviceFormatConversion( IDirect3D9 *iface, UINT adapter,
                                                            D3DDEVTYPE type, D3DFORMAT src,
                                                            D3DFORMAT dst )
{
    return FE9_SCALAR( impl_from_IDirect3D9( iface )->native,
                       FE9_OP_D3D9_CHECK_DEVICE_FORMAT_CONVERSION, adapter, type, src, dst );
}

static HRESULT WINAPI fe9_d3d9_GetDeviceCaps( IDirect3D9 *iface, UINT adapter, D3DDEVTYPE type,
                                              D3DCAPS9 *caps )
{
    if (!caps) return D3DERR_INVALIDCALL;
    return FE9_GET( impl_from_IDirect3D9( iface )->native, FE9_OP_D3D9_GET_DEVICE_CAPS,
                    caps, adapter, type );
}

static UINT WINAPI fe9_d3d9_GetAdapterModeCount( IDirect3D9 *iface, UINT adapter, D3DFORMAT format )
{
    (void)iface;
    return adapter ? 0 : fe9_find_mode( format, ~0u, NULL );
}

static HMONITOR WINAPI fe9_d3d9_GetAdapterMonitor( IDirect3D9 *iface, UINT adapter )
{
    POINT origin = { 0, 0 };

    (void)iface;
    if (adapter != 0) return NULL;
    return MonitorFromPoint( origin, MONITOR_DEFAULTTOPRIMARY );
}

static BOOL fe9_mode_filter_ok( const D3DDISPLAYMODEFILTER *filter )
{
    return filter && filter->Size == sizeof(*filter);
}

static D3DFORMAT fe9_filter_format( const D3DDISPLAYMODEFILTER *filter )
{
    return filter->ScanLineOrdering == D3DSCANLINEORDERING_INTERLACED ? D3DFMT_UNKNOWN : filter->Format;
}

static UINT WINAPI fe9_d3d9_GetAdapterModeCountEx( IDirect3D9Ex *iface, UINT adapter, const D3DDISPLAYMODEFILTER *filter )
{
    (void)iface;
    return adapter || !fe9_mode_filter_ok( filter ) ? 0 : fe9_find_mode( fe9_filter_format( filter ), ~0u, NULL );
}

static HRESULT WINAPI fe9_d3d9_EnumAdapterModesEx( IDirect3D9Ex *iface, UINT adapter, const D3DDISPLAYMODEFILTER *filter,
                                                   UINT index, D3DDISPLAYMODEEX *mode )
{
    D3DDISPLAYMODE plain;

    (void)iface;
    if (adapter || !fe9_mode_filter_ok( filter ) || !mode || mode->Size != sizeof(*mode) ||
        fe9_find_mode( fe9_filter_format( filter ), index, &plain ) <= index)
        return D3DERR_INVALIDCALL;
    fe9_fill_mode_ex( &plain, mode, NULL );
    return D3D_OK;
}

static HRESULT WINAPI fe9_d3d9_GetAdapterDisplayModeEx( IDirect3D9Ex *iface, UINT adapter, D3DDISPLAYMODEEX *mode,
                                                        D3DDISPLAYROTATION *rotation )
{
    D3DDISPLAYMODE plain;
    HRESULT hr;

    if (mode && mode->Size != sizeof(*mode)) return D3DERR_INVALIDCALL;
    if (FAILED(hr = fe9_d3d9_GetAdapterDisplayMode( (IDirect3D9 *)iface, adapter, &plain ))) return hr;
    fe9_fill_mode_ex( &plain, mode, rotation );
    return D3D_OK;
}

static HRESULT WINAPI fe9_d3d9_CreateDeviceEx( IDirect3D9Ex *iface, UINT adapter, D3DDEVTYPE device_type, HWND focus_window,
                                               DWORD behavior_flags, D3DPRESENT_PARAMETERS *pp, D3DDISPLAYMODEEX *mode,
                                               IDirect3DDevice9Ex **out )
{
    if (pp && pp->Windowed && mode) return D3DERR_INVALIDCALL;
    return fe9_create_device( impl_from_IDirect3D9( (IDirect3D9 *)iface ), adapter, device_type, focus_window, behavior_flags,
                              pp, mode, (IDirect3DDevice9 **)out );
}

static HRESULT WINAPI fe9_d3d9_GetAdapterLUID( IDirect3D9Ex *iface, UINT adapter, LUID *luid )
{
    if (!luid || adapter) return D3DERR_INVALIDCALL;
    return FE9_GET( impl_from_IDirect3D9( (IDirect3D9 *)iface )->native, FE9_OP_D3D9_GET_ADAPTER_LUID, luid, adapter );
}

static const struct
{
    IDirect3D9Vtbl base;
    UINT (WINAPI *GetAdapterModeCountEx)( IDirect3D9Ex *, UINT, const D3DDISPLAYMODEFILTER * );
    HRESULT (WINAPI *EnumAdapterModesEx)( IDirect3D9Ex *, UINT, const D3DDISPLAYMODEFILTER *, UINT, D3DDISPLAYMODEEX * );
    HRESULT (WINAPI *GetAdapterDisplayModeEx)( IDirect3D9Ex *, UINT, D3DDISPLAYMODEEX *, D3DDISPLAYROTATION * );
    HRESULT (WINAPI *CreateDeviceEx)( IDirect3D9Ex *, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS *, D3DDISPLAYMODEEX *,
                                       IDirect3DDevice9Ex ** );
    HRESULT (WINAPI *GetAdapterLUID)( IDirect3D9Ex *, UINT, LUID * );
} fe9_d3d9_vtbl =
{
    {
        fe9_d3d9_QueryInterface,
        fe9_d3d9_AddRef,
        fe9_d3d9_Release,
        fe9_d3d9_RegisterSoftwareDevice,
        fe9_d3d9_GetAdapterCount,
        fe9_d3d9_GetAdapterIdentifier,
        fe9_d3d9_GetAdapterModeCount,
        fe9_d3d9_EnumAdapterModes,
        fe9_d3d9_GetAdapterDisplayMode,
        fe9_d3d9_CheckDeviceType,
        fe9_d3d9_CheckDeviceFormat,
        fe9_d3d9_CheckDeviceMultiSampleType,
        fe9_d3d9_CheckDepthStencilMatch,
        fe9_d3d9_CheckDeviceFormatConversion,
        fe9_d3d9_GetDeviceCaps,
        fe9_d3d9_GetAdapterMonitor,
        fe9_d3d9_CreateDevice,
    },
    fe9_d3d9_GetAdapterModeCountEx,
    fe9_d3d9_EnumAdapterModesEx,
    fe9_d3d9_GetAdapterDisplayModeEx,
    fe9_d3d9_CreateDeviceEx,
    fe9_d3d9_GetAdapterLUID,
};
C_ASSERT( sizeof(fe9_d3d9_vtbl) == sizeof(IDirect3D9ExVtbl) );

static BOOL fe9_backend_selected(void)
{
    static int selected = -1;
    char buf[32];
    DWORD len;

    if (selected >= 0) return selected;
    buf[0] = 0;
    len = GetEnvironmentVariableA( "IGAMECX_D3D9_BACKEND", buf, sizeof(buf) );

    if (!len || len >= sizeof(buf))
        selected = 1;
    else if (!strcmp( buf, "d12mt-thin" ) || !strcmp( buf, "d12mt" ))
        selected = 1;
    else if (!strcmp( buf, "wined3d" ) || !strcmp( buf, "dxvk" ) || !strcmp( buf, "legacy" ))
        selected = 0;
    else
        selected = 0;

    ERR( "iGameCX d3d9 backend gate: IGAMECX_D3D9_BACKEND=\"%s\" (len=%u) -> %s\n",
         buf, (unsigned int)len,
         selected ? (len ? "d12mt-thin (explicit)" : "d12mt-thin (DEFAULT)")
                  : "LEGACY wined3d (opt-out or unknown value)" );
    return selected;
}

BOOL igamecx_d9thin_backend_selected( void )
{
    return fe9_backend_selected();
}

static void d9thin_refused( const char *what )
{
    ERR( "iGameCX d3d9 thin proxy: %s -- Direct3DCreate9 returns NULL rather than "
         "silently running wined3d (rules/dx-backend-policy.md principle 4). "
         "Set IGAMECX_D3D9_BACKEND=wined3d to ask for the legacy path on purpose.\n",
         what );
}

BOOL igamecx_d9thin_try_create( UINT sdk_version, BOOL extended, IDirect3D9Ex **out )
{
    struct fe9_init_params init;
    struct fe9_create_d3d9_params params;
    struct fe9_d3d9 *d3d9;
    static BOOL unix_ready;

    if (!fe9_backend_selected()) return FALSE;

    *out = NULL;

    if (!unix_ready)
    {
        if (__wine_init_unix_call())
        {
            d9thin_refused( "d3d9.so unixlib unavailable" );
            return TRUE;
        }
        memset( &init, 0, sizeof(init) );
        init.magic = FE9_ABI_MAGIC;
        init.abi_version = FE9_ABI_VERSION;
        init.table_count = unix_fe9_funcs_count;
        FE9_CALL( init, &init );
        if (init.hr)
        {
            ERR( "iGameCX d3d9 thin proxy: init failed hr=%#x %s\n",
                 init.hr, init.err[0] ? init.err : "" );
            d9thin_refused( "front-end init failed" );
            return TRUE;
        }
        unix_ready = TRUE;
    }

    memset( &params, 0, sizeof(params) );
    params.sdk_version = sdk_version;
    FE9_CALL( create_d3d9, &params );
    if (params.hr || !params.d3d9)
    {
        ERR( "iGameCX d3d9 thin proxy: Direct3DCreate9 failed hr=%#x\n", params.hr );
        d9thin_refused( "front-end Direct3DCreate9 failed" );
        return TRUE;
    }

    if (!(d3d9 = calloc( 1, sizeof(*d3d9) )))
    {
        struct fe9_release_params rel = { .handle = params.d3d9 };
        FE9_CALL( release, &rel );
        d9thin_refused( "out of memory wrapping the front-end object" );
        return TRUE;
    }
    d3d9->IDirect3D9_iface.lpVtbl = (const IDirect3D9ExVtbl *)&fe9_d3d9_vtbl;
    d3d9->extended = extended;
    d3d9->refcount = 1;
    d3d9->native = params.d3d9;

    ERR( "iGameCX d3d9 thin proxy ACTIVE (IGAMECX_D3D9_BACKEND=d12mt-thin): "
         "D3D9 -> libd12mt9 -> D3D12 -> Metal, no wined3d/Vulkan\n" );
    ERR( "iGameCX d3d9 thin proxy log visibility: ERR=%d FIXME=%d WARN=%d TRACE=%d "
         "(a diagnostic written in a disabled class is not a diagnostic)\n",
         ERR_ON(d3d9) ? 1 : 0, FIXME_ON(d3d9) ? 1 : 0,
         WARN_ON(d3d9) ? 1 : 0, TRACE_ON(d3d9) ? 1 : 0 );
    *out = &d3d9->IDirect3D9_iface;
    return TRUE;
}
