#define GLC(name) ({ static PFN_##name glc_; if (!glc_) glc_ = (PFN_##name)ios_core_resolve( #name ); glc_; })

static void core_glBindTextureUnit( GLuint unit, GLuint texture );
static void core_glGetTextureParameteriv( GLuint texture, GLenum pname, GLint *params );
static void core_glGetTextureLevelParameteriv( GLuint texture, GLint level, GLenum pname, GLint *params );
static size_t dsa_image_stride( GLsizei width, GLsizei height, GLenum format, GLenum type );
static GLenum dsa_binding_name( GLenum target );
static void core_glTextureSubImage2D( GLuint texture, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format,
                                      GLenum type, const void *pixels );
static void core_glTextureSubImage3D( GLuint texture, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                                      GLsizei depth, GLenum format, GLenum type, const void *pixels );

static struct
{
    void *(*buffer_persist)( GLuint );
    unsigned char (*texture_barrier)(void);
    unsigned char (*copy_image)( GLuint, unsigned char, GLint, GLint, GLint, GLint, GLuint, unsigned char, GLint, GLint, GLint,
                                 GLint, GLsizei, GLsizei, GLsizei );
    unsigned char (*texture_view)( GLuint, GLuint, GLuint, GLuint, GLuint, GLuint );
    BOOL loaded;
} igx;

static void core_igx_load(void)
{
    Dl_info info;
    void *any, *handle;

    if (igx.loaded) return;
    igx.loaded = TRUE;
    if (!(any = (void *)egl.GetProcAddress( "glGetString" )) || !dladdr( any, &info ) ||
        !(handle = dlopen( info.dli_fname, RTLD_NOW | RTLD_NOLOAD )))
    {
        ERR( "OpenGL core: ANGLE's library is not found: persistent mappings, image copies and views are not provided\n" );
        return;
    }
    igx.buffer_persist = dlsym( handle, "igxBufferPersist" );
    igx.texture_barrier = dlsym( handle, "igxTextureBarrier" );
    igx.copy_image = dlsym( handle, "igxCopyImage" );
    igx.texture_view = dlsym( handle, "igxTextureView" );
}

#define CORE_ATTRIBS 16

struct core_vao
{
    struct core_vao *next;
    GLuint name;
    struct { GLuint buffer, divisor; GLintptr offset; GLsizei stride; } bindings[CORE_ATTRIBS];
    struct { BOOL managed; GLint size; GLenum type; GLboolean normalized, integer; GLuint offset, binding; } attribs[CORE_ATTRIBS];
};

struct core_x
{
    struct core_vao *vaos;
    GLuint dispatch_indirect, shader_storage, atomic_counter, query, parameter;
    BOOL dp_used;
    GLint dp_loc[3], dp_value[3];
    GLuint base_instance;
    struct core_cs_ctx *cs;
    void (*draw_arrays_bi)( GLenum, GLint, GLsizei, GLsizei, GLuint );
    void (*draw_elements_bi)( GLenum, GLsizei, GLenum, const void *, GLsizei, GLint, GLuint );
};

struct core_buffer_info
{
    struct core_buffer_info *next;
    GLuint name;
    GLbitfield flags, access;
    GLsizeiptr size;
    char *persistent;
    GLintptr map_offset;
    GLsizeiptr map_length;
};

struct core_xs
{
    struct core_buffer_info *buffers;
    int persistent;
};

static GLuint core_base_instance(void) { return ios_core->x ? ios_core->x->base_instance : 0; }

static struct core_x *core_x(void)
{
    struct core_x *x = ios_core->x;

    if (!x)
    {
        x = ios_core->x = calloc( 1, sizeof(*x) );
        GLint count = 0, i;

        es.GetIntegerv( GL_NUM_EXTENSIONS_, &count );
        for (i = 0; i < count; i++)
            if (!strcmp( (const char *)es.GetStringi( GL_EXTENSIONS, i ), "GL_EXT_base_instance" ))
            {
                x->draw_arrays_bi = (void *)egl.GetProcAddress( "glDrawArraysInstancedBaseInstanceEXT" );
                x->draw_elements_bi = (void *)egl.GetProcAddress( "glDrawElementsInstancedBaseVertexBaseInstanceEXT" );
                break;
            }
    }
    return x;
}

struct core_shifted { GLint buffer, size, type, normalized, integer, stride; char *pointer; GLuint index; };

static int core_bi_shift( struct core_shifted *saved, GLuint base_instance )
{
    static void (*get)( GLuint, GLenum, GLint * );
    static void (*get_pointer)( GLuint, GLenum, void ** );
    static void (*ipointer)( GLuint, GLint, GLenum, GLsizei, const void * );
    static void (*pointer)( GLuint, GLint, GLenum, GLboolean, GLsizei, const void * );
    GLint bound = 0;
    int i, n = 0;

    if (!get)
    {
        get = (void *)egl.GetProcAddress( "glGetVertexAttribiv" );
        get_pointer = (void *)egl.GetProcAddress( "glGetVertexAttribPointerv" );
        ipointer = (void *)egl.GetProcAddress( "glVertexAttribIPointer" );
        pointer = (void *)egl.GetProcAddress( "glVertexAttribPointer" );
    }
    es.GetIntegerv( 0x8894 , &bound );
    for (i = 0; i < CORE_ATTRIBS; i++)
    {
        struct core_shifted *a = &saved[n];
        GLint enabled = 0, divisor = 0, element;

        get( i, 0x8622 , &enabled );
        if (!enabled) continue;
        get( i, 0x88FE , &divisor );
        if (!divisor) continue;
        a->index = i;
        get( i, 0x889F , &a->buffer );
        get( i, 0x8623, &a->size ); get( i, 0x8625, &a->type ); get( i, 0x886A, &a->normalized );
        get( i, 0x88FD , &a->integer ); get( i, 0x8624 , &a->stride );
        get_pointer( i, 0x8645, (void **)&a->pointer );
        element = a->type == 0x8D9F || a->type == 0x8368 ? 4 :
                  a->size * (a->type == 0x1400 || a->type == 0x1401 ? 1 : a->type == 0x1402 || a->type == 0x1403 ||
                             a->type == 0x140B ? 2 : 4);
        es.BindBuffer( 0x8892, a->buffer );
        if (a->integer) ipointer( i, a->size, a->type, a->stride, a->pointer + (size_t)base_instance * (a->stride ? a->stride : element) );
        else pointer( i, a->size, a->type, a->normalized, a->stride, a->pointer + (size_t)base_instance * (a->stride ? a->stride : element) );
        n++;
    }
    es.BindBuffer( 0x8892, bound );
    return n;
}

static void core_bi_restore( const struct core_shifted *saved, int n )
{
    void (*ipointer)( GLuint, GLint, GLenum, GLsizei, const void * ) = (void *)egl.GetProcAddress( "glVertexAttribIPointer" );
    void (*pointer)( GLuint, GLint, GLenum, GLboolean, GLsizei, const void * ) = (void *)egl.GetProcAddress( "glVertexAttribPointer" );
    GLint bound = 0;
    int i;

    es.GetIntegerv( 0x8894, &bound );
    for (i = 0; i < n; i++)
    {
        const struct core_shifted *a = &saved[i];

        es.BindBuffer( 0x8892, a->buffer );
        if (a->integer) ipointer( a->index, a->size, a->type, a->stride, a->pointer );
        else pointer( a->index, a->size, a->type, a->normalized, a->stride, a->pointer );
    }
    es.BindBuffer( 0x8892, bound );
}

