/*
 * Copyright (C) 2026 iGameCX contributors
 * LGPL-2.1-or-later, as the rest of this driver.
 */

static void core_pack_rows( const void *data, GLenum src_format, GLenum src_type, GLsizei width, GLsizei height, GLsizei image, BOOL volume,
                            const struct core_pixels *to, void *pixels )
{
    GLint align = 4, row_length = 0, skip_rows = 0, skip_pixels = 0, buffer = 0, have = 0;
    BOOL swap = ios_core->pack_swap && to->element > 1, bytes;
    size_t stride, rows, size, start, i;
    unsigned char *target = pixels;
    struct core_pixels from;
    double *row = NULL;
    GLsizei y;

    if (!core_pixels_describe( src_format, src_type, &from )) return;
    es.GetIntegerv( 0x0D05 , &align );
    es.GetIntegerv( 0x0D02 , &row_length );
    es.GetIntegerv( 0x0D03 , &skip_rows );
    es.GetIntegerv( 0x0D04 , &skip_pixels );
    es.GetIntegerv( 0x88ED , &buffer );
    stride = ((size_t)(row_length > 0 ? row_length : width) * to->bytes + align - 1) / align * align;
    rows = volume && ios_core->pack_image_height > 0 ? (size_t)ios_core->pack_image_height : (size_t)height;
    start = ((size_t)image + (volume ? ios_core->pack_skip_images : 0)) * rows * stride;
    size = ((size_t)height - 1 + skip_rows) * stride + ((size_t)skip_pixels + width) * to->bytes;
    if (buffer)
    {
        es.GetBufferParameteriv( 0x88EB, 0x8764 , &have );
        if ((size_t)pixels + start > (size_t)have || size > (size_t)have - (size_t)pixels - start) target = NULL;
        else target = es.MapBufferRange( 0x88EB, (GLintptr)pixels + start, (GLsizeiptr)size, 2 );
        if (!target) { core_error( GL_INVALID_OPERATION ); return; }
    }
    else target += start;
    bytes = from.type == GL_UNSIGNED_BYTE && !from.integer && !to->luminance && !ios_core->pack_legacy &&
            (to->type == GL_UNSIGNED_BYTE || (!swap && to->type == 0x8367 ));
    if (!bytes && !(row = malloc( (size_t)width * 4 * sizeof(*row) ))) { core_error( GL_OUT_OF_MEMORY ); goto done; }
    for (y = 0; y < height; y++)
    {
        const unsigned char *src = (const unsigned char *)data + (size_t)y * width * from.bytes;
        unsigned char *out = target + ((size_t)y + skip_rows) * stride + (size_t)skip_pixels * to->bytes;
        if (bytes) { core_pixels_bytes( &from, to, src, out, width ); continue; }
        core_pixels_load( &from, src, row, width );
        if (ios_core->pack_legacy) for (i = 0; i < (size_t)width; i++) { row[i * 4 + 1] = row[i * 4 + 2] = 0; if (ios_core->pack_legacy == 4) row[i * 4 + 3] = 1; }
        if (to->luminance) for (i = 0; i < (size_t)width; i++) row[i * 4] += row[i * 4 + 1] + row[i * 4 + 2];
        core_pixels_store( to, row, out, width );
        if (!swap) continue;
        for (i = 0; i < (size_t)width * to->bytes; i += to->element)
        {
            unsigned char t = out[i];
            out[i] = out[i + to->element - 1]; out[i + to->element - 1] = t;
            if (to->element == 4) { t = out[i + 1]; out[i + 1] = out[i + 2]; out[i + 2] = t; }
        }
    }
    free( row );
done:
    if (buffer) es.UnmapBuffer( 0x88EB );
}

static void core_pack_tight( BOOL begin, GLint state[5] )
{
    static const GLenum names[4] = { 0x0D05, 0x0D02, 0x0D03, 0x0D04 };
    unsigned int i;

    if (begin)
    {
        es.GetIntegerv( 0x88ED, &state[4] );
        if (state[4]) es.BindBuffer( 0x88EB, 0 );
        for (i = 0; i < 4; i++) { es.GetIntegerv( names[i], &state[i] ); es.PixelStorei( names[i], !i ); }
        return;
    }
    for (i = 0; i < 4; i++) es.PixelStorei( names[i], state[i] );
    if (state[4]) es.BindBuffer( 0x88EB, state[4] );
}

