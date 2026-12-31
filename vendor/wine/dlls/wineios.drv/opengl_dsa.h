static GLenum dsa_binding_name( GLenum target )
{
    switch (CORE_T1( target ))
    {
    case 0x0DE1: return 0x8069;
    case 0x806F: return 0x806A;
    case 0x8513: return 0x8514;
    case 0x8C1A: return 0x8C1D;
    case 0x9100: return 0x9104;
    default: return 0;
    }
}

struct dsa_tex { GLenum target; GLint previous; GLuint name; };

static BOOL dsa_tex_begin( struct dsa_tex *t, GLuint texture )
{
    GLint unit = 0;

    if (!(t->target = core_texture_target( texture ))) { core_error( GL_INVALID_OPERATION ); return FALSE; }
    t->name = texture;
    t->previous = 0;
    if (t->target == 0x84F5 )
    {
        es.GetIntegerv( 0x84E0, &unit );
        t->previous = ios_core->rect_binding[(unit - 0x84C0) % CORE_RECT_UNITS];
    }
    else es.GetIntegerv( dsa_binding_name( t->target ), &t->previous );
    GLC(glBindTexture)( t->target, texture );
    return TRUE;
}

static void dsa_tex_end( const struct dsa_tex *t ) { GLC(glBindTexture)( t->target, t->previous ); }

#define DSA_TEX(texture, call) \
    struct dsa_tex t; \
    if (!dsa_tex_begin( &t, texture )) return; \
    call; \
    dsa_tex_end( &t )

#define DSA_BUF_TARGET 0x8F36
static GLint dsa_buf_begin( GLuint buffer )
{
    GLint previous = 0;
    es.GetIntegerv( 0x8F36 , &previous );
    es.BindBuffer( DSA_BUF_TARGET, buffer );
    return previous;
}

#define DSA_BUF(buffer, call) \
    GLint previous; \
    if (!(buffer)) { core_error( GL_INVALID_OPERATION ); return; } \
    previous = dsa_buf_begin( buffer ); \
    call; \
    es.BindBuffer( DSA_BUF_TARGET, previous )

struct dsa_fbo { GLenum target; GLint previous; };

static void dsa_fbo_begin( struct dsa_fbo *f, GLenum target, GLuint fbo )
{
    f->target = target;
    f->previous = 0;
    es.GetIntegerv( target == 0x8CA8 ? 0x8CAA : 0x8CA6, &f->previous );
    GLC(glBindFramebuffer)( target, fbo );
}
static void dsa_fbo_end( const struct dsa_fbo *f ) { GLC(glBindFramebuffer)( f->target, f->previous ); }

#define DSA_DRAW_FBO(fbo, call) \
    struct dsa_fbo f; \
    dsa_fbo_begin( &f, 0x8CA9 , fbo ); \
    call; \
    dsa_fbo_end( &f )
#define DSA_READ_FBO(fbo, call) \
    struct dsa_fbo f; \
    dsa_fbo_begin( &f, 0x8CA8, fbo ); \
    call; \
    dsa_fbo_end( &f )

#define DSA_RB(rb, call) \
    GLint previous = 0; \
    es.GetIntegerv( 0x8CA7, &previous ); \
    GLC(glBindRenderbuffer)( 0x8D41, rb ); \
    call; \
    GLC(glBindRenderbuffer)( 0x8D41, previous )

#define DSA_VAO(vao, call) \
    GLint previous = 0; \
    es.GetIntegerv( 0x85B5 , &previous ); \
    GLC(glBindVertexArray)( vao ); \
    call; \
    GLC(glBindVertexArray)( previous )

static void core_glCreateTextures( GLenum target, GLsizei n, GLuint *textures )
{
    GLint previous = 0, unit = 0;
    GLsizei i;

    if (n < 0) { core_error( GL_INVALID_VALUE ); return; }
    GLC(glGenTextures)( n, textures );
    if (target == 0x84F5)
    {
        es.GetIntegerv( 0x84E0, &unit );
        previous = ios_core->rect_binding[(unit - 0x84C0) % CORE_RECT_UNITS];
    }
    else if (dsa_binding_name( target )) es.GetIntegerv( dsa_binding_name( target ), &previous );
    for (i = 0; i < n; i++) GLC(glBindTexture)( target, textures[i] );
    GLC(glBindTexture)( target, previous );
}

static void core_glCreateBuffers( GLsizei n, GLuint *buffers )
{
    GLsizei i;
    GLint previous = 0;

    if (n < 0) { core_error( GL_INVALID_VALUE ); return; }
    GLC(glGenBuffers)( n, buffers );
    es.GetIntegerv( 0x8F36, &previous );
    for (i = 0; i < n; i++) es.BindBuffer( DSA_BUF_TARGET, buffers[i] );
    es.BindBuffer( DSA_BUF_TARGET, previous );
}