static void core_bi_arrays( GLenum mode, GLint first, GLsizei count, GLsizei instances, GLuint base_instance )
{
    struct core_shifted saved[CORE_ATTRIBS];
    int n;

    if (core_x()->draw_arrays_bi) { core_x()->draw_arrays_bi( mode, first, count, instances, base_instance ); return; }
    n = core_bi_shift( saved, base_instance );
    es.DrawArraysInstanced( mode, first, count, instances );
    core_bi_restore( saved, n );
}

static void core_bi_elements( GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances, GLint base,
                              GLuint base_instance )
{
    struct core_shifted saved[CORE_ATTRIBS];
    void (*base_vertex)( GLenum, GLsizei, GLenum, const void *, GLsizei, GLint ) = NULL;
    int n;

    if (core_x()->draw_elements_bi) { core_x()->draw_elements_bi( mode, count, type, indices, instances, base, base_instance ); return; }
    if (base && !(base_vertex = (void *)egl.GetProcAddress( "glDrawElementsInstancedBaseVertexEXT" )))
    { CORE_UNPROVIDED( "a base vertex and a base instance together (this GPU has neither)" ); return; }
    n = core_bi_shift( saved, base_instance );
    if (base) base_vertex( mode, count, type, indices, instances, base );
    else es.DrawElementsInstanced( mode, count, type, indices, instances );
    core_bi_restore( saved, n );
}

static void core_x_destroy( struct core_x *x )
{
    struct core_vao *v, *next;

    if (!x) return;
    for (v = x->vaos; v; v = next) { next = v->next; free( v ); }
    free( x->cs );
    free( x );
}

static void core_xs_destroy( struct core_xs *xs )
{
    struct core_buffer_info *b, *next;

    if (!xs) return;
    for (b = xs->buffers; b; b = next) { next = b->next; free( b ); }
    free( xs );
}

static GLuint *core_x_binding( GLenum target )
{
    switch (target)
    {
    case 0x90EE : return &core_x()->dispatch_indirect;
    case 0x90D2 : return &core_x()->shader_storage;
    case 0x92C0 : return &core_x()->atomic_counter;
    case 0x9192 : return &core_x()->query;
    case 0x80EE : return &core_x()->parameter;
    default: return NULL;
    }
}

#include "opengl_compute.h"
#include "opengl_dsa.h"

static GLuint core_bound_buffer( GLenum target )
{
    GLuint *own = core_shared_binding( target );
    GLenum name;
    GLint bound = 0;

    if (own) return *own;
    switch (target)
    {
    case 0x8892: name = 0x8894; break;
    case 0x8893: name = 0x8895; break;
    case 0x8F36: name = 0x8F36; break;
    case 0x88EB: name = 0x88ED; break;
    case 0x88EC: name = 0x88EF; break;
    case 0x8C8E: name = 0x8C8F; break;
    case 0x8A11: name = 0x8A28; break;
    default: return 0;
    }
    es.GetIntegerv( name, &bound );
    return bound;
}

static struct core_buffer_info *core_buffer_info( GLuint name )
{
    struct ios_core_share *share = ios_core->share;
    struct core_buffer_info *b = NULL;

    if (!share->xs || !name) return NULL;
    pthread_mutex_lock( &share->lock );
    for (b = share->xs->buffers; b; b = b->next) if (b->name == name) break;
    pthread_mutex_unlock( &share->lock );
    return b;
}

static struct core_buffer_info *core_target_info( GLenum target )
{
    return ios_core->share->xs ? core_buffer_info( core_bound_buffer( target ) ) : NULL;
}

static void core_glBufferStorage( GLenum target, GLsizeiptr size, const void *data, GLbitfield flags )
{
    struct ios_core_share *share = ios_core->share;
    GLuint name = core_bound_buffer( target );
    struct core_buffer_info *b;
    GLint got = 0;

    if (!name || core_buffer_info( name )) { core_error( GL_INVALID_OPERATION ); return; }
    if (size <= 0 || (flags & ~0x03c3) || ((flags & 0x40 ) && !(flags & 3)) ||
        ((flags & 0x80 ) && !(flags & 0x40))) { core_error( GL_INVALID_VALUE ); return; }
    core_glBufferData( target, size, data, (flags & (0x100 | 2 | 0x40)) ? 0x88E8 : 0x88E4 );
    es.GetBufferParameteriv( core_buffer_target( target ), GL_BUFFER_SIZE_, &got );
    if (got != size) return;
    if (!(b = calloc( 1, sizeof(*b) ))) { core_error( GL_OUT_OF_MEMORY ); return; }
    b->name = name;
    b->flags = flags;
    b->size = size;
    if (flags & 0x40)
    {
        core_igx_load();
        if (igx.buffer_persist) b->persistent = igx.buffer_persist( name );
        if (!b->persistent) ERR( "OpenGL core: no persistent mapping for buffer %u of %ld bytes\n", name, (long)size );
    }
    pthread_mutex_lock( &share->lock );
    if (!share->xs) share->xs = calloc( 1, sizeof(*share->xs) );
    b->next = share->xs->buffers;
    share->xs->buffers = b;
    pthread_mutex_unlock( &share->lock );
}

static void *core_x_glMapBufferRange( GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access )
{
    struct core_buffer_info *b = core_target_info( target );

    if (b && b->access) { core_error( GL_INVALID_OPERATION ); return NULL; }
    if (access & 0xc0 )
    {
        if (!b || !b->persistent || (access & (3 | 0x80) & ~b->flags)) { core_error( GL_INVALID_OPERATION ); return NULL; }
        if (offset < 0 || length <= 0 || offset + length > b->size) { core_error( GL_INVALID_VALUE ); return NULL; }
        b->access = access;
        b->map_offset = offset;
        b->map_length = length;
        __atomic_add_fetch( &ios_core->share->xs->persistent, 1, __ATOMIC_SEQ_CST );
        return b->persistent + offset;
    }
    if (b && (access & 3 & ~b->flags)) { core_error( GL_INVALID_OPERATION ); return NULL; }
    return core_glMapBufferRange( target, offset, length, access );
}

static void *core_x_glMapBuffer( GLenum target, GLenum access )
{
    struct core_buffer_info *b = core_target_info( target );

    if (b && b->access) { core_error( GL_INVALID_OPERATION ); return NULL; }
    return core_glMapBuffer( target, access );
}

static void core_persist_unmap( struct core_buffer_info *b )
{
    b->access = 0;
    __atomic_sub_fetch( &ios_core->share->xs->persistent, 1, __ATOMIC_SEQ_CST );
    __atomic_add_fetch( &ios_core->share->buffer_gen, 1, __ATOMIC_SEQ_CST );
}

static GLboolean core_x_glUnmapBuffer( GLenum target )
{
    struct core_buffer_info *b = core_target_info( target );

    if (b && b->access) { core_persist_unmap( b ); return GL_TRUE; }
    return core_glUnmapBuffer( target );
}

static void core_x_glFlushMappedBufferRange( GLenum target, GLintptr offset, GLsizeiptr length )
{
    struct core_buffer_info *b = core_target_info( target );

    if (b && b->access) return;
    core_glFlushMappedBufferRange( target, offset, length );
}

