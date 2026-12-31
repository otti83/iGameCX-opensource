/*
 * Copyright (C) 2026 iGameCX contributors
 * LGPL-2.1-or-later, as the rest of this driver.
 */

#include <arm_neon.h>

static inline GLfloat core_half_to_float( unsigned short bits )
{
    __fp16 half;
    memcpy( &half, &bits, sizeof(half) );
    return half;
}

static const struct core_tex_format core_tex_more_formats[] =
{
    { 0x8F94 , 0x1903, GL_BYTE }, { 0x8F95 , 0x8227, GL_BYTE },
    { 0x8F96 , GL_RGB, GL_BYTE }, { 0x8F97 , GL_RGBA, GL_BYTE },
    { 0x8F98 , 0x1903, GL_SHORT }, { 0x8F99 , 0x8227, GL_SHORT },
    { 0x8F9B , GL_RGBA, GL_SHORT },
    { 0x8D8F , 0x8D98, GL_BYTE }, { 0x8D7D , 0x8D98, GL_UNSIGNED_BYTE },
    { 0x8D89 , 0x8D98, GL_SHORT }, { 0x8D77 , 0x8D98, GL_UNSIGNED_SHORT },
    { 0x8D83 , 0x8D98, GL_INT }, { 0x8D71 , 0x8D98, GL_UNSIGNED_INT },
    { 0x906F , 0x8D99, 0x8368 },
};

static const struct core_tex_format *core_tex_upload_format( GLenum internal )
{
    const struct core_tex_format *f = core_tex_format_find( internal );
    unsigned int i;
    for (i = 0; !f && i < ARRAY_SIZE(core_tex_more_formats); i++)
        if (core_tex_more_formats[i].internal == internal) f = &core_tex_more_formats[i];
    return f;
}

static GLenum core_tex_sized( GLenum internal )
{
    switch (internal)
    {
    case 0x2A10 : case 0x804F : case 0x8050 : case 0x8052 :
    case 0x8053 : case 0x8054 : return 0x8051;
    case 0x8055 : return 0x8058;
    case 0x805A : return 0x805B;
    case 0x8F9A : return 0x8F96;
    case 0x81A7 : return 0x8CAC;
    default: return internal;
    }
}

static GLenum core_tex_plain( GLenum internal )
{
    switch (internal)
    {
    case 0x8225 : case 0x8DBB : return 0x8229;
    case 0x8226 : case 0x8DBD : return 0x822B;
    case 0x8DBC : return 0x8F94;
    case 0x8DBE : return 0x8F95;
    case 0x84ED : case 0x83F0 : return 0x8051;
    case 0x84EE : case 0x83F1: case 0x83F2: case 0x83F3 : case 0x8E8C : return 0x8058;
    case 0x8C48 : case 0x8C4C: return 0x8C41;
    case 0x8C49 : case 0x8C4D: case 0x8C4E: case 0x8C4F: case 0x8E8D: return 0x8C43;
    case 0x8E8E: case 0x8E8F : return 0x881B;
    default: return internal;
    }
}

static unsigned int core_tex_block( GLenum internal )
{
    switch (internal)
    {
    case 0x83F0: case 0x83F1: case 0x8C4C: case 0x8C4D: case 0x8DBB: case 0x8DBC: return 8;
    case 0x83F2: case 0x83F3: case 0x8C4E: case 0x8C4F: case 0x8DBD: case 0x8DBE: case 0x8E8C: case 0x8E8D: case 0x8E8E: case 0x8E8F: return 16;
    default: return 0;
    }
}

static GLenum core_tex_internal( GLenum internal, GLenum type )
{
    switch (internal)
    {
    case 0x1903 : return 0x8229;
    case 0x8227 : return 0x822B;
    case GL_RGB: return 0x8051;
    case GL_RGBA: case 0x80E1 : return 0x8058;
    case 0x8C40 : return 0x8C41;
    case 0x8C42 : return 0x8C43;
    case 0x1902 : return type == GL_FLOAT ? 0x8CAC : 0x81A6;
    case 0x84F9 : return 0x88F0;
    default: return core_tex_sized( core_tex_plain( internal ) );
    }
}

struct core_pixels
{
    GLenum type;
    unsigned int channels, bytes, element;
    unsigned char map[4];
    BOOL integer, luminance, depth;
    unsigned char width[4], reversed;
};