static void core_glCreateFramebuffers( GLsizei n, GLuint *names )
{
    struct dsa_fbo f;
    GLsizei i;

    if (n < 0) { core_error( GL_INVALID_VALUE ); return; }
    GLC(glGenFramebuffers)( n, names );
    for (i = 0; i < n; i++) { dsa_fbo_begin( &f, 0x8CA8, names[i] ); dsa_fbo_end( &f ); }
}

static void core_glCreateRenderbuffers( GLsizei n, GLuint *names )
{
    GLint previous = 0;
    GLsizei i;

    if (n < 0) { core_error( GL_INVALID_VALUE ); return; }
    GLC(glGenRenderbuffers)( n, names );
    es.GetIntegerv( 0x8CA7, &previous );
    for (i = 0; i < n; i++) GLC(glBindRenderbuffer)( 0x8D41, names[i] );
    GLC(glBindRenderbuffer)( 0x8D41, previous );
}

static void core_glCreateVertexArrays( GLsizei n, GLuint *names )
{
    GLint previous = 0;
    GLsizei i;

    if (n < 0) { core_error( GL_INVALID_VALUE ); return; }
    GLC(glGenVertexArrays)( n, names );
    es.GetIntegerv( 0x85B5, &previous );
    for (i = 0; i < n; i++) GLC(glBindVertexArray)( names[i] );
    GLC(glBindVertexArray)( previous );
}

static void core_glCreateSamplers( GLsizei n, GLuint *names ) { GLC(glGenSamplers)( n, names ); }
static void core_glCreateProgramPipelines( GLsizei n, GLuint *names ) { GLC(glGenProgramPipelines)( n, names ); }

static void core_glCreateTransformFeedbacks( GLsizei n, GLuint *names )
{
    GLint previous = 0;
    GLsizei i;

    if (n < 0) { core_error( GL_INVALID_VALUE ); return; }
    GLC(glGenTransformFeedbacks)( n, names );
    es.GetIntegerv( 0x8E25 , &previous );
    for (i = 0; i < n; i++) GLC(glBindTransformFeedback)( 0x8E22, names[i] );
    GLC(glBindTransformFeedback)( 0x8E22, previous );
}

static void core_glCreateQueries( GLenum target, GLsizei n, GLuint *ids )
{
    GLsizei i;

    if (n < 0) { core_error( GL_INVALID_VALUE ); return; }
    GLC(glGenQueries)( n, ids );
    for (i = 0; i < n; i++)
    {
        struct core_query *query = core_query_find( ids[i], TRUE );
        if (query) query->target = target;
    }
}

static void core_glNamedBufferData( GLuint buffer, GLsizeiptr size, const void *data, GLenum usage )
{ DSA_BUF( buffer, GLC(glBufferData)( DSA_BUF_TARGET, size, data, usage ) ); }
static void core_glNamedBufferStorage( GLuint buffer, GLsizeiptr size, const void *data, GLbitfield flags )
{ DSA_BUF( buffer, GLC(glBufferStorage)( DSA_BUF_TARGET, size, data, flags ) ); }
static void core_glNamedBufferSubData( GLuint buffer, GLintptr offset, GLsizeiptr size, const void *data )
{ DSA_BUF( buffer, GLC(glBufferSubData)( DSA_BUF_TARGET, offset, size, data ) ); }
static void core_glGetNamedBufferSubData( GLuint buffer, GLintptr offset, GLsizeiptr size, void *data )
{ DSA_BUF( buffer, GLC(glGetBufferSubData)( DSA_BUF_TARGET, offset, size, data ) ); }
static void core_glFlushMappedNamedBufferRange( GLuint buffer, GLintptr offset, GLsizeiptr length )
{ DSA_BUF( buffer, GLC(glFlushMappedBufferRange)( DSA_BUF_TARGET, offset, length ) ); }
static void core_glGetNamedBufferParameteriv( GLuint buffer, GLenum pname, GLint *params )
{ DSA_BUF( buffer, GLC(glGetBufferParameteriv)( DSA_BUF_TARGET, pname, params ) ); }
static void core_glGetNamedBufferParameteri64v( GLuint buffer, GLenum pname, GLint64 *params )
{ DSA_BUF( buffer, GLC(glGetBufferParameteri64v)( DSA_BUF_TARGET, pname, params ) ); }
static void core_glGetNamedBufferPointerv( GLuint buffer, GLenum pname, void **params )
{ DSA_BUF( buffer, GLC(glGetBufferPointerv)( DSA_BUF_TARGET, pname, params ) ); }
static void core_glClearNamedBufferData( GLuint buffer, GLenum internal, GLenum format, GLenum type, const void *data )
{ DSA_BUF( buffer, GLC(glClearBufferData)( DSA_BUF_TARGET, internal, format, type, data ) ); }
static void core_glClearNamedBufferSubData( GLuint buffer, GLenum internal, GLintptr offset, GLsizeiptr size, GLenum format,
                                            GLenum type, const void *data )
{ DSA_BUF( buffer, GLC(glClearBufferSubData)( DSA_BUF_TARGET, internal, offset, size, format, type, data ) ); }