struct core_reader
{
    EGLContextT ctx;
    GLuint fbo, sampler, vao, program[4][3], bits, copy_depth;
};
struct core_reader_saved { EGLContextT ctx; EGLSurfaceT draw, read; };

static struct core_reader *core_reader_enter( struct core_reader_saved *saved )
{
    static const EGLintT attribs[] = { EGL_CONTEXT_CLIENT_VERSION_, 3, EGL_NONE_ };
    struct core_reader *r = ios_core->reader;

    saved->ctx = p_eglGetCurrentContext();
    saved->draw = egl.GetCurrentSurface( EGL_DRAW_ );
    saved->read = egl.GetCurrentSurface( EGL_READ_ );
    if (!r)
    {
        if (!(r = calloc( 1, sizeof(*r) ))) return NULL;
        if (!(r->ctx = ios_create_context( config_for_format( 1 ), saved->ctx, attribs ))) { free( r ); return NULL; }
        ios_core->reader = r;
    }
    es.Flush();
    if (!egl.MakeCurrent( egl_display, EGL_NO_SURFACE_, EGL_NO_SURFACE_, r->ctx ))
    {
        ERR( "OpenGL core: the reading context cannot be used, egl error %#x\n", egl.GetError() );
        egl.MakeCurrent( egl_display, saved->draw, saved->read, saved->ctx );
        return NULL;
    }
    if (!r->fbo)
    {
        void (*gen_samplers)( GLsizei, GLuint * ) = (void *)egl.GetProcAddress( "glGenSamplers" );
        void (*sampler_param)( GLuint, GLenum, GLint ) = (void *)egl.GetProcAddress( "glSamplerParameteri" );
        void (*gen_vaos)( GLsizei, GLuint * ) = (void *)egl.GetProcAddress( "glGenVertexArrays" );
        es.GenFramebuffers( 1, &r->fbo );
        gen_vaos( 1, &r->vao );
        gen_samplers( 1, &r->sampler );
        sampler_param( r->sampler, 0x2801 , 0x2600 );
        sampler_param( r->sampler, 0x2800 , 0x2600 );
        sampler_param( r->sampler, 0x2802, 0x812F );
        sampler_param( r->sampler, 0x2803, 0x812F );
        sampler_param( r->sampler, 0x8072, 0x812F );
        es.PixelStorei( 0x0D05, 1 );
        es.BindVertexArray( r->vao );
        es.Disable( 0x0BD0 );
    }
    es.BindFramebuffer( 0x8D40, r->fbo );
    return r;
}

static void core_reader_leave( const struct core_reader_saved *saved )
{
    es.BindFramebuffer( 0x8D40, 0 );
    es.UseProgram( 0 );
    es.Flush();
    egl.MakeCurrent( egl_display, saved->draw, saved->read, saved->ctx );
}

static void core_reader_destroy( struct core_reader *r )
{
    if (!r) return;
    egl.DestroyContext( egl_display, r->ctx );
    free( r );
}

static GLuint core_reader_program( const char *body )
{
    static const char *const vs = "#version 300 es\nvoid main() { gl_Position = vec4( vec2( gl_VertexID & 1, gl_VertexID >> 1 ) * 4.0 - 1.0, 0, 1 ); }\n";
    GLuint program = es.CreateProgram(), shader;
    GLint ok = 0;
    int i;

    for (i = 0; i < 2; i++)
    {
        shader = es.CreateShader( i ? 0x8B30 : 0x8B31 );
        es.ShaderSource( shader, 1, i ? &body : &vs, NULL );
        es.CompileShader( shader );
        es.AttachShader( program, shader );
        es.DeleteShader( shader );
    }
    es.LinkProgram( program );
    es.GetProgramiv( program, 0x8B82, &ok );
    if (!ok)
    {
        char log[400] = "";
        es.GetProgramInfoLog( program, sizeof(log), NULL, log );
        ERR( "OpenGL core: a program of the reading context does not link: %s\n", debugstr_a( log ) );
    }
    return program;
}

static int core_reader_dimension( GLenum target, GLenum *bind )
{
    if (target >= 0x8515 && target <= 0x851A) { *bind = 0x8513; return 3; }
    *bind = target;
    return target == 0x806F ? 2 : target == 0x8C1A ? 1 : 0;
}