static void core_x_glBufferData( GLenum target, GLsizeiptr size, const void *data, GLenum usage )
{
    if (core_target_info( target )) { core_error( GL_INVALID_OPERATION ); return; }
    core_glBufferData( target, size, data, usage );
}

static void core_x_glBufferSubData( GLenum target, GLintptr offset, GLsizeiptr size, const void *data )
{
    struct core_buffer_info *b = core_target_info( target );

    if (b && !(b->flags & 0x100 )) { core_error( GL_INVALID_OPERATION ); return; }
    core_glBufferSubData( target, offset, size, data );
}

static BOOL core_x_buffer_param( GLenum target, GLenum pname, GLint64 *value )
{
    struct core_buffer_info *b = core_target_info( target );

    switch (pname)
    {
    case 0x821F : *value = !!b; return TRUE;
    case 0x8220 : *value = b ? b->flags : 0; return TRUE;
    case 0x88BC : if (!b || !b->access) return FALSE; *value = 1; return TRUE;
    case 0x911F : if (!b || !b->access) return FALSE; *value = b->access; return TRUE;
    case 0x9121 : if (!b || !b->access) return FALSE; *value = b->map_offset; return TRUE;
    case 0x9120 : if (!b || !b->access) return FALSE; *value = b->map_length; return TRUE;
    default: return FALSE;
    }
}

static void core_x_glGetBufferParameteriv( GLenum target, GLenum pname, GLint *params )
{
    GLint64 value;

    if (core_x_buffer_param( target, pname, &value )) *params = value;
    else core_glGetBufferParameteriv( target, pname, params );
}

static void core_x_glGetBufferParameteri64v( GLenum target, GLenum pname, GLint64 *params )
{
    if (!core_x_buffer_param( target, pname, params )) core_glGetBufferParameteri64v( target, pname, params );
}

static void core_x_glGetBufferPointerv( GLenum target, GLenum pname, void **params )
{
    struct core_buffer_info *b = core_target_info( target );

    if (b && b->access) *params = b->persistent + b->map_offset;
    else core_glGetBufferPointerv( target, pname, params );
}

static void core_x_glDeleteBuffers( GLsizei n, const GLuint *buffers )
{
    struct ios_core_share *share = ios_core->share;
    struct core_x *x = core_x();
    struct core_vao *v;
    GLsizei i;
    int k;

    for (i = 0; i < n; i++)
    {
        struct core_buffer_info **p, *b;

        if (!buffers[i]) continue;
        if (x->dispatch_indirect == buffers[i]) x->dispatch_indirect = 0;
        if (x->shader_storage == buffers[i]) x->shader_storage = 0;
        if (x->atomic_counter == buffers[i]) x->atomic_counter = 0;
        if (x->query == buffers[i]) x->query = 0;
        if (x->parameter == buffers[i]) x->parameter = 0;
        core_cs_buffer_deleted( buffers[i] );
        for (v = x->vaos; v; v = v->next)
            for (k = 0; k < CORE_ATTRIBS; k++) if (v->bindings[k].buffer == buffers[i]) v->bindings[k].buffer = 0;
        if (!share->xs) continue;
        pthread_mutex_lock( &share->lock );
        for (p = &share->xs->buffers; (b = *p); p = &b->next)
        {
            if (b->name != buffers[i]) continue;
            if (b->access) share->xs->persistent--;
            *p = b->next;
            free( b );
            break;
        }
        pthread_mutex_unlock( &share->lock );
    }
    es.DeleteBuffers( n, buffers );
}

static BOOL core_clear_layout( GLenum internal, unsigned int *count, unsigned int *width, int *kind )
{
    static const struct { GLenum internal; unsigned char count, width, kind; } f[] =
    {
        { 0x8229, 1, 1, 0 }, { 0x822A, 1, 2, 4 }, { 0x822D, 1, 2, 2 }, { 0x822E, 1, 4, 3 }, { 0x8231, 1, 1, 1 },
        { 0x8233, 1, 2, 1 }, { 0x8235, 1, 4, 1 }, { 0x8232, 1, 1, 1 }, { 0x8234, 1, 2, 1 }, { 0x8236, 1, 4, 1 },
        { 0x822B, 2, 1, 0 }, { 0x822C, 2, 2, 4 }, { 0x822F, 2, 2, 2 }, { 0x8230, 2, 4, 3 }, { 0x8237, 2, 1, 1 },
        { 0x8239, 2, 2, 1 }, { 0x823B, 2, 4, 1 }, { 0x8238, 2, 1, 1 }, { 0x823A, 2, 2, 1 }, { 0x823C, 2, 4, 1 },
        { 0x8815, 3, 4, 3 }, { 0x8D71, 3, 4, 1 }, { 0x8D83, 3, 4, 1 },
        { 0x8058, 4, 1, 0 }, { 0x805B, 4, 2, 4 }, { 0x881A, 4, 2, 2 }, { 0x8814, 4, 4, 3 }, { 0x8D8E, 4, 1, 1 },
        { 0x8D88, 4, 2, 1 }, { 0x8D82, 4, 4, 1 }, { 0x8D7C, 4, 1, 1 }, { 0x8D76, 4, 2, 1 }, { 0x8D70, 4, 4, 1 },
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(f); i++)
    {
        if (f[i].internal != internal) continue;
        *count = f[i].count; *width = f[i].width; *kind = f[i].kind;
        return TRUE;
    }
    return FALSE;
}

static BOOL core_clear_texel( GLenum internal, GLenum format, GLenum type, const void *data, unsigned char texel[16],
                              unsigned int *size )
{
    unsigned int count, width, i, have;
    const unsigned char *order;
    static const unsigned char ident[4] = { 0, 1, 2, 3 }, bgr[4] = { 2, 1, 0, 3 };
    int kind;

    if (!core_clear_layout( internal, &count, &width, &kind )) return FALSE;
    *size = count * width;
    memset( texel, 0, 16 );
    if (!data) return TRUE;
    switch (format)
    {
    case 0x1903: case 0x8D94: have = 1; order = ident; break;
    case 0x8227: case 0x8228: have = 2; order = ident; break;
    case 0x1907: case 0x8D98: have = 3; order = ident; break;
    case GL_RGBA: case 0x8D99: have = 4; order = ident; break;
    case 0x80E0: case 0x8D9A: have = 3; order = bgr; break;
    case 0x80E1: case 0x8D9B: have = 4; order = bgr; break;
    default: return FALSE;
    }
    for (i = 0; i < count; i++)
    {
        unsigned char *out = texel + i * width;
        unsigned int c;
        double v = 0;
        long long raw = 0;
        BOOL given = FALSE;

        for (c = 0; c < have; c++) if (order[c] == i) break;
        if (c < have)
        {
            given = TRUE;
            switch (type)
            {
            case GL_UNSIGNED_BYTE: raw = ((const unsigned char *)data)[c]; v = raw / 255.0; break;
            case 0x1400: raw = ((const signed char *)data)[c]; v = raw / 127.0; break;
            case GL_UNSIGNED_SHORT: raw = ((const unsigned short *)data)[c]; v = raw / 65535.0; break;
            case 0x1402: raw = ((const short *)data)[c]; v = raw / 32767.0; break;
            case GL_UNSIGNED_INT: raw = ((const unsigned int *)data)[c]; v = raw / 4294967295.0; break;
            case 0x1404: raw = ((const int *)data)[c]; v = raw / 2147483647.0; break;
            case GL_FLOAT: v = ((const float *)data)[c]; raw = v; break;
            case 0x140B: v = core_half_to_float( ((const unsigned short *)data)[c] ); raw = v; break;
            default: return FALSE;
            }
        }
        if (!given && i == 3) { v = 1; raw = 1; }
        switch (kind)
        {
        case 0: *out = v <= 0 ? 0 : v >= 1 ? 255 : (int)(v * 255 + 0.5); break;
        case 4: { unsigned short s = v <= 0 ? 0 : v >= 1 ? 65535 : (int)(v * 65535 + 0.5); memcpy( out, &s, 2 ); break; }
        case 1: memcpy( out, &raw, width ); break;
        case 3: { float f = v; memcpy( out, &f, 4 ); break; }
        case 2:
        {
            float f = v;
            unsigned int bits;
            unsigned short h;
            int exp;
            memcpy( &bits, &f, 4 );
            exp = (int)((bits >> 23) & 0xff) - 127 + 15;
            h = (bits >> 16) & 0x8000;
            if (exp >= 31) h |= 0x7c00;
            else if (exp > 0) h |= (exp << 10) | ((bits >> 13) & 0x3ff);
            memcpy( out, &h, 2 );
            break;
        }
        }
    }
    return TRUE;
}