static void *core_glMapNamedBufferRange( GLuint buffer, GLintptr offset, GLsizeiptr length, GLbitfield access )
{
    GLint previous;
    void *ret;

    if (!buffer) { core_error( GL_INVALID_OPERATION ); return NULL; }
    previous = dsa_buf_begin( buffer );
    ret = GLC(glMapBufferRange)( DSA_BUF_TARGET, offset, length, access );
    es.BindBuffer( DSA_BUF_TARGET, previous );
    return ret;
}

static void *core_glMapNamedBuffer( GLuint buffer, GLenum access )
{
    GLint previous;
    void *ret;

    if (!buffer) { core_error( GL_INVALID_OPERATION ); return NULL; }
    previous = dsa_buf_begin( buffer );
    ret = GLC(glMapBuffer)( DSA_BUF_TARGET, access );
    es.BindBuffer( DSA_BUF_TARGET, previous );
    return ret;
}

static GLboolean core_glUnmapNamedBuffer( GLuint buffer )
{
    GLint previous;
    GLboolean ret;

    if (!buffer) { core_error( GL_INVALID_OPERATION ); return GL_FALSE; }
    previous = dsa_buf_begin( buffer );
    ret = GLC(glUnmapBuffer)( DSA_BUF_TARGET );
    es.BindBuffer( DSA_BUF_TARGET, previous );
    return ret;
}

static void core_glCopyNamedBufferSubData( GLuint read, GLuint write, GLintptr read_offset, GLintptr write_offset, GLsizeiptr size )
{
    GLint pr = 0, pw;

    pr = dsa_buf_begin( read );
    pw = ios_core->copy_write_actual;
    es.BindBuffer( 0x8F37 , write );
    __atomic_add_fetch( &ios_core->share->buffer_gen, 1, __ATOMIC_SEQ_CST );
    es.CopyBufferSubData( DSA_BUF_TARGET, 0x8F37, read_offset, write_offset, size );
    es.BindBuffer( 0x8F37, pw );
    es.BindBuffer( DSA_BUF_TARGET, pr );
}

static void core_glTextureStorage1D( GLuint texture, GLsizei levels, GLenum internal, GLsizei width )
{ DSA_TEX( texture, GLC(glTexStorage1D)( t.target, levels, internal, width ) ); }
static void core_glTextureStorage2D( GLuint texture, GLsizei levels, GLenum internal, GLsizei width, GLsizei height )
{ DSA_TEX( texture, GLC(glTexStorage2D)( t.target, levels, internal, width, height ) ); }
static void core_glTextureStorage3D( GLuint texture, GLsizei levels, GLenum internal, GLsizei width, GLsizei height, GLsizei depth )
{ DSA_TEX( texture, GLC(glTexStorage3D)( t.target, levels, internal, width, height, depth ) ); }
static void core_glTextureStorage2DMultisample( GLuint texture, GLsizei samples, GLenum internal, GLsizei width, GLsizei height,
                                                GLboolean fixed )
{ DSA_TEX( texture, GLC(glTexStorage2DMultisample)( t.target, samples, internal, width, height, fixed ) ); }
static void core_glTextureStorage3DMultisample( GLuint texture, GLsizei samples, GLenum internal, GLsizei width, GLsizei height,
                                                GLsizei depth, GLboolean fixed )
{ DSA_TEX( texture, GLC(glTexStorage3DMultisample)( t.target, samples, internal, width, height, depth, fixed ) ); }

static void core_glTextureSubImage1D( GLuint texture, GLint level, GLint x, GLsizei width, GLenum format, GLenum type, const void *pixels )
{ DSA_TEX( texture, GLC(glTexSubImage1D)( t.target, level, x, width, format, type, pixels ) ); }
static void core_glTextureSubImage2D( GLuint texture, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format,
                                      GLenum type, const void *pixels )
{ DSA_TEX( texture, GLC(glTexSubImage2D)( t.target, level, x, y, width, height, format, type, pixels ) ); }