static BOOL core_reader_sample( GLuint texture, GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                                int kind, BOOL encode, void *out )
{
    static const char *const samplers[4] = { "2D", "2DArray", "3D", "Cube" }, *const prefix[3] = { "", "i", "u" };
    static const GLenum storage[3] = { 0x8814, 0x8D82, 0x8D70 }, types[3] = { GL_FLOAT, 0x1404, GL_UNSIGNED_INT };
    static const GLenum names[6] = { 0x813C , 0x813D , 0x8E42, 0x8E43, 0x8E44, 0x8E45 };
    static const GLint plain[4] = { 0x1903, 0x1904, 0x1905, 0x1906 };
    static void (*bind_sampler)( GLuint, GLuint );
    static void (*gen_rb)( GLsizei, GLuint * ), (*bind_rb)( GLenum, GLuint ), (*attach_rb)( GLenum, GLenum, GLenum, GLuint ), (*delete_rb)( GLsizei, const GLuint * );
    struct core_reader_saved saved;
    struct core_reader *r;
    GLint params[6] = { 0 }, at[4] = { x, y, z, encode };
    GLuint rb = 0;
    GLenum bind;
    BOOL ok;
    int dim = core_reader_dimension( target, &bind ), i;

    if (!(r = core_reader_enter( &saved ))) return FALSE;
    if (!bind_sampler)
    {
        gen_rb = (void *)egl.GetProcAddress( "glGenRenderbuffers" );
        bind_rb = (void *)egl.GetProcAddress( "glBindRenderbuffer" );
        attach_rb = (void *)egl.GetProcAddress( "glFramebufferRenderbuffer" );
        delete_rb = (void *)egl.GetProcAddress( "glDeleteRenderbuffers" );
        bind_sampler = (void *)egl.GetProcAddress( "glBindSampler" );
    }
    if (dim == 3) at[2] = target - 0x8515;
    if (!r->program[dim][kind])
    {
        char fs[1700];
        snprintf( fs, sizeof(fs),
                  "#version 300 es\nprecision highp float; precision highp int; precision highp %ssampler%s;\n"
                  "uniform %ssampler%s t; uniform ivec4 at; out %svec4 o;\n"
                  "void main() { ivec2 p = ivec2( gl_FragCoord.xy ) + at.xy;\n%s%s}\n",
                  prefix[kind], samplers[dim], prefix[kind], samplers[dim], prefix[kind],
                  dim == 0 ? " o = texelFetch( t, p, 0 );\n" : dim < 3 ? " o = texelFetch( t, ivec3( p, at.z ), 0 );\n" :
                  " vec2 s = (vec2( p ) + 0.5) * 2.0 / vec2( textureSize( t, 0 ) ) - 1.0;\n"
                  " vec3 d = at.z == 0 ? vec3( 1, -s.y, -s.x ) : at.z == 1 ? vec3( -1, -s.y, s.x ) : at.z == 2 ? vec3( s.x, 1, s.y ) :\n"
                  "          at.z == 3 ? vec3( s.x, -1, -s.y ) : at.z == 4 ? vec3( s.x, -s.y, 1 ) : vec3( -s.x, -s.y, -1 );\n"
                  " o = textureLod( t, d, 0.0 );\n",
                  kind ? "" : " if (at.w != 0) o.rgb = mix( o.rgb * 12.92, 1.055 * pow( o.rgb, vec3( 1.0 / 2.4 ) ) - 0.055, step( 0.0031308, o.rgb ) );\n" );
        r->program[dim][kind] = core_reader_program( fs );
    }
    es.UseProgram( r->program[dim][kind] );
    es.Uniform4iv( es.GetUniformLocation( r->program[dim][kind], "at" ), 1, at );
    gen_rb( 1, &rb );
    bind_rb( 0x8D41, rb );
    es.RenderbufferStorage( 0x8D41, storage[kind], width, height );
    attach_rb( 0x8D40, 0x8CE0, 0x8D41, rb );
    es.ActiveTexture( 0x84C0 );
    es.BindTexture( bind, texture );
    bind_sampler( 0, r->sampler );
    for (i = 0; i < 6; i++) es.GetTexParameteriv( bind, names[i], &params[i] );
    for (i = 0; i < 6; i++) if (params[i] != (i < 2 ? level : plain[i - 2])) es.TexParameteri( bind, names[i], i < 2 ? level : plain[i - 2] );
    es.Viewport( 0, 0, width, height );
    ok = es.CheckFramebufferStatus( 0x8D40 ) == 0x8CD5;
    if (ok)
    {
        es.DrawArrays( GL_TRIANGLES, 0, 3 );
        es.ReadPixels( 0, 0, width, height, kind ? 0x8D99 : GL_RGBA, types[kind], out );
        ok = !es.GetError();
    }
    for (i = 0; i < 6; i++) if (params[i] != (i < 2 ? level : plain[i - 2])) es.TexParameteri( bind, names[i], params[i] );
    es.BindTexture( bind, 0 );
    attach_rb( 0x8D40, 0x8CE0, 0x8D41, 0 );
    delete_rb( 1, &rb );
    while (es.GetError()) {}
    core_reader_leave( &saved );
    return ok;
}

