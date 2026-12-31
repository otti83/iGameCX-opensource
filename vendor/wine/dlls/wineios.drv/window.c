#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <dlfcn.h>

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#include <poll.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "ntuser.h"
#include "wine/gdi_driver.h"
#include "wine/server.h"
#include "wine/debug.h"

#include "wine/igx_presentation.h"
#include "igamecx_zone.h"

WINE_DEFAULT_DEBUG_CHANNEL(wineios);

static inline int get_dib_stride( int width, int bpp )
{
    return ((width * bpp + 31) >> 3) & ~3;
}

static inline int get_dib_image_size_local( const BITMAPINFO *info )
{
    return get_dib_stride( info->bmiHeader.biWidth, info->bmiHeader.biBitCount )
         * abs( info->bmiHeader.biHeight );
}

extern void          *igamecx_ios_framebuffer_base;
extern unsigned int   igamecx_ios_framebuffer_width;
extern unsigned int   igamecx_ios_framebuffer_height;
extern unsigned int   igamecx_ios_framebuffer_stride;
extern pthread_mutex_t *igamecx_ios_framebuffer_lock_ptr;
extern int igamecx_ios_framebuffer_begin_write(void);
extern void igamecx_ios_framebuffer_end_write(void);
extern void igamecx_ios_framebuffer_end_write_paint(void);
extern int igamecx_ios_framebuffer_fill(DWORD *fill);

struct ios_win_data
{
    struct ios_win_data *next;
    HWND                 hwnd;
    struct window_rects  rects;
    int                  did_set_foreground;
    int                  did_dump_tree;
    int                  paints;
    int                  visible;
    int                  top_level;
    int                  has_painted_rect;
    RECT                 painted_rect;
    uint32_t             stamp;
};

static struct ios_win_data *g_win_list = NULL;
static pthread_mutex_t      g_win_list_lock = PTHREAD_MUTEX_INITIALIZER;

static struct ios_win_data *find_win_data( HWND hwnd )
{
    struct ios_win_data *d;
    for (d = g_win_list; d; d = d->next) if (d->hwnd == hwnd) return d;
    return NULL;
}

static uint32_t igx_window_stamp( HWND hwnd );

static void win_list_restack( struct ios_win_data *d, HWND insert_after )
{
    struct ios_win_data **pp, *after;
    uint32_t stamp;

    for (pp = &g_win_list; *pp; pp = &(*pp)->next)
        if (*pp == d) { *pp = d->next; break; }
    d->next = NULL;

    if (insert_after == (HWND)1 )
    {
        for (pp = &g_win_list; *pp; pp = &(*pp)->next) {}
        *pp = d;
        d->stamp = 0;
        return;
    }
    if (insert_after && insert_after != (HWND)-1 &&
        insert_after != (HWND)-2 &&
        (after = find_win_data( insert_after )))
    {
        d->next = after->next;
        after->next = d;
        d->stamp = after->stamp;
        return;
    }
    if (insert_after && insert_after != (HWND)-1 && insert_after != (HWND)-2 && (stamp = igx_window_stamp( insert_after )))
    {
        for (pp = &g_win_list; *pp && (*pp)->stamp >= stamp; pp = &(*pp)->next) {}
        d->stamp = stamp - 1;
        d->next = *pp;
        *pp = d;
        return;
    }
    d->stamp = igx_window_stamp( 0 );
    d->next = g_win_list;
    g_win_list = d;
}

static struct ios_win_data *alloc_win_data( HWND hwnd )
{
    struct ios_win_data *d = find_win_data( hwnd );
    if (d) return d;
    d = calloc( 1, sizeof(*d) );
    if (!d) return NULL;
    d->hwnd = hwnd;
    d->stamp = igx_window_stamp( 0 );
    d->next = g_win_list;
    g_win_list = d;
    return d;
}

static void free_win_data( HWND hwnd )
{
    struct ios_win_data **pp = &g_win_list, *d;
    while ((d = *pp))
    {
        if (d->hwnd == hwnd) { *pp = d->next; free( d ); return; }
        pp = &d->next;
    }
}

#include <signal.h>
#include "wine/igamecx_shared_map.h"
#include "../winebus.sys/igamecx_pad_shm.h"

static int igx_wintrace_level(void);
static int igx_rect_inside( const RECT *inner, const RECT *outer );

#define IGX_FOCUS_MAGIC   0x69474657u
#define IGX_FOCUS_VERSION 3u
#define IGX_FOCUS_ENTRIES 16
#define IGX_FOCUS_WINDOWS 12
struct igx_focus_window
{
    uint32_t hwnd;
    uint32_t stamp;
    int32_t  left, top, right, bottom;
};
struct igx_focus_entry
{
    int32_t  pid;
    uint32_t guest;
    int32_t  valid;
    int32_t  x, y, w, h;
    int32_t  left, top, right, bottom;
    int32_t  windows;
    struct igx_focus_window window[IGX_FOCUS_WINDOWS];
};
struct igx_focus_state
{
    volatile uint32_t magic, version, size;
    volatile uint32_t seq;
    volatile int32_t  shown;
    volatile int32_t  valid;
    volatile int32_t  x, y, w, h;
    volatile uint32_t stamp;
    char              incarnation[33];
    struct igx_focus_entry entry[IGX_FOCUS_ENTRIES];
};

static struct igx_focus_state *igx_focus_map(void)
{
    static struct igx_focus_state *state;
    struct igx_focus_state *p = __atomic_load_n( &state, __ATOMIC_ACQUIRE ), *expected = NULL;
    if (p) return p;
    p = igamecx_shared_map_impl( "/com.igamecx.focusrect", "igamecx-focusrect", sizeof(*p), NULL );
    if (!p || p == MAP_FAILED) return NULL;
    if (!__atomic_compare_exchange_n( &state, &expected, p, 0, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE ))
    {
        munmap( p, sizeof(*p) );
        return expected;
    }
    return p;
}

static const char *igx_focus_nonce(void)
{
    const char *nonce = getenv( "IGAMECX_INPUT_INCARNATION" );
    return (nonce && strlen( nonce ) == 32) ? nonce : NULL;
}

__attribute__((visibility("default")))
int igamecx_ios_focus_rect( int32_t *x, int32_t *y, int32_t *w, int32_t *h )
{
    struct igx_focus_state *p = igx_focus_map();
    const char *nonce = igx_focus_nonce();
    int tries;
    if (!p || !nonce || !x || !y || !w || !h) return 0;
    for (tries = 0; tries < 40; tries++)
    {
        const struct timespec pause = {0, 20000};
        uint32_t s0 = __atomic_load_n( &p->seq, __ATOMIC_ACQUIRE ), s1;
        int32_t rx, ry, rw, rh, ok;
        if (tries > 3) nanosleep( &pause, NULL );
        if (s0 & 1) continue;
        ok = p->magic == IGX_FOCUS_MAGIC && p->version == IGX_FOCUS_VERSION && p->size == sizeof(*p) &&
             !memcmp( p->incarnation, nonce, 33 ) && p->valid;
        rx = p->x; ry = p->y; rw = p->w; rh = p->h;
        __atomic_thread_fence( __ATOMIC_ACQUIRE );
        s1 = __atomic_load_n( &p->seq, __ATOMIC_RELAXED );
        if (s0 != s1) continue;
        if (!ok || rw <= 0 || rh <= 0) return 0;
        *x = rx; *y = ry; *w = rw; *h = rh;
        return 1;
    }
    return 0;
}

struct igx_foreign_window
{
    HWND     hwnd;
    uint32_t stamp;
    RECT     rect;
};
#define IGX_FOREIGN_WINDOWS 32

static uint32_t igx_own_id;

static int igx_foreign_windows( struct igx_foreign_window *out )
{
    struct igx_focus_state *p = igx_focus_map();
    const char *nonce = igx_focus_nonce();
    const int32_t self = (int32_t)getpid();
    const uint32_t guest = igx_own_id ? igx_own_id : GetCurrentProcessId();
    int tries, i, k, count;

    if (!p || !nonce) return 0;
    for (tries = 0; tries < 200; tries++)
    {
        const struct timespec pause = {0, 20000};
        uint32_t seq = __atomic_load_n( &p->seq, __ATOMIC_ACQUIRE );
        if (tries > 3) nanosleep( &pause, NULL );
        if (seq & 1) continue;
        count = 0;
        if (p->magic == IGX_FOCUS_MAGIC && p->version == IGX_FOCUS_VERSION && p->size == sizeof(*p) &&
            !memcmp( p->incarnation, nonce, 33 ))
        {
            for (i = 0; i < IGX_FOCUS_ENTRIES; i++)
            {
                const struct igx_focus_entry *e = &p->entry[i];
                if (!e->pid || (e->pid == self && e->guest == guest)) continue;
                for (k = 0; k < e->windows && k < IGX_FOCUS_WINDOWS && count < IGX_FOREIGN_WINDOWS; k++)
                {
                    const struct igx_focus_window *w = &e->window[k];
                    out[count].hwnd = ULongToHandle( w->hwnd );
                    out[count].stamp = w->stamp;
                    out[count].rect.left = w->left; out[count].rect.top = w->top;
                    out[count].rect.right = w->right; out[count].rect.bottom = w->bottom;
                    count++;
                }
            }
        }
        __atomic_thread_fence( __ATOMIC_ACQUIRE );
        if (__atomic_load_n( &p->seq, __ATOMIC_RELAXED ) == seq) return count;
    }
    return 0;
}

static uint32_t igx_window_stamp( HWND hwnd )
{
    static uint32_t alone;
    struct igx_focus_state *p = igx_focus_map();
    struct igx_foreign_window foreign[IGX_FOREIGN_WINDOWS];
    int i;
    if (!hwnd) return __atomic_add_fetch( p ? &p->stamp : &alone, 2, __ATOMIC_RELAXED );
    for (i = igx_foreign_windows( foreign ); i-- > 0; ) if (foreign[i].hwnd == hwnd) return foreign[i].stamp;
    return 0;
}

static int igx_rects_meet( const RECT *a, const RECT *b )
{
    return a->left < b->right && b->left < a->right && a->top < b->bottom && b->top < a->bottom;
}

static int igx_window_is_there( HWND hwnd )
{
    int there;
    SERVER_START_REQ( get_window_rectangles )
    {
        req->handle = wine_server_user_handle( hwnd );
        req->relative = COORDS_SCREEN;
        there = !wine_server_call( req );
    }
    SERVER_END_REQ;
    return there;
}

static void igx_uncover( HWND closed, const RECT *area, uint32_t stamp )
{
    struct igx_foreign_window foreign[IGX_FOREIGN_WINDOWS];
    HWND own[IGX_FOREIGN_WINDOWS];
    struct ios_win_data *d;
    int i, n = 0;

    pthread_mutex_lock( &g_win_list_lock );
    for (d = g_win_list; d && n < IGX_FOREIGN_WINDOWS; d = d->next)
        if (d->hwnd != closed && d->visible && d->top_level && d->paints && d->stamp <= stamp && igx_rects_meet( &d->rects.visible, area ))
            own[n++] = d->hwnd;
    pthread_mutex_unlock( &g_win_list_lock );
    for (i = 0; i < n; i++) NtUserExposeWindowSurface( own[i], 0, NULL );

    for (i = igx_foreign_windows( foreign ); i-- > 0; )
        if (foreign[i].stamp <= stamp && igx_rects_meet( &foreign[i].rect, area ))
            NtUserRedrawWindow( foreign[i].hwnd, NULL, 0, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN );
}

static int can_restore_empty_frame(DWORD *fill);
static void restore_empty_frame(const RECT *old, DWORD fill, const struct igx_foreign_window *foreign, int foreign_count);

static int igx_rect_inside( const RECT *inner, const RECT *outer )
{
    return inner->left >= outer->left && inner->top >= outer->top &&
           inner->right <= outer->right && inner->bottom <= outer->bottom;
}

static int igx_focus_counts( const struct ios_win_data *d )
{
    const RECT *r = &d->rects.visible;
    if (!d->visible || !d->top_level || !d->paints || r->right <= r->left || r->bottom <= r->top) return 0;
    if (!igamecx_ios_framebuffer_width || !igamecx_ios_framebuffer_height) return 1;
    return r->right > 0 && r->bottom > 0 &&
           r->left < (LONG)igamecx_ios_framebuffer_width && r->top < (LONG)igamecx_ios_framebuffer_height;
}

static int igx_focus_process_gone( int32_t pid, uint32_t guest )
{
    OBJECT_ATTRIBUTES attr = { .Length = sizeof(attr) };
    CLIENT_ID id = { .UniqueProcess = ULongToHandle( guest ) };
    LARGE_INTEGER now = { .QuadPart = 0 };
    HANDLE process;
    NTSTATUS status;
    if (kill( (pid_t)pid, 0 ) && errno == ESRCH) return 1;
    status = NtOpenProcess( &process, SYNCHRONIZE, &attr, &id );
    if (status == STATUS_INVALID_CID || status == STATUS_INVALID_PARAMETER) return 1;
    if (status) return 0;
    status = NtWaitForSingleObject( process, FALSE, &now );
    NtClose( process );
    return status == STATUS_WAIT_0;
}

static void igx_focus_lock( struct igx_focus_state *p )
{
    const struct timespec pause = {0, 200000};
    uint32_t seen = 0;
    int waited = 0;
    for (;;)
    {
        uint32_t s = __atomic_load_n( &p->seq, __ATOMIC_ACQUIRE );
        if (!(s & 1) && __atomic_compare_exchange_n( &p->seq, &s, s + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE )) return;
        if (s != seen) { seen = s; waited = 0; }
        else if ((s & 1) && ++waited > 500 &&
                 __atomic_compare_exchange_n( &p->seq, &s, s + 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE )) return;
        nanosleep( &pause, NULL );
    }
}

static int igx_focus_is_ours( const struct igx_focus_state *p, const char *nonce )
{
    return p->magic == IGX_FOCUS_MAGIC && p->version == IGX_FOCUS_VERSION && p->size == sizeof(*p) &&
           !memcmp( p->incarnation, nonce, 33 );
}