static size_t dsa_image_stride( GLsizei width, GLsizei height, GLenum format, GLenum type )
{
    GLint align = 4, row = 0, rows = 0;
    unsigned int comps = 4, size = 1;

    es.GetIntegerv( 0x0CF5 , &align );
    es.GetIntegerv( 0x0CF2 , &row );
    es.GetIntegerv( 0x806E , &rows );
    switch (format)
    {
    case 0x1903: case 0x1902: case 0x8D94: case 0x1906: case 0x1909: comps = 1; break;
    case 0x8227: case 0x8228: case 0x190A: case 0x84F9: comps = 2; break;
    case 0x1907: case 0x80E0: case 0x8D98: comps = 3; break;
    }
    switch (type)
    {
    case 0x1400: case 0x1401: size = comps; break;
    case 0x1402: case 0x1403: case 0x140B: size = comps * 2; break;
    case 0x1404: case 0x1405: case 0x1406: size = comps * 4; break;
    case 0x8033: case 0x8034: case 0x8363: case 0x8365: case 0x8366: size = 2; break;
    case 0x8DAD: size = 8; break;
    default: size = 4; break;
    }
    return ((size_t)(row ? row : width) * size + align - 1) / align * align * (rows ? rows : height);
}

static void core_glTextureSubImage3D( GLuint texture, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                                      GLsizei depth, GLenum format, GLenum type, const void *pixels )
{
    struct dsa_tex t;
    GLsizei i;

    if (!dsa_tex_begin( &t, texture )) return;
    if (t.target == 0x8513)
    {
        size_t stride = dsa_image_stride( width, height, format, type );
        for (i = 0; i < depth && z + i < 6; i++)
            GLC(glTexSubImage2D)( 0x8515 + z + i, level, x, y, width, height, format, type, (const char *)pixels + i * stride );
    }
    else GLC(glTexSubImage3D)( t.target, level, x, y, z, width, height, depth, format, type, pixels );
    dsa_tex_end( &t );
}

static void core_glCompressedTextureSubImage1D( GLuint texture, GLint level, GLint x, GLsizei width, GLenum format, GLsizei size,
                                                const void *data )
{ DSA_TEX( texture, GLC(glCompressedTexSubImage1D)( t.target, level, x, width, format, size, data ) ); }
static void core_glCompressedTextureSubImage2D( GLuint texture, GLint level, GLint x, GLint y, GLsizei width, GLsizei height,
                                                GLenum format, GLsizei size, const void *data )
{ DSA_TEX( texture, GLC(glCompressedTexSubImage2D)( t.target, level, x, y, width, height, format, size, data ) ); }
static void core_glCompressedTextureSubImage3D( GLuint texture, GLint level, GLint x, GLint y, GLint z, GLsizei width,
                                                GLsizei height, GLsizei depth, GLenum format, GLsizei size, const void *data )
{
    struct dsa_tex t;
    GLsizei i;

    if (!dsa_tex_begin( &t, texture )) return;
    if (t.target == 0x8513)
        for (i = 0; i < depth && z + i < 6; i++)
            GLC(glCompressedTexSubImage2D)( 0x8515 + z + i, level, x, y, width, height, format, size / depth,
                                            (const char *)data + i * (size / depth) );
    else GLC(glCompressedTexSubImage3D)( t.target, level, x, y, z, width, height, depth, format, size, data );
    dsa_tex_end( &t );
}

static void core_glCopyTextureSubImage1D( GLuint texture, GLint level, GLint xoffset, GLint x, GLint y, GLsizei width )
{ DSA_TEX( texture, GLC(glCopyTexSubImage1D)( t.target, level, xoffset, x, y, width ) ); }
static void core_glCopyTextureSubImage2D( GLuint texture, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y,
                                          GLsizei width, GLsizei height )
{ DSA_TEX( texture, GLC(glCopyTexSubImage2D)( t.target, level, xoffset, yoffset, x, y, width, height ) ); }
static void core_glCopyTextureSubImage3D( GLuint texture, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLint x,
                                          GLint y, GLsizei width, GLsizei height )
{
    struct dsa_tex t;

    if (!dsa_tex_begin( &t, texture )) return;
    if (t.target == 0x8513) GLC(glCopyTexSubImage2D)( 0x8515 + zoffset, level, xoffset, yoffset, x, y, width, height );
    else GLC(glCopyTexSubImage3D)( t.target, level, xoffset, yoffset, zoffset, x, y, width, height );
    dsa_tex_end( &t );
}