static void core_glClearBufferSubData( GLenum target, GLenum internal, GLintptr offset, GLsizeiptr length, GLenum format,
                                       GLenum type, const void *data )
{
    unsigned char texel[16];
    unsigned int size;
    GLint64 total = 0;
    char *ptr;
    GLsizeiptr i;
    GLenum real;

    if (!core_clear_texel( internal, format, type, data, texel, &size )) { core_error( GL_INVALID_ENUM ); return; }
    real = core_buffer_target( target );
    es.GetBufferParameteri64v( real, GL_BUFFER_SIZE_, &total );
    if (offset < 0 || length < 0 || offset + length > total || offset % size || length % size)
    { core_error( GL_INVALID_VALUE ); return; }
    if (!length) return;
    __atomic_add_fetch( &ios_core->share->buffer_gen, 1, __ATOMIC_SEQ_CST );
    if (!(ptr = es.MapBufferRange( real, offset, length, 2 | 4 ))) return;
    for (i = 0; i < length; i += size) memcpy( ptr + i, texel, size );
    es.UnmapBuffer( real );
}

static void core_glClearBufferData( GLenum target, GLenum internal, GLenum format, GLenum type, const void *data )
{
    GLint64 total = 0;

    es.GetBufferParameteri64v( core_buffer_target( target ), GL_BUFFER_SIZE_, &total );
    core_glClearBufferSubData( target, internal, 0, total, format, type, data );
}

static void core_glClearTexSubImage( GLuint texture, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                                     GLsizei depth, GLenum format, GLenum type, const void *data )
{
    GLint saved[6], unpack = 0;
    unsigned char value[16] = { 0 };
    size_t size, i, total;
    unsigned char *pixels;
    GLenum target = core_texture_target( texture );

    if (!target || target == 0x9100) { core_error( GL_INVALID_OPERATION ); return; }
    size = dsa_image_stride( 1, 1, format, type );
    switch (type)
    {
    case GL_UNSIGNED_BYTE: case 0x1400: size = format == 0x1903 || format == 0x8D94 || format == 0x1902 ? 1 :
                                                format == 0x8227 || format == 0x8228 ? 2 :
                                                format == 0x1907 || format == 0x80E0 ? 3 : 4; break;
    case GL_UNSIGNED_SHORT: case 0x1402: case 0x140B:
        size = 2 * (format == 0x1903 || format == 0x8D94 || format == 0x1902 ? 1 : format == 0x8227 || format == 0x8228 ? 2 :
                    format == 0x1907 ? 3 : 4); break;
    case GL_UNSIGNED_INT: case 0x1404: case GL_FLOAT:
        size = 4 * (format == 0x1903 || format == 0x8D94 || format == 0x1902 ? 1 : format == 0x8227 || format == 0x8228 ? 2 :
                    format == 0x1907 || format == 0x8D98 ? 3 : 4); break;
    }
    if (data) memcpy( value, data, size );
    total = (size_t)width * height * depth;
    if (!total) return;
    if (!(pixels = malloc( total * size ))) { core_error( GL_OUT_OF_MEMORY ); return; }
    for (i = 0; i < total; i++) memcpy( pixels + i * size, value, size );
    es.GetIntegerv( 0x88EF, &unpack );
    if (unpack) es.BindBuffer( 0x88EC, 0 );
    core_tex_tight( TRUE, saved );
    if (target == 0x8513 || target == 0x806F || target == 0x8C1A || target == 0x9009)
        core_glTextureSubImage3D( texture, level, x, y, z, width, height, depth, format, type, pixels );
    else core_glTextureSubImage2D( texture, level, x, y, width, height, format, type, pixels );
    core_tex_tight( FALSE, saved );
    if (unpack) es.BindBuffer( 0x88EC, unpack );
    free( pixels );
}

static void core_glClearTexImage( GLuint texture, GLint level, GLenum format, GLenum type, const void *data )
{
    GLint width = 0, height = 0, depth = 0;
    GLenum target = core_texture_target( texture );

    core_glGetTextureLevelParameteriv( texture, level, 0x1000, &width );
    core_glGetTextureLevelParameteriv( texture, level, 0x1001, &height );
    core_glGetTextureLevelParameteriv( texture, level, 0x8071, &depth );
    if (target == 0x8513) depth = 6;
    if (width <= 0) { core_error( GL_INVALID_OPERATION ); return; }
    core_glClearTexSubImage( texture, level, 0, 0, 0, width, height, depth > 0 ? depth : 1, format, type, data );
}

static void core_glInvalidateTexImage( GLuint texture, GLint level )
{ if (!core_texture_target( texture )) core_error( GL_INVALID_VALUE ); }
static void core_glInvalidateTexSubImage( GLuint texture, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d )
{ core_glInvalidateTexImage( texture, level ); }
static void core_glInvalidateBufferData( GLuint buffer ) {}
static void core_glInvalidateBufferSubData( GLuint buffer, GLintptr offset, GLsizeiptr length ) {}

static void core_glCopyImageSubData( GLuint src, GLenum src_target, GLint src_level, GLint sx, GLint sy, GLint sz,
                                     GLuint dst, GLenum dst_target, GLint dst_level, GLint dx, GLint dy, GLint dz,
                                     GLsizei width, GLsizei height, GLsizei depth )
{
    core_igx_load();
    if (width < 0 || height < 0 || depth < 0 || sx < 0 || sy < 0 || sz < 0 || dx < 0 || dy < 0 || dz < 0)
    { core_error( GL_INVALID_VALUE ); return; }
    if (!igx.copy_image || !igx.copy_image( src, src_target == 0x8D41, src_level, sx, sy, sz, dst, dst_target == 0x8D41,
                                            dst_level, dx, dy, dz, width, height, depth ))
        core_error( GL_INVALID_OPERATION );
}

static void core_glTextureBarrier(void)
{
    core_igx_load();
    if (igx.texture_barrier) igx.texture_barrier();
    else es.Disable( 0 );
}

