#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sched.h>
#include <sys/mman.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "ntgdi.h"
#include "ntuser.h"
#include "wine/debug.h"

#include "igamecx_zone.h"

WINE_DEFAULT_DEBUG_CHANNEL(cursor);

#define CURSOR_MAGIC  0x49475843u
#define CURSOR_FRAMES 64
#define CURSOR_PIXELS (512 * 512)

struct cursor_shm
{
    uint32_t magic, seq;
    uint32_t serial;
    int32_t  visible, frames, width, height, hot_x, hot_y;
    int32_t  x, y, area_width, area_height;
    int32_t  scale;
    uint32_t delay[CURSOR_FRAMES];
    uint32_t bits[CURSOR_PIXELS];
};

extern void *igamecx_shared_map( const char *shm_name, const char *file_leaf, size_t bytes, int *first_time );
extern RECT igx_pointer_area(void);
extern double igx_mode_scale( POINT *mode, POINT *desktop );
extern void igx_cursor_refresh(void);

static struct cursor_shm *cursor;

static struct cursor_shm *cursor_map(void)
{
    struct cursor_shm *p = __atomic_load_n( &cursor, __ATOMIC_ACQUIRE ), *expected = NULL;

    if (p) return p;
    if ((p = igamecx_shared_map( "/com.igamecx.cursor", "igamecx-cursor-v1", sizeof(*p), NULL )) == MAP_FAILED) return NULL;
    __atomic_store_n( &p->magic, CURSOR_MAGIC, __ATOMIC_RELEASE );
    if (__atomic_compare_exchange_n( &cursor, &expected, p, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE )) return p;
    munmap( p, sizeof(*p) );
    return expected;
}

static void write_begin( struct cursor_shm *c )
{
    uint32_t seq;
    int i;

    for (i = 0; i < 2000; i++)
    {
        seq = __atomic_load_n( &c->seq, __ATOMIC_ACQUIRE );
        if (!(seq & 1) && __atomic_compare_exchange_n( &c->seq, &seq, seq + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED )) break;
        sched_yield();
    }
    __atomic_thread_fence( __ATOMIC_SEQ_CST );
}

static void write_end( struct cursor_shm *c )
{
    __atomic_store_n( &c->seq, (__atomic_load_n( &c->seq, __ATOMIC_RELAXED ) | 1) + 1, __ATOMIC_RELEASE );
}

void igx_cursor_moved( int x, int y )
{
    struct cursor_shm *c = cursor_map();
    POINT mode, desktop;
    double scale;
    RECT area;

    if (!c) return;
    area = igx_pointer_area();
    scale = igx_mode_scale( &mode, &desktop );
    write_begin( c );
    c->x = x - area.left;
    c->y = y - area.top;
    c->area_width = area.right - area.left;
    c->area_height = area.bottom - area.top;
    c->scale = scale * 65536;
    write_end( c );
}

BOOL IOS_SetCursorPos( INT x, INT y )
{
    igx_cursor_moved( x, y );
    return TRUE;
}