static void core_glTextureParameteri( GLuint texture, GLenum pname, GLint param )
{ DSA_TEX( texture, GLC(glTexParameteri)( t.target, pname, param ) ); }
static void core_glTextureParameterf( GLuint texture, GLenum pname, GLfloat param )
{ DSA_TEX( texture, GLC(glTexParameterf)( t.target, pname, param ) ); }
static void core_glTextureParameteriv( GLuint texture, GLenum pname, const GLint *params )
{ DSA_TEX( texture, GLC(glTexParameteriv)( t.target, pname, params ) ); }
static void core_glTextureParameterfv( GLuint texture, GLenum pname, const GLfloat *params )
{ DSA_TEX( texture, GLC(glTexParameterfv)( t.target, pname, params ) ); }
static void core_glTextureParameterIiv( GLuint texture, GLenum pname, const GLint *params )
{ DSA_TEX( texture, GLC(glTexParameterIiv)( t.target, pname, params ) ); }
static void core_glTextureParameterIuiv( GLuint texture, GLenum pname, const GLuint *params )
{ DSA_TEX( texture, GLC(glTexParameterIuiv)( t.target, pname, params ) ); }

static void core_glGetTextureParameteriv( GLuint texture, GLenum pname, GLint *params )
{
    if (pname == 0x1006 ) { *params = core_texture_target( texture ); return; }
    DSA_TEX( texture, GLC(glGetTexParameteriv)( t.target, pname, params ) );
}
static void core_glGetTextureParameterfv( GLuint texture, GLenum pname, GLfloat *params )
{ DSA_TEX( texture, GLC(glGetTexParameterfv)( t.target, pname, params ) ); }
static void core_glGetTextureParameterIiv( GLuint texture, GLenum pname, GLint *params )
{ DSA_TEX( texture, GLC(glGetTexParameterIiv)( t.target, pname, params ) ); }
static void core_glGetTextureParameterIuiv( GLuint texture, GLenum pname, GLuint *params )
{ DSA_TEX( texture, GLC(glGetTexParameterIuiv)( t.target, pname, params ) ); }
static void core_glGetTextureLevelParameteriv( GLuint texture, GLint level, GLenum pname, GLint *params )
{ DSA_TEX( texture, GLC(glGetTexLevelParameteriv)( t.target == 0x8513 ? 0x8515 : t.target, level, pname, params ) ); }
static void core_glGetTextureLevelParameterfv( GLuint texture, GLint level, GLenum pname, GLfloat *params )
{ DSA_TEX( texture, GLC(glGetTexLevelParameterfv)( t.target == 0x8513 ? 0x8515 : t.target, level, pname, params ) ); }

static void core_glGenerateTextureMipmap( GLuint texture ) { DSA_TEX( texture, GLC(glGenerateMipmap)( t.target ) ); }
static void core_glTextureBuffer( GLuint texture, GLenum internal, GLuint buffer )
{ DSA_TEX( texture, GLC(glTexBuffer)( t.target, internal, buffer ) ); }
static void core_glTextureBufferRange( GLuint texture, GLenum internal, GLuint buffer, GLintptr offset, GLsizeiptr size )
{ DSA_TEX( texture, GLC(glTexBufferRange)( t.target, internal, buffer, offset, size ) ); }

static void core_glBindTextureUnit( GLuint unit, GLuint texture )
{
    static const GLenum targets[] = { 0x0DE1, 0x806F, 0x8513, 0x8C1A, 0x9100, 0x84F5 };
    GLint previous = 0;
    GLenum target;
    unsigned int i;

    es.GetIntegerv( 0x84E0, &previous );
    GLC(glActiveTexture)( 0x84C0 + unit );
    if (!texture)
    {
        for (i = 0; i < ARRAY_SIZE(targets); i++)
            if (targets[i] != 0x9100 || ios_core->has_texture_multisample) GLC(glBindTexture)( targets[i], 0 );
    }
    else if ((target = core_texture_target( texture ))) GLC(glBindTexture)( target, texture );
    else core_error( GL_INVALID_OPERATION );
    GLC(glActiveTexture)( previous );
}