static BOOL core_pixels_describe( GLenum format, GLenum type, struct core_pixels *p )
{
    static const struct { GLenum type; unsigned char bytes, channels, width[4], reversed; } packed[] =
    {
        { 0x8032, 1, 3, { 3, 3, 2 }, 0 }, { 0x8362, 1, 3, { 3, 3, 2 }, 1 }, { 0x8363, 2, 3, { 5, 6, 5 }, 0 }, { 0x8364, 2, 3, { 5, 6, 5 }, 1 },
        { 0x8033, 2, 4, { 4, 4, 4, 4 }, 0 }, { 0x8365, 2, 4, { 4, 4, 4, 4 }, 1 }, { 0x8034, 2, 4, { 5, 5, 5, 1 }, 0 }, { 0x8366, 2, 4, { 5, 5, 5, 1 }, 1 },
        { 0x8035, 4, 4, { 8, 8, 8, 8 }, 0 }, { 0x8367, 4, 4, { 8, 8, 8, 8 }, 1 }, { 0x8036, 4, 4, { 10, 10, 10, 2 }, 0 }, { 0x8368, 4, 4, { 10, 10, 10, 2 }, 1 },
    };
    unsigned int i;

    memset( p, 0, sizeof(*p) );
    p->type = type;
#define MAP( n, a, b, c, d ) do { p->channels = n; p->map[0] = a; p->map[1] = b; p->map[2] = c; p->map[3] = d; } while (0)
    switch (format)
    {
    case 0x8D94: p->integer = TRUE;
    case 0x1903: MAP( 1, 0, 0, 0, 0 ); break;
    case 0x8D95: p->integer = TRUE;
    case 0x1904: MAP( 1, 1, 0, 0, 0 ); break;
    case 0x8D96: p->integer = TRUE;
    case 0x1905: MAP( 1, 2, 0, 0, 0 ); break;
    case 0x1906: MAP( 1, 3, 0, 0, 0 ); break;
    case 0x8228: p->integer = TRUE;
    case 0x8227: MAP( 2, 0, 1, 0, 0 ); break;
    case 0x8D98: p->integer = TRUE;
    case GL_RGB: MAP( 3, 0, 1, 2, 0 ); break;
    case 0x8D9A: p->integer = TRUE;
    case 0x80E0: MAP( 3, 2, 1, 0, 0 ); break;
    case 0x8D99: p->integer = TRUE;
    case GL_RGBA: MAP( 4, 0, 1, 2, 3 ); break;
    case 0x8D9B: p->integer = TRUE;
    case 0x80E1: MAP( 4, 2, 1, 0, 3 ); break;
    case 0x8000 : MAP( 4, 3, 2, 1, 0 ); break;
    case 0x1909: MAP( 1, 0, 0, 0, 0 ); p->luminance = TRUE; break;
    case 0x8049 : MAP( 1, 0, 0, 0, 0 ); p->luminance = TRUE; break;
    case 0x190A: MAP( 2, 0, 3, 0, 0 ); p->luminance = TRUE; break;
    case 0x1902: MAP( 1, 0, 0, 0, 0 ); p->depth = TRUE; break;
    case 0x1901 : MAP( 1, 1, 0, 0, 0 ); p->depth = p->integer = TRUE; break;
    case 0x84F9: MAP( 2, 0, 1, 0, 0 ); p->depth = TRUE; break;
    default: return FALSE;
    }
#undef MAP
    if (format == 0x84F9)
    {
        if (type != 0x84FA && type != 0x8DAD) return FALSE;
        p->bytes = type == 0x84FA ? 4 : 8;
        p->element = 4;
        return TRUE;
    }
    for (i = 0; i < ARRAY_SIZE(packed); i++) if (packed[i].type == type)
    {
        if (packed[i].channels != p->channels || p->depth) return FALSE;
        memcpy( p->width, packed[i].width, 4 );
        p->reversed = packed[i].reversed;
        p->bytes = p->element = packed[i].bytes;
        return TRUE;
    }
    switch (type)
    {
    case GL_BYTE: case GL_UNSIGNED_BYTE: p->element = 1; break;
    case GL_SHORT: case GL_UNSIGNED_SHORT: p->element = 2; break;
    case 0x140B : if (p->integer) return FALSE; p->element = 2; break;
    case GL_INT: case GL_UNSIGNED_INT: p->element = 4; break;
    case GL_FLOAT: if (p->integer) return FALSE; p->element = 4; break;
    case 0x8C3B : case 0x8C3E :
        if (p->channels != 3 || p->integer) return FALSE;
        p->bytes = p->element = 4;
        return TRUE;
    default: return FALSE;
    }
    p->bytes = p->element * p->channels;
    return TRUE;
}