static void core_glTextureView( GLuint texture, GLenum target, GLuint orig, GLenum internal, GLuint min_level,
                                GLuint num_levels, GLuint min_layer, GLuint num_layers )
{
    GLint immutable = 0, levels = 0, width = 0, height = 0, depth = 0;
    struct dsa_tex t;

    core_igx_load();
    if (!igx.texture_view) { core_error( GL_INVALID_OPERATION ); return; }
    core_glGetTextureParameteriv( orig, 0x912F , &immutable );
    core_glGetTextureParameteriv( orig, 0x82DF , &levels );
    if (!immutable || !texture || core_texture_target( texture )) { core_error( GL_INVALID_OPERATION ); return; }
    if (min_level >= (GLuint)levels || !num_levels || !num_layers) { core_error( GL_INVALID_VALUE ); return; }
    if (num_levels > levels - min_level) num_levels = levels - min_level;
    core_glGetTextureLevelParameteriv( orig, min_level, 0x1000, &width );
    core_glGetTextureLevelParameteriv( orig, min_level, 0x1001, &height );
    core_glGetTextureLevelParameteriv( orig, min_level, 0x8071, &depth );
    core_glBindTexture( target, 0 );
    {
        GLint previous = 0;
        es.GetIntegerv( dsa_binding_name( target ), &previous );
        core_glBindTexture( target, texture );
        if (target == 0x8C1A || target == 0x9009) core_glTexStorage3D( target, num_levels, internal, width, height, num_layers );
        else if (target == 0x806F) core_glTexStorage3D( target, num_levels, internal, width, height, depth );
        else GLC(glTexStorage2D)( target, num_levels, internal, width, height );
        core_glBindTexture( target, previous );
    }
    if (!igx.texture_view( texture, orig, min_level, num_levels, min_layer, num_layers ))
        core_error( GL_INVALID_OPERATION );
}

static void core_glGetTextureSubImage( GLuint texture, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                                       GLsizei depth, GLenum format, GLenum type, GLsizei bufsize, void *pixels )
{
    GLenum target = core_texture_target( texture );
    GLint pack = 0, align = 4, row_length = 0, skip_rows = 0, skip_pixels = 0, internal = 0, red_type = 0;
    struct core_pixels to;
    size_t stride, rows;

    if (!target) { core_error( GL_INVALID_VALUE ); return; }
    if (!core_pixels_describe( format, type, &to )) { core_error( GL_INVALID_ENUM ); return; }
    if (width <= 0 || height <= 0 || depth <= 0) { if (width < 0 || height < 0 || depth < 0) core_error( GL_INVALID_VALUE ); return; }
    es.GetIntegerv( 0x88ED , &pack );
    es.GetIntegerv( 0x0D05, &align );
    es.GetIntegerv( 0x0D02 , &row_length );
    es.GetIntegerv( 0x0D03, &skip_rows );
    es.GetIntegerv( 0x0D04, &skip_pixels );
    stride = ((size_t)(row_length > 0 ? row_length : width) * to.bytes + align - 1) / align * align;
    rows = depth > 1 && ios_core->pack_image_height > 0 ? (size_t)ios_core->pack_image_height : (size_t)height;
    if (!pack && bufsize >= 0 && (size_t)bufsize < ((size_t)(depth - 1) * rows + height - 1 + skip_rows) * stride + ((size_t)skip_pixels + width) * to.bytes)
    {
        core_error( GL_INVALID_OPERATION );
        return;
    }
    core_glGetTextureLevelParameteriv( texture, level, 0x1003, &internal );
    core_glGetTextureLevelParameteriv( texture, level, 0x8C10, &red_type );
    core_get_image( texture, target == 0x8513 ? target : CORE_CA( CORE_T1( target == 0x84F5 ? GL_TEXTURE_2D : target ) ), level, x, y, z, width, height, depth, internal, red_type, &to, pixels );
}

static void core_glGetTextureImage( GLuint texture, GLint level, GLenum format, GLenum type, GLsizei bufsize, void *pixels )
{
    GLint width = 0, height = 0, depth = 0;
    GLenum target = core_texture_target( texture );

    core_glGetTextureLevelParameteriv( texture, level, 0x1000, &width );
    core_glGetTextureLevelParameteriv( texture, level, 0x1001, &height );
    core_glGetTextureLevelParameteriv( texture, level, 0x8071, &depth );
    if (target == 0x8513) depth = 6;
    if (width <= 0) { core_error( GL_INVALID_OPERATION ); return; }
    core_glGetTextureSubImage( texture, level, 0, 0, 0, width, height, depth > 0 ? depth : 1, format, type, bufsize, pixels );
}

static void core_glReadnPixels( GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLsizei bufsize, void *data )
{
    GLint pack = 0, align = 4, row = 0;
    size_t bytes;

    es.GetIntegerv( 0x88ED, &pack );
    es.GetIntegerv( 0x0D05, &align );
    es.GetIntegerv( 0x0D02, &row );
    bytes = dsa_image_stride( row ? row : width, height, format, type );
    if (!pack && (bufsize < 0 || (size_t)bufsize < bytes - (align > 1 ? align - 1 : 0))) { core_error( GL_INVALID_OPERATION ); return; }
    GLC(glReadPixels)( x, y, width, height, format, type, data );
}
static GLenum core_glGetGraphicsResetStatus(void) { return 0; }

static void core_glBindTextures( GLuint first, GLsizei count, const GLuint *textures )
{
    GLsizei i;
    for (i = 0; i < count; i++) core_glBindTextureUnit( first + i, textures ? textures[i] : 0 );
}

static void core_glBindSamplers( GLuint first, GLsizei count, const GLuint *samplers )
{
    GLsizei i;
    for (i = 0; i < count; i++) GLC(glBindSampler)( first + i, samplers ? samplers[i] : 0 );
}

static void core_glBindBuffersRange( GLenum target, GLuint first, GLsizei count, const GLuint *buffers, const GLintptr *offsets,
                                     const GLsizeiptr *sizes )
{
    GLuint generic = core_bound_buffer( target );
    GLsizei i;

    for (i = 0; i < count; i++)
    {
        if (buffers && buffers[i] && offsets) GLC(glBindBufferRange)( target, first + i, buffers[i], offsets[i], sizes[i] );
        else GLC(glBindBufferBase)( target, first + i, buffers ? buffers[i] : 0 );
    }
    GLC(glBindBuffer)( target, generic );
}

static void core_glBindBuffersBase( GLenum target, GLuint first, GLsizei count, const GLuint *buffers )
{ core_glBindBuffersRange( target, first, count, buffers, NULL, NULL ); }

static struct core_vao *core_vao_current(void)
{
    struct core_x *x = core_x();
    struct core_vao *v;
    GLint name = 0;
    int i;

    es.GetIntegerv( 0x85B5, &name );
    for (v = x->vaos; v; v = v->next) if (v->name == (GLuint)name) return v;
    if (!(v = calloc( 1, sizeof(*v) ))) return NULL;
    v->name = name;
    for (i = 0; i < CORE_ATTRIBS; i++)
    {
        v->attribs[i].size = 4;
        v->attribs[i].type = GL_FLOAT;
        v->attribs[i].binding = i;
        v->bindings[i].stride = 16;
    }
    v->next = x->vaos;
    x->vaos = v;
    return v;
}