static HBITMAP create_dib( HDC hdc, int width, int height, int bpp, void **bits )
{
    char buffer[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *info = (BITMAPINFO *)buffer;

    memset( buffer, 0, sizeof(buffer) );
    info->bmiHeader.biSize = sizeof(info->bmiHeader);
    info->bmiHeader.biWidth = width;
    info->bmiHeader.biHeight = -height;
    info->bmiHeader.biPlanes = 1;
    info->bmiHeader.biBitCount = bpp;
    info->bmiHeader.biSizeImage = (width * bpp + 31) / 32 * 4 * height;
    memset( &info->bmiColors[1], 0xff, 3 );
    return NtGdiCreateDIBSection( hdc, NULL, 0, info, DIB_RGB_COLORS, 0, 0, 0, bits );
}

static inline int mask_bit( const BYTE *bits, int width, int x, int y )
{
    return bits[y * ((width + 31) / 32 * 4) + x / 8] >> (7 - x % 8) & 1;
}

static BOOL color_frame( HDC hdc, HCURSOR handle, int step, int width, int height, uint32_t *out )
{
    HBITMAP color, mask = 0, old;
    void *bits, *mask_bits;
    BOOL ret = FALSE;
    int i;

    if (!(color = create_dib( hdc, width, height, 32, &bits ))) return FALSE;
    memset( bits, 0, width * height * 4 );
    old = NtGdiSelectBitmap( hdc, color );
    if (!NtUserDrawIconEx( hdc, 0, 0, handle, width, height, step, NULL, DI_NORMAL )) goto done;
    memcpy( out, bits, width * height * 4 );
    for (i = 0; i < width * height; i++) if (out[i] >> 24) break;
    if (i == width * height)
    {
        if (!(mask = create_dib( hdc, width, height, 1, &mask_bits ))) goto done;
        memset( mask_bits, 0xff, (width + 31) / 32 * 4 * height );
        NtGdiSelectBitmap( hdc, mask );
        if (!NtUserDrawIconEx( hdc, 0, 0, handle, width, height, step, NULL, DI_MASK )) goto done;
        for (i = 0; i < width * height; i++) out[i] = mask_bit( mask_bits, width, i % width, i / width ) ? 0 : out[i] | 0xff000000;
    }
    ret = TRUE;
done:
    NtGdiSelectBitmap( hdc, old );
    NtGdiDeleteObjectApp( color );
    if (mask) NtGdiDeleteObjectApp( mask );
    return ret;
}

static BOOL mono_frame( HDC hdc, HBITMAP both, int width, int height, uint32_t *out )
{
    char buffer[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *info = (BITMAPINFO *)buffer;
    int x, y, dx, dy, stride = (width + 31) / 32 * 4;
    BYTE *bits;

    memset( buffer, 0, sizeof(buffer) );
    info->bmiHeader.biSize = sizeof(info->bmiHeader);
    info->bmiHeader.biWidth = width;
    info->bmiHeader.biHeight = -height * 2;
    info->bmiHeader.biPlanes = 1;
    info->bmiHeader.biBitCount = 1;
    info->bmiHeader.biSizeImage = stride * height * 2;
    if (!(bits = malloc( stride * height * 2 ))) return FALSE;
    if (!NtGdiGetDIBitsInternal( hdc, both, 0, height * 2, bits, info, DIB_RGB_COLORS, 0, 0 )) { free( bits ); return FALSE; }
#define INVERTS(x, y) (mask_bit( bits, width, x, y ) && mask_bit( bits, width, x, (y) + height ))
    for (y = 0; y < height; y++)
        for (x = 0; x < width; x++)
        {
            uint32_t *p = &out[y * width + x];
            if (!mask_bit( bits, width, x, y )) { *p = mask_bit( bits, width, x, y + height ) ? 0xffffffff : 0xff000000; continue; }
            if (INVERTS( x, y )) { *p = 0xff000000; continue; }
            *p = 0;
            for (dy = -1; dy <= 1; dy++)
                for (dx = -1; dx <= 1; dx++)
                    if (x + dx >= 0 && x + dx < width && y + dy >= 0 && y + dy < height && INVERTS( x + dx, y + dy )) *p = 0xffffffff;
        }
#undef INVERTS
    free( bits );
    return TRUE;
}

void IOS_SetCursor( HWND hwnd, HCURSOR handle )
{
    struct cursor_shm *c = cursor_map();
    uint32_t *bits = NULL, delay[CURSOR_FRAMES];
    int width = 0, height = 0, frames = 0, i;
    DWORD steps = 1, jiffies = 0;
    ICONINFO info;
    BITMAP bm;
    HDC hdc;

    TRACE( "%p %p\n", hwnd, handle );
    if (!c) return;
    igx_cursor_refresh();
    if (handle && NtUserGetIconInfo( handle, &info, NULL, NULL, NULL, 0 ))
    {
        memset( &bm, 0, sizeof(bm) );
        NtGdiExtGetObjectW( info.hbmMask, sizeof(bm), &bm );
        width = bm.bmWidth;
        height = info.hbmColor ? bm.bmHeight : bm.bmHeight / 2;
        if (info.hbmColor && !NtUserGetCursorFrameInfo( handle, 0, &jiffies, &steps )) steps = 1;
        if (width > 0 && height > 0 && width <= CURSOR_PIXELS / height)
        {
            frames = min( min( max( steps, 1 ), CURSOR_FRAMES ), CURSOR_PIXELS / (width * height) );
            if (!(bits = malloc( frames * width * height * 4 ))) frames = 0;
            hdc = NtGdiCreateCompatibleDC( 0 );
            for (i = 0; i < frames; i++)
            {
                DWORD count;
                delay[i] = 100;
                if (frames > 1 && NtUserGetCursorFrameInfo( handle, i, &jiffies, &count )) delay[i] = max( 1, jiffies * 1000 / 60 );
                if (!(info.hbmColor ? color_frame( hdc, handle, i, width, height, bits + i * width * height )
                                    : mono_frame( hdc, info.hbmMask, width, height, bits ))) break;
            }
            frames = i;
            NtGdiDeleteObjectApp( hdc );
        }
        if (!frames) WARN( "no picture of cursor %p (%dx%d)\n", handle, width, height );
        if (info.hbmColor) NtGdiDeleteObjectApp( info.hbmColor );
        NtGdiDeleteObjectApp( info.hbmMask );
    }

    write_begin( c );
    if ((c->visible = frames > 0))
    {
        c->frames = frames;
        c->width = width;
        c->height = height;
        c->hot_x = min( info.xHotspot, width - 1 );
        c->hot_y = min( info.yHotspot, height - 1 );
        memcpy( c->delay, delay, frames * sizeof(*delay) );
        memcpy( c->bits, bits, frames * width * height * 4 );
    }
    c->serial++;
    write_end( c );
    free( bits );
}

__attribute__((visibility("default")))
int igamecx_ios_cursor_state( uint32_t *serial, int32_t out[11] )
{
    struct cursor_shm *c = cursor_map();
    uint32_t seq;
    int i;

    if (!c) return 0;
    for (i = 0; i < 100; i++)
    {
        if ((seq = __atomic_load_n( &c->seq, __ATOMIC_ACQUIRE )) & 1) continue;
        *serial = c->serial;
        out[0] = c->visible; out[1] = c->x; out[2] = c->y; out[3] = c->area_width; out[4] = c->area_height;
        out[5] = c->frames; out[6] = c->width; out[7] = c->height; out[8] = c->hot_x; out[9] = c->hot_y; out[10] = c->scale;
        __atomic_thread_fence( __ATOMIC_ACQUIRE );
        if (__atomic_load_n( &c->seq, __ATOMIC_RELAXED ) == seq) return seq != 0;
    }
    return 0;
}

__attribute__((visibility("default")))
void *igamecx_ios_copy_cursor( uint32_t serial, uint32_t *delays, uint32_t count )
{
    struct cursor_shm *c = cursor_map();
    uint32_t seq, *copy;
    size_t size;

    if (!c || (seq = __atomic_load_n( &c->seq, __ATOMIC_ACQUIRE )) & 1 || c->serial != serial || !c->visible) return NULL;
    size = (size_t)c->frames * c->width * c->height;
    if (!size || size > CURSOR_PIXELS || !(copy = malloc( size * 4 ))) return NULL;
    memcpy( copy, c->bits, size * 4 );
    memcpy( delays, c->delay, min( min( count, (uint32_t)c->frames ), CURSOR_FRAMES ) * sizeof(*delays) );
    __atomic_thread_fence( __ATOMIC_ACQUIRE );
    if (__atomic_load_n( &c->seq, __ATOMIC_RELAXED ) == seq) return copy;
    free( copy );
    return NULL;
}

void igx_cursor_close(void)
{
    if (cursor) munmap( cursor, sizeof(*cursor) );
    cursor = NULL;
}