static double core_small_float( unsigned int bits, unsigned int mantissa )
{
    unsigned int e = bits >> mantissa, m = bits & ((1u << mantissa) - 1);
    if (e == 31) return m ? __builtin_nan( "" ) : __builtin_inf();
    return e ? __builtin_ldexp( (double)((1u << mantissa) | m), (int)e - 15 - (int)mantissa ) : __builtin_ldexp( (double)m, -14 - (int)mantissa );
}

static void core_pixels_load( const struct core_pixels *p, const unsigned char *src, double *out, unsigned int width )
{
    const unsigned int n = p->channels;
    unsigned int x, c;

    for (x = 0; x < width; x++) { out[x * 4] = out[x * 4 + 1] = out[x * 4 + 2] = 0; out[x * 4 + 3] = 1; }
#define EACH( T, value ) \
    for (x = 0; x < width; x++) for (c = 0; c < n; c++) \
    { T v; memcpy( &v, src + (x * n + c) * sizeof(T), sizeof(T) ); out[x * 4 + p->map[c]] = (value); } break
#define SIGNED( max ) (p->integer ? (double)v : v <= -(max) ? -1.0 : v / (double)(max))
#define UNSIGNED( max ) (p->integer ? (double)v : v / (double)(max))
    if (p->width[0])
    {
        for (x = 0; x < width; x++)
        {
            unsigned int v = 0, shift = p->reversed ? 0 : p->bytes * 8;
            memcpy( &v, src + x * p->bytes, p->bytes );
            for (c = 0; c < n; c++)
            {
                unsigned int max = (1u << p->width[c]) - 1, bits;
                if (!p->reversed) shift -= p->width[c];
                bits = (v >> shift) & max;
                if (p->reversed) shift += p->width[c];
                out[x * 4 + p->map[c]] = p->integer ? bits : bits / (double)max;
            }
        }
    }
    else switch (p->type)
    {
    case GL_BYTE: EACH( signed char, SIGNED( 127 ) );
    case GL_UNSIGNED_BYTE: EACH( unsigned char, UNSIGNED( 255 ) );
    case GL_SHORT: EACH( short, SIGNED( 32767 ) );
    case GL_UNSIGNED_SHORT: EACH( unsigned short, UNSIGNED( 65535 ) );
    case GL_INT: EACH( int, SIGNED( 2147483647 ) );
    case GL_UNSIGNED_INT: EACH( unsigned int, UNSIGNED( 4294967295u ) );
    case 0x140B: EACH( __fp16, (double)v );
    case GL_FLOAT: EACH( float, (double)v );
    case 0x84FA:
        for (x = 0; x < width; x++) { unsigned int v; memcpy( &v, src + x * 4, 4 ); out[x * 4] = (v >> 8) / 16777215.0; out[x * 4 + 1] = v & 255; }
        break;
    case 0x8DAD:
        for (x = 0; x < width; x++) { float d; memcpy( &d, src + x * 8, 4 ); out[x * 4] = d; out[x * 4 + 1] = src[x * 8 + 4]; }
        break;
    case 0x8C3B:
        for (x = 0; x < width; x++)
        {
            unsigned int v;
            memcpy( &v, src + x * 4, 4 );
            out[x * 4] = core_small_float( v & 2047, 6 );
            out[x * 4 + 1] = core_small_float( (v >> 11) & 2047, 6 );
            out[x * 4 + 2] = core_small_float( v >> 22, 5 );
        }
        break;
    case 0x8C3E:
        for (x = 0; x < width; x++)
        {
            unsigned int v;
            double scale;
            memcpy( &v, src + x * 4, 4 );
            scale = __builtin_ldexp( 1.0, (int)(v >> 27) - 24 );
            for (c = 0; c < 3; c++) out[x * 4 + p->map[c]] = ((v >> (9 * c)) & 511) * scale;
        }
        break;
    }
#undef EACH
#undef SIGNED
#undef UNSIGNED
    if (p->luminance) for (x = 0; x < width; x++) out[x * 4 + 1] = out[x * 4 + 2] = out[x * 4];
}