static void core_glNamedFramebufferRenderbuffer( GLuint fbo, GLenum attachment, GLenum rbtarget, GLuint rb )
{ DSA_DRAW_FBO( fbo, GLC(glFramebufferRenderbuffer)( 0x8CA9, attachment, rbtarget, rb ) ); }
static void core_glNamedFramebufferTexture( GLuint fbo, GLenum attachment, GLuint texture, GLint level )
{ DSA_DRAW_FBO( fbo, GLC(glFramebufferTexture)( 0x8CA9, attachment, texture, level ) ); }
static void core_glNamedFramebufferTextureLayer( GLuint fbo, GLenum attachment, GLuint texture, GLint level, GLint layer )
{
    DSA_DRAW_FBO( fbo, {
        if (texture && core_texture_target( texture ) == 0x8513)
            GLC(glFramebufferTexture2D)( 0x8CA9, attachment, 0x8515 + layer, texture, level );
        else GLC(glFramebufferTextureLayer)( 0x8CA9, attachment, texture, level, layer );
    } );
}
static void core_glNamedFramebufferDrawBuffer( GLuint fbo, GLenum buf ) { DSA_DRAW_FBO( fbo, GLC(glDrawBuffer)( buf ) ); }
static void core_glNamedFramebufferDrawBuffers( GLuint fbo, GLsizei n, const GLenum *bufs )
{ DSA_DRAW_FBO( fbo, GLC(glDrawBuffers)( n, bufs ) ); }
static void core_glNamedFramebufferReadBuffer( GLuint fbo, GLenum buf ) { DSA_READ_FBO( fbo, GLC(glReadBuffer)( buf ) ); }
static void core_glNamedFramebufferParameteri( GLuint fbo, GLenum pname, GLint param )
{ DSA_DRAW_FBO( fbo, GLC(glFramebufferParameteri)( 0x8CA9, pname, param ) ); }
static void core_glGetNamedFramebufferParameteriv( GLuint fbo, GLenum pname, GLint *params )
{ DSA_DRAW_FBO( fbo, GLC(glGetFramebufferParameteriv)( 0x8CA9, pname, params ) ); }
static void core_glGetNamedFramebufferAttachmentParameteriv( GLuint fbo, GLenum attachment, GLenum pname, GLint *params )
{ DSA_DRAW_FBO( fbo, GLC(glGetFramebufferAttachmentParameteriv)( 0x8CA9, attachment, pname, params ) ); }
static void core_glInvalidateNamedFramebufferData( GLuint fbo, GLsizei n, const GLenum *attachments )
{ DSA_DRAW_FBO( fbo, GLC(glInvalidateFramebuffer)( 0x8CA9, n, attachments ) ); }
static void core_glInvalidateNamedFramebufferSubData( GLuint fbo, GLsizei n, const GLenum *attachments, GLint x, GLint y,
                                                      GLsizei width, GLsizei height )
{ DSA_DRAW_FBO( fbo, GLC(glInvalidateSubFramebuffer)( 0x8CA9, n, attachments, x, y, width, height ) ); }
static void core_glClearNamedFramebufferiv( GLuint fbo, GLenum buffer, GLint index, const GLint *value )
{ DSA_DRAW_FBO( fbo, GLC(glClearBufferiv)( buffer, index, value ) ); }
static void core_glClearNamedFramebufferuiv( GLuint fbo, GLenum buffer, GLint index, const GLuint *value )
{ DSA_DRAW_FBO( fbo, GLC(glClearBufferuiv)( buffer, index, value ) ); }
static void core_glClearNamedFramebufferfv( GLuint fbo, GLenum buffer, GLint index, const GLfloat *value )
{ DSA_DRAW_FBO( fbo, GLC(glClearBufferfv)( buffer, index, value ) ); }
static void core_glClearNamedFramebufferfi( GLuint fbo, GLenum buffer, GLint index, GLfloat depth, GLint stencil )
{ DSA_DRAW_FBO( fbo, GLC(glClearBufferfi)( buffer, index, depth, stencil ) ); }

static GLenum core_glCheckNamedFramebufferStatus( GLuint fbo, GLenum target )
{
    struct dsa_fbo f;
    GLenum real = target == 0x8CA8 ? 0x8CA8 : 0x8CA9, ret;

    dsa_fbo_begin( &f, real, fbo );
    ret = GLC(glCheckFramebufferStatus)( real );
    dsa_fbo_end( &f );
    return ret;
}

static void core_glBlitNamedFramebuffer( GLuint read, GLuint draw, GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0,
                                         GLint dy0, GLint dx1, GLint dy1, GLbitfield mask, GLenum filter )
{
    struct dsa_fbo r, d;

    dsa_fbo_begin( &r, 0x8CA8, read );
    dsa_fbo_begin( &d, 0x8CA9, draw );
    GLC(glBlitFramebuffer)( sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter );
    dsa_fbo_end( &d );
    dsa_fbo_end( &r );
}

static void core_glNamedRenderbufferStorage( GLuint rb, GLenum internal, GLsizei width, GLsizei height )
{ DSA_RB( rb, GLC(glRenderbufferStorage)( 0x8D41, internal, width, height ) ); }
static void core_glNamedRenderbufferStorageMultisample( GLuint rb, GLsizei samples, GLenum internal, GLsizei width, GLsizei height )
{ DSA_RB( rb, GLC(glRenderbufferStorageMultisample)( 0x8D41, samples, internal, width, height ) ); }
static void core_glGetNamedRenderbufferParameteriv( GLuint rb, GLenum pname, GLint *params )
{ DSA_RB( rb, GLC(glGetRenderbufferParameteriv)( 0x8D41, pname, params ) ); }