static void igx_focus_elect( struct igx_focus_state *p, int complete )
{
    const struct igx_focus_entry *top = NULL;
    int i;
    p->shown = 0;
    for (i = 0; i < IGX_FOCUS_ENTRIES; i++)
    {
        const struct igx_focus_entry *e = &p->entry[i];
        if (!e->pid) continue;
        p->shown++;
        if (e->valid && (!top || (int64_t)e->w * e->h > (int64_t)top->w * top->h)) top = e;
    }
    p->valid = top && complete;
    if (top)
    {
        const RECT r = { top->x, top->y, top->x + top->w, top->y + top->h };
        for (i = 0; i < IGX_FOCUS_ENTRIES; i++)
        {
            const struct igx_focus_entry *e = &p->entry[i];
            const RECT o = { e->left, e->top, e->right, e->bottom };
            if (e->pid && e != top && !igx_rect_inside( &o, &r )) p->valid = 0;
        }
        p->x = top->x; p->y = top->y; p->w = top->w; p->h = top->h;
    }
}

static void igx_clear_windows( const struct igx_focus_entry *entry, DWORD fill, const struct igx_foreign_window *foreign, int count )
{
    int k;
    for (k = 0; k < entry->windows && k < IGX_FOCUS_WINDOWS; k++)
    {
        const struct igx_focus_window *w = &entry->window[k];
        const RECT rect = { w->left, w->top, w->right, w->bottom };
        restore_empty_frame( &rect, fill, foreign, count );
    }
}

static void igx_focus_commit( struct igx_focus_state *p, const char *nonce, const struct igx_focus_entry *own )
{
    struct igx_focus_entry others[IGX_FOCUS_ENTRIES], *mine = NULL;
    const int32_t self = (int32_t)getpid();
    const uint32_t guest = GetCurrentProcessId();
    int i, gone_count = 0;

    memcpy( others, p->entry, sizeof(others) );
    for (i = 0; i < IGX_FOCUS_ENTRIES; i++)
    {
        if (!others[i].pid || (others[i].pid == self && others[i].guest == guest)) continue;
        if (igx_focus_is_ours( p, nonce ) && igx_focus_process_gone( others[i].pid, others[i].guest ))
            others[gone_count++] = others[i];
    }

    igx_focus_lock( p );
    if (!igx_focus_is_ours( p, nonce ))
    {
        memset( p->entry, 0, sizeof(p->entry) );
        memcpy( p->incarnation, nonce, 33 );
        p->version = IGX_FOCUS_VERSION; p->size = sizeof(*p); p->magic = IGX_FOCUS_MAGIC;
    }
    for (i = 0; i < IGX_FOCUS_ENTRIES; i++)
    {
        struct igx_focus_entry *e = &p->entry[i];
        int k;
        for (k = 0; k < gone_count; k++)
            if (e->pid && e->pid == others[k].pid && e->guest == others[k].guest) e->pid = 0;
        if (e->pid == self && e->guest == guest) mine = e;
    }
    for (i = 0; i < IGX_FOCUS_ENTRIES && !mine && own && own->pid; i++) if (!p->entry[i].pid) mine = &p->entry[i];
    if (mine && own) *mine = *own;
    igx_focus_elect( p, mine || !own || !own->pid );
    __atomic_fetch_add( &p->seq, 1, __ATOMIC_RELEASE );

    if (gone_count)
    {
        struct igx_foreign_window foreign[IGX_FOREIGN_WINDOWS];
        int foreign_count = igx_foreign_windows( foreign );
        DWORD fill;
        if (can_restore_empty_frame( &fill ))
        {
            pthread_mutex_lock( &g_win_list_lock );
            for (i = 0; i < gone_count; i++) igx_clear_windows( &others[i], fill, foreign, foreign_count );
            pthread_mutex_unlock( &g_win_list_lock );
        }
    }

    if (igx_wintrace_level() >= 1 && (own || gone_count))
    {
        fprintf( stderr, "[iGameCX FOCUSRECT] pid=%d/%04x %s %d,%d %dx%d valid=%d -> processes=%d shown=%d %d,%d %dx%d\n",
                 (int)self, guest, !own ? "others ended" : own->pid ? "window" : "no window", own ? own->x : 0, own ? own->y : 0,
                 own ? own->w : 0, own ? own->h : 0, own ? own->valid : 0,
                 (int)p->shown, (int)p->valid, (int)p->x, (int)p->y, (int)p->w, (int)p->h );
        fflush( stderr );
    }
}

static void igx_focus_publish(void)
{
    struct igx_focus_state *p = igx_focus_map();
    const char *nonce = igx_focus_nonce();
    struct ios_win_data *d, *main_win = NULL;
    RECT crop = {0, 0, 0, 0}, screen;
    HWND main_hwnd = 0;
    LONG best = 0;
    RECT all = {0, 0, 0, 0};
    int count = 0, valid = 0;
    const int32_t self = (int32_t)getpid();
    const uint32_t guest = GetCurrentProcessId();
    struct igx_focus_entry own;

    if (!p || !nonce) return;

    memset( &own, 0, sizeof(own) );
    pthread_mutex_lock( &g_win_list_lock );
    for (d = g_win_list; d; d = d->next)
    {
        LONG cw, ch;
        if (!igx_focus_counts( d )) continue;
        if (own.windows < IGX_FOCUS_WINDOWS)
        {
            struct igx_focus_window *w = &own.window[own.windows++];
            w->hwnd = HandleToULong( d->hwnd ); w->stamp = d->stamp;
            w->left = d->rects.visible.left; w->top = d->rects.visible.top;
            w->right = d->rects.visible.right; w->bottom = d->rects.visible.bottom;
        }
        if (!count++) all = d->rects.visible;
        else
        {
            if (d->rects.visible.left < all.left) all.left = d->rects.visible.left;
            if (d->rects.visible.top < all.top) all.top = d->rects.visible.top;
            if (d->rects.visible.right > all.right) all.right = d->rects.visible.right;
            if (d->rects.visible.bottom > all.bottom) all.bottom = d->rects.visible.bottom;
        }
        cw = d->rects.client.right - d->rects.client.left;
        ch = d->rects.client.bottom - d->rects.client.top;
        if (cw > 0 && ch > 0 && cw * ch > best) { best = cw * ch; main_win = d; }
    }
    if (main_win) { crop = main_win->rects.client; main_hwnd = main_win->hwnd; }
    pthread_mutex_unlock( &g_win_list_lock );

    if (main_hwnd)
    {
        MENUBARINFO info;
        LONG style = NtUserGetWindowLongW( main_hwnd, GWL_STYLE );
        memset( &info, 0, sizeof(info) );
        info.cbSize = sizeof(info);
        if (!(style & (WS_CHILD | WS_MINIMIZE)) &&
            NtUserGetMenuBarInfo( main_hwnd, OBJID_MENU, 0, &info ) &&
            info.rcBar.bottom > info.rcBar.top && info.rcBar.bottom <= crop.top + 2 &&
            info.rcBar.top < crop.top && crop.top - info.rcBar.top <= 200)
            crop.top = info.rcBar.top;
        if (style & WS_MINIMIZE) main_hwnd = 0;
    }
    if (main_hwnd)
    {
        screen.left = screen.top = 0;
        screen.right = (LONG)igamecx_ios_framebuffer_width;
        screen.bottom = (LONG)igamecx_ios_framebuffer_height;
        if (crop.left < screen.left) crop.left = screen.left;
        if (crop.top < screen.top) crop.top = screen.top;
        if (screen.right > 0 && crop.right > screen.right) crop.right = screen.right;
        if (screen.bottom > 0 && crop.bottom > screen.bottom) crop.bottom = screen.bottom;
        valid = crop.right - crop.left >= 64 && crop.bottom - crop.top >= 64;
        if (valid)
        {
            pthread_mutex_lock( &g_win_list_lock );
            for (d = g_win_list; d && valid; d = d->next)
            {
                if (d->hwnd == main_hwnd || !igx_focus_counts( d )) continue;
                if (!igx_rect_inside( &d->rects.visible, &crop )) valid = 0;
            }
            pthread_mutex_unlock( &g_win_list_lock );
        }
    }

    if (count) igx_own_id = guest;
    own.pid = count ? self : 0; own.guest = guest; own.valid = valid;
    own.x = crop.left; own.y = crop.top; own.w = crop.right - crop.left; own.h = crop.bottom - crop.top;
    own.left = all.left; own.top = all.top; own.right = all.right; own.bottom = all.bottom;
    igx_focus_commit( p, nonce, &own );
}

void igx_windows_ended(void)
{
    struct igx_focus_state *p;
    struct igx_focus_entry entry;
    struct igx_foreign_window foreign[IGX_FOREIGN_WINDOWS];
    const char *nonce = igx_focus_nonce();
    const int32_t self = (int32_t)getpid();
    DWORD fill;
    int i, found = 0;

    if (!igx_own_id || !nonce || !(p = igx_focus_map())) return;
    g_win_list = NULL;
    igx_focus_lock( p );
    for (i = 0; i < IGX_FOCUS_ENTRIES && igx_focus_is_ours( p, nonce ); i++)
        if (p->entry[i].pid == self && p->entry[i].guest == igx_own_id)
        {
            entry = p->entry[i];
            p->entry[i].pid = 0;
            found = 1;
        }
    if (found) igx_focus_elect( p, 1 );
    __atomic_fetch_add( &p->seq, 1, __ATOMIC_RELEASE );
    if (found && can_restore_empty_frame( &fill )) igx_clear_windows( &entry, fill, foreign, igx_foreign_windows( foreign ) );
}