static void core_reader_attach( GLenum attachment, GLuint texture, GLenum target, GLint level, GLint z )
{
    if (target == 0x806F || target == 0x8C1A)
    {
        void (*attach_layer)( GLenum, GLenum, GLuint, GLint, GLint ) = (void *)egl.GetProcAddress( "glFramebufferTextureLayer" );
        attach_layer( 0x8D40, attachment, texture, level, z );
    }
    else es.FramebufferTexture2D( 0x8D40, attachment, texture ? target : GL_TEXTURE_2D, texture, level );
}

static BOOL core_reader_stencil( GLuint texture, GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                                 BOOL with_depth, unsigned char *out )
{
    void (*stencil_func)( GLenum, GLint, GLuint ) = (void *)egl.GetProcAddress( "glStencilFunc" );
    void (*blend_func)( GLenum, GLenum ) = (void *)egl.GetProcAddress( "glBlendFunc" );
    struct core_reader_saved saved;
    struct core_reader *r;
    unsigned char *rgba = NULL;
    GLuint colour = 0;
    GLenum attachment = with_depth ? 0x821A : 0x8D20 ;
    BOOL ok;
    size_t i;
    int bit;

    if (!(r = core_reader_enter( &saved ))) return FALSE;
    if (!r->bits) r->bits = core_reader_program( "#version 300 es\nprecision highp float; uniform vec4 v; out vec4 o; void main() { o = v; }\n" );
    es.GenTextures( 1, &colour );
    es.BindTexture( GL_TEXTURE_2D, colour );
    es.TexStorage2D( GL_TEXTURE_2D, 1, 0x8058, x + width, y + height );
    es.FramebufferTexture2D( 0x8D40, 0x8CE0, GL_TEXTURE_2D, colour, 0 );
    core_reader_attach( attachment, texture, target, level, z );
    ok = es.CheckFramebufferStatus( 0x8D40 ) == 0x8CD5 && (rgba = malloc( (size_t)width * height * 4 ));
    if (ok)
    {
        static const GLfloat zero[4] = { 0 };
        es.UseProgram( r->bits );
        es.Viewport( 0, 0, x + width, y + height );
        es.ClearBufferfv( 0x1800, 0, zero );
        es.Enable( 0x0B90 );
        es.Enable( 0x0BE2 );
        blend_func( 1, 1 );
        for (bit = 0; bit < 8; bit++)
        {
            GLfloat value[4] = { (1 << bit) / 255.0f, 0, 0, 0 };
            es.Uniform4fv( es.GetUniformLocation( r->bits, "v" ), 1, value );
            stencil_func( 0x0202 , 0xff, 1u << bit );
            es.DrawArrays( GL_TRIANGLES, 0, 3 );
        }
        es.Disable( 0x0B90 );
        es.Disable( 0x0BE2 );
        es.ReadPixels( x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba );
        ok = !es.GetError();
        for (i = 0; ok && i < (size_t)width * height; i++) out[i] = rgba[i * 4];
    }
    free( rgba );
    core_reader_attach( attachment, 0, target, 0, 0 );
    es.FramebufferTexture2D( 0x8D40, 0x8CE0, GL_TEXTURE_2D, 0, 0 );
    es.BindTexture( GL_TEXTURE_2D, 0 );
    es.DeleteTextures( 1, &colour );
    while (es.GetError()) {}
    core_reader_leave( &saved );
    return ok;
}