static void core_glEnableVertexArrayAttrib( GLuint vao, GLuint index ) { DSA_VAO( vao, GLC(glEnableVertexAttribArray)( index ) ); }
static void core_glDisableVertexArrayAttrib( GLuint vao, GLuint index ) { DSA_VAO( vao, GLC(glDisableVertexAttribArray)( index ) ); }
static void core_glVertexArrayElementBuffer( GLuint vao, GLuint buffer )
{ DSA_VAO( vao, GLC(glBindBuffer)( 0x8893 , buffer ) ); }
static void core_glVertexArrayVertexBuffer( GLuint vao, GLuint binding, GLuint buffer, GLintptr offset, GLsizei stride )
{ DSA_VAO( vao, GLC(glBindVertexBuffer)( binding, buffer, offset, stride ) ); }
static void core_glVertexArrayVertexBuffers( GLuint vao, GLuint first, GLsizei count, const GLuint *buffers,
                                             const GLintptr *offsets, const GLsizei *strides )
{ DSA_VAO( vao, GLC(glBindVertexBuffers)( first, count, buffers, offsets, strides ) ); }
static void core_glVertexArrayAttribFormat( GLuint vao, GLuint index, GLint size, GLenum type, GLboolean normalized, GLuint offset )
{ DSA_VAO( vao, GLC(glVertexAttribFormat)( index, size, type, normalized, offset ) ); }
static void core_glVertexArrayAttribIFormat( GLuint vao, GLuint index, GLint size, GLenum type, GLuint offset )
{ DSA_VAO( vao, GLC(glVertexAttribIFormat)( index, size, type, offset ) ); }
static void core_glVertexArrayAttribLFormat( GLuint vao, GLuint index, GLint size, GLenum type, GLuint offset )
{ DSA_VAO( vao, GLC(glVertexAttribLFormat)( index, size, type, offset ) ); }
static void core_glVertexArrayAttribBinding( GLuint vao, GLuint index, GLuint binding )
{ DSA_VAO( vao, GLC(glVertexAttribBinding)( index, binding ) ); }
static void core_glVertexArrayBindingDivisor( GLuint vao, GLuint binding, GLuint divisor )
{ DSA_VAO( vao, GLC(glVertexBindingDivisor)( binding, divisor ) ); }

static void core_glGetVertexArrayiv( GLuint vao, GLenum pname, GLint *param )
{
    if (pname != 0x8895 ) { core_error( GL_INVALID_ENUM ); return; }
    DSA_VAO( vao, es.GetIntegerv( pname, param ) );
}
static void core_glGetVertexArrayIndexediv( GLuint vao, GLuint index, GLenum pname, GLint *param )
{ DSA_VAO( vao, GLC(glGetVertexAttribiv)( index, pname, param ) ); }
static void core_glGetVertexArrayIndexed64iv( GLuint vao, GLuint index, GLenum pname, GLint64 *param )
{
    DSA_VAO( vao, {
        if (pname == 0x82D7 ) GLC(glGetInteger64i_v)( pname, index, param );
        else core_error( GL_INVALID_ENUM );
    } );
}

static void core_glTransformFeedbackBufferRange( GLuint xfb, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size )
{
    GLint previous = 0, generic = 0;

    es.GetIntegerv( 0x8E25, &previous );
    es.GetIntegerv( 0x8C8F , &generic );
    GLC(glBindTransformFeedback)( 0x8E22, xfb );
    if (size) GLC(glBindBufferRange)( 0x8C8E, index, buffer, offset, size );
    else GLC(glBindBufferBase)( 0x8C8E, index, buffer );
    GLC(glBindTransformFeedback)( 0x8E22, previous );
    GLC(glBindBuffer)( 0x8C8E, generic );
}
static void core_glTransformFeedbackBufferBase( GLuint xfb, GLuint index, GLuint buffer )
{ core_glTransformFeedbackBufferRange( xfb, index, buffer, 0, 0 ); }

static void core_glGetTransformFeedbackiv( GLuint xfb, GLenum pname, GLint *param )
{
    GLint previous = 0;

    es.GetIntegerv( 0x8E25, &previous );
    GLC(glBindTransformFeedback)( 0x8E22, xfb );
    if (pname == 0x8E24 ) es.GetIntegerv( 0x8E24, param );
    else if (pname == 0x8E23 ) es.GetIntegerv( 0x8E23, param );
    else core_error( GL_INVALID_ENUM );
    GLC(glBindTransformFeedback)( 0x8E22, previous );
}
static void core_glGetTransformFeedbacki_v( GLuint xfb, GLenum pname, GLuint index, GLint *param )
{
    GLint previous = 0;

    es.GetIntegerv( 0x8E25, &previous );
    GLC(glBindTransformFeedback)( 0x8E22, xfb );
    GLC(glGetIntegeri_v)( pname, index, param );
    GLC(glBindTransformFeedback)( 0x8E22, previous );
}
static void core_glGetTransformFeedbacki64_v( GLuint xfb, GLenum pname, GLuint index, GLint64 *param )
{
    GLint previous = 0;

    es.GetIntegerv( 0x8E25, &previous );
    GLC(glBindTransformFeedback)( 0x8E22, xfb );
    GLC(glGetInteger64i_v)( pname, index, param );
    GLC(glBindTransformFeedback)( 0x8E22, previous );
}