static void core_vao_apply( struct core_vao *v, GLuint index )
{
    GLuint b = v->attribs[index].binding;
    GLint previous = 0, element = v->attribs[index].size;
    GLsizei stride = v->bindings[b].stride;
    const void *pointer = (const void *)(v->bindings[b].offset + v->attribs[index].offset);

    if (!v->attribs[index].managed || !v->bindings[b].buffer) return;
    switch (v->attribs[index].type)
    {
    case 0x1402: case GL_UNSIGNED_SHORT: case 0x140B: element *= 2; break;
    case 0x1404: case GL_UNSIGNED_INT: case GL_FLOAT: case 0x140C: element *= 4; break;
    case 0x8D9F: case 0x8368: element = 4; break;
    }
    es.GetIntegerv( 0x8894, &previous );
    es.BindBuffer( 0x8892, v->bindings[b].buffer );
    if (v->attribs[index].integer)
        GLC(glVertexAttribIPointer)( index, v->attribs[index].size, v->attribs[index].type, stride ? stride : element, pointer );
    else GLC(glVertexAttribPointer)( index, v->attribs[index].size, v->attribs[index].type, v->attribs[index].normalized,
                                    stride ? stride : element, pointer );
    GLC(glVertexAttribDivisor)( index, stride ? v->bindings[b].divisor : 0x7fffffff );
    es.BindBuffer( 0x8892, previous );
}

static void core_glBindVertexBuffer( GLuint binding, GLuint buffer, GLintptr offset, GLsizei stride )
{
    struct core_vao *v = core_vao_current();
    int i;

    if (binding >= CORE_ATTRIBS || offset < 0 || stride < 0) { core_error( GL_INVALID_VALUE ); return; }
    v->bindings[binding].buffer = buffer;
    v->bindings[binding].offset = offset;
    v->bindings[binding].stride = stride;
    for (i = 0; i < CORE_ATTRIBS; i++) if (v->attribs[i].binding == binding) core_vao_apply( v, i );
}

static void core_glBindVertexBuffers( GLuint first, GLsizei count, const GLuint *buffers, const GLintptr *offsets, const GLsizei *strides )
{
    GLsizei i;

    if (first + count > CORE_ATTRIBS) { core_error( GL_INVALID_OPERATION ); return; }
    for (i = 0; i < count; i++)
    {
        if (buffers) core_glBindVertexBuffer( first + i, buffers[i], offsets[i], strides[i] );
        else core_glBindVertexBuffer( first + i, 0, 0, 16 );
    }
}

static void core_attrib_format( GLuint index, GLint size, GLenum type, GLboolean normalized, GLboolean integer, GLuint offset )
{
    struct core_vao *v = core_vao_current();

    if (index >= CORE_ATTRIBS || size < 1 || size > 4) { core_error( GL_INVALID_VALUE ); return; }
    v->attribs[index].managed = TRUE;
    v->attribs[index].size = size;
    v->attribs[index].type = type;
    v->attribs[index].normalized = normalized;
    v->attribs[index].integer = integer;
    v->attribs[index].offset = offset;
    core_vao_apply( v, index );
}

static void core_glVertexAttribFormat( GLuint index, GLint size, GLenum type, GLboolean normalized, GLuint offset )
{ core_attrib_format( index, size, type, normalized, FALSE, offset ); }
static void core_glVertexAttribIFormat( GLuint index, GLint size, GLenum type, GLuint offset )
{ core_attrib_format( index, size, type, FALSE, TRUE, offset ); }

static void core_glVertexAttribBinding( GLuint index, GLuint binding )
{
    struct core_vao *v = core_vao_current();

    if (index >= CORE_ATTRIBS || binding >= CORE_ATTRIBS) { core_error( GL_INVALID_VALUE ); return; }
    v->attribs[index].managed = TRUE;
    v->attribs[index].binding = binding;
    core_vao_apply( v, index );
}

static void core_glVertexBindingDivisor( GLuint binding, GLuint divisor )
{
    struct core_vao *v = core_vao_current();
    int i;

    if (binding >= CORE_ATTRIBS) { core_error( GL_INVALID_VALUE ); return; }
    v->bindings[binding].divisor = divisor;
    for (i = 0; i < CORE_ATTRIBS; i++) if (v->attribs[i].binding == binding) core_vao_apply( v, i );
}

static void core_x_glDeleteVertexArrays( GLsizei n, const GLuint *arrays )
{
    struct core_vao **p, *v;
    GLsizei i;

    for (i = 0; i < n; i++)
        for (p = &core_x()->vaos; (v = *p); p = &v->next)
            if (arrays[i] && v->name == arrays[i]) { *p = v->next; free( v ); break; }
    GLC(glDeleteVertexArraysOES)( n, arrays );
}

static void core_dp_set( GLint base_vertex, GLint base_instance, GLint draw_id )
{
    struct core_x *x = core_x();
    GLint value[3] = { base_vertex, base_instance, draw_id };
    struct core_program *emulated = core_emulated();
    int i;

    if (emulated) es.UseProgram( emulated->emu->prog[IGXGLSL_P_VERTEX] );
    for (i = 0; i < 3; i++)
        if (x->dp_loc[i] >= 0 && x->dp_value[i] != value[i]) es.Uniform1i( x->dp_loc[i], x->dp_value[i] = value[i] );
    if (emulated) es.UseProgram( emulated->name );
}

static void core_dp_program( GLuint program )
{
    static const char *const names[3] = { "igx_BaseVertex", "igx_BaseInstance", "igx_DrawID" };
    struct core_x *x = core_x();
    struct core_program *emulated = core_emulated();
    GLuint own = program;
    GLint linked = 0;
    int i;

    x->dp_used = FALSE;
    if (!core_dp_any) return;
    if (program && emulated && emulated->name == program && !(program = emulated->emu->prog[IGXGLSL_P_VERTEX])) return;
    if (program) es.GetProgramiv( program, 0x8B82, &linked );
    if (program != own) es.UseProgram( program );
    for (i = 0; i < 3; i++)
    {
        x->dp_loc[i] = linked ? es.GetUniformLocation( program, names[i] ) : -1;
        x->dp_value[i] = 0;
        if (x->dp_loc[i] >= 0) { x->dp_used = TRUE; es.Uniform1i( x->dp_loc[i], 0 ); }
    }
    if (program != own) es.UseProgram( own );
}

static void core_draw_one( GLenum mode, GLint first, GLsizei count, GLenum type, const void *indices, GLsizei instances,
                           GLint base_vertex, GLuint base_instance, GLint draw_id )
{
    struct core_x *x = core_x();

    if (core_dp_any && ios_core->pipeline && !ios_core->user_program) core_dp_program( core_pipeline_use() );
    if (x->dp_used) core_dp_set( type ? base_vertex : first, base_instance, draw_id );
    x->base_instance = base_instance;
    if (type) core_draw_elements( mode, count, type, indices, instances, base_vertex );
    else GLC(glDrawArraysInstanced)( mode, first, count, instances );
    x->base_instance = 0;
}

static void core_glDrawArraysInstancedBaseInstance( GLenum mode, GLint first, GLsizei count, GLsizei instances, GLuint base_instance )
{ core_draw_one( mode, first, count, 0, NULL, instances, 0, base_instance, 0 ); }
static void core_glDrawElementsInstancedBaseInstance( GLenum mode, GLsizei count, GLenum type, const void *indices,
                                                      GLsizei instances, GLuint base_instance )
{ core_draw_one( mode, 0, count, type, indices, instances, 0, base_instance, 0 ); }
static void core_glDrawElementsInstancedBaseVertexBaseInstance( GLenum mode, GLsizei count, GLenum type, const void *indices,
                                                                GLsizei instances, GLint base_vertex, GLuint base_instance )
{ core_draw_one( mode, 0, count, type, indices, instances, base_vertex, base_instance, 0 ); }