static void igx_focus_recheck( int ended )
{
    static uint64_t last;
    struct igx_focus_state *p = igx_focus_map();
    struct timespec ts;
    uint64_t now;
    const char *nonce = igx_focus_nonce();
    if (!p || !nonce || (!ended && p->shown < 2)) return;
    clock_gettime( CLOCK_MONOTONIC, &ts );
    now = (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    if (now - __atomic_load_n( &last, __ATOMIC_RELAXED ) < (ended ? 30 : 500)) return;
    __atomic_store_n( &last, now, __ATOMIC_RELAXED );
    igx_focus_commit( p, nonce, NULL );
}


static int can_restore_empty_frame(DWORD *fill)
{
    int (*owns_layer)(void);
    if (!igamecx_ios_framebuffer_fill(fill) && (!igx_focus_map() || !igx_focus_nonce())) return 0;
    owns_layer = (int (*)(void))dlsym(RTLD_DEFAULT, "igamecx_ios_vulkan_owns_layer");
    return owns_layer && !owns_layer();
}

static void restore_empty_frame(const RECT *old, DWORD fill, const struct igx_foreign_window *foreign, int foreign_count)
{
    RECT r = *old;
    int y, i;
    DWORD *base = igamecx_ios_framebuffer_base;
    unsigned int pitch = igamecx_ios_framebuffer_stride / sizeof(DWORD);
    if (!base) return;
    if (r.left < 0) r.left = 0;
    if (r.top < 0) r.top = 0;
    if (r.right > (int)igamecx_ios_framebuffer_width) r.right = igamecx_ios_framebuffer_width;
    if (r.bottom > (int)igamecx_ios_framebuffer_height) r.bottom = igamecx_ios_framebuffer_height;
    if (r.left >= r.right || r.top >= r.bottom) return;
    if (!igamecx_ios_framebuffer_begin_write()) return;
    for (y = r.top; y < r.bottom; ++y)
    {
        int xs = r.left;
        while (xs < r.right)
        {
            struct ios_win_data *o;
            int xe = r.right, moved;
            do {
                moved = 0;
                for (o = g_win_list; o; o = o->next)
                    if (o->visible && o->top_level && y >= o->rects.window.top && y < o->rects.window.bottom &&
                        xs >= o->rects.window.left && xs < o->rects.window.right)
                    { xs = o->rects.window.right; moved = 1; }
                for (i = 0; i < foreign_count; i++)
                    if (y >= foreign[i].rect.top && y < foreign[i].rect.bottom && xs >= foreign[i].rect.left && xs < foreign[i].rect.right)
                    { xs = foreign[i].rect.right; moved = 1; }
            } while (moved);
            if (xs >= r.right) break;
            for (o = g_win_list; o; o = o->next)
                if (o->visible && o->top_level && y >= o->rects.window.top && y < o->rects.window.bottom &&
                    o->rects.window.left > xs && o->rects.window.left < xe)
                    xe = o->rects.window.left;
            for (i = 0; i < foreign_count; i++)
                if (y >= foreign[i].rect.top && y < foreign[i].rect.bottom && foreign[i].rect.left > xs && foreign[i].rect.left < xe)
                    xe = foreign[i].rect.left;
            while (xs < xe) base[(size_t)y * pitch + xs++] = fill;
        }
    }
    igamecx_ios_framebuffer_end_write();
}

static int igx_wintrace_level(void)
{
    static int level = -1;
    if (level < 0)
    {
        const char *e = getenv( "IGAMECX_WINTREE" );
        level = (e && *e) ? atoi( e ) : 0;
    }
    return level;
}

static void igx_win_class_a( HWND hwnd, char *out, size_t out_size )
{
    WCHAR cls[64] = {0};
    UNICODE_STRING cs = { 0, sizeof(cls), cls };
    size_t i;

    out[0] = 0;
    if (!hwnd) return;
    NtUserGetClassName( hwnd, FALSE, &cs );
    for (i = 0; i + 1 < out_size && i < ARRAY_SIZE(cls) && cls[i]; i++)
        out[i] = (cls[i] < 0x80) ? (char)cls[i] : '?';
    out[i] = 0;
}

struct ios_window_surface
{
    struct window_surface  header;
    RECT                  *clip_rects;
    UINT                   clip_count;
    int                    clip_failed;
};

static struct ios_window_surface *get_ios_surface( struct window_surface *ws )
{
    return (struct ios_window_surface *)ws;
}

static void ios_surface_set_clip( struct window_surface *ws, const RECT *rects, UINT count )
{
    struct ios_window_surface *s = get_ios_surface( ws );
    free( s->clip_rects );
    s->clip_rects = NULL;
    s->clip_count = 0;
    s->clip_failed = 0;
    if (!count) return;
    if (!(s->clip_rects = malloc( count * sizeof(*rects) )))
    {
        s->clip_failed = 1;
        ERR( "iGameCX wineios: could not allocate %u clip rects -- refusing to flush this "
             "surface rather than painting it UNCLIPPED over everything else\n", count );
        return;
    }
    memcpy( s->clip_rects, rects, count * sizeof(*rects) );
    s->clip_count = count;
}

extern unsigned int igamecx_ios_surface_flush_count;

static BOOL igx_flush_declined( const char *why )
{
    static const char *seen[8];
    static unsigned int seen_count, declined;
    unsigned int i;

    declined++;
    for (i = 0; i < seen_count; i++) if (seen[i] == why) break;
    if (i == seen_count)
    {
        if (seen_count < ARRAY_SIZE(seen)) seen[seen_count++] = why;
        ERR( "iGameCX wineios: surface flush painted NOTHING (%s) -- reporting failure so "
             "win32u keeps the damage; claiming success here loses those pixels for good "
             "(%u declines so far)\n", why, declined );
    }
    return FALSE;
}

static BOOL ios_surface_flush( struct window_surface *ws, const RECT *rect, const RECT *dirty,
                               const BITMAPINFO *color_info, const void *color_bits,
                               BOOL shape_changed,
                               const BITMAPINFO *shape_info, const void *shape_bits )
{
    const unsigned int fb_w = igamecx_ios_framebuffer_width;
    const unsigned int fb_h = igamecx_ios_framebuffer_height;
    DWORD       *fb_base    = (DWORD *)igamecx_ios_framebuffer_base;
    unsigned int fb_pitch_px = igamecx_ios_framebuffer_stride / 4;
    int          src_pitch_px;
    int          off_x = 0, off_y = 0;
    RECT         d;
    int          x, y, w_px;
    const DWORD *src_row;
    DWORD       *dst_row;
#define MAX_OCCLUDERS 16
    RECT         occ[MAX_OCCLUDERS];
    int          nocc = 0;
    struct igx_foreign_window foreign[IGX_FOREIGN_WINDOWS];
    int          nforeign, ended = 0;
    struct ios_win_data *paint_data;

    {
        static unsigned int flushes, shaped, changed, every;
        if (!every) every = getenv( "IGAMECX_PERF_LOG" ) ? 64 : 4096;
        flushes++;
        if (shape_bits)
        {
            if (shape_changed) changed++;
            if (!shaped++)
                ERR( "iGameCX wineios: layered/shaped window %p supplies per-pixel transparency "
                     "and we DROP it (every pixel composites opaque)\n", ws->hwnd );
        }
        if (flushes == 1 || flushes % every == 0)
            ERR( "iGameCX wineios: %u surface flushes, %u carried a window shape we dropped "
                 "(%u of those with shape_changed)\n", flushes, shaped, changed );
    }
    (void)shape_changed; (void)shape_info; (void)shape_bits;

    if (!fb_base || !color_bits || !color_info)
        return igx_flush_declined( "no framebuffer or no colour bits yet" );
    if (color_info->bmiHeader.biBitCount != 32)
        return igx_flush_declined( "surface is not 32bpp" );

    src_pitch_px = color_info->bmiHeader.biWidth;
    if (src_pitch_px <= 0)
        return igx_flush_declined( "non-positive source pitch" );
    if (get_ios_surface( ws )->clip_failed)
        return igx_flush_declined( "clip region allocation failed" );

    if ((nforeign = igx_foreign_windows( foreign )))
    {
        struct ios_win_data *data;
        uint32_t stamp = 0;
        RECT area = *dirty;
        int i, n = 0;
        pthread_mutex_lock( &g_win_list_lock );
        if ((data = find_win_data( ws->hwnd )))
        {
            stamp = data->stamp;
            area.left += data->rects.window.left; area.right += data->rects.window.left;
            area.top += data->rects.window.top; area.bottom += data->rects.window.top;
        }
        pthread_mutex_unlock( &g_win_list_lock );
        for (i = 0; i < nforeign; i++)
        {
            if (foreign[i].stamp <= stamp || !igx_rects_meet( &foreign[i].rect, &area )) continue;
            if (igx_window_is_there( foreign[i].hwnd )) foreign[n++] = foreign[i];
            else ended = 1;
        }
        nforeign = n;
    }
    pthread_mutex_lock( &g_win_list_lock );
    {
        struct ios_win_data *data = find_win_data( ws->hwnd );
        paint_data = data;
        if (!data || !data->visible)
        {
            pthread_mutex_unlock(&g_win_list_lock);
            return TRUE;
        }
        if (data && data->rects.visible.right > data->rects.visible.left &&
            data->rects.visible.bottom > data->rects.visible.top)
        {
            off_x = data->rects.window.left;
            off_y = data->rects.window.top;
        }
        if (data)
        {
            struct ios_win_data *o;
            int dropped = 0;
            for (o = g_win_list; o && o != data; o = o->next)
            {
                if (!o->paints) continue;
                if (o->rects.visible.right <= o->rects.visible.left) continue;
                if (o->rects.visible.bottom <= o->rects.visible.top) continue;
                if (nocc >= MAX_OCCLUDERS) { dropped++; continue; }
                occ[nocc++] = o->rects.visible;
            }
            for (y = 0; y < nforeign; y++)
            {
                if (nocc >= MAX_OCCLUDERS) { dropped++; continue; }
                occ[nocc++] = foreign[y].rect;
            }
            if (dropped)
            {
                static unsigned int told;
                if (!told++)
                    ERR( "iGameCX wineios: %d window(s) above hwnd %p did not fit in the "
                         "%d-occluder list -- their pixels will be painted over\n",
                         dropped, ws->hwnd, MAX_OCCLUDERS );
            }
        }
    }
    {
        struct ios_window_surface *ios_s = get_ios_surface( ws );
        const RECT *clips = ios_s->clip_rects;
        UINT nclips = clips ? ios_s->clip_count : 0;
        UINT ci;
        int wrote = 0;

        if (!igamecx_ios_framebuffer_begin_write())
        {
            pthread_mutex_unlock(&g_win_list_lock);
            return igx_flush_declined("shared framebuffer unavailable or poisoned");
        }

        for (ci = 0; ci == 0 || ci < nclips; ci++)
        {
            RECT c = *dirty;

            if (nclips)
            {
                if (clips[ci].left   > c.left)   c.left   = clips[ci].left;
                if (clips[ci].top    > c.top)    c.top    = clips[ci].top;
                if (clips[ci].right  < c.right)  c.right  = clips[ci].right;
                if (clips[ci].bottom < c.bottom) c.bottom = clips[ci].bottom;
            }
            d = c;
            d.left += off_x; d.right  += off_x;
            d.top  += off_y; d.bottom += off_y;
            if (d.left < 0) d.left = 0;
            if (d.top  < 0) d.top  = 0;
            if (d.right  > (int)fb_w) d.right  = (int)fb_w;
            if (d.bottom > (int)fb_h) d.bottom = (int)fb_h;
            if (d.left >= d.right || d.top >= d.bottom) continue;

            if (paint_data)
            {
                if (paint_data->has_painted_rect)
                {
                    RECT *old = &paint_data->painted_rect;
                    if (d.left < old->left) old->left = d.left;
                    if (d.top < old->top) old->top = d.top;
                    if (d.right > old->right) old->right = d.right;
                    if (d.bottom > old->bottom) old->bottom = d.bottom;
                }
                else { paint_data->painted_rect = d; paint_data->has_painted_rect = 1; }
            }
            w_px = d.right - d.left;
            (void)w_px;
            for (y = d.top; y < d.bottom; y++)
            {
                int xs = d.left;

                src_row = (const DWORD *)color_bits +
                          (y - off_y - rect->top) * src_pitch_px - (off_x + rect->left);
                dst_row = fb_base + (size_t)y * fb_pitch_px;

                while (xs < d.right)
                {
                    int xe = d.right, oi, moved = 1;

                    while (moved)
                    {
                        moved = 0;
                        for (oi = 0; oi < nocc; oi++)
                            if (y >= occ[oi].top && y < occ[oi].bottom &&
                                xs >= occ[oi].left && xs < occ[oi].right)
                            { xs = occ[oi].right; moved = 1; }
                    }
                    if (xs >= d.right) break;

                    for (oi = 0; oi < nocc; oi++)
                        if (y >= occ[oi].top && y < occ[oi].bottom &&
                            occ[oi].left > xs && occ[oi].left < xe)
                            xe = occ[oi].left;

                    for (x = xs; x < xe; x++) dst_row[x] = src_row[x] | 0xff000000u;
                    wrote |= xe > xs;
                    xs = xe;
                }
            }
        }

        if (wrote) igamecx_ios_framebuffer_end_write_paint();
        else igamecx_ios_framebuffer_end_write();
        pthread_mutex_unlock(&g_win_list_lock);

        d = *dirty;
        d.left += off_x; d.right  += off_x;
        d.top  += off_y; d.bottom += off_y;
        (void)nclips;
    }

    {
        unsigned int n = __sync_add_and_fetch( &igamecx_ios_surface_flush_count, 1 );
        if (n <= 20 || (n % 100) == 0)
            fprintf( stderr,
                     "[iGameCX P6-7] surface_flush #%u hwnd=%p surface=(%d,%d)-(%d,%d) at screen +%d+%d "
                     "-> fb dirty=(%d,%d)-(%d,%d) of %ux%u clips=%u\n",
                     n, ws->hwnd, (int)rect->left, (int)rect->top, (int)rect->right, (int)rect->bottom,
                     off_x, off_y,
                     (int)d.left, (int)d.top, (int)d.right, (int)d.bottom, fb_w, fb_h,
                     get_ios_surface( ws )->clip_rects ? get_ios_surface( ws )->clip_count : 0u );
        {
            const char *owner_trace = getenv( "IGAMECX_STEAM_PRESENT_OWNER_TRACE" );
            if (owner_trace && owner_trace[0] == '1' && !owner_trace[1] &&
                (n <= 20 || (n % 100) == 0))
            fprintf( stderr, "[iGameCX PRESENT-OWNER] pid=%u flush=%u hwnd=%p fb=%p\n",
                     (unsigned int)getpid(), n, ws->hwnd, igamecx_ios_framebuffer_base );
        }
    }

    TRACE( "hwnd %p rect %s dirty %s -> fb %ux%u\n",
           ws->hwnd, wine_dbgstr_rect( rect ), wine_dbgstr_rect( &d ), fb_w, fb_h );
    igx_focus_recheck( ended );
    return TRUE;
}

static void ios_surface_destroy( struct window_surface *ws )
{
    struct ios_window_surface *s = get_ios_surface( ws );
    free( s->clip_rects );
}

static const struct window_surface_funcs ios_surface_funcs =
{
    .size     = sizeof(struct ios_window_surface),
    .set_clip = ios_surface_set_clip,
    .flush    = ios_surface_flush,
    .destroy  = ios_surface_destroy,
};

typedef int (*ios_owns_layer_fn)(void);
#include <math.h>
extern void igx_cursor_moved( int x, int y );
void igx_cursor_refresh(void);
static const char *igx_touch_route = "desktop";
static HWND igx_touch_hwnd;

#define IGX_EV_MOUSE 1
#define IGX_EV_KEY   2
#define IGX_EV_TICK  3
#define IGX_EV_ACTIVATE 4

#define IGX_EV_MOUSE_RELATIVE 5

#define IGX_EV_TEXT     6
#define IGX_EV_TEXT_END 7
#define IGX_EV_TOUCH    8
#define IGX_EV_CLIP     9
#define IGX_CLIP_MAX    (1024 * 1024)
#define IGX_TEXT_MAX    240
#define WM_WINE_IOS_TEXT WM_WINE_FIRST_DRIVER_MSG
#define WM_WINE_IOS_CLIPBOARD (WM_WINE_FIRST_DRIVER_MSG + 1)
#define IGX_TEXT_FIRST  0x100
#define IGX_TEXT_LAST   0x200
#define IGX_TEXT_MARKED 0x400

struct ios_input_event {
    int32_t type;
    int32_t a;
    int32_t b;
    int32_t c;
};

#include <sys/mman.h>

#include "input_transport.h"

static struct ios_input_shm *g_input_shm = NULL;
int igamecx_ios_inject_text( const uint16_t *text, int count, int composing, int cursor );
int igamecx_ios_inject_touch( int32_t x, int32_t y, int32_t contact, int32_t phase );
int igamecx_ios_inject_mouse_relative( int32_t dx, int32_t dy, uint32_t flags );
int igamecx_ios_inject_clipboard( int32_t op );

#include <stdio.h>
extern void *igamecx_shared_map( const char *shm_name, const char *file_leaf,
                                 size_t bytes, int *first_time );

static BOOL ios_input_shm_attach(void)
{
    struct ios_input_shm *p, *expected = NULL;
    if (__atomic_load_n( &g_input_shm, __ATOMIC_ACQUIRE )) return TRUE;
    if (!(p = igx_input_map())) return FALSE;
    if (!__atomic_compare_exchange_n( &g_input_shm, &expected, p, 0,
                                      __ATOMIC_RELEASE, __ATOMIC_ACQUIRE ))
        munmap( p, sizeof(*p) );
    return TRUE;
}

BOOL ios_event_queue_init(void)
{
    static __thread int registered;
    HANDLE handle;
    int ret, first;
    int pipefd[2] = {-1, -1};

    if (!ios_input_shm_attach()) return FALSE;
    if (!igx_input_identity( g_input_shm, getenv("IGAMECX_INPUT_INCARNATION") )) return FALSE;
    if (registered) return igx_input_ready( g_input_shm );
    if ((first = igx_input_begin_init( g_input_shm )) < 0) return FALSE;
    if (first)
    {
        if (pipe( pipefd )) goto failed;
        for (int i = 0; i < 2; ++i)
        {
            int fl = fcntl( pipefd[i], F_GETFL, 0 );
            int fdfl = fcntl( pipefd[i], F_GETFD, 0 );
            if (fl < 0 || fdfl < 0 || fcntl( pipefd[i], F_SETFL, fl | O_NONBLOCK ) < 0 ||
                fcntl( pipefd[i], F_SETFD, fdfl | FD_CLOEXEC ) < 0) goto failed;
        }
    }
    if (wine_server_fd_to_handle( first ? pipefd[0] : g_input_shm->fd_read,
                                 GENERIC_READ | SYNCHRONIZE, 0, &handle )) goto failed;
    SERVER_START_REQ( set_queue_fd )
    {
        req->handle = wine_server_obj_handle( handle );
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    NtClose( handle );
    if (ret)
    {
        ERR( "ios_event_queue_init: set_queue_fd failed %x\n", ret );
        goto failed;
    }
    registered = 1;
    if (first)
    {
        g_input_shm->fd_read = pipefd[0];
        g_input_shm->fd_write = pipefd[1];
        __atomic_store_n( &g_input_shm->ready, IGX_INPUT_READY, __ATOMIC_RELEASE );
    }
    return TRUE;
failed:
    if (first)
    {
        if (pipefd[0] >= 0) close( pipefd[0] );
        if (pipefd[1] >= 0) close( pipefd[1] );
        __atomic_store_n( &g_input_shm->ready, 0, __ATOMIC_RELEASE );
    }
    return FALSE;
}

static int ios_inject_event( int32_t type, int32_t a, int32_t b, int32_t c )
{
    struct ios_input_event ev = { type, a, b, c };
    ssize_t w;
    if (!ios_input_shm_attach()) return 0;
    if (!igx_input_ready( g_input_shm )) return 0;
    w = write( g_input_shm->fd_write, &ev, sizeof(ev) );
    return (w == sizeof(ev)) ? 1 : 0;
}

__attribute__((visibility("default")))
int igamecx_ios_inject_mouse( int32_t x, int32_t y, uint32_t flags )
{
    return ios_inject_event( IGX_EV_MOUSE, x, y, (int32_t)flags );
}

__attribute__((visibility("default")))
int igamecx_ios_inject_mouse_relative( int32_t dx, int32_t dy, uint32_t flags )
{
    return ios_inject_event( IGX_EV_MOUSE_RELATIVE, dx, dy, (int32_t)flags );
}

__attribute__((visibility("default")))
int igamecx_ios_inject_touch( int32_t x, int32_t y, int32_t contact, int32_t phase )
{
    if (contact < 0 || contact > 255 || phase < 0 || phase > 2) return 0;
    return ios_inject_event( IGX_EV_TOUCH, x, y, contact | (phase << 8) );
}

__attribute__((visibility("default")))
int igamecx_ios_inject_clipboard( int32_t op )
{
    return ios_inject_event( IGX_EV_CLIP, op, 0, 0 );
}

__attribute__((visibility("default")))
int igamecx_ios_inject_key( int32_t vk, int32_t scan, uint32_t flags )
{
    return ios_inject_event( IGX_EV_KEY, vk, scan, (int32_t)flags );
}

__attribute__((visibility("default")))
int igamecx_ios_inject_text( const uint16_t *text, int count, int composing, int cursor )
{
    int i;
    if (count < 0 || count > IGX_TEXT_MAX || (count && !text)) return 0;
    for (i = 0; i < count; i++) if (!ios_inject_event( IGX_EV_TEXT, text[i], 0, 0 )) return 0;
    return ios_inject_event( IGX_EV_TEXT_END, composing != 0, cursor, count );
}

static void igx_post_text( const WCHAR *text, int count, int composing, int cursor )
{
    GUITHREADINFO info = { .cbSize = sizeof(info) };
    HWND hwnd = 0;
    int i = 0;

    if (NtUserGetGUIThreadInfo( 0, &info )) hwnd = info.hwndFocus;
    if (!hwnd) hwnd = NtUserGetForegroundWindow();
    if (!hwnd)
    {
        ERR( "text: no window has the focus, %d character(s) are lost\n", count );
        return;
    }
    do
    {
        int n = count - i < 4 ? count - i : 4, j;
        WPARAM wparam = n | (composing ? IGX_TEXT_MARKED : 0) | (!i ? IGX_TEXT_FIRST : 0) |
                        (i + n == count ? IGX_TEXT_LAST : 0) | ((WPARAM)(cursor & 0xffff) << 16);
        ULONGLONG packed = 0;
        for (j = 0; j < n; j++) packed |= (ULONGLONG)text[i + j] << (16 * j);
        NtUserPostMessage( hwnd, WM_WINE_IOS_TEXT, wparam, packed );
        i += n;
    } while (i < count);
}

static void igx_send_unicode( const WCHAR *text, int count )
{
    INPUT input = {.type = INPUT_KEYBOARD};
    int i;

    for (i = 0; i < count; i++)
    {
        input.ki.wScan = text[i];
        input.ki.dwFlags = KEYEVENTF_UNICODE;
        NtUserSendHardwareInput( 0, 0, &input, 0 );
        input.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        NtUserSendHardwareInput( 0, 0, &input, 0 );
    }
}

static void igx_clipboard_set( HWND hwnd )
{
    const char *dir = getenv( "IGAMECX_WINE_RUNTIME_DIR" );
    struct set_clipboard_params params = {0};
    char path[1024];
    WCHAR *text;
    FILE *file;
    size_t len;

    if (!dir) return;
    snprintf( path, sizeof(path), "%s/igx-clipboard", dir );
    if (!(file = fopen( path, "rb" ))) return;
    if ((text = malloc( (IGX_CLIP_MAX + 1) * sizeof(WCHAR) )))
    {
        len = fread( text, sizeof(WCHAR), IGX_CLIP_MAX, file );
        text[len] = 0;
        params.data = text;
        params.size = (len + 1) * sizeof(WCHAR);
        if (NtUserOpenClipboard( hwnd, 0 ))
        {
            NtUserEmptyClipboard();
            if (NtUserSetClipboardData( CF_UNICODETEXT, 0, &params )) ERR( "clipboard: the text was not taken\n" );
            NtUserCloseClipboard();
        }
        else ERR( "clipboard: another program holds it, the text is not pasted\n" );
        free( text );
    }
    fclose( file );
    unlink( path );
}

static void igx_clipboard_get( HWND hwnd )
{
    void (*give)( const uint16_t *text, int count ) = dlsym( RTLD_DEFAULT, "igamecx_ios_clipboard_text" );
    struct get_clipboard_params params = { .data_only = TRUE };
    WCHAR *text = NULL;
    ULONG len = 0;

    if (!give) return;
    if (NtUserOpenClipboard( hwnd, 0 ))
    {
        params.size = (IGX_CLIP_MAX + 1) * sizeof(WCHAR);
        if ((params.data = text = malloc( params.size )))
        {
            if (NtUserGetClipboardData( CF_UNICODETEXT, &params )) len = params.size / sizeof(WCHAR);
            else if (params.data_size && params.data_size <= IGX_CLIP_MAX * sizeof(WCHAR))
            {
                params.size = params.data_size;
                params.data_size = 0;
                if (NtUserGetClipboardData( CF_UNICODETEXT, &params )) len = params.size / sizeof(WCHAR);
            }
        }
        NtUserCloseClipboard();
    }
    { ULONG n = 0; while (n < len && text[n]) n++; len = n; }
    give( text, len );
    free( text );
}

LRESULT IOS_WindowMessage( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    static __thread WCHAR text[IGX_TEXT_MAX + 1];
    static __thread int len;
    int i, n, composing, cursor;

    if (msg == WM_WINE_IOS_CLIPBOARD)
    {
        if (wparam == 1) igx_clipboard_set( hwnd );
        else igx_clipboard_get( hwnd );
        return 0;
    }
    if (msg != WM_WINE_IOS_TEXT) return 0;
    if (wparam & IGX_TEXT_FIRST) len = 0;
    n = wparam & 0xff;
    for (i = 0; i < n && len < IGX_TEXT_MAX; i++) text[len++] = (WCHAR)((ULONGLONG)lparam >> (16 * i));
    if (!(wparam & IGX_TEXT_LAST)) return 0;
    text[len] = 0;
    composing = (wparam & IGX_TEXT_MARKED) != 0;
    cursor = (wparam >> 16) & 0xffff;
    if (cursor > len) cursor = len;

    if (NtUserGetWindowInputContext( hwnd ) && NtUserQueryWindow( hwnd, WindowDefaultImeWindow ))
    {
        const WCHAR *strings[2] = { composing && len ? text : NULL, !composing && len ? text : NULL };
        NtUserMessageCall( hwnd, WINE_IME_POST_UPDATE, composing ? MAKELONG( cursor, cursor ) : -1,
                           (LPARAM)strings, NULL, NtUserImeDriverCall, FALSE );
    }
    else if (!composing) igx_send_unicode( text, len );
    len = 0;
    return 0;
}

__attribute__((visibility("default")))
int igamecx_ios_activate_foreground(void)
{
    return ios_inject_event( IGX_EV_ACTIVATE, 0, 0, 0 );
}

volatile int g_igx_autoinput_fired = 0;

volatile int g_igx_drag_live = 0;
#define IGX_DRAG_GRACE_TICKS 400

static const char *igx_autoinput_spec(void)
{
    static const char *s; static int inited;
    if (!inited) { inited = 1; s = getenv( "IGAMECX_AUTOINPUT" ); }
    return s;
}

static void *igx_autoinput_heartbeat( void *arg )
{
    (void)arg;
    int i;
    for (i = 0; i < 2400 + IGX_DRAG_GRACE_TICKS; i++)
    {
        struct ios_input_event ev = { IGX_EV_TICK, 0, 0, 0 };
        int drag_live = g_igx_drag_live;
        if (igx_input_ready( __atomic_load_n( &g_input_shm, __ATOMIC_ACQUIRE ) ))
            (void)write( g_input_shm->fd_write, &ev, sizeof(ev) );
        if (!drag_live && i >= 2400) break;
        if (!drag_live && g_igx_autoinput_fired && i > 6) break;
        {
            struct timespec ts = { 0, 150 * 1000 * 1000 };
            while (nanosleep( &ts, &ts ) == -1 && errno == EINTR) {}
        }
    }
    return NULL;
}

static void igx_autoinput_maybe_start(void)
{
    static int started;
    if (started) return;
    if (!igx_autoinput_spec()) return;
    started = 1;
    { pthread_t th; if (pthread_create( &th, NULL, igx_autoinput_heartbeat, NULL ) == 0) pthread_detach( th ); }
}

static void igx_autoinput_dump_one( HWND hwnd, int depth )
{
    WCHAR text[128] = {0}, cls[64] = {0};
    char atext[256] = {0}, acls[128] = {0};
    UNICODE_STRING cs = { 0, sizeof(cls), cls };
    RECT r = {0};
    int i;

    NtUserGetClassName( hwnd, FALSE, &cs );
    NtUserInternalGetWindowText( hwnd, text, ARRAY_SIZE(text) );
    NtUserGetWindowRect( hwnd, &r, 0 );
    for (i = 0; i < 120 && text[i]; i++) atext[i] = (text[i] < 0x80) ? (char)text[i] : '?';
    for (i = 0; i < 60 && cls[i]; i++)   acls[i]  = (cls[i]  < 0x80) ? (char)cls[i]  : '?';
    fprintf( stderr, "[iGameCX WINTREE] %*shwnd=%p id=%d class='%s' text='%s' "
                     "rect=%ld,%ld-%ld,%ld vis=%d en=%d\n",
             depth * 2, "", hwnd, (int)NtUserGetWindowLongW( hwnd, GWLP_ID ),
             acls, atext, (long)r.left, (long)r.top, (long)r.right, (long)r.bottom,
             NtUserIsWindowVisible( hwnd ) ? 1 : 0,
             NtUserIsWindowEnabled( hwnd ) ? 1 : 0 );
}

static void igx_autoinput_dump_tree( HWND parent, int depth )
{
    HWND child = 0;
    int n = 0;

    if (depth > 5) return;
    while ((child = NtUserFindWindowEx( parent, child, NULL, NULL, 0 )) && n++ < 256)
    {
        igx_autoinput_dump_one( child, depth );
        igx_autoinput_dump_tree( child, depth + 1 );
    }
    fflush( stderr );
}

static HWND igx_autoinput_find_id( HWND parent, int want, int depth )
{
    HWND child = 0, hit;
    int n = 0;

    if (depth > 4) return 0;
    while ((child = NtUserFindWindowEx( parent, child, NULL, NULL, 0 )) && n++ < 256)
    {
        if ((int)NtUserGetWindowLongW( child, GWLP_ID ) == want &&
            NtUserIsWindowVisible( child ) && NtUserIsWindowEnabled( child ))
            return child;
        if ((hit = igx_autoinput_find_id( child, want, depth + 1 ))) return hit;
    }
    return 0;
}

#define IGX_DRAG_PRE_MS      150
#define IGX_DRAG_PRESS_MS    100
#define IGX_DRAG_DWELL_MS    150
#define IGX_DRAG_DEFAULT_MS  600
#define IGX_DRAG_SLACK_MS    5000
#define IGX_DRAG_MIN_SAMPLES 3
#define IGX_DRAG_MIN_PX      11

static struct igx_drag_state
{
    int  hold_click;
    NTSTATUS last_status;
    BOOL last_sent;
    BOOL down_sent, up_sent;
    int  phase;
    int  step;
    long t_phase;
    long t_press;
    int  have_press;
    LONG sx, sy;
    LONG ex, ey;
    LONG lx, ly;
    int  dur_ms;
    int  deadline_ms;
    int  moves;
    int  travel;
    int  skipped;
    int  forced;
} g_igx_drag = { .step = -1 };

static void igx_drag_emit( LONG x, LONG y, DWORD extra )
{
    INPUT in;
    memset( &in, 0, sizeof(in) );
    in.type = INPUT_MOUSE;
    in.mi.dx = x;
    in.mi.dy = y;
    in.mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE | extra;
    g_igx_drag.last_status = (NTSTATUS)NtUserSendHardwareInput( 0, 0, &in, 0 );
    g_igx_drag.last_sent = !g_igx_drag.last_status;
    g_igx_drag.lx = x;
    g_igx_drag.ly = y;
}

static int igx_holdclick_parse( const char *spec, int *x, int *y, int *duration )
{
    const char *p = spec;
    long values[3] = {0};
    char *end;
    int i, actions = 0;
    while (*p)
    {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) return 0;
        if (!strncmp( p, "holdclickclient:", sizeof("holdclickclient:") - 1 ))
        {
            if (++actions != 1) return 0;
            p += sizeof("holdclickclient:") - 1;
            for (i = 0; i < 3; i++)
            {
                errno = 0;
                values[i] = strtol( p, &end, 10 );
                if (end == p || errno == ERANGE) return 0;
                if (i < 2) { if (*end != ',') return 0; p = end + 1; }
            }
            p = end;
        }
        else if (*p == '@' || !strncmp( p, "hold:", 5 ))
        {
            long delay;
            p += *p == '@' ? 1 : 5;
            errno = 0;
            delay = strtol( p, &end, 10 );
            if (end == p || errno == ERANGE || delay < 0 || delay > 2147483647) return 0;
            p = end;
        }
        else if (!strncmp( p, "whenclass:", 10 ))
        {
            const char *start = p += 10;
            while (*p && *p != ',' && *p != '@' && *p != ' ') p++;
            if (p == start || p - start >= 64) return 0;
        }
        else if (!strncmp( p, "activate", 8 )) p += 8;
        else return 0;
        if (*p && *p != ',' && *p != ' ' && *p != '@') return 0;
    }
    if (actions != 1 || values[0] < -8192 || values[0] > 8192 ||
        values[1] < -8192 || values[1] > 8192 || values[2] < 1 || values[2] > 10000) return 0;
    *x = values[0]; *y = values[1]; *duration = values[2];
    return 1;
}

static int igx_drag_start( const char *spec, long elapsed_ms, HWND target, int step_index )
{
    int held = strstr( spec, "holdclickclient" ) != NULL;
    int x1 = 0, y1 = 0, x2 = 0, y2 = 0, dur = 0, got = 0;
    POINT pt = { 0, 0 };
    long dx, dy;
    if (held)
    {
        if (!igx_holdclick_parse( spec, &x1, &y1, &dur ))
        {
            fprintf( stderr, "[iGameCX AUTOINPUT] holdclickclient REFUSED spec='%s' "
                             "reason=need x,y,duration_ms; coordinates +-8192, duration 1..10000\n", spec );
            fflush( stderr );
            return 0;
        }
        x2 = x1; y2 = y1;
        got = 5;
    }
    else got = sscanf( strstr( spec, "dragclient:" ) + 11, "%d,%d,%d,%d,%d",
                       &x1, &y1, &x2, &y2, &dur );

    if (got < 4)
    {
        fprintf( stderr, "[iGameCX AUTOINPUT] dragclient REFUSED spec='%s' reason=need "
                         "x1,y1,x2,y2[,travel_ms] (parsed %d)\n", spec, got );
        fflush( stderr );
        return 0;
    }
    if (got < 5 || dur <= 0) dur = IGX_DRAG_DEFAULT_MS;
    if (!held && dur < 50) dur = 50;
    if (dur > 10000) dur = 10000;

    if (x1 < -8192 || x1 > 8192 || y1 < -8192 || y1 > 8192 ||
        x2 < -8192 || x2 > 8192 || y2 < -8192 || y2 > 8192)
    {
        fprintf( stderr, "[iGameCX AUTOINPUT] dragclient REFUSED spec='%s' reason=coordinate "
                         "out of the +-8192 client-px range (%d,%d -> %d,%d)\n",
                 spec, x1, y1, x2, y2 );
        fflush( stderr );
        return 0;
    }
    dx = (long)x2 - (long)x1; if (dx < 0) dx = -dx;
    dy = (long)y2 - (long)y1; if (dy < 0) dy = -dy;
    if (!held && dx < IGX_DRAG_MIN_PX && dy < IGX_DRAG_MIN_PX)
    {
        fprintf( stderr, "[iGameCX AUTOINPUT] dragclient REFUSED spec='%s' reason=travel "
                         "dx=%ld dy=%ld px, both under the %d px a title needs to arm a drag "
                         "(the test is per axis, not a distance); "
                         "use clickclient: if a click is what you meant\n",
                 spec, dx, dy, IGX_DRAG_MIN_PX );
        fflush( stderr );
        return 0;
    }

    if (g_igx_drag.phase)
    {
        fprintf( stderr, "[iGameCX AUTOINPUT] dragclient BUG: starting step=%d while step=%d "
                         "is still in phase %d — releasing the old button first\n",
                 step_index, g_igx_drag.step, g_igx_drag.phase );
        fflush( stderr );
        g_igx_drag.phase = 0;
        g_igx_drag.step  = -1;
        g_igx_drag_live  = 0;
        igx_drag_emit( g_igx_drag.ex, g_igx_drag.ey, MOUSEEVENTF_LEFTUP );
    }

    NtUserMapWindowPoints( target, 0, &pt, 1, 0 );
    g_igx_drag.sx = pt.x + x1;
    g_igx_drag.sy = pt.y + y1;
    g_igx_drag.ex = pt.x + x2;
    g_igx_drag.ey = pt.y + y2;
    g_igx_drag.hold_click  = held;
    g_igx_drag.last_status = STATUS_PENDING;
    g_igx_drag.last_sent   = FALSE;
    g_igx_drag.down_sent = g_igx_drag.up_sent = FALSE;
    g_igx_drag.t_press     = 0;
    g_igx_drag.have_press  = 0;
    g_igx_drag.t_phase     = elapsed_ms;
    g_igx_drag.dur_ms      = dur;
    g_igx_drag.deadline_ms = dur + IGX_DRAG_SLACK_MS +
                            (held ? 0 : IGX_DRAG_PRESS_MS + IGX_DRAG_DWELL_MS);
    g_igx_drag.moves       = 0;
    g_igx_drag.travel      = 0;
    g_igx_drag.skipped     = 0;
    g_igx_drag.forced      = 0;
    g_igx_drag.lx = g_igx_drag.ly = -1;
    g_igx_drag.step        = step_index;
    g_igx_drag.phase       = 1;
    g_igx_drag_live        = 1;

    if (held)
        fprintf( stderr, "[iGameCX AUTOINPUT] holdclickclient start step=%d hwnd=%p "
                         "client=%d,%d screen=%ld,%ld requested=%dms t=%ldms\n",
                 step_index, target, x1, y1, (long)g_igx_drag.sx, (long)g_igx_drag.sy, dur, elapsed_ms );
    else
    {
    fprintf( stderr, "[iGameCX AUTOINPUT] dragclient start step=%d hwnd=%p client %d,%d -> %d,%d "
                     "screen %ld,%ld -> %ld,%ld travel=%dms t=%ldms\n",
             step_index, target, x1, y1, x2, y2,
             (long)g_igx_drag.sx, (long)g_igx_drag.sy,
             (long)g_igx_drag.ex, (long)g_igx_drag.ey, dur, elapsed_ms );
    fprintf( stderr, "[iGameCX AUTOINPUT] dragclient deadline=%dms (schedule %d+%d+%d + %d slack)\n",
             g_igx_drag.deadline_ms, IGX_DRAG_PRESS_MS, dur, IGX_DRAG_DWELL_MS,
             IGX_DRAG_SLACK_MS );
    }
    fflush( stderr );

    igx_drag_emit( g_igx_drag.sx, g_igx_drag.sy, 0 );
    g_igx_drag.moves++;
    return 1;
}

static int igx_holdclick_release( long elapsed_ms, int forced )
{
    struct igx_drag_state *d = &g_igx_drag;
    d->forced = forced;
    d->phase = 0; d->step = -1; g_igx_drag_live = 0;
    igx_drag_emit( d->sx, d->sy, MOUSEEVENTF_LEFTUP );
    d->up_sent = d->last_sent;
    fprintf( stderr, "[iGameCX AUTOINPUT] holdclickclient release t=%ldms at %ld,%ld "
                     "held=%ldms requested=%dms forced=%d sent=%d status=%08x\n",
             elapsed_ms, (long)d->sx, (long)d->sy, elapsed_ms - d->t_press,
             d->dur_ms, forced, d->last_sent, (unsigned int)d->last_status );
    if (!d->down_sent || !d->up_sent)
        fprintf( stderr, "[iGameCX AUTOINPUT] holdclickclient INCOMPLETE down_sent=%d "
                         "up_sent=%d; sequence stopped, release delivery unproven\n",
                 d->down_sent, d->up_sent );
    fflush( stderr );
    return 1;
}

static int igx_drag_tick( long elapsed_ms )
{
    struct igx_drag_state *d = &g_igx_drag;
    long since = elapsed_ms - d->t_phase;

    if (d->phase >= 2 && d->have_press && elapsed_ms - d->t_press > d->deadline_ms)
    {
        if (d->hold_click) return igx_holdclick_release( elapsed_ms, 1 );
        d->forced = 1;
        d->phase = 0; d->step = -1; g_igx_drag_live = 0;
        igx_drag_emit( d->ex, d->ey, MOUSEEVENTF_LEFTUP );
        fprintf( stderr, "[iGameCX AUTOINPUT] dragclient release t=%ldms at %ld,%ld "
                         "moves=%d travel=%d skipped=%d forced=1 (deadline %d ms)\n",
                 elapsed_ms, (long)d->ex, (long)d->ey, d->moves, d->travel, d->skipped,
                 d->deadline_ms );
        fflush( stderr );
        return 1;
    }

    switch (d->phase)
    {
    case 1:
        if (since < IGX_DRAG_PRE_MS) return 0;
        d->t_press    = elapsed_ms;
        d->have_press = 1;
        d->t_phase = elapsed_ms;
        d->phase   = 2;
        igx_drag_emit( d->sx, d->sy, MOUSEEVENTF_LEFTDOWN );
        d->down_sent = d->last_sent;
        fprintf( stderr, "[iGameCX AUTOINPUT] %s press t=%ldms at %ld,%ld sent=%d status=%08x\n",
                 d->hold_click ? "holdclickclient" : "dragclient",
                 elapsed_ms, (long)d->sx, (long)d->sy, d->last_sent, (unsigned int)d->last_status );
        fflush( stderr );
        return 0;

    case 2:
        if (d->hold_click)
        {
            if (since < d->dur_ms) return 0;
            return igx_holdclick_release( elapsed_ms, 0 );
        }
        if (since < IGX_DRAG_PRESS_MS) return 0;
        d->t_phase = elapsed_ms;
        d->phase   = 3;
        return 0;

    case 3:
    {
        long num = since, den = d->dur_ms;
        LONG x, y;
        if (num > den) num = den;
        x = d->sx + (LONG)(((long long)(d->ex - d->sx) * num) / den);
        y = d->sy + (LONG)(((long long)(d->ey - d->sy) * num) / den);
        if (x != d->lx || y != d->ly) { igx_drag_emit( x, y, 0 ); d->moves++; d->travel++; }
        else d->skipped++;
        if (num < den) return 0;
        d->t_phase = elapsed_ms;
        d->phase   = 4;
        fprintf( stderr, "[iGameCX AUTOINPUT] dragclient travelled t=%ldms to %ld,%ld "
                         "moves=%d travel=%d skipped=%d\n",
                 elapsed_ms, (long)x, (long)y, d->moves, d->travel, d->skipped );
        fflush( stderr );
        return 0;
    }

    case 4:
        if (since < IGX_DRAG_DWELL_MS) return 0;
        d->phase = 0; d->step = -1; g_igx_drag_live = 0;
        igx_drag_emit( d->ex, d->ey, MOUSEEVENTF_LEFTUP );
        fprintf( stderr, "[iGameCX AUTOINPUT] dragclient release t=%ldms at %ld,%ld "
                         "moves=%d travel=%d skipped=%d forced=0\n",
                 elapsed_ms, (long)d->ex, (long)d->ey, d->moves, d->travel, d->skipped );
        if (d->travel < IGX_DRAG_MIN_SAMPLES)
            fprintf( stderr, "[iGameCX AUTOINPUT] dragclient DEGRADED: only %d motion "
                             "sample(s) during travel (want >= %d). The guest may have "
                             "seen a jump, not a drag — its message pump is slower than "
                             "the travel time. Lengthen travel_ms.\n",
                     d->travel, IGX_DRAG_MIN_SAMPLES );
        fflush( stderr );
        return 1;

    default:
        fprintf( stderr, "[iGameCX AUTOINPUT] dragclient BUG: phase=%d is not a state; "
                         "releasing at %ld,%ld\n", d->phase, (long)d->ex, (long)d->ey );
        fflush( stderr );
        d->phase = 0; d->step = -1; g_igx_drag_live = 0;
        igx_drag_emit( d->ex, d->ey, MOUSEEVENTF_LEFTUP );
        return 1;
    }
}

static int igx_autoinput_scan_keys( const char *spec, INPUT *inputs )
{
    const char *p = strstr( spec, "scankey" );
    WORD scans[4];
    DWORD flags[4];
    int count = 0, down = 1, up = 1, n = 0, i;
    unsigned int qualifiers = 0;
    const char *q = spec;
    HKL layout = NtUserGetKeyboardLayout( 0 );

    while (q < p)
    {
        const char *end = strchr( q, ',' );
        const char *v;
        if (!end || end >= p) goto invalid;
        if (*q == '@' && !(qualifiers & 1))
        {
            qualifiers |= 1;
            for (v = q + 1; v < end && *v >= '0' && *v <= '9'; v++);
            if (v == q + 1 || v != end) goto invalid;
            if (end - q > 11 || strtoul( q + 1, NULL, 10 ) > 2147483647UL) goto invalid;
        }
        else if (!strncmp( q, "whenclass:", 10 ) && !(qualifiers & 2))
        {
            qualifiers |= 2;
            if (end - q <= 10 || end - q > 73) goto invalid;
            for (v = q + 10; v < end; v++)
                if (!((*v >= 'a' && *v <= 'z') || (*v >= 'A' && *v <= 'Z') ||
                      (*v >= '0' && *v <= '9') || *v == '_')) goto invalid;
        }
        else goto invalid;
        q = end + 1;
    }
    if (q != p) goto invalid;
    if (!strncmp( p, "scankeydown:", 12 )) { up = 0; p += 12; }
    else if (!strncmp( p, "scankeyup:", 10 )) { down = 0; p += 10; }
    else if (!strncmp( p, "scankey:", 8 )) p += 8;
    else goto invalid;

    for (;;)
    {
        char *end;
        unsigned long scan;
        UINT vk;
        if (count == ARRAY_SIZE(scans) || *p < '0' || *p > '9') goto invalid;
        scan = strtoul( p, &end, 0 );
        if (end == p || !((scan >= 1 && scan <= 0x7f) ||
                         (scan >= 0xe001 && scan <= 0xe07f))) goto invalid;
        vk = NtUserMapVirtualKeyEx( scan, MAPVK_VSC_TO_VK_EX, layout );
        if (!vk || vk == 0xff) goto invalid;
        scans[count] = scan;
        flags[count] = KEYEVENTF_SCANCODE;
        if ((scan & 0xff00) == 0xe000 || vk == VK_RSHIFT)
            flags[count] |= KEYEVENTF_EXTENDEDKEY;
        count++;
        if (!*end) break;
        if (*end != '+') goto invalid;
        p = end + 1;
    }
    if (down) for (i = 0; i < count; i++)
    {
        inputs[n].type = INPUT_KEYBOARD;
        inputs[n].ki.wScan = scans[i];
        inputs[n++].ki.dwFlags = flags[i];
    }
    if (up) for (i = count - 1; i >= 0; i--)
    {
        inputs[n].type = INPUT_KEYBOARD;
        inputs[n].ki.wScan = scans[i];
        inputs[n++].ki.dwFlags = flags[i] | KEYEVENTF_KEYUP;
    }
    return n;
invalid:
    fprintf( stderr, "[iGameCX AUTOINPUT] REFUSED physical-key spec='%s'\n", spec );
    return -1;
}

static void igx_autoinput_try_fire_locked(void)
{
    static char specbuf[512];
    static const char *steps[16];
    static struct timespec t0;
    static int step_count, step_index, inited;
    static long cond_since_ms = -1;
    static int  cond_step = -1;
    const char *spec = igx_autoinput_spec();
    struct timespec now;
    long elapsed_ms;
    HWND fg, target;
    INPUT in[8];
    int n = 0, k, physical = 0;

    if (!spec) return;
    if (!inited)
    {
        char *p;
        inited = 1;
        if (strstr( spec, "scankey" ))
        {
            const char *s;
            unsigned int count = 1;
            for (s = spec; *s; s++) if (*s == ';') count++;
            if (strlen( spec ) >= sizeof(specbuf) || count > ARRAY_SIZE(steps))
            {
                fprintf( stderr, "[iGameCX AUTOINPUT] REFUSED physical-key schedule: bytes=%lu steps=%u\n",
                         (unsigned long)strlen( spec ), count );
                g_igx_autoinput_fired = 1;
                return;
            }
        }
        clock_gettime( CLOCK_MONOTONIC, &t0 );
        fprintf( stderr, "[iGameCX AUTOINPUT] clock t0 = %lld ns (CLOCK_MONOTONIC) spec='%s'\n",
                 (long long)t0.tv_sec * 1000000000LL + t0.tv_nsec, spec );
        fflush( stderr );
        snprintf( specbuf, sizeof(specbuf), "%s", spec );
        steps[step_count++] = specbuf;
        for (p = specbuf; *p && step_count < (int)ARRAY_SIZE(steps); p++)
        {
            if (*p != ';') continue;
            *p = 0;
            while (p[1] == ' ') p++;
            steps[step_count++] = p + 1;
        }
    }
    if (step_index >= step_count) { g_igx_autoinput_fired = 1; return; }
    spec = steps[step_index];

    clock_gettime( CLOCK_MONOTONIC, &now );
    elapsed_ms = (long)((now.tv_sec - t0.tv_sec) * 1000 +
                        (now.tv_nsec - t0.tv_nsec) / 1000000);

    if (g_igx_drag.step == step_index && g_igx_drag.phase)
    {
        if (!igx_drag_tick( elapsed_ms )) return;
        step_index++;
        fprintf( stderr, "[iGameCX AUTOINPUT] fired step %d/%d spec='%s' (%s) t=%ldms\n",
                 step_index, step_count, spec, g_igx_drag.hold_click ?
                     (g_igx_drag.down_sent && g_igx_drag.up_sent ? "held-click sent" : "held-click INCOMPLETE") :
                     "drag", elapsed_ms );
        fflush( stderr );
        if (step_index >= step_count) g_igx_autoinput_fired = 1;
        return;
    }

    if (strstr( spec, "scankey" ))
    {
        memset( in, 0, sizeof(in) );
        if (igx_autoinput_scan_keys( spec, in ) < 0)
        {
            step_index++;
            fprintf( stderr, "[iGameCX AUTOINPUT] fired step %d/%d spec='%s' n=0 t=%ldms\n",
                     step_index, step_count, spec, elapsed_ms );
            return;
        }
        physical = 1;
    }
    { const char *at = strchr( spec, '@' );
      if (at && elapsed_ms < atoi( at + 1 )) return; }
    fg = NtUserGetForegroundWindow();

    { const char *wc = strstr( spec, "whenclass:" );
      const char *hold = strstr( spec, "hold:" );
      if (step_index != cond_step) { cond_step = step_index; cond_since_ms = -1; }
      if (wc)
      {
          char want[64], cls[128];
          size_t i;
          for (i = 0; i + 1 < sizeof(want); i++)
          {
              char c = wc[10 + i];
              if (!c || c == ',' || c == '@' || c == ';' || c == ' ') break;
              want[i] = c;
          }
          want[i] = 0;
          igx_win_class_a( fg, cls, sizeof(cls) );
          if (!i || !strstr( cls, want ))
          {
              cond_since_ms = -1;
              return;
          }
      }
      if (cond_since_ms < 0) cond_since_ms = elapsed_ms;
      if (hold && elapsed_ms - cond_since_ms < atoi( hold + 5 )) return;
    }
    if (!strncmp( spec, "dump", 4 ))
    {
        fprintf( stderr, "[iGameCX WINTREE] ==== desktop tree (fg=%p) ====\n", fg );
        igx_autoinput_dump_tree( NtUserGetDesktopWindow(), 0 );
        step_index++;
        return;
    }
    target = fg;
    if (!target || !NtUserIsWindowVisible( target ) || !NtUserIsWindowEnabled( target ))
        return;

    if (!physical && strstr( spec, "activate" )) NtUserSetForegroundWindow( target );

    if (!strncmp( spec, "text:", 5 ) || !strncmp( spec, "mark:", 5 ))
    {
        uint16_t units[IGX_TEXT_MAX];
        const char *p = spec + 5;
        int count = 0;
        char *end;

        while (count < IGX_TEXT_MAX)
        {
            unsigned long unit = strtoul( p, &end, 16 );
            if (end == p) break;
            units[count++] = unit;
            if (*end != '.') break;
            p = end + 1;
        }
        igamecx_ios_inject_text( units, count, spec[0] == 'm', count );
        step_index++;
        fprintf( stderr, "[iGameCX AUTOINPUT] fired step %d/%d spec='%s' n=%d t=%ldms\n",
                 step_index, step_count, spec, count, elapsed_ms );
        return;
    }

    if (!strncmp( spec, "paste:", 6 ) || !strncmp( spec, "copy", 4 ))
    {
        const char *dir = getenv( "IGAMECX_WINE_RUNTIME_DIR" );
        char path[1024];
        FILE *file;

        if (spec[0] == 'p' && dir)
        {
            const char *p;
            snprintf( path, sizeof(path), "%s/igx-clipboard", dir );
            if ((file = fopen( path, "wb" )))
            {
                for (p = spec + 6; *p && *p != '@'; p++) { WCHAR c = (unsigned char)*p; fwrite( &c, sizeof(c), 1, file ); }
                fclose( file );
            }
        }
        igamecx_ios_inject_clipboard( spec[0] == 'p' ? 1 : 2 );
        step_index++;
        fprintf( stderr, "[iGameCX AUTOINPUT] fired step %d/%d spec='%s' t=%ldms\n",
                 step_index, step_count, spec, elapsed_ms );
        return;
    }

    if (!strncmp( spec, "mouse:", 6 ))
    {
        unsigned int mflags = 0;
        int data = 0, dx = 0, dy = 0;

        if (sscanf( spec + 6, "%x,%d,%d,%d", &mflags, &data, &dx, &dy ) == 4)
            igamecx_ios_inject_mouse_relative( dx, dy, (mflags & 0xffff) | ((uint32_t)data << 16) );
        step_index++;
        fprintf( stderr, "[iGameCX AUTOINPUT] fired step %d/%d spec='%s' t=%ldms\n",
                 step_index, step_count, spec, elapsed_ms );
        return;
    }

    if (!strncmp( spec, "touch:", 6 ))
    {
        char phase = spec[6];
        int contact = 0, x = 0, y = 0;

        if (sscanf( spec + 7, ",%d,%d,%d", &contact, &x, &y ) == 3)
            igamecx_ios_inject_touch( x, y, contact, phase == 'd' ? 0 : phase == 'm' ? 1 : 2 );
        step_index++;
        fprintf( stderr, "[iGameCX AUTOINPUT] fired step %d/%d spec='%s' t=%ldms\n",
                 step_index, step_count, spec, elapsed_ms );
        return;
    }

    memset( in, 0, sizeof(in) );
    if (physical)
    {
        n = igx_autoinput_scan_keys( spec, in );
    }
    else if (strstr( spec, "holdclickclient" ) || strstr( spec, "dragclient:" ))
    {
        if (igx_drag_start( spec, elapsed_ms, target, step_index )) return;
        n = 0;
    }
    else if (strstr( spec, "clickid:" ))
    {
        int want = atoi( strstr( spec, "clickid:" ) + 8 );
        static HWND cached_ctl; static int cached_id;
        HWND ctl;
        RECT r;
        ctl = igx_autoinput_find_id( target, want, 0 );
        if (!ctl) ctl = igx_autoinput_find_id( NtUserGetDesktopWindow(), want, 0 );
        if (!ctl && cached_id == want && cached_ctl &&
            NtUserIsWindowVisible( cached_ctl ) && NtUserIsWindowEnabled( cached_ctl ))
            ctl = cached_ctl;
        if (ctl) { cached_ctl = ctl; cached_id = want; }
        if (!ctl)
        {
            fprintf( stderr, "[iGameCX AUTOINPUT] clickid:%d not found under %p yet\n", want, target );
            fflush( stderr );
            return;
        }
        if (!NtUserGetWindowRect( ctl, &r, 0 )) return;
        in[0].type = INPUT_MOUSE;
        in[0].mi.dx = (r.left + r.right) / 2;
        in[0].mi.dy = (r.top + r.bottom) / 2;
        in[0].mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE | MOUSEEVENTF_LEFTDOWN;
        in[1] = in[0];
        in[1].mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE | MOUSEEVENTF_LEFTUP;
        n = 2;
        fprintf( stderr, "[iGameCX AUTOINPUT] clickid:%d hwnd=%p rect=%ld,%ld-%ld,%ld -> (%ld,%ld)\n",
                 want, ctl, (long)r.left, (long)r.top, (long)r.right, (long)r.bottom,
                 (long)in[0].mi.dx, (long)in[0].mi.dy );
        fflush( stderr );
    }
    else if (strstr( spec, "clickclient:" ))
    {
        POINT pt = {0, 0};
        int cx = 0, cy = 0;
        sscanf( strstr( spec, "clickclient:" ) + 12, "%d,%d", &cx, &cy );
        NtUserMapWindowPoints( target, 0, &pt, 1, 0 );
        in[0].type = INPUT_MOUSE;
        in[0].mi.dx = pt.x + cx;
        in[0].mi.dy = pt.y + cy;
        in[0].mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE | MOUSEEVENTF_LEFTDOWN;
        in[1] = in[0];
        in[1].mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE | MOUSEEVENTF_LEFTUP;
        n = 2;
        fprintf( stderr, "[iGameCX AUTOINPUT] clickclient %d,%d of %p -> screen %ld,%ld\n",
                 cx, cy, target, (long)in[0].mi.dx, (long)in[0].mi.dy );
        fflush( stderr );
    }
    else if (strstr( spec, "click:" ))
    {
        extern unsigned int igamecx_ios_framebuffer_width, igamecx_ios_framebuffer_height;
        int nx = 0, ny = 0;
        LONG fbw = (LONG)igamecx_ios_framebuffer_width, fbh = (LONG)igamecx_ios_framebuffer_height;
        sscanf( strstr( spec, "click:" ) + 6, "%d,%d", &nx, &ny );
        if (fbw <= 0) fbw = 1024;
        if (fbh <= 0) fbh = 768;
        in[0].type = INPUT_MOUSE;
        in[0].mi.dx = (LONG)(((int64_t)nx * fbw) >> 16);
        in[0].mi.dy = (LONG)(((int64_t)ny * fbh) >> 16);
        in[0].mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE | MOUSEEVENTF_LEFTDOWN;
        in[1] = in[0];
        in[1].mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE | MOUSEEVENTF_LEFTUP;
        n = 2;
    }
    else if (strstr( spec, "pad:" ) || strstr( spec, "pad1:" ) || strstr( spec, "pad2:" ) || strstr( spec, "pad3:" ) ||
             strstr( spec, "padoff" ))
    {
        static struct igamecx_pad_state *pads;
        const char *off = strstr( spec, "padoff" );
        const char *v = off ? off + 6 : strstr( spec, "pad" ) + 3;
        unsigned int slot = 0;
        char *e;

        if (*v >= '0' && *v < '0' + IGX_PAD_COUNT) slot = *v++ - '0';
        if (*v == ':') v++;
        if (!pads)
        {
            void *m = igamecx_shared_map_impl( IGX_PAD_SHM_NAME, IGX_PAD_SHM_LEAF, IGX_PAD_SHM_SIZE, NULL );
            if (m && m != MAP_FAILED) pads = m;
        }
        if (pads)
        {
            struct igamecx_pad_state *pad = pads + slot;
            unsigned long b = off ? 0 : strtoul( v, &e, 0 );
            long lx = 0, ly = 0;
            if (!off && *e == ',') { lx = strtol( e + 1, &e, 0 ); if (*e == ',') ly = strtol( e + 1, &e, 0 ); }
            pad->lx = lx; pad->ly = ly; pad->rx = pad->ry = 0; pad->lt = pad->rt = 0;
            pad->hat_x = pad->hat_y = 0;
            pad->buttons = (uint32_t)b; pad->vendor_buttons = 0;
            pad->connected = !off;
            pad->writer_pid = (uint32_t)getpid();
            pad->version = IGX_PAD_SHM_VERSION; pad->size = sizeof(*pad);
            __sync_synchronize();
            pad->magic = IGX_PAD_SHM_MAGIC; pad->seq = pad->seq + 1;
        }
        else fprintf( stderr, "[iGameCX AUTOINPUT] pad: could not map the pad state\n" );
        n = 0;
    }
    else if (strstr( spec, "key:" ) || strstr( spec, "keydown:" ) || strstr( spec, "keyup:" ))
    {
        int only_down = (strstr( spec, "keydown:" ) != NULL);
        int only_up   = (strstr( spec, "keyup:" ) != NULL);
        const char *v = strchr( strstr( spec, "key" ), ':' ) + 1;
        WORD vks[4];
        int nvk = 0, j;

        while (nvk < (int)ARRAY_SIZE(vks))
        {
            vks[nvk++] = (WORD)((v[0] == '0' && (v[1] == 'x' || v[1] == 'X'))
                                ? strtol( v + 2, NULL, 16 ) : atoi( v ));
            if (!(v = strchr( v, '+' ))) break;
            v++;
        }
        if (!only_up)
            for (j = 0; j < nvk; j++)
            {
                in[n].type = INPUT_KEYBOARD;
                in[n].ki.wVk = vks[j];
                n++;
            }
        if (!only_down)
            for (j = 0; j < nvk; j++)
            {
                in[n].type = INPUT_KEYBOARD;
                in[n].ki.wVk = vks[nvk - 1 - j];
                in[n].ki.dwFlags = KEYEVENTF_KEYUP;
                n++;
            }
    }
    else if (strstr( spec, "noinput" ) ||
             (strstr( spec, "activate" ) && !strstr( spec, "enter" )))
    {
        n = 0;
    }
    else
    {
        in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_RETURN;
        in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = VK_RETURN; in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        n = 2;
    }
    for (k = 0; k < n; k++) NtUserSendHardwareInput( 0, 0, &in[k], 0 );
    step_index++;
    if (step_index >= step_count) g_igx_autoinput_fired = 1;
    {
        GUITHREADINFO gti = { sizeof(gti) };
        DWORD tid = fg ? NtUserGetWindowThread( fg, NULL ) : 0;
        if (!tid || !NtUserGetGUIThreadInfo( tid, &gti )) memset( &gti, 0, sizeof(gti) );
        fprintf( stderr, "[iGameCX AUTOINPUT] fired step %d/%d spec='%s' fg=%p "
                         "fgtid=%04x focus=%p active=%p target=%p n=%d t=%ldms tick=%u\n",
                 step_index, step_count, spec, fg, (unsigned int)tid,
                 gti.hwndFocus, gti.hwndActive, target, n, elapsed_ms, (unsigned int)NtGetTickCount() );
    }
    fflush( stderr );
}

static void igx_autoinput_try_fire(void)
{
    static int busy;
    if (__atomic_exchange_n( &busy, 1, __ATOMIC_ACQ_REL )) return;
    igx_autoinput_try_fire_locked();
    __atomic_store_n( &busy, 0, __ATOMIC_RELEASE );
}

double igx_mode_scale( POINT *mode, POINT *desktop )
{
    extern unsigned int igamecx_ios_framebuffer_width, igamecx_ios_framebuffer_height;

    desktop->x = igamecx_ios_framebuffer_width ? igamecx_ios_framebuffer_width : 1024;
    desktop->y = igamecx_ios_framebuffer_height ? igamecx_ios_framebuffer_height : 768;
    mode->x = NtUserGetSystemMetrics( SM_CXSCREEN );
    mode->y = NtUserGetSystemMetrics( SM_CYSCREEN );
    if (mode->x <= 0 || mode->y <= 0) *mode = *desktop;
    return min( (double)desktop->x / mode->x, (double)desktop->y / mode->y );
}

static POINT igx_to_desktop( LONG x, LONG y )
{
    POINT mode, desktop, pt;
    double scale = igx_mode_scale( &mode, &desktop );

    pt.x = lround( (x - mode.x / 2.0) * scale + desktop.x / 2.0 );
    pt.y = lround( (y - mode.y / 2.0) * scale + desktop.y / 2.0 );
    return pt;
}

RECT igx_pointer_area(void)
{
    extern unsigned int igamecx_ios_framebuffer_width, igamecx_ios_framebuffer_height;
    static ios_owns_layer_fn owns_fn;
    static int owns_tried;
    RECT area = { 0, 0, igamecx_ios_framebuffer_width ? igamecx_ios_framebuffer_width : 1024,
                  igamecx_ios_framebuffer_height ? igamecx_ios_framebuffer_height : 768 };

    if (!owns_tried)
    {
        igx_host_presentation_get_v1_fn get =
            (igx_host_presentation_get_v1_fn)dlsym( RTLD_DEFAULT, "igx_host_presentation_get_v1" );
        const igx_host_presentation_v1 *svc = get ? get() : NULL;
        owns_tried = 1;
        if (svc && svc->version >= 1 && svc->struct_size >= IGX_PRESENTATION_BASE_SIZE && igx_self_slot() > 0)
            owns_fn = (ios_owns_layer_fn)svc->presenter_visible;
        else
            owns_fn = (ios_owns_layer_fn)dlsym( RTLD_DEFAULT, "igamecx_ios_vulkan_owns_layer" );
        if (!owns_fn) WARN( "igamecx_ios_vulkan_owns_layer not exported — touch stays on "
                            "the desktop mapping even under a presenter\n" );
    }
    if (owns_fn && owns_fn())
    {
        HWND fg = NtUserGetForegroundWindow();
        RECT cr = {0};
        POINT org = {0, 0};
        if (fg && NtUserGetClientRect( fg, &cr, NtUserGetDpiForWindow( fg ) ) && NtUserClientToScreen( fg, &org ) &&
            cr.right > cr.left && cr.bottom > cr.top)
        {
            POINT from = igx_to_desktop( org.x, org.y );
            POINT to = igx_to_desktop( org.x + cr.right - cr.left, org.y + cr.bottom - cr.top );
            area.left = from.x;
            area.top = from.y;
            area.right = to.x;
            area.bottom = to.y;
            igx_touch_route = "presenter-client";
            igx_touch_hwnd  = fg;
        }
    }
    return area;
}

void igx_cursor_refresh(void)
{
    POINT pt;

    if (!NtUserGetCursorPos( &pt )) return;
    pt = igx_to_desktop( pt.x, pt.y );
    igx_cursor_moved( pt.x, pt.y );
}

static void igx_pointer_publish(void)
{
    INPUT flush = { .type = INPUT_MOUSE, .mi.dwFlags = MOUSEEVENTF_MOVE_NOCOALESCE };

    NtUserSendHardwareInput( 0, 0, &flush, 0 );
    igx_cursor_refresh();
}

BOOL ios_drain_mouse_events( void )
{
    static WCHAR typed[IGX_TEXT_MAX];
    static int typed_len;
    struct ios_input_event ev;
    BOOL any = FALSE, mouse = FALSE;
    int fd_r;

    if (!ios_event_queue_init() || !igx_input_ready( g_input_shm )) return FALSE;
    fd_r = g_input_shm->fd_read;
    if (fd_r < 0) return FALSE;
    if (__atomic_exchange_n( &g_input_shm->drain_busy, 1, __ATOMIC_ACQ_REL )) return FALSE;

    while (1)
    {
        ssize_t r = read( fd_r, &ev, sizeof(ev) );
        if (r != sizeof(ev)) break;

        if (ev.type == IGX_EV_MOUSE)
        {
            extern unsigned int igamecx_ios_framebuffer_width, igamecx_ios_framebuffer_height;
            INPUT input = {0};
            LONG fbw = (LONG)igamecx_ios_framebuffer_width;
            LONG fbh = (LONG)igamecx_ios_framebuffer_height;
            if (fbw <= 0) fbw = 1024;
            if (fbh <= 0) fbh = 768;
            input.type   = INPUT_MOUSE;
            {
                RECT area = igx_pointer_area();
                input.mi.dx = area.left + (LONG)(((int64_t)ev.a * (area.right - area.left)) >> 16);
                input.mi.dy = area.top + (LONG)(((int64_t)ev.b * (area.bottom - area.top)) >> 16);
            }
            input.mi.dwFlags = ((DWORD)ev.c & 0xffff) | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE;
            if (ev.c & (MOUSEEVENTF_WHEEL | MOUSEEVENTF_HWHEEL))
                input.mi.mouseData = (DWORD)(INT)(SHORT)((UINT)ev.c >> 16);

            TRACE( "drain mouse norm=(%d,%d) -> px=(%ld,%ld) flags=%#x fb=%ldx%ld\n",
                   ev.a, ev.b, (long)input.mi.dx, (long)input.mi.dy, (unsigned int)ev.c,
                   (long)fbw, (long)fbh );
            {
                static unsigned igx_touch_n;
                if (++igx_touch_n <= 8)
                {
                    HWND hit = igx_touch_hwnd;
                    RECT wr = {0}, cr = {0};
                    POINT org = {0, 0};
                    if (hit)
                    {
                        UINT dpi = NtUserGetDpiForWindow( hit );
                        NtUserGetWindowRect( hit, &wr, dpi );
                        NtUserGetClientRect( hit, &cr, dpi );
                        NtUserClientToScreen( hit, &org );
                    }
                    ERR( "iGameCX P6-190 touch #%u route=%s route_hwnd=%p norm=(%d,%d) screen=(%ld,%ld) screen_size=%ldx%ld "
                         "routed_hwnd=%p window=(%ld,%ld)-(%ld,%ld) client=%ldx%ld client_origin=(%ld,%ld) "
                         "client_pt=(%ld,%ld)\n",
                         igx_touch_n, igx_touch_route, igx_touch_hwnd,
                         ev.a, ev.b, (long)input.mi.dx, (long)input.mi.dy,
                         (long)fbw, (long)fbh, hit,
                         (long)wr.left, (long)wr.top, (long)wr.right, (long)wr.bottom,
                         (long)(cr.right - cr.left), (long)(cr.bottom - cr.top),
                         (long)org.x, (long)org.y,
                         (long)(input.mi.dx - org.x), (long)(input.mi.dy - org.y) );
                }
            }

            NtUserSendHardwareInput( 0, 0, &input, 0 );
            any = mouse = TRUE;
        }
        else if (ev.type == IGX_EV_MOUSE_RELATIVE)
        {
            INPUT input = {0};
            POINT mode, desktop;
            input.type       = INPUT_MOUSE;
            input.mi.dx      = lround( ev.a * igx_mode_scale( &mode, &desktop ) );
            input.mi.dy      = lround( ev.b * igx_mode_scale( &mode, &desktop ) );
            input.mi.dwFlags = (DWORD)ev.c & 0xffff & ~MOUSEEVENTF_ABSOLUTE;
            if (ev.a || ev.b) input.mi.dwFlags |= MOUSEEVENTF_MOVE;
            if (ev.c & (MOUSEEVENTF_WHEEL | MOUSEEVENTF_HWHEEL)) input.mi.mouseData = (DWORD)(INT)(SHORT)((UINT)ev.c >> 16);
            if (ev.c & (MOUSEEVENTF_XDOWN | MOUSEEVENTF_XUP)) input.mi.mouseData = (UINT)ev.c >> 16;
            if (input.mi.dwFlags) NtUserSendHardwareInput( 0, 0, &input, 0 );
            any = mouse = TRUE;
        }
        else if (ev.type == IGX_EV_TOUCH)
        {
            INPUT input = {.type = INPUT_HARDWARE};
            RECT area = igx_pointer_area(), screen = NtUserGetVirtualScreenRect( MDT_RAW_DPI );
            int phase = (ev.c >> 8) & 0xff, width = screen.right - screen.left, height = screen.bottom - screen.top;
            LONG x = area.left + (LONG)(((int64_t)ev.a * (area.right - area.left)) >> 16);
            LONG y = area.top + (LONG)(((int64_t)ev.b * (area.bottom - area.top)) >> 16);
            UINT flags = POINTER_MESSAGE_FLAG_INRANGE;

            if (width <= 0 || height <= 0) continue;
            x = max( 0, min( 65535, ((x - screen.left) * 65535 + width - 1) / width ) );
            y = max( 0, min( 65535, ((y - screen.top) * 65535 + height - 1) / height ) );
            if (phase != 2) flags |= POINTER_MESSAGE_FLAG_INCONTACT | POINTER_MESSAGE_FLAG_FIRSTBUTTON;
            if (!phase) flags |= POINTER_MESSAGE_FLAG_NEW;
            input.hi.uMsg = !phase ? WM_POINTERDOWN : phase == 1 ? WM_POINTERUPDATE : WM_POINTERUP;
            input.hi.wParamL = (ev.c & 0xff) + 2;
            input.hi.wParamH = flags;
            NtUserSendHardwareInput( 0, 0, &input, MAKELPARAM( x, y ) );
            any = mouse = TRUE;
        }
        else if (ev.type == IGX_EV_CLIP)
        {
            GUITHREADINFO info = { .cbSize = sizeof(info) };
            HWND hwnd = 0;

            if (NtUserGetGUIThreadInfo( 0, &info )) hwnd = info.hwndFocus;
            if (!hwnd) hwnd = NtUserGetForegroundWindow();
            if (hwnd) NtUserPostMessage( hwnd, WM_WINE_IOS_CLIPBOARD, ev.a, 0 );
            else ERR( "clipboard: no program window to do it in\n" );
            any = TRUE;
        }
        else if (ev.type == IGX_EV_KEY)
        {
            INPUT input = {0};
            input.type       = INPUT_KEYBOARD;
            input.ki.wVk     = (WORD)ev.a;
            input.ki.wScan   = (WORD)ev.b;
            input.ki.dwFlags = (DWORD)ev.c;

            if (!(ev.c & (KEYEVENTF_UNICODE | KEYEVENTF_EXTENDEDKEY)) && ev.b &&
                LOWORD(NtUserGetKeyboardLayout( 0 )) == MAKELANGID( LANG_JAPANESE, SUBLANG_JAPANESE_JAPAN ))
            {
                UINT vk = NtUserMapVirtualKeyEx( ev.b, MAPVK_VSC_TO_VK, NtUserGetKeyboardLayout( 0 ) );
                if (vk >= VK_OEM_1 || vk == VK_KANJI || vk == VK_CONVERT || vk == VK_NONCONVERT) input.ki.wVk = vk;
            }

            TRACE( "drain key vk=%#x scan=%#x flags=%#x\n",
                   (unsigned int)ev.a, (unsigned int)ev.b, (unsigned int)ev.c );

            NtUserSendHardwareInput( 0, 0, &input, 0 );
            any = TRUE;
        }
        else if (ev.type == IGX_EV_TEXT)
        {
            if (typed_len < IGX_TEXT_MAX) typed[typed_len++] = (WCHAR)ev.a;
            any = TRUE;
        }
        else if (ev.type == IGX_EV_TEXT_END)
        {
            int count = ev.c >= 0 && ev.c <= typed_len ? ev.c : typed_len;
            igx_post_text( typed + typed_len - count, count, ev.a, ev.b );
            typed_len = 0;
            any = TRUE;
        }
        else if (ev.type == IGX_EV_ACTIVATE)
        {
            HWND fg = NtUserGetForegroundWindow();
            if (fg && NtUserIsWindowVisible( fg ) && NtUserIsWindowEnabled( fg ))
            {
                NtUserSetForegroundWindow( fg );
                TRACE( "drain activate hwnd=%p\n", fg );
            }
            else ERR( "activate: no visible, enabled foreground window yet — "
                      "keyboard events still have no destination\n" );
            any = TRUE;
        }
        else if (ev.type == IGX_EV_TICK)
        {
            igx_autoinput_try_fire();
            any = TRUE;
        }
    }
    if (mouse) igx_pointer_publish();
    __atomic_store_n( &g_input_shm->drain_busy, 0, __ATOMIC_RELEASE );
    return any;
}

BOOL IOS_CreateWindow( HWND hwnd )
{
    TRACE( "hwnd=%p\n", hwnd );
    if (ios_event_queue_init())
    {
        static int clip_done = 0;
        if (!clip_done)
        {
            NtUserClipCursor( NULL );
            clip_done = 1;
            TRACE( "IOS_CreateWindow: NtUserClipCursor(NULL) issued\n" );
        }
        igx_autoinput_maybe_start();
    }
    return TRUE;
}

void IOS_DestroyWindow( HWND hwnd )
{
    DWORD fill;
    int repair = can_restore_empty_frame(&fill);
    RECT painted;
    int had_paint = 0;
    uint32_t stamp = 0;
    struct igx_foreign_window foreign[IGX_FOREIGN_WINDOWS];
    int nforeign = igx_foreign_windows( foreign );
    struct ios_win_data *data;
    TRACE( "hwnd=%p\n", hwnd );
    if (igx_wintrace_level() >= 2)
    {
        fprintf( stderr, "[iGameCX WINEV] destroy hwnd=%p fg=%p\n",
                 hwnd, NtUserGetForegroundWindow() );
        fflush( stderr );
    }
    pthread_mutex_lock( &g_win_list_lock );
    data = find_win_data(hwnd);
    if (data && data->has_painted_rect) { painted = data->painted_rect; stamp = data->stamp; had_paint = 1; }
    free_win_data( hwnd );
    if (repair && had_paint) restore_empty_frame(&painted, fill, foreign, nforeign);
    pthread_mutex_unlock( &g_win_list_lock );
    igx_focus_publish();
    if (had_paint) igx_uncover( hwnd, &painted, stamp );
}

void IOS_ActivateWindow( HWND hwnd, HWND previous )
{
    TRACE( "hwnd=%p previous=%p\n", hwnd, previous );
    {
        static int said_top, said_behind;
        struct ios_win_data *d;
        HWND head = NULL;
        int behind = 0;

        pthread_mutex_lock( &g_win_list_lock );
        if (g_win_list) head = g_win_list->hwnd;
        for (d = g_win_list; d; d = d->next)
        {
            if (d->hwnd == hwnd) break;
            if (d->paints) behind++;
        }
        pthread_mutex_unlock( &g_win_list_lock );

        if (!behind)
        {
            if (!said_top++)
                ERR( "iGameCX wineios: activate %p -- already front-most, so the dropped raise "
                     "is redundant here (head=%p)\n", hwnd, head );
        }
        else if (!said_behind++)
            ERR( "iGameCX wineios: activate %p -- but %d PAINTING window(s) are ahead of it in "
                 "the compositing order (head=%p) and this driver ignores pActivateWindow, so it "
                 "stays behind them while the guest thinks it is in front\n",
                 hwnd, behind, head );
    }
    if (igx_wintrace_level() >= 2)
    {
        char cls[128];
        igx_win_class_a( hwnd, cls, sizeof(cls) );
        fprintf( stderr, "[iGameCX WINEV] activate hwnd=%p ('%s') previous=%p tid=%04x\n",
                 hwnd, cls, previous, (unsigned int)GetCurrentThreadId() );
        fflush( stderr );
    }
}

BOOL IOS_WindowPosChanging( HWND hwnd, UINT swp_flags, BOOL shaped, const struct window_rects *rects )
{
    struct ios_win_data *data;

    TRACE( "hwnd=%p swp=%#x shaped=%d\n", hwnd, swp_flags, shaped );
    pthread_mutex_lock( &g_win_list_lock );
    data = alloc_win_data( hwnd );
    (void)rects;
    pthread_mutex_unlock( &g_win_list_lock );
    return data != NULL;
}

void IOS_WindowPosChanged( HWND hwnd, HWND insert_after, HWND owner_hint, UINT swp_flags,
                           const struct window_rects *new_rects, struct window_surface *surface )
{
    BOOL expose_moved = FALSE;
    struct igx_foreign_window foreign[IGX_FOREIGN_WINDOWS];
    int nforeign = 0, uncovered = 0;
    uint32_t old_stamp = 0;
    RECT left_behind = {0, 0, 0, 0};
    (void)owner_hint;
    TRACE( "hwnd=%p swp=%#x\n", hwnd, swp_flags );

    if (igx_wintrace_level() >= 2)
    {
        LONG style = NtUserGetWindowLongW( hwnd, GWL_STYLE );
        if (!(style & WS_CHILD))
        {
            char cls[128];
            igx_win_class_a( hwnd, cls, sizeof(cls) );
            fprintf( stderr, "[iGameCX WINEV] pos hwnd=%p ('%s') swp=%#x after=%p "
                             "style=%#lx ex=%#lx win=%ld,%ld-%ld,%ld surf=%d fg=%p tid=%04x\n",
                     hwnd, cls, swp_flags, insert_after, (long)style,
                     (long)NtUserGetWindowLongW( hwnd, GWL_EXSTYLE ),
                     (long)new_rects->window.left,  (long)new_rects->window.top,
                     (long)new_rects->window.right, (long)new_rects->window.bottom,
                     surface != NULL, NtUserGetForegroundWindow(),
                     (unsigned int)GetCurrentThreadId() );
            fflush( stderr );
        }
    }

    {
        LONG style = NtUserGetWindowLongW( hwnd, GWL_STYLE );
        int visible = (style & WS_VISIBLE) != 0;
        HWND parent = NtUserGetAncestor(hwnd, GA_PARENT);
        int top_level = !parent || parent == NtUserGetDesktopWindow();
        DWORD fill;
        int repair = can_restore_empty_frame(&fill);

        if (top_level && visible) igx_cursor_refresh();
        if (top_level) nforeign = igx_foreign_windows( foreign );
        pthread_mutex_lock( &g_win_list_lock );
        {
            struct ios_win_data *data = find_win_data( hwnd );
            if (data)
            {
                const struct window_rects *old = &data->rects;
                const int was_shown = igx_focus_counts( data );
                old_stamp = data->stamp;
                left_behind = data->rects.visible;
                expose_moved = visible && data->visible && top_level && data->top_level &&
                    surface && surface->funcs == &ios_surface_funcs &&
                    !(swp_flags & (SWP_NOREDRAW | SWP_NOCOPYBITS | SWP_FRAMECHANGED | SWP_STATECHANGED)) &&
                    old->window.right - old->window.left == new_rects->window.right - new_rects->window.left &&
                    old->window.bottom - old->window.top == new_rects->window.bottom - new_rects->window.top &&
                    old->visible.right - old->visible.left == new_rects->visible.right - new_rects->visible.left &&
                    old->visible.bottom - old->visible.top == new_rects->visible.bottom - new_rects->visible.top &&
                    (old->visible.left != new_rects->visible.left || old->visible.top != new_rects->visible.top);
                data->rects = *new_rects;
                data->visible = visible;
                data->top_level = top_level;
                if (expose_moved && repair && data->has_painted_rect)
                {
                    restore_empty_frame(&data->painted_rect, fill, foreign, nforeign);
                    data->has_painted_rect = 0;
                }
                if (!visible && data->has_painted_rect)
                {
                    if (repair) restore_empty_frame(&data->painted_rect, fill, foreign, nforeign);
                    data->has_painted_rect = 0;
                }
                data->paints = (surface && visible) ? 1 : 0;
                if (!(swp_flags & SWP_NOZORDER)) win_list_restack( data, insert_after );
                uncovered = was_shown && (!visible || data->stamp < old_stamp ||
                                          !igx_rect_inside( &left_behind, &data->rects.visible ));
                if (visible && top_level && surface && surface->funcs == &ios_surface_funcs && was_shown && data->stamp > old_stamp)
                {
                    const struct ios_win_data *o;
                    int i;
                    for (o = g_win_list; o; o = o->next)
                        if (o != data && o->visible && o->top_level && o->paints && o->stamp >= old_stamp &&
                            igx_rects_meet( &o->rects.visible, &data->rects.visible )) expose_moved = TRUE;
                    for (i = 0; i < nforeign; i++)
                        if (foreign[i].stamp > old_stamp && igx_rects_meet( &foreign[i].rect, &data->rects.visible )) expose_moved = TRUE;
                }
            }
        }
        pthread_mutex_unlock( &g_win_list_lock );
    }

    if (hwnd)
    {
        LONG style = NtUserGetWindowLongW( hwnd, GWL_STYLE );
        LONG exstyle = NtUserGetWindowLongW( hwnd, GWL_EXSTYLE );
        HWND fg = NtUserGetForegroundWindow();
        int do_fg = 0, do_dump = 0;
        pthread_mutex_lock( &g_win_list_lock );
        {
            struct ios_win_data *data = find_win_data( hwnd );
            if (data && !data->did_dump_tree && !(style & WS_CHILD) && (style & WS_VISIBLE))
            {
                data->did_dump_tree = 1;
                do_dump = 1;
            }
            if (data && !data->did_set_foreground &&
                !(style & (WS_CHILD | WS_MINIMIZE)) && (style & WS_VISIBLE) &&
                !(exstyle & WS_EX_NOACTIVATE) && !fg)
            {
                data->did_set_foreground = 1;
                do_fg = 1;
            }
        }
        pthread_mutex_unlock( &g_win_list_lock );
        if (do_fg)
        {
            NtUserSetForegroundWindow( hwnd );
            TRACE( "first WindowPosChanged: SetForegroundWindow(%p)\n", hwnd );
        }
        if (do_dump && igx_wintrace_level() >= 1)
        {
            fprintf( stderr, "[iGameCX WINTREE] ==== top-level %p shown ====\n", hwnd );
            igx_autoinput_dump_one( hwnd, 0 );
            igx_autoinput_dump_tree( hwnd, 1 );
        }
    }

    if (hwnd && (swp_flags & (SWP_SHOWWINDOW | SWP_FRAMECHANGED)) &&
        !(swp_flags & SWP_HIDEWINDOW))
    {
        LONG style = NtUserGetWindowLongW( hwnd, GWL_STYLE );
        if (style & WS_VISIBLE)
        {
            NtUserRedrawWindow( hwnd, NULL, 0,
                                RDW_INVALIDATE | RDW_ERASE | RDW_FRAME |
                                RDW_ALLCHILDREN );
            TRACE( "P4-6.1 expose RedrawWindow(%p) swp=%#x\n", hwnd, swp_flags );
        }
    }
    igx_focus_publish();
    if (expose_moved) NtUserExposeWindowSurface(hwnd, 0, NULL);
    if (uncovered) igx_uncover( hwnd, &left_behind, old_stamp );
}

BOOL IOS_CreateWindowSurface( HWND hwnd, BOOL layered, const RECT *surface_rect, struct window_surface **surface )
{
    struct window_surface *previous;
    char buffer[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *info = (BITMAPINFO *)buffer;
    int width  = surface_rect->right  - surface_rect->left;
    int height = surface_rect->bottom - surface_rect->top;

    TRACE( "hwnd=%p layered=%d rect=%s\n", hwnd, layered, wine_dbgstr_rect( surface_rect ) );

    if (igx_wintrace_level() >= 2)
        fprintf( stderr, "[iGameCX SURFACE] IOS_CreateWindowSurface pid=%u hwnd=%p layered=%u "
                 "rect=(%d,%d)-(%d,%d) old=%s\n", (unsigned int)getpid(),
                 hwnd, layered, (int)surface_rect->left, (int)surface_rect->top,
                 (int)surface_rect->right, (int)surface_rect->bottom,
                 *surface && (*surface)->funcs == &ios_surface_funcs ? "ios" : *surface ? "other" : "none" );

    if ((previous = *surface) && previous->funcs == &ios_surface_funcs) return TRUE;
    if (previous) window_surface_release( previous );

    memset( info, 0, sizeof(*info) );
    info->bmiHeader.biSize        = sizeof(info->bmiHeader);
    info->bmiHeader.biWidth       = width;
    info->bmiHeader.biHeight      = -height;
    info->bmiHeader.biPlanes      = 1;
    info->bmiHeader.biBitCount    = 32;
    info->bmiHeader.biSizeImage   = get_dib_image_size_local( info );
    info->bmiHeader.biCompression = BI_RGB;

    *surface = window_surface_create( &ios_surface_funcs, hwnd, surface_rect, info, 0 );
    if (!*surface)
    {
        if (igx_wintrace_level() >= 2)
            fprintf( stderr, "[iGameCX SURFACE] IOS_CreateWindowSurface FAILED pid=%u hwnd=%p\n",
                     (unsigned int)getpid(), hwnd );
        return FALSE;
    }

    if (igx_wintrace_level() >= 2)
        fprintf( stderr, "[iGameCX SURFACE] IOS_CreateWindowSurface OK pid=%u hwnd=%p surface=%p\n",
                 (unsigned int)getpid(), hwnd, *surface );

    return TRUE;
}