static BOOL core_format_srgb( GLint internal )
{
    return internal == 0x8C41 || internal == 0x8C43 || (internal >= 0x8C4C && internal <= 0x8C4F) || internal == 0x8E8D;
}

static BOOL core_get_depth( GLuint texture, GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                            BOOL has_depth, BOOL has_stencil, const struct core_pixels *to, GLsizei image, BOOL volume, void *pixels )
{
    BOOL want_stencil = to->integer || to->channels == 2, want_depth = !to->integer, ok = TRUE;
    size_t count = (size_t)width * height, i;
    unsigned char *stencil = NULL;
    GLfloat *values;

    if ((want_depth && !has_depth) || (want_stencil && !has_stencil)) { core_error( GL_INVALID_OPERATION ); return TRUE; }
    if (!(values = calloc( count, 16 )) || (want_stencil && !(stencil = malloc( count ))))
    {
        free( values );
        core_error( GL_OUT_OF_MEMORY );
        return TRUE;
    }
    if (want_depth) ok = core_reader_sample( texture, target, level, x, y, z, width, height, 0, FALSE, values );
    if (ok && want_stencil && (ok = core_reader_stencil( texture, target, level, x, y, z, width, height, has_depth, stencil )))
        for (i = 0; i < count; i++) values[i * 4 + 1] = stencil[i];
    if (ok) core_pack_rows( values, GL_RGBA, GL_FLOAT, width, height, image, volume, to, pixels );
    free( stencil );
    free( values );
    return ok;
}

static BOOL core_read_colour( GLint x, GLint y, GLsizei width, GLsizei height, const struct core_pixels *to, GLsizei image, BOOL volume,
                              void *pixels )
{
    GLint read_type = 0, component = 0, pack[5];
    GLenum type, format = GL_RGBA, error;
    BOOL integer;
    void *data;

    es.GetIntegerv( 0x8B9A , &read_type );
    es.GetIntegerv( 0x8B9B , &component );
    while (es.GetError()) {}
    integer = component == 0x8D94 || component == 0x8228 || component == 0x8D98 || component == 0x8D99;
    if (integer != to->integer) { core_error( GL_INVALID_OPERATION ); return TRUE; }
    if (integer)
    {
        format = 0x8D99;
        type = read_type == 0x1404 || read_type == 0x1402 || read_type == 0x1400 ? 0x1404 : GL_UNSIGNED_INT;
    }
    else switch (read_type)
    {
    case GL_FLOAT: case 0x140B: case 0x8C3B: type = GL_FLOAT; break;
    case GL_UNSIGNED_SHORT: type = GL_UNSIGNED_SHORT; break;
    case 0x8368: type = 0x8368; break;
    case GL_BYTE: case GL_SHORT: format = component; type = read_type; break;
    default: type = GL_UNSIGNED_BYTE; break;
    }
    if (!(data = calloc( (size_t)width * height, 16 ))) { core_error( GL_OUT_OF_MEMORY ); return TRUE; }
    core_pack_tight( TRUE, pack );
    es.ReadPixels( x, y, width, height, format, type, data );
    error = es.GetError();
    if (error && !integer)
    {
        format = component;
        type = read_type;
        es.ReadPixels( x, y, width, height, format, type, data );
        error = es.GetError();
    }
    core_pack_tight( FALSE, pack );
    if (!error) core_pack_rows( data, format, type, width, height, image, volume, to, pixels );
    free( data );
    if (error) core_error( error );
    return !error;
}

static GLenum core_read_depth_format( BOOL *has_depth, BOOL *has_stencil )
{
    void (*get)( GLenum, GLenum, GLenum, GLint * ) = (void *)egl.GetProcAddress( "glGetFramebufferAttachmentParameteriv" );
    GLint fbo = 0, type = 0, depth = 0, stencil = 0, component = 0;

    es.GetIntegerv( 0x8CAA, &fbo );
    get( 0x8CA8, fbo ? 0x8D00 : 0x1801, 0x8CD0 , &type );
    if (type)
    {
        get( 0x8CA8, fbo ? 0x8D00 : 0x1801, 0x8216 , &depth );
        get( 0x8CA8, fbo ? 0x8D00 : 0x1801, 0x8211 , &component );
    }
    type = 0;
    get( 0x8CA8, fbo ? 0x8D20 : 0x1802, 0x8CD0, &type );
    if (type) get( 0x8CA8, fbo ? 0x8D20 : 0x1802, 0x8217 , &stencil );
    while (es.GetError()) {}
    *has_depth = depth > 0;
    *has_stencil = stencil > 0;
    if (!depth) return stencil ? 0x8D48 : 0;
    if (stencil) return component == GL_FLOAT || depth == 32 ? 0x8CAD : 0x88F0;
    return depth == 16 ? 0x81A5 : component == GL_FLOAT || depth == 32 ? 0x8CAC : 0x81A6;
}