static void core_indirect_draws( GLenum mode, GLenum type, const void *indirect, GLsizei count, GLsizei stride )
{
    unsigned int words = type ? 5 : 4, size = type == GL_UNSIGNED_BYTE ? 1 : type == GL_UNSIGNED_SHORT ? 2 : 4;
    GLuint *commands;
    const char *src;
    GLenum target;
    GLsizei i;

    if (count < 0 || stride % 4) { core_error( GL_INVALID_VALUE ); return; }
    if (!ios_core->draw_indirect_binding || ((GLintptr)indirect & 3)) { core_error( GL_INVALID_OPERATION ); return; }
    if (!count) return;
    if (!stride) stride = words * 4;
    if (!(commands = malloc( (size_t)count * words * 4 ))) { core_error( GL_OUT_OF_MEMORY ); return; }
    target = core_buffer_target( 0x8F3F );
    if (!(src = es.MapBufferRange( target, (GLintptr)indirect, (GLsizeiptr)(count - 1) * stride + words * 4, 1 )))
    { free( commands ); return; }
    for (i = 0; i < count; i++) memcpy( commands + i * words, src + (size_t)i * stride, words * 4 );
    es.UnmapBuffer( target );
    for (i = 0; i < count; i++)
    {
        const GLuint *c = commands + i * words;

        if (!c[0] || !c[1]) continue;
        if (type) core_draw_one( mode, 0, c[0], type, (const void *)((GLintptr)c[2] * size), c[1], c[3], c[4], i );
        else core_draw_one( mode, c[2], c[0], 0, NULL, c[1], 0, c[3], i );
    }
    free( commands );
}

static void core_x_glDrawArraysIndirect( GLenum mode, const void *indirect )
{ core_indirect_draws( mode, 0, indirect, 1, 0 ); }
static void core_x_glDrawElementsIndirect( GLenum mode, GLenum type, const void *indirect )
{ core_indirect_draws( mode, type, indirect, 1, 0 ); }
static void core_glMultiDrawArraysIndirect( GLenum mode, const void *indirect, GLsizei count, GLsizei stride )
{ core_indirect_draws( mode, 0, indirect, count, stride ); }
static void core_glMultiDrawElementsIndirect( GLenum mode, GLenum type, const void *indirect, GLsizei count, GLsizei stride )
{ core_indirect_draws( mode, type, indirect, count, stride ); }

static BOOL core_parameter_count( GLintptr offset, GLsizei max, GLsizei *count )
{
    GLuint buffer = core_x()->parameter;
    GLint previous;
    const GLuint *src;

    if (!buffer || (offset & 3)) { core_error( GL_INVALID_OPERATION ); return FALSE; }
    previous = dsa_buf_begin( buffer );
    if ((src = es.MapBufferRange( DSA_BUF_TARGET, offset, 4, 1 )))
    {
        *count = *src < (GLuint)max ? *src : max;
        es.UnmapBuffer( DSA_BUF_TARGET );
    }
    es.BindBuffer( DSA_BUF_TARGET, previous );
    return !!src;
}

static void core_glMultiDrawArraysIndirectCount( GLenum mode, const void *indirect, GLintptr drawcount, GLsizei max, GLsizei stride )
{
    GLsizei count;
    if (core_parameter_count( drawcount, max, &count )) core_indirect_draws( mode, 0, indirect, count, stride );
}
static void core_glMultiDrawElementsIndirectCount( GLenum mode, GLenum type, const void *indirect, GLintptr drawcount,
                                                   GLsizei max, GLsizei stride )
{
    GLsizei count;
    if (core_parameter_count( drawcount, max, &count )) core_indirect_draws( mode, type, indirect, count, stride );
}

static void core_x_glMultiDrawArrays( GLenum mode, const GLint *first, const GLsizei *count, GLsizei drawcount )
{
    GLsizei i;
    if (drawcount < 0) { core_error( GL_INVALID_VALUE ); return; }
    for (i = 0; i < drawcount; i++) if (count[i] > 0) core_draw_one( mode, first[i], count[i], 0, NULL, 1, 0, 0, i );
}
static void core_x_glMultiDrawElementsBaseVertex( GLenum mode, const GLsizei *count, GLenum type, const void *const *indices,
                                                  GLsizei drawcount, const GLint *base )
{
    GLsizei i;
    if (drawcount < 0) { core_error( GL_INVALID_VALUE ); return; }
    for (i = 0; i < drawcount; i++)
        if (count[i] > 0) core_draw_one( mode, 0, count[i], type, indices[i], 1, base ? base[i] : 0, 0, i );
}
static void core_x_glMultiDrawElements( GLenum mode, const GLsizei *count, GLenum type, const void *const *indices, GLsizei drawcount )
{ core_x_glMultiDrawElementsBaseVertex( mode, count, type, indices, drawcount, NULL ); }

static void core_query_get( GLuint id, GLenum pname, void *out, int type, GLuint buffer )
{
    union { GLint i; GLuint u; GLint64 i64; GLuint64 u64; } value;
    size_t size = type < 2 ? 4 : 8;
    GLint previous;

    value.u64 = 0;
    if (pname == 0x9194 )
    {
        GLuint ready = 0;
        core_glGetQueryObjectuiv( id, 0x8867 , &ready );
        if (!ready) return;
        pname = 0x8866;
    }
    if (pname == 0x82EA ) value.u = core_query_find( id, FALSE ) ? core_query_find( id, FALSE )->target : 0;
    else
    {
        GLuint result = 0;
        core_glGetQueryObjectuiv( id, pname, &result );
        value.u64 = result;
        if (type == 0 && result > 0x7fffffff) value.u64 = 0x7fffffff;
    }
    if (!buffer) { memcpy( out, &value, size ); return; }
    previous = dsa_buf_begin( buffer );
    es.BufferSubData( DSA_BUF_TARGET, (GLintptr)out, size, &value );
    es.BindBuffer( DSA_BUF_TARGET, previous );
    __atomic_add_fetch( &ios_core->share->buffer_gen, 1, __ATOMIC_SEQ_CST );
}

static void core_x_glGetQueryObjectiv( GLuint id, GLenum pname, GLint *params )
{ core_query_get( id, pname, params, 0, core_x()->query ); }
static void core_x_glGetQueryObjectuiv( GLuint id, GLenum pname, GLuint *params )
{ core_query_get( id, pname, params, 1, core_x()->query ); }
static void core_x_glGetQueryObjecti64v( GLuint id, GLenum pname, GLint64 *params )
{ core_query_get( id, pname, params, 2, core_x()->query ); }
static void core_x_glGetQueryObjectui64v( GLuint id, GLenum pname, GLuint64 *params )
{ core_query_get( id, pname, params, 3, core_x()->query ); }
static void core_glGetQueryBufferObjectiv( GLuint id, GLuint buffer, GLenum pname, GLintptr offset )
{ core_query_get( id, pname, (void *)offset, 0, buffer ); }
static void core_glGetQueryBufferObjectuiv( GLuint id, GLuint buffer, GLenum pname, GLintptr offset )
{ core_query_get( id, pname, (void *)offset, 1, buffer ); }
static void core_glGetQueryBufferObjecti64v( GLuint id, GLuint buffer, GLenum pname, GLintptr offset )
{ core_query_get( id, pname, (void *)offset, 2, buffer ); }
static void core_glGetQueryBufferObjectui64v( GLuint id, GLuint buffer, GLenum pname, GLintptr offset )
{ core_query_get( id, pname, (void *)offset, 3, buffer ); }