static void core_pixels_store( const struct core_pixels *p, const double *in, unsigned char *dst, unsigned int width )
{
    const unsigned int n = p->channels;
    unsigned int x, c;

#define CLAMP( v, low, high ) (!((v) > (low)) ? (low) : (v) >= (high) ? (high) : (v))
#define EACH( T, value ) \
    for (x = 0; x < width; x++) for (c = 0; c < n; c++) \
    { double v = in[x * 4 + p->map[c]]; T t = (T)(value); memcpy( dst + (x * n + c) * sizeof(T), &t, sizeof(T) ); } break
#define SIGNED( max ) (p->integer ? CLAMP( v, -(max) - 1.0, (double)(max) ) : __builtin_round( CLAMP( v, -1.0, 1.0 ) * (max) ))
#define UNSIGNED( max ) (p->integer ? CLAMP( v, 0.0, (double)(max) ) : CLAMP( v, 0.0, 1.0 ) * (max) + 0.5)
    if (p->width[0])
    {
        for (x = 0; x < width; x++)
        {
            unsigned int v = 0, shift = p->reversed ? 0 : p->bytes * 8;
            for (c = 0; c < n; c++)
            {
                unsigned int max = (1u << p->width[c]) - 1;
                double value = in[x * 4 + p->map[c]];
                if (!p->reversed) shift -= p->width[c];
                v |= (unsigned int)(p->integer ? CLAMP( value, 0.0, (double)max ) : CLAMP( value, 0.0, 1.0 ) * max + 0.5) << shift;
                if (p->reversed) shift += p->width[c];
            }
            memcpy( dst + x * p->bytes, &v, p->bytes );
        }
        return;
    }
    switch (p->type)
    {
    case GL_BYTE: EACH( signed char, SIGNED( 127 ) );
    case GL_UNSIGNED_BYTE: EACH( unsigned char, UNSIGNED( 255 ) );
    case GL_SHORT: EACH( short, SIGNED( 32767 ) );
    case GL_UNSIGNED_SHORT: EACH( unsigned short, UNSIGNED( 65535 ) );
    case GL_INT: EACH( int, SIGNED( 2147483647 ) );
    case GL_UNSIGNED_INT: EACH( unsigned int, UNSIGNED( 4294967295.0 ) );
    case 0x140B: EACH( __fp16, v );
    case GL_FLOAT: EACH( float, v );
    case 0x84FA:
        for (x = 0; x < width; x++)
        {
            unsigned int v = (unsigned int)(CLAMP( in[x * 4], 0.0, 1.0 ) * 16777215.0 + 0.5) << 8 | (unsigned int)CLAMP( in[x * 4 + 1], 0.0, 255.0 );
            memcpy( dst + x * 4, &v, 4 );
        }
        break;
    case 0x8DAD:
        for (x = 0; x < width; x++)
        {
            float d = (float)in[x * 4];
            unsigned int s = (unsigned int)CLAMP( in[x * 4 + 1], 0.0, 255.0 );
            memcpy( dst + x * 8, &d, 4 );
            memcpy( dst + x * 8 + 4, &s, 4 );
        }
        break;
    }
#undef CLAMP
#undef EACH
#undef SIGNED
#undef UNSIGNED
}

static void core_pixels_bytes( const struct core_pixels *from, const struct core_pixels *to, const unsigned char *src, unsigned char *dst,
                               unsigned int width )
{
    unsigned char index[16], fill[16];
    const unsigned int in = from->bytes, out = to->channels;
    unsigned int x = 0, c, k;
    int at[4];

    for (c = 0; c < out; c++)
    {
        at[c] = -1;
        for (k = 0; k < in; k++) if (from->map[k] == to->map[c]) at[c] = from->width[0] && !from->reversed ? (int)(3 - k) : (int)k;
    }
    memset( index, 0xff, sizeof(index) );
    memset( fill, 0, sizeof(fill) );
    for (k = 0; k < 4; k++) for (c = 0; c < out; c++)
    {
        if (at[c] >= 0) index[k * out + c] = k * in + at[c];
        else if (to->map[c] == 3) fill[k * out + c] = 255;
    }
    if (width >= 16)
    {
        const uint8x16_t order = vld1q_u8( index ), ones = vld1q_u8( fill );
        for (; x + 16 <= width; x += 4) vst1q_u8( dst + x * out, vorrq_u8( vqtbl1q_u8( vld1q_u8( src + x * in ), order ), ones ) );
    }
    for (; x < width; x++) for (c = 0; c < out; c++) dst[x * out + c] = at[c] >= 0 ? src[x * in + at[c]] : to->map[c] == 3 ? 255 : 0;
}

#define CORE_TEX_COPY 5
static void core_tex_legacy( int kind, double *row, unsigned int width )
{
    unsigned int x;
    for (x = 0; x < width; x++, row += 4) switch (kind)
    {
    case 1: row[0] = row[1] = row[2] = 0; break;
    case 2: row[1] = row[2] = row[0]; row[3] = 1; break;
    case 3: row[1] = row[2] = row[0]; break;
    case 4: row[1] = row[2] = row[3] = row[0]; break;
    }
}