static GLuint core_read_depth_copy( GLint x, GLint y, GLsizei width, GLsizei height, GLint at[2], BOOL *has_depth, BOOL *has_stencil )
{
    GLenum format = core_read_depth_format( has_depth, has_stencil );
    GLint draw = 0, samples = 0, bound = 0;
    GLboolean scissor;
    GLuint fbo = 0, texture = 0;
    BOOL ok;

    if (!format || format == 0x8D48) return 0;
    es.GetIntegerv( 0x8CA6, &draw );
    es.GetIntegerv( 0x8069, &bound );
    es.GenFramebuffers( 1, &fbo );
    es.GenTextures( 1, &texture );
    es.BindTexture( GL_TEXTURE_2D, texture );
    {
        GLint read = 0;
        es.GetIntegerv( 0x8CAA, &read );
        es.BindFramebuffer( 0x8CA9, read );
        es.GetIntegerv( 0x80A9 , &samples );
    }
    at[0] = samples > 0 && x > 0 ? x : 0;
    at[1] = samples > 0 && y > 0 ? y : 0;
    es.TexStorage2D( GL_TEXTURE_2D, 1, format, at[0] + width, at[1] + height );
    es.TexParameteri( GL_TEXTURE_2D, 0x2801, 0x2600 );
    es.TexParameteri( GL_TEXTURE_2D, 0x2800, 0x2600 );
    es.BindFramebuffer( 0x8CA9, fbo );
    es.FramebufferTexture2D( 0x8CA9, *has_stencil ? 0x821A : 0x8D00, GL_TEXTURE_2D, texture, 0 );
    scissor = es.IsEnabled( 0x0C11 );
    if (scissor) es.Disable( 0x0C11 );
    while (es.GetError()) {}
    es.BlitFramebuffer( x, y, x + width, y + height, at[0], at[1], at[0] + width, at[1] + height,
                        0x100 | (*has_stencil ? 0x400 : 0), 0x2600 );
    ok = !es.GetError();
    if (scissor) es.Enable( 0x0C11 );
    es.BindFramebuffer( 0x8CA9, draw );
    es.DeleteFramebuffers( 1, &fbo );
    es.BindTexture( GL_TEXTURE_2D, bound );
    if (!ok) { es.DeleteTextures( 1, &texture ); return 0; }
    return texture;
}

static void core_glReadPixels( GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels )
{
    GLint read_format = 0, read_type = 0;
    struct core_pixels to;
    GLenum error;
    BOOL as_float, bytes, swap;

    if (!core_pixels_describe( format, type, &to ) || width <= 0 || height <= 0 || es.CheckFramebufferStatus( 0x8CA8 ) != 0x8CD5)
    {
        es.ReadPixels( x, y, width, height, format, type, pixels );
        return;
    }
    while ((error = es.GetError())) core_error( error );
    if (to.depth)
    {
        BOOL has_depth, has_stencil;
        GLint at[2];
        GLuint copy = core_read_depth_copy( x, y, width, height, at, &has_depth, &has_stencil );
        if (!copy || !core_get_depth( copy, GL_TEXTURE_2D, 0, at[0], at[1], 0, width, height, has_depth, has_stencil, &to, 0, FALSE, pixels ))
            core_error( GL_INVALID_OPERATION );
        if (copy) es.DeleteTextures( 1, &copy );
        return;
    }
    es.GetIntegerv( 0x8B9B , &read_format );
    es.GetIntegerv( 0x8B9A , &read_type );
    if (es.GetError())
    {
        es.ReadPixels( x, y, width, height, format, type, pixels );
        return;
    }
    as_float = read_type == GL_FLOAT || read_type == 0x140B || read_type == 0x8C3B ;
    bytes = format == GL_RGBA && (type == GL_UNSIGNED_BYTE || type == 0x8367 ) &&
            read_type != GL_BYTE && read_type != GL_SHORT;
    swap = ios_core->pack_swap && to.element > 1;
    if (!swap && ((format == (GLenum)read_format && type == (GLenum)read_type) || (as_float ? format == GL_RGBA && type == GL_FLOAT : bytes && !to.integer)))
        es.ReadPixels( x, y, width, height, format, bytes && !as_float ? GL_UNSIGNED_BYTE : type, pixels );
    else core_read_colour( x, y, width, height, &to, 0, FALSE, pixels );
}