#include "opengl_query4.h"

#define CORE_X(name) { #name, (void *)core_x_##name }

static const struct { const char *name; void *func; } core_gl4x_overrides[] =
{
#define CORE(name) { #name, (void *)core_##name }
    CORE_DSA_OVERRIDES
    CORE_QUERY4_OVERRIDES
    CORE_CS_OVERRIDES
    { "glGetIntegeri_v", (void *)core_cs_glGetIntegeri_v }, { "glGetInteger64i_v", (void *)core_cs_glGetInteger64i_v },
    CORE(glBufferStorage), CORE_X(glMapBufferRange), CORE_X(glMapBuffer), CORE_X(glUnmapBuffer),
    CORE_X(glFlushMappedBufferRange), CORE_X(glBufferData), CORE_X(glBufferSubData), CORE_X(glGetBufferParameteriv),
    CORE_X(glGetBufferParameteri64v), CORE_X(glGetBufferPointerv), CORE_X(glDeleteBuffers),
    CORE(glClearBufferData), CORE(glClearBufferSubData), CORE(glClearTexImage), CORE(glClearTexSubImage),
    CORE(glInvalidateTexImage), CORE(glInvalidateTexSubImage), CORE(glInvalidateBufferData), CORE(glInvalidateBufferSubData),
    CORE(glCopyImageSubData), CORE(glTextureBarrier), CORE(glTextureView), CORE(glGetTextureSubImage),
    CORE(glGetTextureImage), CORE(glReadnPixels), CORE(glGetGraphicsResetStatus), CORE(glBindTextures), CORE(glBindSamplers),
    CORE(glBindBuffersRange), CORE(glBindBuffersBase), CORE(glBindVertexBuffer), CORE(glBindVertexBuffers),
    CORE(glVertexAttribFormat), CORE(glVertexAttribIFormat), CORE(glVertexAttribBinding), CORE(glVertexBindingDivisor),
    CORE_X(glDeleteVertexArrays),
    CORE(glDrawArraysInstancedBaseInstance), CORE(glDrawElementsInstancedBaseInstance),
    CORE(glDrawElementsInstancedBaseVertexBaseInstance), CORE_X(glDrawArraysIndirect), CORE_X(glDrawElementsIndirect),
    CORE(glMultiDrawArraysIndirect), CORE(glMultiDrawElementsIndirect), CORE(glMultiDrawArraysIndirectCount),
    CORE(glMultiDrawElementsIndirectCount), CORE_X(glMultiDrawArrays), CORE_X(glMultiDrawElements),
    CORE_X(glMultiDrawElementsBaseVertex), CORE_X(glGetQueryObjectiv), CORE_X(glGetQueryObjectuiv),
    CORE_X(glGetQueryObjecti64v), CORE_X(glGetQueryObjectui64v), CORE(glGetQueryBufferObjectiv),
    CORE(glGetQueryBufferObjectuiv), CORE(glGetQueryBufferObjecti64v), CORE(glGetQueryBufferObjectui64v),
#undef CORE
};
#undef CORE_X

static const struct { const char *name, *needs; } core_gl4x_extensions[] =
{
    { "GL_ARB_buffer_storage", "igxBufferPersist" }, { "GL_ARB_copy_image", "igxCopyImage" },
    { "GL_ARB_texture_barrier", "igxTextureBarrier" }, { "GL_ARB_texture_view", "igxTextureView" },
    { "GL_ARB_direct_state_access", NULL }, { "GL_ARB_vertex_attrib_binding", NULL }, { "GL_ARB_multi_bind", NULL },
    { "GL_ARB_base_instance", NULL }, { "GL_ARB_draw_indirect", NULL },
    { "GL_ARB_multi_draw_indirect", NULL }, { "GL_ARB_indirect_parameters", NULL },
    { "GL_ARB_shader_draw_parameters", NULL }, { "GL_ARB_clear_buffer_object", NULL }, { "GL_ARB_clear_texture", NULL },
    { "GL_ARB_invalidate_subdata", NULL }, { "GL_ARB_get_texture_sub_image", NULL }, { "GL_ARB_query_buffer_object", NULL },
    { "GL_ARB_program_interface_query", NULL }, { "GL_ARB_internalformat_query", NULL },
    { "GL_ARB_internalformat_query2", NULL }, { "GL_ARB_explicit_uniform_location", NULL },
    { "GL_ARB_explicit_attrib_location", NULL }, { "GL_ARB_shading_language_420pack", NULL },
    { "GL_ARB_shading_language_packing", NULL }, { "GL_ARB_conservative_depth", NULL },
    { "GL_ARB_stencil_texturing", "GL_ANGLE_stencil_texturing" },
    { "GL_ARB_polygon_offset_clamp", "GL_EXT_polygon_offset_clamp" }, { "GL_ARB_robustness", NULL },
    { "GL_ARB_compute_shader", "igxComputeLimits" }, { "GL_ARB_shader_storage_buffer_object", "igxComputeLimits" },
    { "GL_ARB_shader_image_load_store", "igxComputeLimits" }, { "GL_ARB_shader_atomic_counters", "igxComputeLimits" },
};

static void *core_gl4x_resolve( const char *name )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(core_gl4x_overrides); i++)
        if (!strcmp( core_gl4x_overrides[i].name, name )) return core_gl4x_overrides[i].func;
    return NULL;
}

static BOOL core_gl4x_available( const char *needs )
{
    GLint count = 0, i;

    if (!needs) return TRUE;
    if (!strncmp( needs, "igx", 3 ))
    {
        core_igx_load();
        if (!strcmp( needs, "igxComputeLimits" )) return cs_available();
        if (!strcmp( needs, "igxBufferPersist" )) return !!igx.buffer_persist;
        if (!strcmp( needs, "igxCopyImage" )) return !!igx.copy_image;
        if (!strcmp( needs, "igxTextureView" )) return !!igx.texture_view;
        return !!igx.texture_barrier;
    }
    es.GetIntegerv( GL_NUM_EXTENSIONS_, &count );
    if (!strncmp( needs, "gl", 2 )) return !!egl.GetProcAddress( needs );
    for (i = 0; i < count; i++)
    {
        const char *name = (const char *)es.GetStringi( GL_EXTENSIONS, i );
        if (name && !strcmp( name, needs )) return TRUE;
    }
    return FALSE;
}

static void core_gl4x_add_extensions( struct ios_core_ctx *core )
{
    const char **grown;
    unsigned int i;

    if (!core->extensions ||
        !(grown = realloc( core->extensions, (core->extension_count + ARRAY_SIZE(core_gl4x_extensions)) * sizeof(*grown) )))
        return;
    core->extensions = grown;
    for (i = 0; i < ARRAY_SIZE(core_gl4x_extensions); i++)
        if (core_gl4x_available( core_gl4x_extensions[i].needs )) grown[core->extension_count++] = core_gl4x_extensions[i].name;
}