static BOOL core_tex_takes( const struct core_tex_format *f, GLenum format, GLenum type )
{
    if (format != f->format) return FALSE;
    if (type == f->type) return TRUE;
    switch (f->internal)
    {
    case 0x822D: case 0x822F: case 0x881B: case 0x881A:
    case 0x8C3A: case 0x8C3D: return type == GL_FLOAT || type == 0x140B;
    case 0x8057: return type == GL_UNSIGNED_BYTE || type == 0x8368;
    case 0x8056: case 0x8D62: return type == GL_UNSIGNED_BYTE;
    case 0x81A5: return type == GL_UNSIGNED_INT;
    default: return FALSE;
    }
}

static void *core_tex_convert( GLenum internal, GLenum *format, GLenum *type, GLsizei width, GLsizei height, GLsizei depth,
                               const void *pixels )
{
    const struct core_tex_format *f = core_tex_upload_format( internal );
    GLint align = 4, row_length = 0, image_height = 0, skip_pixels = 0, skip_rows = 0, skip_images = 0;
    BOOL mapped, volume = depth > 0, bytes, swap;
    size_t stride, rows, size, tight, i;
    struct core_pixels from, to;
    unsigned char *out, *dst, *swapped = NULL;
    double *row = NULL;
    GLenum out_type;
    GLsizei y, z;

    if (width <= 0 || height <= 0 || depth < 0 || !f) return NULL;
    if (!core_pixels_describe( *format, *type, &from )) return NULL;
    swap = ios_core->unpack_swap && from.element > 1;
    if (!swap && !ios_core->upload_legacy && core_tex_takes( f, *format, *type )) return NULL;
    out_type = f->type;
    switch (f->internal)
    {
    case 0x8C3A: case 0x8C3D: out_type = GL_FLOAT; break;
    case 0x8057: case 0x8056: case 0x8D62: out_type = GL_UNSIGNED_BYTE; break;
    }
    if (!core_pixels_describe( f->format, out_type, &to )) return NULL;
    if (from.integer != to.integer || from.depth != to.depth) return NULL;

    if (!volume) depth = 1;
    es.GetIntegerv( 0x0CF5 , &align );
    es.GetIntegerv( 0x0CF2 , &row_length );
    es.GetIntegerv( 0x0CF4 , &skip_pixels );
    es.GetIntegerv( 0x0CF3 , &skip_rows );
    if (volume) es.GetIntegerv( 0x806E , &image_height );
    if (volume) es.GetIntegerv( 0x806D , &skip_images );
    stride = ((size_t)(row_length > 0 ? row_length : width) * from.bytes + align - 1) / align * align;
    rows = image_height > 0 ? (size_t)image_height : (size_t)height;
    size = (((size_t)depth - 1 + skip_images) * rows + height - 1 + skip_rows) * stride + ((size_t)skip_pixels + width) * from.bytes;
    if (!(pixels = core_unpack_source( pixels, size, &mapped ))) return NULL;

    tight = (size_t)width * to.bytes;
    bytes = to.type == GL_UNSIGNED_BYTE && !to.integer && !from.luminance && (!ios_core->upload_legacy || ios_core->upload_legacy == CORE_TEX_COPY) &&
            (from.type == GL_UNSIGNED_BYTE || (!swap && (from.type == 0x8035 || from.type == 0x8367)));
    out = dst = malloc( tight * height * depth );
    if (!bytes) row = malloc( (size_t)width * 4 * sizeof(*row) );
    if (swap) swapped = malloc( (size_t)width * from.bytes );
    if (!out || (!bytes && !row) || (swap && !swapped)) { free( out ); out = NULL; }
    else for (z = 0; z < depth; z++) for (y = 0; y < height; y++, dst += tight)
    {
        const unsigned char *src = (const unsigned char *)pixels + ((size_t)(z + skip_images) * rows + y + skip_rows) * stride +
                                   (size_t)skip_pixels * from.bytes;
        if (swap)
        {
            size_t count = (size_t)width * from.bytes;
            if (from.element == 2) for (i = 0; i < count; i += 2) { swapped[i] = src[i + 1]; swapped[i + 1] = src[i]; }
            else for (i = 0; i < count; i += 4) { swapped[i] = src[i + 3]; swapped[i + 1] = src[i + 2]; swapped[i + 2] = src[i + 1]; swapped[i + 3] = src[i]; }
            src = swapped;
        }
        if (bytes) { core_pixels_bytes( &from, &to, src, dst, width ); continue; }
        core_pixels_load( &from, src, row, width );
        if (ios_core->upload_legacy) core_tex_legacy( ios_core->upload_legacy, row, width );
        core_pixels_store( &to, row, dst, width );
    }
    free( row );
    free( swapped );
    core_unpack_done( mapped );
    if (!out) return NULL;
    *format = f->format;
    *type = out_type;
    return out;
}