static void core_get_image( GLuint texture, GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                            GLsizei depth, GLint internal, GLint red_type, const struct core_pixels *to, void *pixels )
{
    static void (*attach_layer)( GLenum, GLenum, GLuint, GLint, GLint );
    BOOL cube = target == 0x8513, layered = target == 0x806F || target == 0x8C1A, volume = cube || layered, attachable;
    BOOL integer = red_type == 0x1404 || red_type == GL_UNSIGNED_INT;
    GLint prev_read = 0;
    GLuint fbo = 0;
    GLsizei i;

    if (!attach_layer) attach_layer = (void *)egl.GetProcAddress( "glFramebufferTextureLayer" );
    if (to->depth)
    {
        BOOL has_depth = internal != 0x8D48, has_stencil = internal == 0x88F0 || internal == 0x8CAD || internal == 0x8D48;
        if (!(internal == 0x81A5 || internal == 0x81A6 || internal == 0x81A7 || internal == 0x8CAC || has_stencil)) { core_error( GL_INVALID_OPERATION ); return; }
        for (i = 0; i < depth; i++)
            if (!core_get_depth( texture, cube ? 0x8515 + z + i : target, level, x, y, cube ? 0 : z + i, width, height, has_depth, has_stencil,
                                 to, i, volume, pixels )) { core_error( GL_INVALID_OPERATION ); return; }
        return;
    }
    if (integer != to->integer || internal == 0x81A5 || internal == 0x81A6 || internal == 0x81A7 || internal == 0x8CAC || internal == 0x88F0 ||
        internal == 0x8CAD) { core_error( GL_INVALID_OPERATION ); return; }
    es.GetIntegerv( 0x8CAA , &prev_read );
    es.GenFramebuffers( 1, &fbo );
    es.BindFramebuffer( 0x8CA8 , fbo );
    for (i = 0; i < depth; i++)
    {
        if (layered) attach_layer( 0x8CA8, 0x8CE0, texture, level, z + i );
        else es.FramebufferTexture2D( 0x8CA8, 0x8CE0, cube ? 0x8515 + z + i : target, texture, level );
        attachable = es.CheckFramebufferStatus( 0x8CA8 ) == 0x8CD5 && !(internal >= 0x8F94 && internal <= 0x8F9B) && internal != 0x8C3D;
        while (es.GetError()) {}
        if (attachable)
        {
            es.ReadBuffer( 0x8CE0 );
            if (!core_read_colour( x, y, width, height, to, i, volume, pixels )) break;
        }
        else
        {
            int kind = !integer ? 0 : red_type == 0x1404 ? 1 : 2;
            void *data = malloc( (size_t)width * height * 16 );
            if (!data) { core_error( GL_OUT_OF_MEMORY ); break; }
            if (core_reader_sample( texture, cube ? 0x8515 + z + i : target, level, x, y, z + i, width, height, kind, core_format_srgb( internal ), data ))
                core_pack_rows( data, integer ? 0x8D99 : GL_RGBA, !kind ? GL_FLOAT : kind == 1 ? 0x1404 : GL_UNSIGNED_INT, width, height, i, volume, to, pixels );
            else { core_error( GL_INVALID_OPERATION ); free( data ); break; }
            free( data );
        }
    }
    es.BindFramebuffer( 0x8CA8, prev_read );
    es.DeleteFramebuffers( 1, &fbo );
}

