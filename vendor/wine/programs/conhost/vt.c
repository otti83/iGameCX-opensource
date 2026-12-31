/*
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdio.h>
#include <stdlib.h>

#include "conhost.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(console);

#define VT_COLOR_DEFAULT  0xffffffff
#define VT_COLOR_INDEX    0x80000000

static int rows( const struct screen_buffer *sb )
{
    return sb->win.bottom - sb->win.top + 1;
}

static int region_top( const struct screen_buffer *sb )
{
    return sb->win.top + sb->vt.margin_top;
}

static int region_bottom( const struct screen_buffer *sb )
{
    return sb->vt.margin_bottom ? min( sb->win.top + sb->vt.margin_bottom, sb->win.bottom ) : sb->win.bottom;
}

static BOOL has_region( const struct screen_buffer *sb )
{
    return sb->vt.margin_top || (sb->vt.margin_bottom && sb->vt.margin_bottom < rows( sb ) - 1);
}

static void add_rect( RECT *rect, int left, int top, int right, int bottom )
{
    rect->left   = min( rect->left, left );
    rect->top    = min( rect->top, top );
    rect->right  = max( rect->right, right );
    rect->bottom = max( rect->bottom, bottom );
}

static unsigned int ansi_index( unsigned int n )
{
    return (n & 8) | (n & 2) | ((n & 1) << 2) | ((n & 4) >> 2);
}

static unsigned int color_256( unsigned int n )
{
    static const BYTE levels[] = { 0, 95, 135, 175, 215, 255 };

    if (n < 16) return VT_COLOR_INDEX | ansi_index( n );
    if (n > 255) return VT_COLOR_DEFAULT;
    if (n >= 232) return RGB( 8 + (n - 232) * 10, 8 + (n - 232) * 10, 8 + (n - 232) * 10 );
    n -= 16;
    return RGB( levels[n / 36], levels[n / 6 % 6], levels[n % 6] );
}

static unsigned int nearest_index( const struct screen_buffer *sb, COLORREF color )
{
    unsigned int i, best = 0, best_distance = ~0u;

    for (i = 0; i < ARRAY_SIZE(sb->color_map); i++)
    {
        int r = GetRValue( color ) - GetRValue( sb->color_map[i] );
        int g = GetGValue( color ) - GetGValue( sb->color_map[i] );
        int b = GetBValue( color ) - GetBValue( sb->color_map[i] );
        unsigned int distance = r * r * 3 + g * g * 4 + b * b * 2;
        if (distance < best_distance)
        {
            best_distance = distance;
            best = i;
        }
    }
    return best;
}

static void apply_colors( struct screen_buffer *sb )
{
    unsigned int fg = sb->vt.fg, bg = sb->vt.bg, default_attr = sb->console->default_attr;

    if (fg == VT_COLOR_DEFAULT) fg = VT_COLOR_INDEX | (default_attr & 0xf);
    if (bg == VT_COLOR_DEFAULT) bg = VT_COLOR_INDEX | ((default_attr >> 4) & 0xf);
    if (sb->vt.bold && (fg & VT_COLOR_INDEX)) fg |= FOREGROUND_INTENSITY;
    if (sb->vt.faint && fg == (VT_COLOR_INDEX | (default_attr & 0xf))) fg = VT_COLOR_INDEX | FOREGROUND_INTENSITY;
    if (sb->vt.reverse)
    {
        unsigned int swap = fg;
        fg = bg;
        bg = swap;
    }
    if (sb->vt.hidden) fg = bg;

    sb->fg = (fg & VT_COLOR_INDEX) ? CLR_INVALID : fg;
    sb->bg = (bg & VT_COLOR_INDEX) ? CLR_INVALID : bg;
    sb->attr = ((fg & VT_COLOR_INDEX) ? fg & 0xf : nearest_index( sb, fg )) |
               ((bg & VT_COLOR_INDEX) ? bg & 0xf : nearest_index( sb, bg )) << 4;
    if (sb->vt.underline) sb->attr |= COMMON_LVB_UNDERSCORE;
}

static void reset_colors( struct screen_buffer *sb )
{
    sb->vt.fg = sb->vt.bg = VT_COLOR_DEFAULT;
    sb->vt.bold = sb->vt.faint = sb->vt.reverse = sb->vt.underline = sb->vt.hidden = FALSE;
}

void vt_set_attr( struct screen_buffer *sb, unsigned int attr )
{
    reset_colors( sb );
    sb->vt.fg = VT_COLOR_INDEX | (attr & 0xf);
    sb->vt.bg = VT_COLOR_INDEX | ((attr >> 4) & 0xf);
    sb->vt.underline = (attr & COMMON_LVB_UNDERSCORE) != 0;
    sb->attr = attr;
    sb->fg = sb->bg = CLR_INVALID;
}

static unsigned int param( const struct screen_buffer *sb, unsigned int index, unsigned int def )
{
    if (index >= sb->vt.param_count || !sb->vt.params[index]) return def;
    return min( sb->vt.params[index], 32767 );
}

static void select_graphics( struct screen_buffer *sb )
{
    unsigned int i, n, *color;

    if (!sb->vt.param_count) sb->vt.params[sb->vt.param_count++] = 0;
    for (i = 0; i < sb->vt.param_count; i++)
    {
        n = sb->vt.params[i];
        switch (n)
        {
        case 0:  reset_colors( sb ); break;
        case 1:  sb->vt.bold = TRUE; break;
        case 2:  sb->vt.faint = TRUE; break;
        case 4:  sb->vt.underline = TRUE; break;
        case 7:  sb->vt.reverse = TRUE; break;
        case 8:  sb->vt.hidden = TRUE; break;
        case 21:
        case 22: sb->vt.bold = sb->vt.faint = FALSE; break;
        case 24: sb->vt.underline = FALSE; break;
        case 27: sb->vt.reverse = FALSE; break;
        case 28: sb->vt.hidden = FALSE; break;
        case 39: sb->vt.fg = VT_COLOR_DEFAULT; break;
        case 49: sb->vt.bg = VT_COLOR_DEFAULT; break;
        case 38:
        case 48:
            color = n == 38 ? &sb->vt.fg : &sb->vt.bg;
            if (i + 2 < sb->vt.param_count && sb->vt.params[i + 1] == 5)
            {
                *color = color_256( sb->vt.params[i + 2] );
                i += 2;
            }
            else if (i + 4 < sb->vt.param_count && sb->vt.params[i + 1] == 2)
            {
                *color = RGB( min( sb->vt.params[i + 2], 255 ), min( sb->vt.params[i + 3], 255 ), min( sb->vt.params[i + 4], 255 ) );
                i += 4;
            }
            else i = sb->vt.param_count;
            break;
        default:
            if (n >= 30 && n <= 37) sb->vt.fg = VT_COLOR_INDEX | ansi_index( n - 30 );
            else if (n >= 40 && n <= 47) sb->vt.bg = VT_COLOR_INDEX | ansi_index( n - 40 );
            else if (n >= 90 && n <= 97) sb->vt.fg = VT_COLOR_INDEX | ansi_index( n - 90 + 8 );
            else if (n >= 100 && n <= 107) sb->vt.bg = VT_COLOR_INDEX | ansi_index( n - 100 + 8 );
            break;
        }
    }
    apply_colors( sb );
}

static void erase( struct screen_buffer *sb, int x, int y, int count, RECT *update )
{
    struct cell *cell;
    int i;

    if (x < 0 || y < 0 || x >= sb->width || y >= sb->height) return;
    count = min( count, sb->width - x );
    cell = &sb->data[y * sb->width + x];
    for (i = 0; i < count; i++)
    {
        cell[i].ch   = ' ';
        cell[i].attr = sb->attr & 0xff;
        cell[i].fg   = sb->fg;
        cell[i].bg   = sb->bg;
    }
    if (count > 0) add_rect( update, x, y, x + count - 1, y );
}

static void scroll_lines( struct screen_buffer *sb, int top, int bottom, int count, RECT *update )
{
    int i, height = bottom - top + 1, move;

    if (height <= 0) return;
    count = max( min( count, height ), -height );
    move = height - abs( count );
    if (count > 0)
    {
        memmove( &sb->data[top * sb->width], &sb->data[(top + count) * sb->width], move * sb->width * sizeof(*sb->data) );
        for (i = 0; i < count; i++) erase( sb, 0, bottom - i, sb->width, update );
    }
    else if (count < 0)
    {
        memmove( &sb->data[(top - count) * sb->width], &sb->data[top * sb->width], move * sb->width * sizeof(*sb->data) );
        for (i = 0; i < -count; i++) erase( sb, 0, top + i, sb->width, update );
    }
    add_rect( update, 0, top, sb->width - 1, bottom );
}

static void line_feed( struct screen_buffer *sb, RECT *update )
{
    if (has_region( sb ))
    {
        if (sb->cursor_y == region_bottom( sb )) scroll_lines( sb, region_top( sb ), region_bottom( sb ), 1, update );
        else if (sb->cursor_y < sb->win.bottom) sb->cursor_y++;
    }
    else if (sb->vt.alternate && sb->cursor_y >= sb->win.bottom)
        scroll_lines( sb, sb->win.top, sb->win.bottom, 1, update );
    else
    {
        if (++sb->cursor_y >= sb->height) new_line( sb, update );
        if (sb->cursor_y > sb->win.bottom)
        {
            sb->win.top += sb->cursor_y - sb->win.bottom;
            sb->win.bottom = sb->cursor_y;
        }
    }
}

static void reverse_line_feed( struct screen_buffer *sb, RECT *update )
{
    if (sb->cursor_y == region_top( sb )) scroll_lines( sb, region_top( sb ), region_bottom( sb ), -1, update );
    else if (sb->cursor_y > sb->win.top) sb->cursor_y--;
}

static void set_cursor( struct screen_buffer *sb, int x, int y )
{
    sb->cursor_x = max( 0, min( x, (int)sb->width - 1 ) );
    sb->cursor_y = max( sb->win.top, min( y, sb->win.bottom ) );
}

static void save_cursor( struct screen_buffer *sb, struct vt_cursor *saved )
{
    saved->x         = get_bounded_cursor_x( sb );
    saved->y         = sb->cursor_y - sb->win.top;
    saved->fg        = sb->vt.fg;
    saved->bg        = sb->vt.bg;
    saved->bold      = sb->vt.bold;
    saved->reverse   = sb->vt.reverse;
    saved->underline = sb->vt.underline;
    saved->graphics  = sb->vt.graphics;
    saved->valid     = TRUE;
}

static void restore_cursor( struct screen_buffer *sb, const struct vt_cursor *saved )
{
    if (!saved->valid)
    {
        set_cursor( sb, 0, sb->win.top );
        return;
    }
    set_cursor( sb, saved->x, sb->win.top + saved->y );
    sb->vt.fg        = saved->fg;
    sb->vt.bg        = saved->bg;
    sb->vt.bold      = saved->bold;
    sb->vt.reverse   = saved->reverse;
    sb->vt.underline = saved->underline;
    sb->vt.graphics  = saved->graphics;
    apply_colors( sb );
}

static void set_alternate( struct screen_buffer *sb, BOOL enable, RECT *update )
{
    struct vt_state *vt = &sb->vt;
    int i, height = rows( sb );

    if (enable == vt->alternate) return;
    if (enable)
    {
        struct cell *data = malloc( sb->width * height * sizeof(*data) );
        if (!data) return;
        save_cursor( sb, &vt->main_cursor );
        vt->main_data   = sb->data;
        vt->main_height = sb->height;
        vt->main_width  = sb->width;
        vt->main_win    = sb->win;
        sb->cursor_y   -= sb->win.top;
        sb->data        = data;
        sb->height      = height;
        sb->win.top     = 0;
        sb->win.bottom  = height - 1;
        vt->alternate   = TRUE;
        for (i = 0; i < height; i++) erase( sb, 0, i, sb->width, update );
    }
    else
    {
        free( sb->data );
        sb->data      = vt->main_data;
        sb->height    = vt->main_height;
        sb->width     = vt->main_width;
        sb->win       = vt->main_win;
        vt->main_data = NULL;
        vt->alternate = FALSE;
        restore_cursor( sb, &vt->main_cursor );
    }
    vt->margin_top = vt->margin_bottom = 0;
    SetRect( update, 0, 0, sb->width - 1, sb->height - 1 );
}

void vt_leave_alternate( struct screen_buffer *sb )
{
    RECT update;
    if (sb->vt.alternate) set_alternate( sb, FALSE, &update );
}

static void set_mode( struct screen_buffer *sb, BOOL enable, RECT *update )
{
    unsigned int i;

    if (sb->vt.prefix != '?') return;
    for (i = 0; i < sb->vt.param_count; i++)
    {
        switch (sb->vt.params[i])
        {
        case 1:    sb->console->vt_cursor_keys = enable; break;
        case 7:
            if (enable) sb->mode |= ENABLE_WRAP_AT_EOL_OUTPUT;
            else sb->mode &= ~ENABLE_WRAP_AT_EOL_OUTPUT;
            break;
        case 25:   sb->cursor_visible = enable; break;
        case 47:
        case 1047:
        case 1049: set_alternate( sb, enable, update ); break;
        }
    }
}

static void reset( struct screen_buffer *sb, RECT *update )
{
    int i;

    set_alternate( sb, FALSE, update );
    sb->vt.margin_top = sb->vt.margin_bottom = 0;
    sb->vt.graphics = FALSE;
    sb->vt.cursor.valid = FALSE;
    sb->cursor_visible = TRUE;
    sb->mode |= ENABLE_WRAP_AT_EOL_OUTPUT;
    sb->console->vt_cursor_keys = FALSE;
    reset_colors( sb );
    apply_colors( sb );
    for (i = sb->win.top; i <= sb->win.bottom; i++) erase( sb, 0, i, sb->width, update );
    set_cursor( sb, 0, sb->win.top );
}

static void reply( struct console *console, const char *text )
{
    for (; *text; text++) write_key_char( console, *text );
}

static void control_sequence( struct screen_buffer *sb, WCHAR ch, RECT *update )
{
    unsigned int n = param( sb, 0, 1 );
    int i, x = get_bounded_cursor_x( sb ), y = sb->cursor_y;
    struct cell *line = &sb->data[y * sb->width];
    char text[32];

    if (sb->vt.intermediate)
    {
        if (sb->vt.intermediate == ' ' && ch == 'q')
        {
            n = param( sb, 0, 0 );
            sb->cursor_size = n == 3 || n == 4 ? 15 : n == 5 || n == 6 ? 25 : 100;
        }
        else if (sb->vt.intermediate == '!' && ch == 'p')
        {
            sb->vt.margin_top = sb->vt.margin_bottom = 0;
            sb->cursor_visible = TRUE;
            sb->console->vt_cursor_keys = FALSE;
            reset_colors( sb );
            apply_colors( sb );
        }
        return;
    }
    if (sb->vt.prefix && ch != 'h' && ch != 'l' && ch != 'c' && ch != 'n') return;

    switch (ch)
    {
    case 'A': set_cursor( sb, x, max( y - (int)n, y >= region_top( sb ) ? region_top( sb ) : sb->win.top )); break;
    case 'e':
    case 'B': set_cursor( sb, x, min( y + (int)n, y <= region_bottom( sb ) ? region_bottom( sb ) : sb->win.bottom )); break;
    case 'a':
    case 'C': set_cursor( sb, x + n, y ); break;
    case 'D': set_cursor( sb, x - (int)n, y ); break;
    case 'E': set_cursor( sb, 0, y + n ); break;
    case 'F': set_cursor( sb, 0, y - (int)n ); break;
    case '`':
    case 'G': set_cursor( sb, n - 1, y ); break;
    case 'd': set_cursor( sb, x, sb->win.top + n - 1 ); break;
    case 'f':
    case 'H': set_cursor( sb, param( sb, 1, 1 ) - 1, sb->win.top + n - 1 ); break;
    case 'I': set_cursor( sb, (x / 8 + n) * 8, y ); break;
    case 'Z': set_cursor( sb, ((x + 7) / 8 - (int)n) * 8, y ); break;
    case 'J':
        n = param( sb, 0, 0 );
        if (!n) erase( sb, x, y, sb->width, update );
        else if (n == 1) erase( sb, 0, y, x + 1, update );
        for (i = sb->win.top; i <= sb->win.bottom; i++)
            if ((n == 0 && i > y) || (n == 1 && i < y) || n == 2) erase( sb, 0, i, sb->width, update );
        if (n == 3 && !sb->vt.alternate && sb->win.top)
        {
            int height = rows( sb );
            memmove( sb->data, &sb->data[sb->win.top * sb->width], height * sb->width * sizeof(*sb->data) );
            sb->cursor_y  -= sb->win.top;
            sb->win.top    = 0;
            sb->win.bottom = height - 1;
            for (i = height; i < sb->height; i++) erase( sb, 0, i, sb->width, update );
            SetRect( update, 0, 0, sb->width - 1, sb->height - 1 );
        }
        break;
    case 'K':
        n = param( sb, 0, 0 );
        if (!n) erase( sb, x, y, sb->width, update );
        else if (n == 1) erase( sb, 0, y, x + 1, update );
        else if (n == 2) erase( sb, 0, y, sb->width, update );
        break;
    case 'X': erase( sb, x, y, n, update ); break;
    case '@':
        n = min( n, sb->width - x );
        memmove( &line[x + n], &line[x], (sb->width - x - n) * sizeof(*line) );
        erase( sb, x, y, n, update );
        add_rect( update, x, y, sb->width - 1, y );
        break;
    case 'P':
        n = min( n, sb->width - x );
        memmove( &line[x], &line[x + n], (sb->width - x - n) * sizeof(*line) );
        erase( sb, sb->width - n, y, n, update );
        add_rect( update, x, y, sb->width - 1, y );
        break;
    case 'L':
    case 'M':
        if (y < region_top( sb ) || y > region_bottom( sb )) break;
        scroll_lines( sb, y, region_bottom( sb ), ch == 'L' ? -(int)n : (int)n, update );
        sb->cursor_x = 0;
        break;
    case 'S': scroll_lines( sb, region_top( sb ), region_bottom( sb ), n, update ); break;
    case 'T': scroll_lines( sb, region_top( sb ), region_bottom( sb ), -(int)n, update ); break;
    case 'r':
        {
            int top = param( sb, 0, 1 ), bottom = param( sb, 1, rows( sb ) );
            bottom = min( bottom, rows( sb ) );
            if (top >= bottom) break;
            sb->vt.margin_top    = top - 1;
            sb->vt.margin_bottom = bottom == rows( sb ) ? 0 : bottom - 1;
            set_cursor( sb, 0, sb->win.top );
            break;
        }
    case 's': save_cursor( sb, &sb->vt.cursor ); break;
    case 'u': restore_cursor( sb, &sb->vt.cursor ); break;
    case 'm': select_graphics( sb ); break;
    case 'h': set_mode( sb, TRUE, update ); break;
    case 'l': set_mode( sb, FALSE, update ); break;
    case 'n':
        n = param( sb, 0, 0 );
        if (n == 5) reply( sb->console, "\x1b[0n" );
        else if (n == 6)
        {
            sprintf( text, "\x1b[%u;%uR", y - (int)sb->win.top + 1, x + 1 );
            reply( sb->console, text );
        }
        break;
    case 'c':
        if (!sb->vt.prefix) reply( sb->console, "\x1b[?1;0c" );
        break;
    default:
        TRACE( "sequence %s not known\n", debugstr_wn( &ch, 1 ));
        break;
    }
}

static void operating_command( struct screen_buffer *sb )
{
    struct vt_state *vt = &sb->vt;
    unsigned int n, r, g, b;
    WCHAR *text;

    vt->text[vt->text_len] = 0;
    n = wcstoul( vt->text, &text, 10 );
    if (*text != ';') return;
    text++;
    if (n == 0 || n == 1 || n == 2 || n == 21) set_console_title( sb->console, text, wcslen( text ) * sizeof(WCHAR) );
    else if (n == 4)
    {
        n = wcstoul( text, &text, 10 );
        if (n < 16 && swscanf( text, L";rgb:%2x/%2x/%2x", &r, &g, &b ) == 3)
        {
            sb->color_map[ansi_index( n )] = RGB( r, g, b );
            update_window_config( sb->console, FALSE );
        }
    }
}

static WCHAR line_drawing( WCHAR ch )
{
    static const WCHAR map[] = L"\x25c6\x2592\x2409\x240c\x240d\x240a\x00b0\x00b1\x2424\x240b\x2518\x2510\x250c\x2514\x253c"
                               L"\x23ba\x23bb\x2500\x23bc\x23bd\x251c\x2524\x2534\x252c\x2502\x2264\x2265\x03c0\x2260\x00a3\x00b7";
    return ch >= 0x60 && ch <= 0x7e ? map[ch - 0x60] : ch;
}

static void print_char( struct screen_buffer *sb, WCHAR ch, RECT *update )
{
    int wide = 0, count;

    if (sb->vt.graphics) ch = line_drawing( ch );
    else wide = is_wide_char( sb->console, ch ) && sb->width > 1;
    if (sb->cursor_x + wide >= sb->width)
    {
        if (sb->mode & ENABLE_WRAP_AT_EOL_OUTPUT)
        {
            line_feed( sb, update );
            sb->cursor_x = 0;
        }
        else sb->cursor_x = sb->width - 1 - wide;
    }
    count = put_char( sb, sb->cursor_x, sb->cursor_y, ch, wide );
    add_rect( update, sb->cursor_x, sb->cursor_y, sb->cursor_x + count - 1, sb->cursor_y );
    sb->cursor_x += count;
}

static void escape( struct screen_buffer *sb, WCHAR ch, RECT *update )
{
    struct vt_state *vt = &sb->vt;

    vt->state = VT_GROUND;
    switch (ch)
    {
    case '[':
        vt->state = VT_CSI;
        memset( vt->params, 0, sizeof(vt->params) );
        vt->param_count = 0;
        vt->prefix = vt->intermediate = 0;
        break;
    case ']':
        vt->state = VT_OSC;
        vt->text_len = 0;
        break;
    case 'P':
    case 'X':
    case '^':
    case '_': vt->state = VT_STRING; break;
    case '(':
    case ')':
    case '*':
    case '+':
        vt->state = VT_CHARSET;
        vt->prefix = ch;
        break;
    case '#': vt->state = VT_CHARSET; vt->prefix = ch; break;
    case '7': save_cursor( sb, &vt->cursor ); break;
    case '8': restore_cursor( sb, &vt->cursor ); break;
    case 'D': line_feed( sb, update ); break;
    case 'E': line_feed( sb, update ); sb->cursor_x = 0; break;
    case 'M': reverse_line_feed( sb, update ); break;
    case 'c': reset( sb, update ); break;
    }
}

void vt_write( struct screen_buffer *sb, const WCHAR *buffer, size_t len, RECT *update )
{
    struct vt_state *vt = &sb->vt;
    size_t i;

    if (!vt->used)
    {
        vt->used = TRUE;
        vt_set_attr( sb, sb->attr );
    }

    for (i = 0; i < len; i++)
    {
        WCHAR ch = buffer[i];

        if (ch == 0x1b && vt->state != VT_OSC && vt->state != VT_STRING)
        {
            vt->state = VT_ESCAPE;
            continue;
        }
        switch (vt->state)
        {
        case VT_ESCAPE:
            escape( sb, ch, update );
            continue;

        case VT_CHARSET:
            if (vt->prefix == '(') vt->graphics = ch == '0';
            vt->state = VT_GROUND;
            continue;

        case VT_CSI:
            if (ch >= '0' && ch <= '9')
            {
                if (!vt->param_count) vt->param_count = 1;
                if (vt->param_count <= ARRAY_SIZE(vt->params) && vt->params[vt->param_count - 1] < 100000)
                    vt->params[vt->param_count - 1] = vt->params[vt->param_count - 1] * 10 + ch - '0';
                continue;
            }
            if (ch == ';' || ch == ':')
            {
                if (!vt->param_count) vt->param_count = 1;
                if (vt->param_count <= ARRAY_SIZE(vt->params)) vt->param_count++;
                continue;
            }
            if (ch >= '<' && ch <= '?')
            {
                vt->prefix = ch;
                continue;
            }
            if (ch >= ' ' && ch <= '/')
            {
                vt->intermediate = ch;
                continue;
            }
            if (ch >= '@' && ch <= '~')
            {
                vt->param_count = min( vt->param_count, ARRAY_SIZE(vt->params) );
                vt->state = VT_GROUND;
                control_sequence( sb, ch, update );
                continue;
            }
            if (ch == 0x18 || ch == 0x1a) vt->state = VT_GROUND;
            break;

        case VT_OSC:
        case VT_STRING:
            if (ch == 0x07 || ch == 0x9c || ch == 0x18 || ch == 0x1b)
            {
                if (vt->state == VT_OSC && ch != 0x18) operating_command( sb );
                vt->state = ch == 0x1b ? VT_ESCAPE : VT_GROUND;
            }
            else if (vt->state == VT_OSC && vt->text_len < ARRAY_SIZE(vt->text) - 1) vt->text[vt->text_len++] = ch;
            continue;

        case VT_GROUND:
            break;
        }

        switch (ch)
        {
        case 0:
        case 0x7f:
            break;
        case '\a':
            play_console_beep( sb->console );
            break;
        case '\b':
            sb->cursor_x = get_bounded_cursor_x( sb );
            if (sb->cursor_x) sb->cursor_x--;
            break;
        case '\t':
            set_cursor( sb, (get_bounded_cursor_x( sb ) / 8 + 1) * 8, sb->cursor_y );
            break;
        case '\n':
        case '\v':
        case '\f':
            if (!(sb->mode & DISABLE_NEWLINE_AUTO_RETURN)) sb->cursor_x = 0;
            line_feed( sb, update );
            break;
        case '\r':
            sb->cursor_x = 0;
            break;
        case 0x0e: vt->graphics = TRUE; break;
        case 0x0f: vt->graphics = FALSE; break;
        default:
            if (vt->state == VT_GROUND && ch >= ' ') print_char( sb, ch, update );
            break;
        }
    }
}

BOOL vt_key( struct console *console, unsigned int vk, unsigned int state )
{
    static const struct { WORD vk; char letter; BYTE number; } keys[] =
    {
        { VK_UP, 'A' }, { VK_DOWN, 'B' }, { VK_RIGHT, 'C' }, { VK_LEFT, 'D' }, { VK_HOME, 'H' }, { VK_END, 'F' },
        { VK_F1, 'P' }, { VK_F2, 'Q' }, { VK_F3, 'R' }, { VK_F4, 'S' },
        { VK_INSERT, '~', 2 }, { VK_DELETE, '~', 3 }, { VK_PRIOR, '~', 5 }, { VK_NEXT, '~', 6 }, { VK_F5, '~', 15 },
        { VK_F6, '~', 17 }, { VK_F7, '~', 18 }, { VK_F8, '~', 19 }, { VK_F9, '~', 20 }, { VK_F10, '~', 21 },
        { VK_F11, '~', 23 }, { VK_F12, '~', 24 }
    };
    unsigned int i, modifier = 1;
    char text[32];

    if (state & SHIFT_PRESSED) modifier += 1;
    if (state & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) modifier += 2;
    if (state & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) modifier += 4;

    if (vk == VK_BACK) strcpy( text, (modifier & ~1) == 4 ? "\b" : "\x7f" );
    else if (vk == VK_TAB && modifier == 2) strcpy( text, "\x1b[Z" );
    else
    {
        for (i = 0; i < ARRAY_SIZE(keys); i++) if (keys[i].vk == vk) break;
        if (i == ARRAY_SIZE(keys)) return FALSE;
        if (keys[i].number)
        {
            if (modifier > 1) sprintf( text, "\x1b[%u;%u~", keys[i].number, modifier );
            else sprintf( text, "\x1b[%u~", keys[i].number );
        }
        else if (modifier > 1) sprintf( text, "\x1b[1;%u%c", modifier, keys[i].letter );
        else sprintf( text, "\x1b%c%c", keys[i].letter >= 'P' || console->vt_cursor_keys ? 'O' : '[', keys[i].letter );
    }
    reply( console, text );
    return TRUE;
}