#define CORE_DSA_OVERRIDES \
    CORE(glCreateTextures), CORE(glCreateBuffers), CORE(glCreateFramebuffers), CORE(glCreateRenderbuffers), \
    CORE(glCreateVertexArrays), CORE(glCreateSamplers), CORE(glCreateProgramPipelines), CORE(glCreateTransformFeedbacks), \
    CORE(glCreateQueries), CORE(glNamedBufferData), CORE(glNamedBufferStorage), CORE(glNamedBufferSubData), \
    CORE(glGetNamedBufferSubData), CORE(glFlushMappedNamedBufferRange), CORE(glGetNamedBufferParameteriv), \
    CORE(glGetNamedBufferParameteri64v), CORE(glGetNamedBufferPointerv), CORE(glClearNamedBufferData), \
    CORE(glClearNamedBufferSubData), CORE(glMapNamedBufferRange), CORE(glMapNamedBuffer), CORE(glUnmapNamedBuffer), \
    CORE(glCopyNamedBufferSubData), CORE(glTextureStorage1D), CORE(glTextureStorage2D), CORE(glTextureStorage3D), \
    CORE(glTextureStorage2DMultisample), CORE(glTextureStorage3DMultisample), CORE(glTextureSubImage1D), \
    CORE(glTextureSubImage2D), CORE(glTextureSubImage3D), CORE(glCompressedTextureSubImage1D), \
    CORE(glCompressedTextureSubImage2D), CORE(glCompressedTextureSubImage3D), CORE(glCopyTextureSubImage1D), \
    CORE(glCopyTextureSubImage2D), CORE(glCopyTextureSubImage3D), CORE(glTextureParameteri), CORE(glTextureParameterf), \
    CORE(glTextureParameteriv), CORE(glTextureParameterfv), CORE(glTextureParameterIiv), CORE(glTextureParameterIuiv), \
    CORE(glGetTextureParameteriv), CORE(glGetTextureParameterfv), CORE(glGetTextureParameterIiv), \
    CORE(glGetTextureParameterIuiv), CORE(glGetTextureLevelParameteriv), CORE(glGetTextureLevelParameterfv), \
    CORE(glGenerateTextureMipmap), CORE(glTextureBuffer), CORE(glTextureBufferRange), CORE(glBindTextureUnit), \
    CORE(glNamedFramebufferRenderbuffer), CORE(glNamedFramebufferTexture), CORE(glNamedFramebufferTextureLayer), \
    CORE(glNamedFramebufferDrawBuffer), CORE(glNamedFramebufferDrawBuffers), CORE(glNamedFramebufferReadBuffer), \
    CORE(glNamedFramebufferParameteri), CORE(glGetNamedFramebufferParameteriv), \
    CORE(glGetNamedFramebufferAttachmentParameteriv), CORE(glInvalidateNamedFramebufferData), \
    CORE(glInvalidateNamedFramebufferSubData), CORE(glClearNamedFramebufferiv), CORE(glClearNamedFramebufferuiv), \
    CORE(glClearNamedFramebufferfv), CORE(glClearNamedFramebufferfi), CORE(glCheckNamedFramebufferStatus), \
    CORE(glBlitNamedFramebuffer), CORE(glNamedRenderbufferStorage), CORE(glNamedRenderbufferStorageMultisample), \
    CORE(glGetNamedRenderbufferParameteriv), CORE(glEnableVertexArrayAttrib), CORE(glDisableVertexArrayAttrib), \
    CORE(glVertexArrayElementBuffer), CORE(glVertexArrayVertexBuffer), CORE(glVertexArrayVertexBuffers), \
    CORE(glVertexArrayAttribFormat), CORE(glVertexArrayAttribIFormat), CORE(glVertexArrayAttribLFormat), \
    CORE(glVertexArrayAttribBinding), CORE(glVertexArrayBindingDivisor), CORE(glGetVertexArrayiv), \
    CORE(glGetVertexArrayIndexediv), CORE(glGetVertexArrayIndexed64iv), CORE(glTransformFeedbackBufferRange), \
    CORE(glTransformFeedbackBufferBase), CORE(glGetTransformFeedbackiv), CORE(glGetTransformFeedbacki_v), \
    CORE(glGetTransformFeedbacki64_v),