static void core_glGetTexImage( GLenum target, GLint level, GLenum format, GLenum type, void *pixels )
{
    GLint texture = 0, width = 0, height = 0, depth = 1, internal = 0, red_type = 0;
    struct core_pixels to;
    GLenum binding, error;

    CORE_RECT( core_glGetTexImage( target, level, format, type, pixels ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    if (!core_pixels_describe( format, type, &to )) { core_error( GL_INVALID_ENUM ); return; }
    target = CORE_CA( CORE_T1( target ) );
    if (target == GL_TEXTURE_2D) binding = 0x8069;
    else if (target >= 0x8515 && target <= 0x851A) binding = 0x8514;
    else if (target == 0x806F) binding = 0x806A;
    else if (target == 0x8C1A) binding = 0x8C1D;
    else { core_error( GL_INVALID_ENUM ); return; }
    while ((error = es.GetError())) core_error( error );
    es.GetIntegerv( binding, &texture );
    es.GetTexLevelParameterivANGLE( target, level, 0x1000 , &width );
    es.GetTexLevelParameterivANGLE( target, level, 0x1001 , &height );
    es.GetTexLevelParameterivANGLE( target, level, 0x1003 , &internal );
    es.GetTexLevelParameterivANGLE( target, level, 0x8C10 , &red_type );
    if (target == 0x806F || target == 0x8C1A) es.GetTexLevelParameterivANGLE( target, level, 0x8071 , &depth );
    while ((error = es.GetError())) core_error( error );
    if (!texture || width <= 0 || height <= 0) { core_error( GL_INVALID_OPERATION ); return; }
    core_get_image( texture, target, level, 0, 0, 0, width, height, depth, internal, red_type, &to, pixels );
}

static BOOL core_copy_depth( GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height )
{
    static void (*bind_sampler)( GLuint, GLuint );
    GLint texture = 0, internal = 0, at[4] = { 0 }, stencil;
    BOOL has_depth = FALSE, has_stencil = FALSE, ok = FALSE;
    struct core_reader_saved saved;
    struct core_reader *r;
    GLenum attachment;
    GLuint copy;

    es.GetTexLevelParameterivANGLE( target, level, 0x1003, &internal );
    if (internal != 0x81A5 && internal != 0x81A6 && internal != 0x81A7 && internal != 0x8CAC && internal != 0x88F0 && internal != 0x8CAD) return FALSE;
    stencil = internal == 0x88F0 || internal == 0x8CAD;
    if (width <= 0 || height <= 0) return TRUE;
    es.GetIntegerv( target == GL_TEXTURE_2D ? 0x8069 : 0x8514, &texture );
    if (!(copy = core_read_depth_copy( x, y, width, height, at, &has_depth, &has_stencil ))) { core_error( GL_INVALID_OPERATION ); return TRUE; }
    if ((r = core_reader_enter( &saved )))
    {
        void (*depth_func)( GLenum ) = (void *)egl.GetProcAddress( "glDepthFunc" );
        if (!bind_sampler) bind_sampler = (void *)egl.GetProcAddress( "glBindSampler" );
        if (!r->copy_depth) r->copy_depth = core_reader_program(
            "#version 300 es\nprecision highp float; precision highp sampler2D; uniform sampler2D t; uniform ivec4 at;\n"
            "void main() { gl_FragDepth = texelFetch( t, ivec2( gl_FragCoord.xy ) + at.xy, 0 ).r; }\n" );
        attachment = stencil ? 0x821A : 0x8D00;
        es.FramebufferTexture2D( 0x8D40, attachment, target, texture, level );
        if (es.CheckFramebufferStatus( 0x8D40 ) == 0x8CD5)
        {
            at[0] -= xoffset;
            at[1] -= yoffset;
            es.UseProgram( r->copy_depth );
            es.Uniform4iv( es.GetUniformLocation( r->copy_depth, "at" ), 1, at );
            es.ActiveTexture( 0x84C0 );
            es.BindTexture( GL_TEXTURE_2D, copy );
            bind_sampler( 0, r->sampler );
            es.Viewport( xoffset, yoffset, width, height );
            es.Enable( 0x0B71 );
            depth_func( 0x0207 );
            es.DrawArrays( GL_TRIANGLES, 0, 3 );
            es.Disable( 0x0B71 );
            es.BindTexture( GL_TEXTURE_2D, 0 );
            ok = !es.GetError();
        }
        es.FramebufferTexture2D( 0x8D40, attachment, GL_TEXTURE_2D, 0, 0 );
        while (es.GetError()) {}
        core_reader_leave( &saved );
    }
    es.DeleteTextures( 1, &copy );
    if (!ok) core_error( GL_INVALID_OPERATION );
    return TRUE;
}
