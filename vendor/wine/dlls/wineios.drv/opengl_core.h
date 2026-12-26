struct core_shader
{
    struct core_shader *next;
    GLuint name;
    GLenum type;
    char *source;
    char *log;
    BOOL failed;
    struct igxglsl_uniform_init *inits;
    int init_count;
    int gs_input, gs_output, gs_per, gs_floats;
    char **gs_varyings;
    int gs_varying_count;
};

struct core_gs_uniform { char *name; GLint main, capture; };
struct core_gs_active { GLuint program, index; };
struct core_attrib_binding { char *name; GLuint index; };
struct core_program
{
    struct core_program *next;
    GLuint name;
    GLuint gs;
    struct core_attrib_binding *attribs;
    int attrib_count;
    BOOL gs_linked;
    BOOL link_failed;
    GLuint capture;
    int gs_input, gs_output, gs_per, gs_floats;
    GLint loc_capture, loc_index, loc_indexed, loc_mode, loc_count;
    struct core_gs_uniform *uniforms;
    int uniform_count;
    struct core_gs_active *actives;
    int active_count;
};
#define CORE_PROGRAM_BUCKETS 64

#define CORE_SHADER_BUCKETS 256
#define CORE_TEXTURE_BUCKETS 1024
struct core_texture
{
    struct core_texture *next;
    GLuint name;
    GLenum target;
    BOOL is_buffer;
    GLuint buffer;
    GLenum buffer_internal;
    GLintptr buffer_offset;
    GLsizeiptr buffer_size;
    unsigned int buffer_gen;
    GLint buffer_w, buffer_h;
};

struct ios_core_share
{
    int refs;
    pthread_mutex_t lock;
    struct core_shader *shaders[CORE_SHADER_BUCKETS];
    struct core_texture *textures[CORE_TEXTURE_BUCKETS];
    struct core_program *programs[CORE_PROGRAM_BUCKETS];
    GLuint gs_dummy_fs;
    int buffer_textures;
    unsigned int buffer_gen;
};

struct ios_core_ctx
{
    struct ios_core_share *share;
    int major, minor;
    GLint context_flags;
    BOOL ready;
    GLenum error;
    GLenum last_pname;
    GLint last_mip_format;
    struct core_program *gs_program;
    GLuint gs_tfo, gs_buffer, gs_texture, gs_index_texture, gs_vao;
    GLint gs_texture_rows, gs_index_rows, gs_unit;
    BOOL has_texture_multisample;
    BOOL probing;
    GLuint texture_buffer_binding, copy_write_binding, copy_write_actual;
    BOOL rgb9e5_as_rgba16f;
    BOOL mip32f_cpu;
    BOOL primitive_restart;
    GLuint restart_index;
    BOOL framebuffer_srgb, seamless_cube, program_point_size, multisample, line_smooth, polygon_smooth;
    GLenum polygon_mode;
    GLfloat point_size;
    const char **extensions;
    GLint extension_count;
    BOOL has_base_vertex;
    GLuint index_buffer;
    GLuint resolve_fbo, resolve_rb;
    GLint resolve_format, resolve_w, resolve_h;
};

static __thread struct ios_core_ctx *ios_core;

#define CORE_ES_FUNCS \
    ES(GLenum, GetError, (void)) \
    ES(const GLubyte *, GetString, (GLenum)) \
    ES(const GLubyte *, GetStringi, (GLenum, GLuint)) \
    ES(void, GetIntegerv, (GLenum, GLint *)) \
    ES(void, GetFloatv, (GLenum, GLfloat *)) \
    ES(void, GetBooleanv, (GLenum, GLboolean *)) \
    ES(void, GetInteger64v, (GLenum, GLint64 *)) \
    ES(GLuint, CreateShader, (GLenum)) \
    ES(void, ShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
    ES(void, CompileShader, (GLuint)) \
    ES(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
    ES(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    ES(void, DeleteShader, (GLuint)) \
    ES(void, LinkProgram, (GLuint)) \
    ES(void, UseProgram, (GLuint)) \
    ES(void, GetProgramiv, (GLuint, GLenum, GLint *)) \
    ES(void, GetAttachedShaders, (GLuint, GLsizei, GLsizei *, GLuint *)) \
    ES(GLint, GetUniformLocation, (GLuint, const GLchar *)) \
    ES(void, Uniform1fv, (GLint, GLsizei, const GLfloat *)) ES(void, Uniform2fv, (GLint, GLsizei, const GLfloat *)) \
    ES(void, Uniform3fv, (GLint, GLsizei, const GLfloat *)) ES(void, Uniform4fv, (GLint, GLsizei, const GLfloat *)) \
    ES(void, Uniform1iv, (GLint, GLsizei, const GLint *)) ES(void, Uniform2iv, (GLint, GLsizei, const GLint *)) \
    ES(void, Uniform3iv, (GLint, GLsizei, const GLint *)) ES(void, Uniform4iv, (GLint, GLsizei, const GLint *)) \
    ES(void, Uniform1uiv, (GLint, GLsizei, const GLuint *)) ES(void, Uniform2uiv, (GLint, GLsizei, const GLuint *)) \
    ES(void, Uniform3uiv, (GLint, GLsizei, const GLuint *)) ES(void, Uniform4uiv, (GLint, GLsizei, const GLuint *)) \
    ES(void, UniformMatrix2fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    ES(void, UniformMatrix3fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    ES(void, UniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    ES(void, ClearDepthf, (GLfloat)) \
    ES(void, DepthRangef, (GLfloat, GLfloat)) \
    ES(void, DrawBuffers, (GLsizei, const GLenum *)) \
    ES(void, Enable, (GLenum)) \
    ES(void, Disable, (GLenum)) \
    ES(GLboolean, IsEnabled, (GLenum)) \
    ES(void *, MapBufferRange, (GLenum, GLintptr, GLsizeiptr, GLbitfield)) \
    ES(GLboolean, UnmapBuffer, (GLenum)) \
    ES(void, GetBufferParameteri64v, (GLenum, GLenum, GLint64 *)) \
    ES(void, FlushMappedBufferRange, (GLenum, GLintptr, GLsizeiptr)) \
    ES(void, GetBufferPointerv, (GLenum, GLenum, void **)) \
    ES(void, DrawArrays, (GLenum, GLint, GLsizei)) \
    ES(void, DrawElements, (GLenum, GLsizei, GLenum, const void *)) \
    ES(void, DrawElementsInstanced, (GLenum, GLsizei, GLenum, const void *, GLsizei)) \
    ES(void, TexParameteri, (GLenum, GLenum, GLint)) \
    ES(void, TexParameteriv, (GLenum, GLenum, const GLint *)) \
    ES(void, TexParameterf, (GLenum, GLenum, GLfloat)) \
    ES(void, TexParameterfv, (GLenum, GLenum, const GLfloat *)) \
    ES(void, BindTexture, (GLenum, GLuint)) \
    ES(void, DeleteTextures, (GLsizei, const GLuint *)) \
    ES(void, GetTexParameteriv, (GLenum, GLenum, GLint *)) \
    ES(void, GetTexParameterfv, (GLenum, GLenum, GLfloat *)) \
    ES(void, TexStorage2D, (GLenum, GLsizei, GLenum, GLsizei, GLsizei)) \
    ES(void, CopyTexSubImage2D, (GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei)) \
    ES(void, GenTextures, (GLsizei, GLuint *)) \
    ES(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    ES(void, BeginQuery, (GLenum, GLuint)) \
    ES(void, GetQueryObjectuiv, (GLuint, GLenum, GLuint *)) \
    ES(void, GenFramebuffers, (GLsizei, GLuint *)) \
    ES(void, DeleteFramebuffers, (GLsizei, const GLuint *)) \
    ES(void, BindFramebuffer, (GLenum, GLuint)) \
    ES(GLenum, CheckFramebufferStatus, (GLenum)) \
    ES(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
    ES(void, ReadBuffer, (GLenum)) \
    ES(void, PixelStorei, (GLenum, GLint)) \
    ES(void, GenBuffers, (GLsizei, GLuint *)) \
    ES(void, AttachShader, (GLuint, GLuint)) \
    ES(void, DetachShader, (GLuint, GLuint)) \
    ES(GLuint, CreateProgram, (void)) \
    ES(void, DeleteProgram, (GLuint)) \
    ES(void, BindAttribLocation, (GLuint, GLuint, const GLchar *)) \
    ES(GLint, GetAttribLocation, (GLuint, const GLchar *)) \
    ES(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    ES(void, TransformFeedbackVaryings, (GLuint, GLsizei, const GLchar *const *, GLenum)) \
    ES(void, BindTransformFeedback, (GLenum, GLuint)) \
    ES(void, GenTransformFeedbacks, (GLsizei, GLuint *)) \
    ES(void, BeginTransformFeedback, (GLenum)) \
    ES(void, BindBufferBase, (GLenum, GLuint, GLuint)) \
    ES(void, BindVertexArray, (GLuint)) \
    ES(void, GenVertexArrays, (GLsizei, GLuint *)) \
    ES(void, ActiveTexture, (GLenum)) \
    ES(void, BindSampler, (GLuint, GLuint)) \
    ES(void, GetActiveUniform, (GLuint, GLuint, GLsizei, GLsizei *, GLint *, GLenum *, GLchar *)) \
    ES(void, GetActiveAttrib, (GLuint, GLuint, GLsizei, GLsizei *, GLint *, GLenum *, GLchar *)) \
    ES(void, UniformBlockBinding, (GLuint, GLuint, GLuint)) \
    ES(GLuint, GetUniformBlockIndex, (GLuint, const GLchar *)) \
    ES(void, GetActiveUniformBlockName, (GLuint, GLuint, GLsizei, GLsizei *, GLchar *)) \
    ES(void, GetUniformfv, (GLuint, GLint, GLfloat *)) \
    ES(void, GetUniformiv, (GLuint, GLint, GLint *)) \
    ES(void, Uniform1f, (GLint, GLfloat)) \
    ES(void, Uniform2f, (GLint, GLfloat, GLfloat)) \
    ES(void, Uniform3f, (GLint, GLfloat, GLfloat, GLfloat)) \
    ES(void, Uniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) \
    ES(void, Uniform1i, (GLint, GLint)) \
    ES(void, Uniform2i, (GLint, GLint, GLint)) \
    ES(void, Uniform3i, (GLint, GLint, GLint, GLint)) \
    ES(void, Uniform4i, (GLint, GLint, GLint, GLint, GLint)) \
    ES(void, Uniform1ui, (GLint, GLuint)) \
    ES(void, Uniform2ui, (GLint, GLuint, GLuint)) \
    ES(void, Uniform3ui, (GLint, GLuint, GLuint, GLuint)) \
    ES(void, Uniform4ui, (GLint, GLuint, GLuint, GLuint, GLuint)) \
    ES(void, UniformMatrix2x3fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    ES(void, UniformMatrix3x2fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    ES(void, UniformMatrix2x4fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    ES(void, UniformMatrix4x2fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    ES(void, UniformMatrix3x4fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    ES(void, UniformMatrix4x3fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    ES(void, BindBuffer, (GLenum, GLuint)) \
    ES(void, BufferData, (GLenum, GLsizeiptr, const void *, GLenum)) \
    ES(void, BufferSubData, (GLenum, GLintptr, GLsizeiptr, const void *)) \
    ES(void, CopyBufferSubData, (GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr)) \
    ES(void, GetBufferParameteriv, (GLenum, GLenum, GLint *)) \
    ES(void, EndTransformFeedback, (void)) \
    ES(void, DrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei)) \
    ES(void, GenerateMipmap, (GLenum)) \
    ES(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
    ES(void, GetFramebufferAttachmentParameteriv, (GLenum, GLenum, GLenum, GLint *)) \
    ES(void, GenRenderbuffers, (GLsizei, GLuint *)) \
    ES(void, BindRenderbuffer, (GLenum, GLuint)) \
    ES(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
    ES(void, RenderbufferStorageMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei)) \
    ES(void, GetRenderbufferParameteriv, (GLenum, GLenum, GLint *)) \
    ES(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
    ES(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    ES(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    ES(void, TexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    ES(void, TexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *))

#define CORE_ES_EXT_FUNCS \
    ES(void, PolygonModeANGLE, (GLenum, GLenum)) \
    ES(void, GetTexLevelParameterivANGLE, (GLenum, GLint, GLenum, GLint *)) \
    ES(void, GetTexLevelParameterfvANGLE, (GLenum, GLint, GLenum, GLfloat *)) \
    ES(void, TexStorage2DMultisampleANGLE, (GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean)) \
    ES(void, ProvokingVertexANGLE, (GLenum)) \
    ES(void, DrawElementsBaseVertexEXT, (GLenum, GLsizei, GLenum, const void *, GLint)) \
    ES(void, DrawElementsInstancedBaseVertexEXT, (GLenum, GLsizei, GLenum, const void *, GLsizei, GLint)) \
    ES(void, DebugMessageCallbackKHR, (void *, const void *)) \
    ES(void, DebugMessageControlKHR, (GLenum, GLenum, GLenum, GLsizei, const GLuint *, GLboolean))

static struct
{
#define ES(ret, name, args) ret (*name) args;
    CORE_ES_FUNCS
    CORE_ES_EXT_FUNCS
#undef ES
    BOOL loaded, usable;
} es;

struct igxglsl_location { char *name; int location; };
struct igxglsl_uniform_init { char *name; int kind; int columns, rows; float f[16]; int i[16]; };
struct igxglsl_result
{
    int ok; char *essl; char *log; unsigned needs; struct igxglsl_location *locations; int location_count;
    struct igxglsl_uniform_init *uniform_inits; int uniform_init_count;
    int gs_input, gs_output, gs_vertices_per_primitive, gs_capture_floats; char **gs_varyings; int gs_varying_count;
};
static int (*p_igxglsl_translate)( unsigned stage, const char *source, struct igxglsl_result *out );
static void (*p_igxglsl_free)( struct igxglsl_result *result );
static void *igxglsl_handle;

#define GL_PRIMITIVE_RESTART_             0x8F9D
#define GL_PRIMITIVE_RESTART_INDEX_       0x8F9E
#define GL_PRIMITIVE_RESTART_FIXED_INDEX_ 0x8D69
#define GL_FRAMEBUFFER_SRGB_              0x8DB9
#define GL_TEXTURE_CUBE_MAP_SEAMLESS_     0x884F
#define GL_PROGRAM_POINT_SIZE_            0x8642
#define GL_MULTISAMPLE_                   0x809D
#define GL_LINE_SMOOTH_                   0x0B20
#define GL_POLYGON_SMOOTH_                0x0B41
#define GL_COLOR_LOGIC_OP_                0x0BF2
#define GL_GEOMETRY_SHADER_               0x8DD9
#define GL_MAJOR_VERSION_                 0x821B
#define GL_MINOR_VERSION_                 0x821C
#define GL_NUM_EXTENSIONS_                0x821D
#define GL_CONTEXT_FLAGS_                 0x821E
#define GL_CONTEXT_PROFILE_MASK_          0x9126
#define GL_SHADING_LANGUAGE_VERSION_      0x8B8C
#define GL_POLYGON_MODE_                  0x0B40
#define GL_POINT_SIZE_                    0x0B11
#define GL_DRAW_BUFFER_                   0x0C01
#define GL_DRAW_BUFFER0_                  0x8825
#define GL_TEXTURE_SWIZZLE_RGBA_          0x8E46
#define GL_TEXTURE_SWIZZLE_R_             0x8E42
#define GL_TEXTURE_LOD_BIAS_              0x8501
#define GL_DEBUG_OUTPUT_                  0x92E0
#define GL_DEBUG_OUTPUT_SYNCHRONOUS_      0x8242
#define GL_DEBUG_TYPE_ERROR_              0x824C
#define GL_SAMPLES_PASSED_                0x8914
#define GL_COMPILE_STATUS_                0x8B81
#define GL_INFO_LOG_LENGTH_               0x8B84
#define GL_SHADER_SOURCE_LENGTH_          0x8B88
#define GL_BUFFER_SIZE_                   0x8764
#define CORE_BUFFER_TEXTURE_WIDTH 4096
#define GL_TEXTURE_1D_                    0x0DE0
#define GL_TEXTURE_BUFFER_                0x8C2A
#define GL_COPY_WRITE_BUFFER_             0x8F37
#define GL_FILL_                          0x1B02
#define GL_LINE_                          0x1B01
#define GL_POINT_                         0x1B00
#define GL_FRONT_AND_BACK_                0x0408

static void core_error( GLenum error )
{
    if (ios_core && !ios_core->error) ios_core->error = error;
}

static void ios_gl_unprovided( const char *name, int *once )
{
    if (!(*once)++)
        ERR( "%s is not provided by the OpenGL %s implementation of this driver; the call fails with "
             "GL_INVALID_OPERATION\n", name, ios_core ? "3.3 core" : "2.1 (gl4es)" );
    core_error( GL_INVALID_OPERATION );
}
#define CORE_UNPROVIDED(what) do { static int once_; ios_gl_unprovided( what, &once_ ); } while (0)
#define CORE_DIFFERS(...) do { static int once_; if (!once_++) ERR( __VA_ARGS__ ); } while (0)

static BOOL ios_core_enabled(void)
{
    const char *env = getenv( "IGAMECX_GL_CORE" );
    return !(env && env[0] == '0' && !env[1]);
}

static BOOL ios_core_load(void)
{
    static const char *const names[] =
    {
        "libigxglsl.dylib", "@rpath/libigxglsl.dylib", "@bundle/Frameworks/libigxglsl.dylib",
        "@bundle/Frameworks/igxglsl.framework/igxglsl", NULL
    };

    if (es.loaded) return es.usable;
    es.loaded = TRUE;
    es.usable = TRUE;
#define ES(ret, name, args) \
    if (!(es.name = (void *)egl.GetProcAddress( "gl" #name ))) { ERR( "ANGLE has no gl%s\n", #name ); es.usable = FALSE; }
    CORE_ES_FUNCS
#undef ES
#define ES(ret, name, args) es.name = (void *)egl.GetProcAddress( "gl" #name );
    CORE_ES_EXT_FUNCS
#undef ES
    if (!(igxglsl_handle = ios_dlopen_any( "IGAMECX_IGXGLSL", names )))
    {
        ERR( "libigxglsl (the GLSL translator of the OpenGL core implementation) is not staged on this lane: %s\n", dlerror() );
        es.usable = FALSE;
    }
    else
    {
        p_igxglsl_translate = dlsym( igxglsl_handle, "igxglsl_translate" );
        p_igxglsl_free = dlsym( igxglsl_handle, "igxglsl_free" );
        if (!p_igxglsl_translate || !p_igxglsl_free) es.usable = FALSE;
    }
    return es.usable;
}

static void core_shader_free_inits( struct core_shader *s )
{
    int i;
    for (i = 0; i < s->gs_varying_count; i++) free( s->gs_varyings[i] );
    free( s->gs_varyings );
    s->gs_varyings = NULL;
    s->gs_varying_count = 0;
    for (i = 0; i < s->init_count; i++) free( s->inits[i].name );
    free( s->inits );
    s->inits = NULL;
    s->init_count = 0;
}

static struct ios_core_share *ios_core_share_create(void)
{
    struct ios_core_share *share = calloc( 1, sizeof(*share) );
    if (share) pthread_mutex_init( &share->lock, NULL );
    return share;
}

static void core_program_free( struct core_program *p )
{
    int i;
    for (i = 0; i < p->attrib_count; i++) free( p->attribs[i].name );
    for (i = 0; i < p->uniform_count; i++) free( p->uniforms[i].name );
    free( p->attribs );
    free( p->uniforms );
    free( p->actives );
    free( p );
}

static void ios_core_share_release( struct ios_core_share *share )
{
    unsigned int i;

    if (!share || __atomic_sub_fetch( &share->refs, 1, __ATOMIC_SEQ_CST )) return;
    for (i = 0; i < CORE_SHADER_BUCKETS; i++)
    {
        struct core_shader *s = share->shaders[i], *next;
        for (; s; s = next) { next = s->next; core_shader_free_inits( s ); free( s->source ); free( s->log ); free( s ); }
    }
    for (i = 0; i < CORE_TEXTURE_BUCKETS; i++)
    {
        struct core_texture *t = share->textures[i], *next;
        for (; t; t = next) { next = t->next; free( t ); }
    }
    for (i = 0; i < CORE_PROGRAM_BUCKETS; i++)
    {
        struct core_program *p = share->programs[i], *next;
        for (; p; p = next) { next = p->next; core_program_free( p ); }
    }
    pthread_mutex_destroy( &share->lock );
    free( share );
}

static struct ios_core_ctx *ios_core_create( int flags, struct ios_core_share *share )
{
    struct ios_core_ctx *core = calloc( 1, sizeof(*core) );

    if (!core) return NULL;
    core->share = share;
    __atomic_add_fetch( &share->refs, 1, __ATOMIC_SEQ_CST );
    core->major = 3;
    core->minor = 3;
    core->context_flags = flags;
    core->multisample = TRUE;
    core->polygon_mode = GL_FILL_;
    core->point_size = 1.0f;
    return core;
}

static void ios_core_destroy( struct ios_core_ctx *core )
{
    if (!core) return;
    ios_core_share_release( core->share );
    free( core->extensions );
    free( core );
}

static void core_debug_message( GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length,
                                const GLchar *message, const void *user )
{
    static int count;
    (void)source; (void)id; (void)severity; (void)length; (void)user;
    if (type != GL_DEBUG_TYPE_ERROR_) return;
    if (ios_core && ios_core->probing) return;
    if (__atomic_add_fetch( &count, 1, __ATOMIC_SEQ_CST ) > 60) return;
    if (ios_core && message && strstr( message, "pname" ))
        ERR( "OpenGL core: ANGLE refused a call: %s (last state name asked: %#x)\n", debugstr_a( message ), ios_core->last_pname );
    else if (ios_core && message && strstr( message, "glGenerateMipmap" ))
        ERR( "OpenGL core: ANGLE refused a call: %s (internal format %#x)\n", debugstr_a( message ), ios_core->last_mip_format );
    else ERR( "OpenGL core: ANGLE refused a call: %s\n", debugstr_a( message ) );
}

static void core_setup_extensions( struct ios_core_ctx *core )
{
    static const struct { const char *desktop, *es; } map[] =
    {
        { "GL_EXT_texture_compression_s3tc", "GL_EXT_texture_compression_dxt1" },
        { "GL_EXT_texture_compression_rgtc", "GL_EXT_texture_compression_rgtc" },
        { "GL_ARB_texture_compression_bptc", "GL_EXT_texture_compression_bptc" },
        { "GL_EXT_texture_filter_anisotropic", "GL_EXT_texture_filter_anisotropic" },
        { "GL_ARB_texture_filter_anisotropic", "GL_EXT_texture_filter_anisotropic" },
        { "GL_KHR_texture_compression_astc_ldr", "GL_KHR_texture_compression_astc_ldr" },
        { "GL_ARB_ES2_compatibility", "GL_OES_texture_npot" },
    };
    GLint count = 0, i;
    unsigned int m;

    es.GetIntegerv( GL_NUM_EXTENSIONS_, &count );
    for (i = 0; i < count; i++)
    {
        const char *name = (const char *)es.GetStringi( GL_EXTENSIONS, i );
        if (name && (!strcmp( name, "GL_EXT_draw_elements_base_vertex" ) || !strcmp( name, "GL_OES_draw_elements_base_vertex" )))
            core->has_base_vertex = es.DrawElementsBaseVertexEXT && es.DrawElementsInstancedBaseVertexEXT;
        if (name && !strcmp( name, "GL_ANGLE_texture_multisample" )) core->has_texture_multisample = !!es.TexStorage2DMultisampleANGLE;
    }
    if (getenv( "IGAMECX_GL_CORE_NO_BASE_VERTEX" )) core->has_base_vertex = FALSE;
    if (!(core->extensions = calloc( ARRAY_SIZE(map) + 1, sizeof(*core->extensions) ))) return;
    for (m = 0; m < ARRAY_SIZE(map); m++)
    {
        for (i = 0; i < count; i++)
        {
            const char *name = (const char *)es.GetStringi( GL_EXTENSIONS, i );
            if (name && !strcmp( name, map[m].es )) { core->extensions[core->extension_count++] = map[m].desktop; break; }
        }
        if (!strcmp( map[m].es, "GL_EXT_texture_compression_dxt1" ) && i < count)
        {
            BOOL dxt3 = FALSE, dxt5 = FALSE;
            for (i = 0; i < count; i++)
            {
                const char *name = (const char *)es.GetStringi( GL_EXTENSIONS, i );
                if (name && !strcmp( name, "GL_ANGLE_texture_compression_dxt3" )) dxt3 = TRUE;
                if (name && !strcmp( name, "GL_ANGLE_texture_compression_dxt5" )) dxt5 = TRUE;
            }
            if (!dxt3 || !dxt5) core->extension_count--;
        }
    }
}

static BOOL core_probe_mipmap( GLint internal, GLenum format, GLenum type )
{
    GLint prev = 0;
    GLuint texture = 0;
    BOOL ok;

    es.GetIntegerv( 0x8069 , &prev );
    es.GenTextures( 1, &texture );
    es.BindTexture( GL_TEXTURE_2D, texture );
    es.TexImage2D( GL_TEXTURE_2D, 0, internal, 2, 2, 0, format, type, NULL );
    while (es.GetError()) {}
    es.GenerateMipmap( GL_TEXTURE_2D );
    ok = !es.GetError();
    es.BindTexture( GL_TEXTURE_2D, prev );
    es.DeleteTextures( 1, &texture );
    return ok;
}

static void ios_core_activated( struct ios_core_ctx *core )
{
    ios_core = core;
    if (!core || core->ready) return;
    core->ready = TRUE;
    core_setup_extensions( core );
    if (es.DebugMessageCallbackKHR)
    {
        es.DebugMessageCallbackKHR( (void *)core_debug_message, NULL );
        es.Enable( GL_DEBUG_OUTPUT_ );
        es.Enable( GL_DEBUG_OUTPUT_SYNCHRONOUS_ );
    }
    core->probing = TRUE;
    core->rgb9e5_as_rgba16f = !core_probe_mipmap( 0x8C3D, GL_RGB, 0x8C3E );
    core->mip32f_cpu = !core_probe_mipmap( 0x8814, GL_RGBA, GL_FLOAT );
    core->probing = FALSE;
    if (getenv( "IGAMECX_GL_CORE_FORCE_FALLBACKS" )) core->rgb9e5_as_rgba16f = core->mip32f_cpu = TRUE;
    ERR( "OpenGL 3.3 core context on %s (%s)%s%s%s\n", (const char *)es.GetString( GL_VERSION ),
         (const char *)es.GetString( GL_RENDERER ),
         core->rgb9e5_as_rgba16f ? "; GL_RGB9_E5 textures are stored as GL_RGBA16F (this GPU generates no mipmaps for "
                                   "RGB9_E5; every RGB9_E5 value is exact in RGBA16F)" : "",
         core->mip32f_cpu ? "; mipmaps of 32-bit float textures are generated on the CPU" : "",
         core->has_texture_multisample ? "" : "; multisample textures are not provided on this GPU" );
}

static GLenum core_glGetError(void)
{
    GLenum error = ios_core->error, es_error = es.GetError();
    ios_core->error = 0;
    return error ? error : es_error;
}

static const GLubyte *core_glGetString( GLenum name )
{
    switch (name)
    {
    case GL_VERSION: return (const GLubyte *)"3.3.0 iGameCX (OpenGL ES 3.0 ANGLE Metal)";
    case GL_SHADING_LANGUAGE_VERSION_: return (const GLubyte *)"3.30";
    case GL_EXTENSIONS: core_error( GL_INVALID_ENUM ); return NULL;
    default: return es.GetString( name );
    }
}

static const GLubyte *core_glGetStringi( GLenum name, GLuint index )
{
    if (name == GL_EXTENSIONS)
    {
        if (index >= (GLuint)ios_core->extension_count) { core_error( GL_INVALID_VALUE ); return NULL; }
        return (const GLubyte *)ios_core->extensions[index];
    }
    return es.GetStringi( name, index );
}

static BOOL core_get_own( GLenum pname, GLint *value )
{
    struct ios_core_ctx *core = ios_core;

    switch (pname)
    {
    case GL_MAJOR_VERSION_: *value = core->major; return TRUE;
    case GL_MINOR_VERSION_: *value = core->minor; return TRUE;
    case GL_NUM_EXTENSIONS_: *value = core->extension_count; return TRUE;
    case GL_CONTEXT_FLAGS_: *value = core->context_flags; return TRUE;
    case GL_CONTEXT_PROFILE_MASK_: *value = 1; return TRUE;
    case GL_PRIMITIVE_RESTART_: *value = core->primitive_restart; return TRUE;
    case GL_PRIMITIVE_RESTART_INDEX_: *value = (GLint)core->restart_index; return TRUE;
    case GL_FRAMEBUFFER_SRGB_: *value = core->framebuffer_srgb; return TRUE;
    case GL_TEXTURE_CUBE_MAP_SEAMLESS_: *value = core->seamless_cube; return TRUE;
    case GL_PROGRAM_POINT_SIZE_: *value = core->program_point_size; return TRUE;
    case GL_MULTISAMPLE_: *value = core->multisample; return TRUE;
    case GL_LINE_SMOOTH_: *value = core->line_smooth; return TRUE;
    case GL_POLYGON_SMOOTH_: *value = core->polygon_smooth; return TRUE;
    case GL_POLYGON_MODE_: *value = (GLint)core->polygon_mode; return TRUE;
    case GL_POINT_SIZE_: *value = (GLint)core->point_size; return TRUE;
    default: return FALSE;
    }
}

static void core_glGetIntegerv( GLenum pname, GLint *data )
{
    if (core_get_own( pname, data )) return;
    ios_core->last_pname = pname;
    es.GetIntegerv( pname == GL_DRAW_BUFFER_ ? GL_DRAW_BUFFER0_ : pname == 0x8068 || pname == 0x8C2C ? 0x8069 : pname, data );
    if (pname == GL_TEXTURE_BUFFER_) *data = ios_core->texture_buffer_binding;
    else if (pname == GL_COPY_WRITE_BUFFER_) *data = ios_core->copy_write_binding;
    else if (pname == 0x8C2B ) { es.GetIntegerv( 0x0D33, data ); *data = *data > 4096 ? 4096 * 4096 : *data * 4096; }
}

static void core_glGetInteger64v( GLenum pname, GLint64 *data )
{
    GLint value;
    if (core_get_own( pname, &value )) { *data = value; return; }
    es.GetInteger64v( pname == GL_DRAW_BUFFER_ ? GL_DRAW_BUFFER0_ : pname, data );
}

static void core_glGetBooleanv( GLenum pname, GLboolean *data )
{
    GLint value;
    if (core_get_own( pname, &value )) { *data = value != 0; return; }
    es.GetBooleanv( pname, data );
}

static void core_glGetFloatv( GLenum pname, GLfloat *data )
{
    GLint value;
    if (pname == GL_POINT_SIZE_) { *data = ios_core->point_size; return; }
    if (core_get_own( pname, &value )) { *data = (GLfloat)value; return; }
    switch (pname)
    {
    case 0x0B12:
        es.GetFloatv( 0x846D, data ); return;
    case 0x0B13:
    case 0x0B23:
        *data = 1.0f; return;
    case 0x0B22:
        es.GetFloatv( 0x846E, data ); return;
    }
    ios_core->last_pname = pname;
    es.GetFloatv( pname, data );
}

static void core_glGetDoublev( GLenum pname, GLdouble *data )
{
    static const GLuint marker = 0x7fc5a5a5;
    GLfloat values[16];
    GLint value;
    unsigned int i;

    if (pname == GL_POINT_SIZE_) { *data = ios_core->point_size; return; }
    if (core_get_own( pname, &value )) { *data = value; return; }
    for (i = 0; i < 16; i++) memcpy( &values[i], &marker, sizeof(marker) );
    es.GetFloatv( pname, values );
    for (i = 0; i < 16 && memcmp( &values[i], &marker, sizeof(marker) ); i++) data[i] = values[i];
}

static BOOL core_cap_own( GLenum cap, BOOL set, BOOL value, GLboolean *out )
{
    struct ios_core_ctx *core = ios_core;
    BOOL *field;

    switch (cap)
    {
    case GL_PRIMITIVE_RESTART_:
        if (set)
        {
            core->primitive_restart = value;
            if (value) es.Enable( GL_PRIMITIVE_RESTART_FIXED_INDEX_ ); else es.Disable( GL_PRIMITIVE_RESTART_FIXED_INDEX_ );
        }
        else *out = core->primitive_restart;
        return TRUE;
    case GL_FRAMEBUFFER_SRGB_: field = &core->framebuffer_srgb; break;
    case GL_TEXTURE_CUBE_MAP_SEAMLESS_: field = &core->seamless_cube; break;
    case GL_PROGRAM_POINT_SIZE_: field = &core->program_point_size; break;
    case GL_MULTISAMPLE_:
        if (set && !value) CORE_DIFFERS( "OpenGL core: glDisable(GL_MULTISAMPLE) has no effect here (multisampled "
                                         "targets stay multisampled)\n" );
        field = &core->multisample;
        break;
    case GL_LINE_SMOOTH_:
    case GL_POLYGON_SMOOTH_:
        if (set && value) CORE_DIFFERS( "OpenGL core: line/polygon smoothing is not provided; primitives are drawn "
                                        "without it\n" );
        field = cap == GL_LINE_SMOOTH_ ? &core->line_smooth : &core->polygon_smooth;
        break;
    case GL_COLOR_LOGIC_OP_:
        if (set && value) CORE_UNPROVIDED( "glEnable(GL_COLOR_LOGIC_OP)" );
        else if (!set) *out = GL_FALSE;
        return TRUE;
    default:
        return FALSE;
    }
    if (set) *field = value; else *out = *field;
    return TRUE;
}

static void core_glEnable( GLenum cap )  { if (!core_cap_own( cap, TRUE, TRUE, NULL )) es.Enable( cap ); }
static void core_glDisable( GLenum cap ) { if (!core_cap_own( cap, TRUE, FALSE, NULL )) es.Disable( cap ); }
static GLboolean core_glIsEnabled( GLenum cap )
{
    GLboolean value = GL_FALSE;
    if (core_cap_own( cap, FALSE, FALSE, &value )) return value;
    return es.IsEnabled( cap );
}

static void core_trace_text( const char *what, const char *text )
{
    size_t left = text ? strlen( text ) : 0;

    while (left)
    {
        size_t n = min( left, 700 ), i;

        for (i = n; i && text[i - 1] != '\n'; i--) ;
        if (i) n = i;
        TRACE( "%s: %.*s%s", what, (int)n, text, text[n - 1] == '\n' ? "" : "\n" );
        text += n;
        left -= n;
    }
}

static struct core_shader *core_shader_find( GLuint name, BOOL remove )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader **p, *s;

    for (p = &share->shaders[name % CORE_SHADER_BUCKETS]; (s = *p); p = &s->next)
    {
        if (s->name != name) continue;
        if (remove) *p = s->next;
        return s;
    }
    return NULL;
}

static GLuint core_glCreateShader( GLenum type )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;
    GLuint name;

    if (!(name = es.CreateShader( type == GL_GEOMETRY_SHADER_ ? GL_VERTEX_SHADER : type ))) return 0;
    if (!(s = calloc( 1, sizeof(*s) ))) return name;
    s->name = name;
    s->type = type;
    pthread_mutex_lock( &share->lock );
    s->next = share->shaders[name % CORE_SHADER_BUCKETS];
    share->shaders[name % CORE_SHADER_BUCKETS] = s;
    pthread_mutex_unlock( &share->lock );
    return name;
}

static void core_glDeleteShader( GLuint shader )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;

    pthread_mutex_lock( &share->lock );
    s = core_shader_find( shader, TRUE );
    pthread_mutex_unlock( &share->lock );
    if (s) { core_shader_free_inits( s ); free( s->source ); free( s->log ); free( s ); }
    es.DeleteShader( shader );
}

static void core_glShaderSource( GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;
    size_t total = 0, pos = 0;
    char *source;
    GLsizei i;

    if (count < 0) { core_error( GL_INVALID_VALUE ); return; }
    for (i = 0; i < count; i++) total += (length && length[i] >= 0) ? (size_t)length[i] : strlen( string[i] );
    if (!(source = malloc( total + 1 ))) { core_error( GL_OUT_OF_MEMORY ); return; }
    for (i = 0; i < count; i++)
    {
        size_t n = (length && length[i] >= 0) ? (size_t)length[i] : strlen( string[i] );
        memcpy( source + pos, string[i], n );
        pos += n;
    }
    source[pos] = 0;
    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )))
    {
        free( s->source );
        s->source = source;
        source = NULL;
    }
    pthread_mutex_unlock( &share->lock );
    if (source)
    {
        es.ShaderSource( shader, count, string, length );
        free( source );
    }
}

static void core_glCompileShader( GLuint shader )
{
    struct ios_core_share *share = ios_core->share;
    struct igxglsl_result result;
    struct core_shader *s;
    char *source = NULL, *essl = NULL;
    GLenum type = 0;

    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )) && s->source)
    {
        source = strdup( s->source );
        type = s->type;
    }
    pthread_mutex_unlock( &share->lock );
    if (!s) { es.CompileShader( shader ); return; }

    memset( &result, 0, sizeof(result) );
    if (source) p_igxglsl_translate( type, source, &result );
    if (result.ok && type == GL_FRAGMENT_SHADER)
    {
        static const char ext[] = "#extension GL_EXT_blend_func_extended : enable\n";
        const char *eol = strchr( result.essl, '\n' );
        if (eol && es.GetStringi && (essl = malloc( strlen( result.essl ) + sizeof(ext) )))
        {
            size_t head = eol + 1 - result.essl;
            memcpy( essl, result.essl, head );
            memcpy( essl + head, ext, sizeof(ext) - 1 );
            strcpy( essl + head + sizeof(ext) - 1, eol + 1 );
        }
    }
    if (TRACE_ON(wgl) && source)
    {
        TRACE( "shader %u type %#x: %s\n", shader, type, result.ok ? "translated" : "FAILED" );
        core_trace_text( "source", source );
        if (result.ok) core_trace_text( "GLSL ES", essl ? essl : result.essl );
        core_trace_text( "log", result.log );
    }
    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )))
    {
        free( s->log );
        s->log = strdup( source ? (result.log ? result.log : "") : "ERROR: the shader has no source\n" );
        s->failed = !result.ok;
        core_shader_free_inits( s );
        if (result.ok && result.uniform_init_count &&
            (s->inits = calloc( result.uniform_init_count, sizeof(*s->inits) )))
        {
            int i;
            for (i = 0; i < result.uniform_init_count; i++)
            {
                s->inits[i] = result.uniform_inits[i];
                s->inits[i].name = strdup( result.uniform_inits[i].name );
            }
            s->init_count = result.uniform_init_count;
        }
        if (result.ok && type == GL_GEOMETRY_SHADER_)
        {
            int i;
            s->gs_input = result.gs_input;
            s->gs_output = result.gs_output;
            s->gs_per = result.gs_vertices_per_primitive;
            s->gs_floats = result.gs_capture_floats;
            if (result.gs_varying_count && (s->gs_varyings = calloc( result.gs_varying_count, sizeof(char *) )))
            {
                for (i = 0; i < result.gs_varying_count; i++) s->gs_varyings[i] = strdup( result.gs_varyings[i] );
                s->gs_varying_count = result.gs_varying_count;
            }
        }
    }
    pthread_mutex_unlock( &share->lock );
    if (result.ok)
    {
        const GLchar *text = essl ? essl : result.essl;
        GLint status = 0;

        es.ShaderSource( shader, 1, &text, NULL );
        es.CompileShader( shader );
        es.GetShaderiv( shader, GL_COMPILE_STATUS_, &status );
        if (!status)
        {
            char log[1024] = "";
            es.GetShaderInfoLog( shader, sizeof(log), NULL, log );
            ERR( "OpenGL core: ANGLE refused the GLSL ES translation of shader %u (type %#x): %s\n", shader, type,
                 debugstr_a( log ) );
            if (!TRACE_ON(wgl)) ERR( "(WINEDEBUG=+wgl prints the source and the translation)\n" );
        }
    }
    else if (source)
        WARN( "shader %u (type %#x) does not compile: %s\n", shader, type, debugstr_a( result.log ) );
    if (source) p_igxglsl_free( &result );
    free( essl );
    free( source );
}

static void core_glGetShaderiv( GLuint shader, GLenum pname, GLint *params )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;
    BOOL done = FALSE;

    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )))
    {
        if (pname == GL_SHADER_SOURCE_LENGTH_) { *params = s->source ? (GLint)strlen( s->source ) + 1 : 0; done = TRUE; }
        else if (pname == 0x8B4F ) { *params = s->type; done = TRUE; }
        else if (s->failed && pname == GL_COMPILE_STATUS_) { *params = GL_FALSE; done = TRUE; }
        else if (s->failed && pname == GL_INFO_LOG_LENGTH_) { *params = s->log ? (GLint)strlen( s->log ) + 1 : 0; done = TRUE; }
    }
    pthread_mutex_unlock( &share->lock );
    if (!done) es.GetShaderiv( shader, pname, params );
}

static void core_copy_string( const char *text, GLsizei size, GLsizei *length, GLchar *out )
{
    size_t n = text ? strlen( text ) : 0;

    if (size <= 0) { if (length) *length = 0; return; }
    if (n > (size_t)size - 1) n = size - 1;
    if (n) memcpy( out, text, n );
    out[n] = 0;
    if (length) *length = (GLsizei)n;
}

static void core_glGetShaderInfoLog( GLuint shader, GLsizei size, GLsizei *length, GLchar *log )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;
    BOOL done = FALSE;

    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )) && s->failed)
    {
        core_copy_string( s->log, size, length, log );
        done = TRUE;
    }
    pthread_mutex_unlock( &share->lock );
    if (!done) es.GetShaderInfoLog( shader, size, length, log );
}

static void core_glGetShaderSource( GLuint shader, GLsizei size, GLsizei *length, GLchar *source )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;

    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE ))) core_copy_string( s->source, size, length, source );
    else core_error( GL_INVALID_VALUE );
    pthread_mutex_unlock( &share->lock );
}

static struct core_program *core_program_find( GLuint name, BOOL create )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;

    for (p = share->programs[name % CORE_PROGRAM_BUCKETS]; p; p = p->next) if (p->name == name) return p;
    if (!create || !name || !(p = calloc( 1, sizeof(*p) ))) return NULL;
    p->name = name;
    p->next = share->programs[name % CORE_PROGRAM_BUCKETS];
    share->programs[name % CORE_PROGRAM_BUCKETS] = p;
    return p;
}

static struct core_program *core_gs_program( GLuint name )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;

    pthread_mutex_lock( &share->lock );
    p = core_program_find( name, FALSE );
    pthread_mutex_unlock( &share->lock );
    return p && p->gs_linked ? p : NULL;
}

static GLuint core_program_gs( GLuint name )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    GLuint gs;

    pthread_mutex_lock( &share->lock );
    p = core_program_find( name, FALSE );
    gs = p ? p->gs : 0;
    pthread_mutex_unlock( &share->lock );
    return gs;
}

static void core_glAttachShader( GLuint program, GLuint shader )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;
    struct core_program *p;
    BOOL geometry = FALSE;

    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )) && s->type == GL_GEOMETRY_SHADER_ && (p = core_program_find( program, TRUE )))
    {
        p->gs = shader;
        geometry = TRUE;
    }
    pthread_mutex_unlock( &share->lock );
    if (!geometry) es.AttachShader( program, shader );
}

static void core_glDetachShader( GLuint program, GLuint shader )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    BOOL geometry = FALSE;

    pthread_mutex_lock( &share->lock );
    if ((p = core_program_find( program, FALSE )) && p->gs == shader) { p->gs = 0; geometry = TRUE; }
    pthread_mutex_unlock( &share->lock );
    if (!geometry) es.DetachShader( program, shader );
}

static void core_glBindAttribLocation( GLuint program, GLuint index, const GLchar *name )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    int i;

    es.BindAttribLocation( program, index, name );
    if (!name) return;
    pthread_mutex_lock( &share->lock );
    if ((p = core_program_find( program, TRUE )))
    {
        struct core_attrib_binding *grown;
        for (i = 0; i < p->attrib_count; i++) if (!strcmp( p->attribs[i].name, name )) break;
        if (i < p->attrib_count) p->attribs[i].index = index;
        else if ((grown = realloc( p->attribs, (p->attrib_count + 1) * sizeof(*grown) )))
        {
            p->attribs = grown;
            p->attribs[p->attrib_count].name = strdup( name );
            p->attribs[p->attrib_count++].index = index;
        }
    }
    pthread_mutex_unlock( &share->lock );
}

static void core_glDeleteProgram( GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program **at, *p = NULL;
    GLuint capture = 0;

    pthread_mutex_lock( &share->lock );
    for (at = &share->programs[program % CORE_PROGRAM_BUCKETS]; (p = *at); at = &p->next)
        if (p->name == program) { *at = p->next; break; }
    pthread_mutex_unlock( &share->lock );
    if (p)
    {
        capture = p->capture;
        if (ios_core->gs_program == p) ios_core->gs_program = NULL;
        core_program_free( p );
    }
    es.DeleteProgram( program );
    if (capture) es.DeleteProgram( capture );
}

static void core_glUseProgram( GLuint program )
{
    es.UseProgram( program );
    ios_core->gs_program = program ? core_gs_program( program ) : NULL;
}

static GLuint core_link( GLuint program )
{
    static const char dummy_fs[] = "#version 300 es\nprecision mediump float;\nout vec4 o;\nvoid main() { o = vec4(0.0); }\n";
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    struct core_shader *s;
    const char *names[65];
    char *owned[64];
    GLuint shaders[8], gs = 0, vs = 0;
    GLsizei count = 0, i;
    GLint ok = 0, ok_capture = 0, n_main = 0, n_capture = 0, current = 0;
    int varyings = 0, k;
    BOOL usable = FALSE;
    char log[512] = "", name[256];

    es.GetAttachedShaders( program, ARRAY_SIZE(shaders), &count, shaders );
    pthread_mutex_lock( &share->lock );
    if ((p = core_program_find( program, FALSE )))
    {
        p->gs_linked = p->link_failed = FALSE;
        for (k = 0; k < p->uniform_count; k++) free( p->uniforms[k].name );
        p->uniform_count = 0;
        p->active_count = 0;
        if ((gs = p->gs) && (s = core_shader_find( gs, FALSE )))
        {
            usable = !s->failed && s->gs_per > 0 && s->gs_varying_count <= (int)ARRAY_SIZE(owned);
            p->gs_input = s->gs_input; p->gs_output = s->gs_output; p->gs_per = s->gs_per; p->gs_floats = s->gs_floats;
            for (k = 0; usable && k < s->gs_varying_count; k++) owned[varyings++] = strdup( s->gs_varyings[k] );
        }
        for (i = 0; i < count; i++) if ((s = core_shader_find( shaders[i], FALSE )) && s->type == GL_VERTEX_SHADER) vs = shaders[i];
    }
    pthread_mutex_unlock( &share->lock );
    if (ios_core->gs_program == p) ios_core->gs_program = NULL;
    if (!gs) { es.LinkProgram( program ); return 0; }
    if (!usable || !vs)
    {
        p->link_failed = TRUE;
        for (k = 0; k < varyings; k++) free( owned[k] );
        return 0;
    }

    if (!share->gs_dummy_fs)
    {
        const GLchar *text = dummy_fs;
        share->gs_dummy_fs = es.CreateShader( GL_FRAGMENT_SHADER );
        es.ShaderSource( share->gs_dummy_fs, 1, &text, NULL );
        es.CompileShader( share->gs_dummy_fs );
    }
    if (!p->capture) p->capture = es.CreateProgram();
    else
    {
        GLuint old[8];
        GLsizei old_count = 0;
        es.GetAttachedShaders( p->capture, ARRAY_SIZE(old), &old_count, old );
        for (i = 0; i < old_count; i++) es.DetachShader( p->capture, old[i] );
    }
    es.AttachShader( p->capture, vs );
    es.AttachShader( p->capture, share->gs_dummy_fs );
    for (k = 0; k < p->attrib_count; k++) es.BindAttribLocation( p->capture, p->attribs[k].index, p->attribs[k].name );
    names[0] = "gl_Position";
    for (k = 0; k < varyings; k++) names[k + 1] = owned[k];
    es.TransformFeedbackVaryings( p->capture, varyings + 1, names, 0x8C8C );
    es.LinkProgram( p->capture );
    es.GetProgramiv( p->capture, 0x8B82, &ok_capture );
    for (k = 0; k < varyings; k++) free( owned[k] );
    if (!ok_capture)
    {
        es.GetProgramInfoLog( p->capture, sizeof(log), NULL, log );
        ERR( "OpenGL core: the capture program of a program with a geometry shader does not link: %s\n", debugstr_a( log ) );
    }

    es.DetachShader( program, vs );
    es.AttachShader( program, gs );
    es.LinkProgram( program );
    es.DetachShader( program, gs );
    es.AttachShader( program, vs );
    es.GetProgramiv( program, 0x8B82, &ok );
    if (!ok)
    {
        es.GetProgramInfoLog( program, sizeof(log), NULL, log );
        ERR( "OpenGL core: a program with a geometry shader does not link: %s\n", debugstr_a( log ) );
    }
    p->link_failed = !ok_capture;
    if (!ok || !ok_capture) return 0;

    p->loc_capture = es.GetUniformLocation( program, "igx_gs_capture" );
    p->loc_index = es.GetUniformLocation( program, "igx_gs_index" );
    p->loc_indexed = es.GetUniformLocation( program, "igx_gs_indexed" );
    p->loc_mode = es.GetUniformLocation( program, "igx_gs_mode" );
    p->loc_count = es.GetUniformLocation( program, "igx_gs_count" );

    es.GetProgramiv( program, 0x8B86 , &n_main );
    es.GetProgramiv( p->capture, 0x8B86, &n_capture );
    free( p->actives );
    if ((p->actives = calloc( n_main + n_capture + 1, sizeof(*p->actives) )))
    {
        GLint size;
        GLenum type;
        for (k = 0; k < n_main; k++)
        {
            name[0] = 0;
            es.GetActiveUniform( program, k, sizeof(name), NULL, &size, &type, name );
            if (!strncmp( name, "igx_gs_", 7 )) continue;
            p->actives[p->active_count].program = program;
            p->actives[p->active_count++].index = k;
        }
        for (k = 0; k < n_capture; k++)
        {
            name[0] = 0;
            es.GetActiveUniform( p->capture, k, sizeof(name), NULL, &size, &type, name );
            if (es.GetUniformLocation( program, name ) >= 0) continue;
            if (!strncmp( name, "gl_", 3 )) continue;
            if (es.GetUniformLocation( p->capture, name ) < 0)
            {
                GLint j, found = 0;
                char other[256];
                for (j = 0; j < n_main && !found; j++)
                {
                    other[0] = 0;
                    es.GetActiveUniform( program, j, sizeof(other), NULL, &size, &type, other );
                    found = !strcmp( other, name );
                }
                if (found) continue;
            }
            p->actives[p->active_count].program = p->capture;
            p->actives[p->active_count++].index = k;
        }
    }
    p->gs_linked = TRUE;
    es.GetIntegerv( 0x8B8D , &current );
    if ((GLuint)current == program) ios_core->gs_program = p;
    return p->capture;
}

static GLint core_glGetUniformLocation( GLuint program, const GLchar *name )
{
    struct core_program *p = core_gs_program( program );
    struct core_gs_uniform *grown;
    GLint main_location, capture_location;
    int i;

    if (!p) return es.GetUniformLocation( program, name );
    if (!name || !strncmp( name, "igx_gs_", 7 )) return -1;
    for (i = 0; i < p->uniform_count; i++) if (!strcmp( p->uniforms[i].name, name )) return i;
    main_location = es.GetUniformLocation( program, name );
    capture_location = es.GetUniformLocation( p->capture, name );
    if (main_location < 0 && capture_location < 0) return -1;
    if (!(grown = realloc( p->uniforms, (p->uniform_count + 1) * sizeof(*grown) ))) return -1;
    p->uniforms = grown;
    p->uniforms[p->uniform_count].name = strdup( name );
    p->uniforms[p->uniform_count].main = main_location;
    p->uniforms[p->uniform_count].capture = capture_location;
    return p->uniform_count++;
}

#define CORE_GS_UNIFORMS(X) \
    X(1f, (GLint location, GLfloat a), (location, a)) \
    X(2f, (GLint location, GLfloat a, GLfloat b), (location, a, b)) \
    X(3f, (GLint location, GLfloat a, GLfloat b, GLfloat c), (location, a, b, c)) \
    X(4f, (GLint location, GLfloat a, GLfloat b, GLfloat c, GLfloat d), (location, a, b, c, d)) \
    X(1i, (GLint location, GLint a), (location, a)) \
    X(2i, (GLint location, GLint a, GLint b), (location, a, b)) \
    X(3i, (GLint location, GLint a, GLint b, GLint c), (location, a, b, c)) \
    X(4i, (GLint location, GLint a, GLint b, GLint c, GLint d), (location, a, b, c, d)) \
    X(1ui, (GLint location, GLuint a), (location, a)) \
    X(2ui, (GLint location, GLuint a, GLuint b), (location, a, b)) \
    X(3ui, (GLint location, GLuint a, GLuint b, GLuint c), (location, a, b, c)) \
    X(4ui, (GLint location, GLuint a, GLuint b, GLuint c, GLuint d), (location, a, b, c, d)) \
    X(1fv, (GLint location, GLsizei count, const GLfloat *v), (location, count, v)) \
    X(2fv, (GLint location, GLsizei count, const GLfloat *v), (location, count, v)) \
    X(3fv, (GLint location, GLsizei count, const GLfloat *v), (location, count, v)) \
    X(4fv, (GLint location, GLsizei count, const GLfloat *v), (location, count, v)) \
    X(1iv, (GLint location, GLsizei count, const GLint *v), (location, count, v)) \
    X(2iv, (GLint location, GLsizei count, const GLint *v), (location, count, v)) \
    X(3iv, (GLint location, GLsizei count, const GLint *v), (location, count, v)) \
    X(4iv, (GLint location, GLsizei count, const GLint *v), (location, count, v)) \
    X(1uiv, (GLint location, GLsizei count, const GLuint *v), (location, count, v)) \
    X(2uiv, (GLint location, GLsizei count, const GLuint *v), (location, count, v)) \
    X(3uiv, (GLint location, GLsizei count, const GLuint *v), (location, count, v)) \
    X(4uiv, (GLint location, GLsizei count, const GLuint *v), (location, count, v)) \
    X(Matrix2fv, (GLint location, GLsizei count, GLboolean t, const GLfloat *v), (location, count, t, v)) \
    X(Matrix3fv, (GLint location, GLsizei count, GLboolean t, const GLfloat *v), (location, count, t, v)) \
    X(Matrix4fv, (GLint location, GLsizei count, GLboolean t, const GLfloat *v), (location, count, t, v)) \
    X(Matrix2x3fv, (GLint location, GLsizei count, GLboolean t, const GLfloat *v), (location, count, t, v)) \
    X(Matrix3x2fv, (GLint location, GLsizei count, GLboolean t, const GLfloat *v), (location, count, t, v)) \
    X(Matrix2x4fv, (GLint location, GLsizei count, GLboolean t, const GLfloat *v), (location, count, t, v)) \
    X(Matrix4x2fv, (GLint location, GLsizei count, GLboolean t, const GLfloat *v), (location, count, t, v)) \
    X(Matrix3x4fv, (GLint location, GLsizei count, GLboolean t, const GLfloat *v), (location, count, t, v)) \
    X(Matrix4x3fv, (GLint location, GLsizei count, GLboolean t, const GLfloat *v), (location, count, t, v))

#define CORE_GS_UNIFORM_FUNC(suffix, params, args) \
static void core_glUniform##suffix params \
{ \
    struct core_program *p = ios_core->gs_program; \
    GLint main_location, capture_location; \
    if (!p) { es.Uniform##suffix args; return; } \
    if (location < 0 || location >= p->uniform_count) { if (location != -1) core_error( GL_INVALID_OPERATION ); return; } \
    main_location = p->uniforms[location].main; \
    capture_location = p->uniforms[location].capture; \
    if ((location = main_location) >= 0) es.Uniform##suffix args; \
    if ((location = capture_location) >= 0) \
    { \
        es.UseProgram( p->capture ); \
        es.Uniform##suffix args; \
        es.UseProgram( p->name ); \
    } \
}
CORE_GS_UNIFORMS(CORE_GS_UNIFORM_FUNC)
#define CORE_GS_UNIFORM_ENTRY(suffix, params, args) CORE(glUniform##suffix),

static void core_glGetUniformfv( GLuint program, GLint location, GLfloat *params )
{
    struct core_program *p = core_gs_program( program );
    if (!p) { es.GetUniformfv( program, location, params ); return; }
    if (location < 0 || location >= p->uniform_count) { core_error( GL_INVALID_OPERATION ); return; }
    if (p->uniforms[location].main >= 0) es.GetUniformfv( program, p->uniforms[location].main, params );
    else es.GetUniformfv( p->capture, p->uniforms[location].capture, params );
}
static void core_glGetUniformiv( GLuint program, GLint location, GLint *params )
{
    struct core_program *p = core_gs_program( program );
    if (!p) { es.GetUniformiv( program, location, params ); return; }
    if (location < 0 || location >= p->uniform_count) { core_error( GL_INVALID_OPERATION ); return; }
    if (p->uniforms[location].main >= 0) es.GetUniformiv( program, p->uniforms[location].main, params );
    else es.GetUniformiv( p->capture, p->uniforms[location].capture, params );
}

static void core_glGetProgramiv( GLuint program, GLenum pname, GLint *params )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    GLint other = 0;

    pthread_mutex_lock( &share->lock );
    p = core_program_find( program, FALSE );
    pthread_mutex_unlock( &share->lock );
    if (p && p->link_failed && pname == 0x8B82 ) { *params = GL_FALSE; return; }
    if (p && p->gs && pname == 0x8B85 ) { es.GetProgramiv( program, pname, params ); ++*params; return; }
    if (!p || !p->gs_linked) { es.GetProgramiv( program, pname, params ); return; }
    switch (pname)
    {
    case 0x8B86 : *params = p->active_count; break;
    case 0x8B87 :
        es.GetProgramiv( program, pname, params );
        es.GetProgramiv( p->capture, pname, &other );
        if (other > *params) *params = other;
        break;
    case 0x8B89 : case 0x8B8A :
        es.GetProgramiv( p->capture, pname, params );
        break;
    default: es.GetProgramiv( program, pname, params ); break;
    }
}

static void core_glGetProgramInfoLog( GLuint program, GLsizei size, GLsizei *length, GLchar *log )
{
    static const char failed[] = "ERROR: the program does not link with its geometry shader (the driver's log names the reason)\n";
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;

    pthread_mutex_lock( &share->lock );
    p = core_program_find( program, FALSE );
    pthread_mutex_unlock( &share->lock );
    if (!p || !p->link_failed) { es.GetProgramInfoLog( program, size, length, log ); return; }
    if (size > 0 && log)
    {
        size_t n = min( (size_t)size - 1, sizeof(failed) - 1 );
        memcpy( log, failed, n );
        log[n] = 0;
    }
    if (length) *length = size > 0 && log ? (GLsizei)strlen( log ) : 0;
}

static void core_glGetActiveUniform( GLuint program, GLuint index, GLsizei size, GLsizei *length, GLint *count, GLenum *type, GLchar *name )
{
    struct core_program *p = core_gs_program( program );
    if (!p) { es.GetActiveUniform( program, index, size, length, count, type, name ); return; }
    if (index >= (GLuint)p->active_count) { core_error( GL_INVALID_VALUE ); return; }
    es.GetActiveUniform( p->actives[index].program, p->actives[index].index, size, length, count, type, name );
}

static GLint core_glGetAttribLocation( GLuint program, const GLchar *name )
{
    struct core_program *p = core_gs_program( program );
    return es.GetAttribLocation( p ? p->capture : program, name );
}

static void core_glGetActiveAttrib( GLuint program, GLuint index, GLsizei size, GLsizei *length, GLint *count, GLenum *type, GLchar *name )
{
    struct core_program *p = core_gs_program( program );
    es.GetActiveAttrib( p ? p->capture : program, index, size, length, count, type, name );
}

static GLuint core_glGetUniformBlockIndex( GLuint program, const GLchar *name )
{
    struct core_program *p = core_gs_program( program );
    GLuint index = es.GetUniformBlockIndex( program, name );

    if (!p || index != 0xFFFFFFFFu) return index;
    index = es.GetUniformBlockIndex( p->capture, name );
    return index == 0xFFFFFFFFu ? index : 0x10000u + index;
}

static void core_glUniformBlockBinding( GLuint program, GLuint index, GLuint binding )
{
    struct core_program *p = core_gs_program( program );
    char name[256] = "";
    GLuint other;

    if (!p) { es.UniformBlockBinding( program, index, binding ); return; }
    if (index >= 0x10000u) { es.UniformBlockBinding( p->capture, index - 0x10000u, binding ); return; }
    es.UniformBlockBinding( program, index, binding );
    es.GetActiveUniformBlockName( program, index, sizeof(name), NULL, name );
    if (name[0] && (other = es.GetUniformBlockIndex( p->capture, name )) != 0xFFFFFFFFu)
        es.UniformBlockBinding( p->capture, other, binding );
}

static void core_glLinkProgram( GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct igxglsl_uniform_init *inits = NULL;
    GLuint shaders[8];
    GLsizei count = 0, i;
    GLint linked = 0, current = 0;
    int total = 0, n;

    GLuint capture = core_link( program ), targets[2];
    int pass;

    es.GetProgramiv( program, 0x8B82 , &linked );
    if (!linked) return;
    es.GetAttachedShaders( program, ARRAY_SIZE(shaders) - 1, &count, shaders );
    if (capture) shaders[count++] = core_program_gs( program );
    pthread_mutex_lock( &share->lock );
    for (i = 0; i < count; i++)
    {
        struct core_shader *s = core_shader_find( shaders[i], FALSE );
        struct igxglsl_uniform_init *grown;
        if (!s || !s->init_count) continue;
        if (!(grown = realloc( inits, (total + s->init_count) * sizeof(*inits) ))) break;
        inits = grown;
        for (n = 0; n < s->init_count; n++)
        {
            inits[total] = s->inits[n];
            inits[total++].name = strdup( s->inits[n].name );
        }
    }
    pthread_mutex_unlock( &share->lock );
    if (!total) return;
    es.GetIntegerv( 0x8B8D , &current );
    targets[0] = program;
    targets[1] = capture;
    for (pass = 0; pass < 2; pass++)
    {
    if (!targets[pass]) continue;
    es.UseProgram( targets[pass] );
    for (n = 0; n < total; n++)
    {
        const struct igxglsl_uniform_init *u = &inits[n];
        GLint location = u->name ? es.GetUniformLocation( targets[pass], u->name ) : -1;

        if (location >= 0)
        {
            if (u->columns > 1)
            {
                if (u->columns != u->rows || u->kind)
                    CORE_DIFFERS( "OpenGL core: the initial value of a non-square matrix uniform (%s) is not set\n", u->name );
                else if (u->columns == 2) es.UniformMatrix2fv( location, 1, GL_FALSE, u->f );
                else if (u->columns == 3) es.UniformMatrix3fv( location, 1, GL_FALSE, u->f );
                else es.UniformMatrix4fv( location, 1, GL_FALSE, u->f );
            }
            else if (u->kind == 0)
            {
                if (u->rows == 1) es.Uniform1fv( location, 1, u->f ); else if (u->rows == 2) es.Uniform2fv( location, 1, u->f );
                else if (u->rows == 3) es.Uniform3fv( location, 1, u->f ); else es.Uniform4fv( location, 1, u->f );
            }
            else if (u->kind == 2)
            {
                if (u->rows == 1) es.Uniform1uiv( location, 1, (const GLuint *)u->i ); else if (u->rows == 2) es.Uniform2uiv( location, 1, (const GLuint *)u->i );
                else if (u->rows == 3) es.Uniform3uiv( location, 1, (const GLuint *)u->i ); else es.Uniform4uiv( location, 1, (const GLuint *)u->i );
            }
            else
            {
                if (u->rows == 1) es.Uniform1iv( location, 1, u->i ); else if (u->rows == 2) es.Uniform2iv( location, 1, u->i );
                else if (u->rows == 3) es.Uniform3iv( location, 1, u->i ); else es.Uniform4iv( location, 1, u->i );
            }
        }
    }
    }
    for (n = 0; n < total; n++) free( inits[n].name );
    free( inits );
    es.UseProgram( current );
}

static void core_glClearDepth( GLdouble depth ) { es.ClearDepthf( (GLfloat)depth ); }
static void core_glDepthRange( GLdouble n, GLdouble f ) { es.DepthRangef( (GLfloat)n, (GLfloat)f ); }

static void core_glDrawBuffer( GLenum buf )
{
    if (buf == 0x0404 || buf == 0x0406 || buf == 0x0408 ||
        buf == 0x0402 || buf == 0x0400 )
        buf = 0x0405;
    es.DrawBuffers( 1, &buf );
}

static void core_glPolygonMode( GLenum face, GLenum mode )
{
    if (face != GL_FRONT_AND_BACK_) { core_error( GL_INVALID_ENUM ); return; }
    if (mode == GL_POINT_ || !es.PolygonModeANGLE)
    {
        if (mode != GL_FILL_) { CORE_UNPROVIDED( mode == GL_POINT_ ? "glPolygonMode(GL_POINT)" : "glPolygonMode(GL_LINE)" ); return; }
    }
    else es.PolygonModeANGLE( face, mode );
    ios_core->polygon_mode = mode;
}

static void core_glPointSize( GLfloat size )
{
    if (size <= 0.0f) { core_error( GL_INVALID_VALUE ); return; }
    ios_core->point_size = size;
    if (size != 1.0f)
        CORE_DIFFERS( "OpenGL core: glPointSize(%g) is not applied (points take the size the vertex shader writes, "
                      "1 when it writes none)\n", size );
}

static void core_glProvokingVertex( GLenum mode )
{
    if (es.ProvokingVertexANGLE) es.ProvokingVertexANGLE( mode );
    else if (mode != 0x8E4E ) CORE_UNPROVIDED( "glProvokingVertex(GL_FIRST_VERTEX_CONVENTION)" );
}

static GLenum core_buffer_target( GLenum target )
{
    struct ios_core_ctx *core = ios_core;
    GLuint want;

    if (target != GL_TEXTURE_BUFFER_ && target != GL_COPY_WRITE_BUFFER_) return target;
    want = target == GL_TEXTURE_BUFFER_ ? core->texture_buffer_binding : core->copy_write_binding;
    if (core->copy_write_actual != want) { es.BindBuffer( GL_COPY_WRITE_BUFFER_, want ); core->copy_write_actual = want; }
    return GL_COPY_WRITE_BUFFER_;
}

static void core_glBindBuffer( GLenum target, GLuint buffer )
{
    struct ios_core_ctx *core = ios_core;

    if (target == GL_TEXTURE_BUFFER_) core->texture_buffer_binding = buffer;
    else if (target == GL_COPY_WRITE_BUFFER_) core->copy_write_binding = buffer;
    else { es.BindBuffer( target, buffer ); return; }
    es.BindBuffer( GL_COPY_WRITE_BUFFER_, buffer );
    core->copy_write_actual = buffer;
}
static void *core_glMapBufferRange( GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access )
{
    return es.MapBufferRange( core_buffer_target( target ), offset, length, access );
}
static void core_glFlushMappedBufferRange( GLenum target, GLintptr offset, GLsizeiptr length )
{
    es.FlushMappedBufferRange( core_buffer_target( target ), offset, length );
}
static void core_glGetBufferParameteriv( GLenum target, GLenum pname, GLint *params )
{
    es.GetBufferParameteriv( core_buffer_target( target ), pname, params );
}
static void core_glGetBufferParameteri64v( GLenum target, GLenum pname, GLint64 *params )
{
    es.GetBufferParameteri64v( core_buffer_target( target ), pname, params );
}
static void core_glGetBufferPointerv( GLenum target, GLenum pname, void **params )
{
    es.GetBufferPointerv( core_buffer_target( target ), pname, params );
}

static void *core_glMapBuffer( GLenum target, GLenum access )
{
    GLint64 size = 0;
    GLbitfield bits;

    switch (access)
    {
    case 0x88B8 :  bits = 1; break;
    case 0x88B9 : bits = 2; break;
    case 0x88BA : bits = 3; break;
    default: core_error( GL_INVALID_ENUM ); return NULL;
    }
    target = core_buffer_target( target );
    es.GetBufferParameteri64v( target, GL_BUFFER_SIZE_, &size );
    if (size <= 0) { core_error( GL_INVALID_OPERATION ); return NULL; }
    return es.MapBufferRange( target, 0, (GLsizeiptr)size, bits );
}

static void core_glGetBufferSubData( GLenum target, GLintptr offset, GLsizeiptr size, void *data )
{
    void *ptr;

    if (!size) return;
    target = core_buffer_target( target );
    if (!(ptr = es.MapBufferRange( target, offset, size, 1 ))) return;
    memcpy( data, ptr, size );
    es.UnmapBuffer( target );
}

static void core_buffer_textures_sync(void);
static void core_tex_tight( BOOL begin, GLint saved[6] );

static void core_gs_texture( GLuint *texture, GLint *rows, GLint need, GLint internal, GLenum format, GLenum type )
{
    if (!*texture)
    {
        es.GenTextures( 1, texture );
        es.BindTexture( GL_TEXTURE_2D, *texture );
        es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
        es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
        es.TexParameteri( GL_TEXTURE_2D, 0x813D , 0 );
    }
    else es.BindTexture( GL_TEXTURE_2D, *texture );
    if (need < 1) need = 1;
    if (*rows < need)
    {
        es.TexImage2D( GL_TEXTURE_2D, 0, internal, CORE_BUFFER_TEXTURE_WIDTH, need, 0, format, type, NULL );
        *rows = need;
    }
}

static void core_gs_draw( GLenum mode, GLint first, GLsizei count, GLenum type, const void *indices, GLint base )
{
    struct ios_core_ctx *core = ios_core;
    struct core_program *p = core->gs_program;
    GLint prev_tfo = 0, prev_tfb = 0, prev_vao = 0, prev_active = 0, prev_unpack = 0, prev_tex[2] = { 0, 0 }, prev_sampler[2] = { 0, 0 };
    GLint saved[6], element_buffer = 0, assembly, prims, capture_first = first, capture_count = count, rows;
    GLuint *index_data = NULL;
    GLboolean discard;
    size_t floats, full, rest;
    int unit;

    switch (mode)
    {
    case GL_POINTS: assembly = 0; prims = p->gs_input == 1 ? count : -1; break;
    case GL_LINES: assembly = 0; prims = p->gs_input == 2 ? count / 2 : -1; break;
    case GL_LINE_STRIP: assembly = 1; prims = p->gs_input == 2 ? count - 1 : -1; break;
    case GL_LINE_LOOP: assembly = 3; prims = p->gs_input == 2 ? (count >= 2 ? count : 0) : -1; break;
    case GL_TRIANGLES: assembly = 0; prims = p->gs_input == 4 ? count / 3 : -1; break;
    case GL_TRIANGLE_STRIP: assembly = 1; prims = p->gs_input == 4 ? count - 2 : -1; break;
    case GL_TRIANGLE_FAN: assembly = 2; prims = p->gs_input == 4 ? count - 2 : -1; break;
    case 0x000A : assembly = 0; prims = p->gs_input == 3 ? count / 4 : -1; break;
    case 0x000B : assembly = 1; prims = p->gs_input == 3 ? count - 3 : -1; break;
    case 0x000C : assembly = 0; prims = p->gs_input == 5 ? count / 6 : -1; break;
    case 0x000D :
        CORE_UNPROVIDED( "a draw of GL_TRIANGLE_STRIP_ADJACENCY with a geometry shader" );
        return;
    default: core_error( GL_INVALID_ENUM ); return;
    }
    if (prims < 0) { core_error( GL_INVALID_OPERATION ); return; }
    if (prims == 0) return;

    if (type)
    {
        unsigned int size = type == GL_UNSIGNED_BYTE ? 1 : type == GL_UNSIGNED_SHORT ? 2 : 4;
        GLuint restart = type == GL_UNSIGNED_BYTE ? 0xffu : type == GL_UNSIGNED_SHORT ? 0xffffu : 0xffffffffu, low = 0xffffffffu, high = 0;
        const unsigned char *src;
        GLsizei i;

        if (core->primitive_restart && core->restart_index != restart) restart = core->restart_index;
        es.GetIntegerv( 0x8895, &element_buffer );
        if (!element_buffer) { core_error( GL_INVALID_OPERATION ); return; }
        rows = (count + CORE_BUFFER_TEXTURE_WIDTH - 1) / CORE_BUFFER_TEXTURE_WIDTH;
        if (!(index_data = calloc( (size_t)rows * CORE_BUFFER_TEXTURE_WIDTH, sizeof(*index_data) ))) { core_error( GL_OUT_OF_MEMORY ); return; }
        if (!(src = es.MapBufferRange( 0x8893, (GLintptr)indices, (GLsizeiptr)count * size, 1 )))
        {
            free( index_data );
            return;
        }
        for (i = 0; i < count; i++)
        {
            GLuint index = size == 1 ? src[i] : size == 2 ? ((const GLushort *)src)[i] : ((const GLuint *)src)[i];
            if (core->primitive_restart && index == restart)
            {
                CORE_DIFFERS( "OpenGL core: primitive restart inside a draw with a geometry shader is not provided; the "
                              "restart index is drawn as vertex 0 of the draw\n" );
                index_data[i] = 0xffffffffu;
                continue;
            }
            index_data[i] = index + (GLuint)base;
            if (index_data[i] < low) low = index_data[i];
            if (index_data[i] > high) high = index_data[i];
        }
        es.UnmapBuffer( 0x8893 );
        if (low > high) { free( index_data ); return; }
        for (i = 0; i < count; i++) index_data[i] = index_data[i] == 0xffffffffu ? 0 : index_data[i] - low;
        capture_first = (GLint)low;
        capture_count = (GLsizei)(high - low + 1);
    }

    if (!core->gs_unit)
    {
        es.GetIntegerv( 0x8B4D , &core->gs_unit );
        core->gs_unit -= 1;
        es.GenTransformFeedbacks( 1, &core->gs_tfo );
        es.GenBuffers( 1, &core->gs_buffer );
        es.GenVertexArrays( 1, &core->gs_vao );
    }
    unit = core->gs_unit;
    floats = (size_t)capture_count * p->gs_floats;

    es.GetIntegerv( 0x8E25 , &prev_tfo );
    es.GetIntegerv( 0x8C8F , &prev_tfb );
    discard = es.IsEnabled( 0x8C89 );
    es.BindTransformFeedback( 0x8E22, core->gs_tfo );
    es.BindBufferBase( 0x8C8E, 0, core->gs_buffer );
    es.BufferData( 0x8C8E, (GLsizeiptr)(floats * sizeof(GLfloat)), NULL, 0x88E2 );
    es.UseProgram( p->capture );
    if (!discard) es.Enable( 0x8C89 );
    es.BeginTransformFeedback( GL_POINTS );
    es.DrawArrays( GL_POINTS, capture_first, capture_count );
    es.EndTransformFeedback();
    if (!discard) es.Disable( 0x8C89 );
    es.BindBufferBase( 0x8C8E, 0, 0 );
    es.BindTransformFeedback( 0x8E22, prev_tfo );
    es.BindBuffer( 0x8C8E, prev_tfb );
    es.UseProgram( p->name );

    es.GetIntegerv( 0x84E0 , &prev_active );
    es.GetIntegerv( 0x88EF , &prev_unpack );
    core_tex_tight( TRUE, saved );
    es.ActiveTexture( 0x84C0 + unit );
    es.GetIntegerv( 0x8069, &prev_tex[0] );
    es.GetIntegerv( 0x8919 , &prev_sampler[0] );
    es.BindSampler( unit, 0 );
    es.BindBuffer( 0x88EC, 0 );
    core_gs_texture( &core->gs_texture, &core->gs_texture_rows, (GLint)((floats + CORE_BUFFER_TEXTURE_WIDTH - 1) / CORE_BUFFER_TEXTURE_WIDTH),
                     0x822E , 0x1903, GL_FLOAT );
    es.BindBuffer( 0x88EC, core->gs_buffer );
    full = floats / CORE_BUFFER_TEXTURE_WIDTH;
    rest = floats % CORE_BUFFER_TEXTURE_WIDTH;
    if (full) es.TexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, CORE_BUFFER_TEXTURE_WIDTH, (GLsizei)full, 0x1903, GL_FLOAT, NULL );
    if (rest) es.TexSubImage2D( GL_TEXTURE_2D, 0, 0, (GLint)full, (GLsizei)rest, 1, 0x1903, GL_FLOAT,
                                (const void *)(full * CORE_BUFFER_TEXTURE_WIDTH * sizeof(GLfloat)) );
    es.BindBuffer( 0x88EC, 0 );
    es.ActiveTexture( 0x84C0 + unit - 1 );
    es.GetIntegerv( 0x8069, &prev_tex[1] );
    es.GetIntegerv( 0x8919, &prev_sampler[1] );
    es.BindSampler( unit - 1, 0 );
    rows = index_data ? (count + CORE_BUFFER_TEXTURE_WIDTH - 1) / CORE_BUFFER_TEXTURE_WIDTH : 1;
    core_gs_texture( &core->gs_index_texture, &core->gs_index_rows, rows, 0x8236 , 0x8D94, GL_UNSIGNED_INT );
    if (index_data) es.TexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, CORE_BUFFER_TEXTURE_WIDTH, rows, 0x8D94, GL_UNSIGNED_INT, index_data );
    core_tex_tight( FALSE, saved );
    free( index_data );

    if (p->loc_capture >= 0) es.Uniform1i( p->loc_capture, unit );
    if (p->loc_index >= 0) es.Uniform1i( p->loc_index, unit - 1 );
    if (p->loc_indexed >= 0) es.Uniform1i( p->loc_indexed, type ? 1 : 0 );
    if (p->loc_mode >= 0) es.Uniform1i( p->loc_mode, assembly );
    if (p->loc_count >= 0) es.Uniform1i( p->loc_count, count );
    es.GetIntegerv( 0x85B5 , &prev_vao );
    es.BindVertexArray( core->gs_vao );
    es.DrawArrays( p->gs_output == 2 ? GL_TRIANGLES : p->gs_output == 1 ? GL_LINES : GL_POINTS, 0, prims * p->gs_per );
    es.BindVertexArray( prev_vao );

    es.BindTexture( GL_TEXTURE_2D, prev_tex[1] );
    es.BindSampler( unit - 1, prev_sampler[1] );
    es.ActiveTexture( 0x84C0 + unit );
    es.BindTexture( GL_TEXTURE_2D, prev_tex[0] );
    es.BindSampler( unit, prev_sampler[0] );
    es.ActiveTexture( prev_active );
    es.BindBuffer( 0x88EC, prev_unpack );
}


static inline void core_pre_draw(void)
{
    if (ios_core->share->buffer_textures) core_buffer_textures_sync();
}

static void core_glDrawArrays( GLenum mode, GLint first, GLsizei count )
{
    core_pre_draw();
    if (ios_core->gs_program) { core_gs_draw( mode, first, count, 0, NULL, 0 ); return; }
    es.DrawArrays( mode, first, count );
}
static void core_glDrawArraysInstanced( GLenum mode, GLint first, GLsizei count, GLsizei instances )
{
    core_pre_draw();
    if (ios_core->gs_program)
    {
        if (instances == 1) core_gs_draw( mode, first, count, 0, NULL, 0 );
        else if (instances > 1) CORE_UNPROVIDED( "instanced draws with a geometry shader" );
        return;
    }
    es.DrawArraysInstanced( mode, first, count, instances );
}

static void core_glBufferData( GLenum target, GLsizeiptr size, const void *data, GLenum usage )
{
    __atomic_add_fetch( &ios_core->share->buffer_gen, 1, __ATOMIC_SEQ_CST );
    es.BufferData( core_buffer_target( target ), size, data, usage );
}
static void core_glBufferSubData( GLenum target, GLintptr offset, GLsizeiptr size, const void *data )
{
    __atomic_add_fetch( &ios_core->share->buffer_gen, 1, __ATOMIC_SEQ_CST );
    es.BufferSubData( core_buffer_target( target ), offset, size, data );
}
static GLboolean core_glUnmapBuffer( GLenum target )
{
    __atomic_add_fetch( &ios_core->share->buffer_gen, 1, __ATOMIC_SEQ_CST );
    return es.UnmapBuffer( core_buffer_target( target ) );
}
static void core_glCopyBufferSubData( GLenum read, GLenum write, GLintptr read_offset, GLintptr write_offset, GLsizeiptr size )
{
    __atomic_add_fetch( &ios_core->share->buffer_gen, 1, __ATOMIC_SEQ_CST );
    if ((read == GL_TEXTURE_BUFFER_ || read == GL_COPY_WRITE_BUFFER_) && (write == GL_TEXTURE_BUFFER_ || write == GL_COPY_WRITE_BUFFER_) && read != write)
    {
        GLint prev_read = 0;
        GLuint source = read == GL_TEXTURE_BUFFER_ ? ios_core->texture_buffer_binding : ios_core->copy_write_binding;
        es.GetIntegerv( 0x8F36 , &prev_read );
        es.BindBuffer( 0x8F36, source );
        es.CopyBufferSubData( 0x8F36, core_buffer_target( write ), read_offset, write_offset, size );
        es.BindBuffer( 0x8F36, prev_read );
        return;
    }
    read = core_buffer_target( read );
    es.CopyBufferSubData( read, core_buffer_target( write ), read_offset, write_offset, size );
}
static void core_glEndTransformFeedback(void)
{
    __atomic_add_fetch( &ios_core->share->buffer_gen, 1, __ATOMIC_SEQ_CST );
    es.EndTransformFeedback();
}

static void core_draw_elements( GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances, GLint base )
{
    core_pre_draw();
    struct ios_core_ctx *core = ios_core;
    GLuint fixed = type == GL_UNSIGNED_BYTE ? 0xffu : type == GL_UNSIGNED_SHORT ? 0xffffu : 0xffffffffu;
    unsigned int size = type == GL_UNSIGNED_BYTE ? 1 : type == GL_UNSIGNED_SHORT ? 2 : 4;
    BOOL restart = core->primitive_restart, remap_restart = restart && core->restart_index != fixed;
    GLint element_buffer = 0;
    const unsigned char *src;
    GLuint *out;
    GLsizei i;

    if (type != GL_UNSIGNED_BYTE && type != GL_UNSIGNED_SHORT && type != GL_UNSIGNED_INT) { core_error( GL_INVALID_ENUM ); return; }
    if (count <= 0) { if (count < 0) core_error( GL_INVALID_VALUE ); return; }
    if (core->gs_program)
    {
        if (instances > 1) CORE_UNPROVIDED( "instanced draws with a geometry shader" );
        else core_gs_draw( mode, 0, count, type, indices, base );
        return;
    }
    if (!remap_restart && (!base || core->has_base_vertex))
    {
        if (base && instances >= 0) es.DrawElementsInstancedBaseVertexEXT( mode, count, type, indices, instances, base );
        else if (base) es.DrawElementsBaseVertexEXT( mode, count, type, indices, base );
        else if (instances >= 0) es.DrawElementsInstanced( mode, count, type, indices, instances );
        else es.DrawElements( mode, count, type, indices );
        return;
    }
    es.GetIntegerv( 0x8895 , &element_buffer );
    if (!element_buffer) { core_error( GL_INVALID_OPERATION ); return; }
    if (!(out = malloc( (size_t)count * sizeof(*out) ))) { core_error( GL_OUT_OF_MEMORY ); return; }
    if (!(src = es.MapBufferRange( 0x8893, (GLintptr)indices, (GLsizeiptr)count * size, 1 )))
    {
        free( out );
        return;
    }
    for (i = 0; i < count; i++)
    {
        GLuint index = size == 1 ? src[i] : size == 2 ? ((const GLushort *)src)[i] : ((const GLuint *)src)[i];
        out[i] = (restart && index == (remap_restart ? core->restart_index : fixed)) ? 0xffffffffu : index + (GLuint)base;
    }
    es.UnmapBuffer( 0x8893 );
    if (!core->index_buffer) es.GenBuffers( 1, &core->index_buffer );
    es.BindBuffer( 0x8893, core->index_buffer );
    es.BufferData( 0x8893, (GLsizeiptr)count * sizeof(*out), out, 0x88E0 );
    if (instances >= 0) es.DrawElementsInstanced( mode, count, GL_UNSIGNED_INT, NULL, instances );
    else es.DrawElements( mode, count, GL_UNSIGNED_INT, NULL );
    es.BindBuffer( 0x8893, element_buffer );
    free( out );
}

static void core_glDrawElements( GLenum mode, GLsizei count, GLenum type, const void *indices )
{
    core_draw_elements( mode, count, type, indices, -1, 0 );
}
static void core_glDrawRangeElements( GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const void *indices )
{
    (void)start; (void)end;
    core_draw_elements( mode, count, type, indices, -1, 0 );
}
static void core_glDrawElementsInstanced( GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances )
{
    if (instances < 0) { core_error( GL_INVALID_VALUE ); return; }
    core_draw_elements( mode, count, type, indices, instances, 0 );
}
static void core_glDrawElementsBaseVertex( GLenum mode, GLsizei count, GLenum type, const void *indices, GLint base )
{
    core_draw_elements( mode, count, type, indices, -1, base );
}
static void core_glDrawRangeElementsBaseVertex( GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type,
                                                const void *indices, GLint base )
{
    (void)start; (void)end;
    core_draw_elements( mode, count, type, indices, -1, base );
}
static void core_glDrawElementsInstancedBaseVertex( GLenum mode, GLsizei count, GLenum type, const void *indices,
                                                    GLsizei instances, GLint base )
{
    if (instances < 0) { core_error( GL_INVALID_VALUE ); return; }
    core_draw_elements( mode, count, type, indices, instances, base );
}
static void core_glMultiDrawArrays( GLenum mode, const GLint *first, const GLsizei *count, GLsizei drawcount )
{
    GLsizei i;
    for (i = 0; i < drawcount; i++) if (count[i] > 0) core_glDrawArrays( mode, first[i], count[i] );
}
static void core_glMultiDrawElements( GLenum mode, const GLsizei *count, GLenum type, const void *const *indices, GLsizei drawcount )
{
    GLsizei i;
    for (i = 0; i < drawcount; i++) if (count[i] > 0) core_draw_elements( mode, count[i], type, indices[i], -1, 0 );
}
static void core_glMultiDrawElementsBaseVertex( GLenum mode, const GLsizei *count, GLenum type, const void *const *indices,
                                                GLsizei drawcount, const GLint *base )
{
    GLsizei i;
    for (i = 0; i < drawcount; i++) if (count[i] > 0) core_draw_elements( mode, count[i], type, indices[i], -1, base[i] );
}
static void core_glPrimitiveRestartIndex( GLuint index ) { ios_core->restart_index = index; }

#define CORE_T1(target) ((target) == GL_TEXTURE_1D_ || (target) == GL_TEXTURE_BUFFER_ ? GL_TEXTURE_2D : (target))

static GLenum core_texture_target( GLuint name )
{
    struct ios_core_share *share = ios_core->share;
    struct core_texture *t;
    GLenum target = 0;

    pthread_mutex_lock( &share->lock );
    for (t = share->textures[name % CORE_TEXTURE_BUCKETS]; t; t = t->next) if (t->name == name) { target = t->target; break; }
    pthread_mutex_unlock( &share->lock );
    return target;
}

static void core_glBindTexture( GLenum target, GLuint texture )
{
    struct ios_core_share *share = ios_core->share;
    struct core_texture *t;

    if (target == 0x9100 && !ios_core->has_texture_multisample)
    {
        CORE_UNPROVIDED( "glBindTexture(GL_TEXTURE_2D_MULTISAMPLE) (this GPU has no multisample textures; multisampled renderbuffers work)" );
        return;
    }
    es.BindTexture( CORE_T1( target ), texture );
    if (!texture) return;
    if (target == GL_TEXTURE_1D_)
        CORE_DIFFERS( "OpenGL core: 1D textures are 2D textures of height 1 here; a texture unit's 1D and 2D bindings are one\n" );
    if (target == 0x8513 && !ios_core->seamless_cube)
        CORE_DIFFERS( "OpenGL core: cube maps are always filtered across faces (GL_TEXTURE_CUBE_MAP_SEAMLESS is "
                      "disabled, which is OpenGL's default)\n" );
    pthread_mutex_lock( &share->lock );
    for (t = share->textures[texture % CORE_TEXTURE_BUCKETS]; t; t = t->next) if (t->name == texture) break;
    if (!t && (t = calloc( 1, sizeof(*t) )))
    {
        t->name = texture;
        t->target = target;
        t->next = share->textures[texture % CORE_TEXTURE_BUCKETS];
        share->textures[texture % CORE_TEXTURE_BUCKETS] = t;
    }
    pthread_mutex_unlock( &share->lock );
}

static void core_glDeleteTextures( GLsizei n, const GLuint *textures )
{
    struct ios_core_share *share = ios_core->share;
    GLsizei i;

    es.DeleteTextures( n, textures );
    pthread_mutex_lock( &share->lock );
    for (i = 0; i < n; i++)
    {
        struct core_texture **p, *t;
        for (p = &share->textures[textures[i] % CORE_TEXTURE_BUCKETS]; (t = *p); p = &t->next)
            if (t->name == textures[i]) { *p = t->next; if (t->is_buffer) share->buffer_textures--; free( t ); break; }
    }
    pthread_mutex_unlock( &share->lock );
}

struct core_tex_format { GLenum internal, format, type; };
static const struct core_tex_format core_tex_formats[] =
{
    { 0x8229 , 0x1903, GL_UNSIGNED_BYTE }, { 0x822B , 0x8227, GL_UNSIGNED_BYTE },
    { 0x8051 , GL_RGB, GL_UNSIGNED_BYTE }, { 0x8058 , GL_RGBA, GL_UNSIGNED_BYTE },
    { 0x8C41 , GL_RGB, GL_UNSIGNED_BYTE }, { 0x8C43 , GL_RGBA, GL_UNSIGNED_BYTE },
    { 0x822D , 0x1903, 0x140B }, { 0x822F , 0x8227, 0x140B },
    { 0x881B , GL_RGB, 0x140B }, { 0x881A , GL_RGBA, 0x140B },
    { 0x822E , 0x1903, GL_FLOAT }, { 0x8230 , 0x8227, GL_FLOAT },
    { 0x8815 , GL_RGB, GL_FLOAT }, { 0x8814 , GL_RGBA, GL_FLOAT },
    { 0x8C3A , GL_RGB, 0x8C3B }, { 0x8C3D , GL_RGB, 0x8C3E },
    { 0x8059 , GL_RGBA, 0x8368 }, { 0x8057 , GL_RGBA, 0x8034 },
    { 0x8D62 , GL_RGB, 0x8363 }, { 0x8056 , GL_RGBA, 0x8033 },
    { 0x822A , 0x1903, GL_UNSIGNED_SHORT }, { 0x822C , 0x8227, GL_UNSIGNED_SHORT },
    { 0x805B , GL_RGBA, GL_UNSIGNED_SHORT },
    { 0x8231 , 0x8D94, GL_BYTE }, { 0x8232 , 0x8D94, GL_UNSIGNED_BYTE },
    { 0x8233 , 0x8D94, GL_SHORT }, { 0x8234 , 0x8D94, GL_UNSIGNED_SHORT },
    { 0x8235 , 0x8D94, GL_INT }, { 0x8236 , 0x8D94, GL_UNSIGNED_INT },
    { 0x8237 , 0x8228, GL_BYTE }, { 0x8238 , 0x8228, GL_UNSIGNED_BYTE },
    { 0x8239 , 0x8228, GL_SHORT }, { 0x823A , 0x8228, GL_UNSIGNED_SHORT },
    { 0x823B , 0x8228, GL_INT }, { 0x823C , 0x8228, GL_UNSIGNED_INT },
    { 0x8D8E , 0x8D99, GL_BYTE }, { 0x8D7C , 0x8D99, GL_UNSIGNED_BYTE },
    { 0x8D88 , 0x8D99, GL_SHORT }, { 0x8D76 , 0x8D99, GL_UNSIGNED_SHORT },
    { 0x8D82 , 0x8D99, GL_INT }, { 0x8D70 , 0x8D99, GL_UNSIGNED_INT },
    { 0x81A5 , 0x1902, GL_UNSIGNED_SHORT }, { 0x81A6 , 0x1902, GL_UNSIGNED_INT },
    { 0x8CAC , 0x1902, GL_FLOAT }, { 0x88F0 , 0x84F9, 0x84FA },
    { 0x8CAD , 0x84F9, 0x8DAD },
};

static const struct core_tex_format *core_tex_format_find( GLenum internal )
{
    unsigned int i;
    for (i = 0; i < ARRAY_SIZE(core_tex_formats); i++) if (core_tex_formats[i].internal == internal) return &core_tex_formats[i];
    return NULL;
}

static const void *core_unpack_source( const void *pixels, size_t size, BOOL *mapped )
{
    GLint buffer = 0, have = 0;

    *mapped = FALSE;
    es.GetIntegerv( 0x88EF , &buffer );
    if (!buffer) return pixels;
    es.GetBufferParameteriv( 0x88EC, 0x8764 , &have );
    if (!size || (size_t)pixels > (size_t)have || size > (size_t)have - (size_t)pixels) return NULL;
    pixels = es.MapBufferRange( 0x88EC, (GLintptr)pixels, (GLsizeiptr)size, 1 );
    *mapped = pixels != NULL;
    return pixels;
}

static void core_unpack_done( BOOL mapped )
{
    if (mapped) es.UnmapBuffer( 0x88EC );
}

static void *core_tex_convert( GLenum internal, GLenum *format, GLenum *type, GLsizei width, GLsizei height, GLsizei depth,
                               const void *pixels )
{
    GLint align = 4, row_length = 0, image_height = 0, skip_pixels = 0, skip_rows = 0, skip_images = 0;
    unsigned int in_channels, out_channels, order[4] = { 0, 1, 2, 3 }, x, c;
    BOOL bgr = FALSE, reversed = FALSE, internal_rgba, internal_rgb, mapped, volume = depth > 0;
    size_t in_stride, rows_per_image;
    unsigned char *out, *dst;
    GLsizei y, z;

    if (width <= 0 || height <= 0 || depth < 0) return NULL;
    if (!volume) depth = 1;
    switch (*format)
    {
    case GL_RGBA: in_channels = 4; break;
    case 0x80E1 : in_channels = 4; bgr = TRUE; break;
    case GL_RGB: in_channels = 3; break;
    case 0x80E0 : in_channels = 3; bgr = TRUE; break;
    default: return NULL;
    }
    if (*type == 0x8035 && in_channels == 4) reversed = TRUE;
    else if (*type != GL_UNSIGNED_BYTE && !(*type == 0x8367 && in_channels == 4)) return NULL;
    internal_rgba = internal == 0x8058 || internal == 0x8C43 || internal == GL_RGBA || internal == 0x80E1;
    internal_rgb = internal == 0x8051 || internal == 0x8C41 || internal == GL_RGB;
    out_channels = internal_rgba ? 4 : internal_rgb ? 3 : in_channels;
    if (!internal) out_channels = in_channels;
    if (!bgr && !reversed && *type == GL_UNSIGNED_BYTE && out_channels == in_channels) return NULL;

    es.GetIntegerv( 0x0CF5 , &align );
    es.GetIntegerv( 0x0CF2 , &row_length );
    if (volume) es.GetIntegerv( 0x806E , &image_height );
    es.GetIntegerv( 0x0CF4 , &skip_pixels );
    es.GetIntegerv( 0x0CF3 , &skip_rows );
    if (volume) es.GetIntegerv( 0x806D , &skip_images );
    in_stride = ((size_t)(row_length > 0 ? row_length : width) * in_channels + align - 1) / align * align;
    rows_per_image = image_height > 0 ? (size_t)image_height : (size_t)height;
    if (!(pixels = core_unpack_source( pixels, (((size_t)depth - 1 + skip_images) * rows_per_image + height - 1 + skip_rows) * in_stride +
                                               ((size_t)skip_pixels + width) * in_channels, &mapped ))) return NULL;
    if (!(out = malloc( (size_t)width * height * depth * out_channels ))) { core_unpack_done( mapped ); return NULL; }
    if (reversed) { order[0] = bgr ? 1 : 3; order[1] = 2; order[2] = bgr ? 3 : 1; order[3] = 0; }
    else if (bgr) { order[0] = 2; order[2] = 0; }
    dst = out;
    for (z = 0; z < depth; z++)
    {
        for (y = 0; y < height; y++)
        {
            const unsigned char *src = (const unsigned char *)pixels + ((size_t)(z + skip_images) * rows_per_image + y + skip_rows) * in_stride +
                                       (size_t)skip_pixels * in_channels;
            for (x = 0; x < (unsigned int)width; x++, src += in_channels, dst += out_channels)
                for (c = 0; c < out_channels; c++) dst[c] = c < in_channels ? src[order[c]] : 255;
        }
    }
    core_unpack_done( mapped );
    *format = out_channels == 4 ? GL_RGBA : GL_RGB;
    *type = GL_UNSIGNED_BYTE;
    return out;
}

static void *core_tex_convert_depth( GLint internal, GLenum *format, GLenum *type, GLsizei width, GLsizei height, const void *pixels )
{
    GLint row_length = 0, skip_pixels = 0, skip_rows = 0;
    GLuint *out;
    GLsizei x, y;
    BOOL mapped;

    if (width <= 0 || height <= 0 || *format != 0x1902 || *type != GL_FLOAT) return NULL;
    if (internal != 0x81A5 && internal != 0x81A6) return NULL;
    es.GetIntegerv( 0x0CF2, &row_length );
    es.GetIntegerv( 0x0CF4, &skip_pixels );
    es.GetIntegerv( 0x0CF3, &skip_rows );
    if (!(pixels = core_unpack_source( pixels, (((size_t)height - 1 + skip_rows) * (row_length > 0 ? row_length : width) +
                                                skip_pixels + width) * sizeof(GLfloat), &mapped ))) return NULL;
    if (!(out = malloc( (size_t)width * height * sizeof(*out) ))) { core_unpack_done( mapped ); return NULL; }
    for (y = 0; y < height; y++)
    {
        const GLfloat *src = (const GLfloat *)pixels + (size_t)(y + skip_rows) * (row_length > 0 ? row_length : width) + skip_pixels;
        for (x = 0; x < width; x++)
        {
            GLfloat v = src[x];
            out[(size_t)y * width + x] = v <= 0.0f ? 0 : v >= 1.0f ? 0xffffffffu : (GLuint)((double)v * 4294967295.0 + 0.5);
        }
    }
    core_unpack_done( mapped );
    *type = GL_UNSIGNED_INT;
    return out;
}

static GLfloat core_half_to_float( unsigned short h )
{
    unsigned int sign = (h >> 15) & 1, exponent = (h >> 10) & 0x1f, mantissa = h & 0x3ff;
    union { unsigned int u; GLfloat f; } v;

    if (!exponent)
    {
        if (!mantissa) { v.u = sign << 31; return v.f; }
        while (!(mantissa & 0x400)) { mantissa <<= 1; exponent--; }
        exponent++; mantissa &= 0x3ff;
    }
    else if (exponent == 31) { v.u = (sign << 31) | 0x7f800000u | (mantissa << 13); return v.f; }
    v.u = (sign << 31) | ((exponent + 112) << 23) | (mantissa << 13);
    return v.f;
}

static void *core_tex_convert_rgb_to_rgba_float( GLenum *format, GLenum *type, GLsizei width, GLsizei height, const void *pixels )
{
    GLint row_length = 0, skip_pixels = 0, skip_rows = 0, alignment = 4;
    size_t bpp, stride;
    BOOL mapped;
    GLfloat *out;
    GLsizei x, y;

    if (width <= 0 || height <= 0 || *format != GL_RGB) return NULL;
    if (*type == 0x8C3E ) bpp = 4;
    else if (*type == GL_FLOAT) bpp = 12;
    else if (*type == 0x140B ) bpp = 6;
    else return NULL;
    es.GetIntegerv( 0x0CF2, &row_length );
    es.GetIntegerv( 0x0CF4, &skip_pixels );
    es.GetIntegerv( 0x0CF3, &skip_rows );
    es.GetIntegerv( 0x0CF5, &alignment );
    if (alignment < 1) alignment = 1;
    stride = (size_t)(row_length > 0 ? row_length : width) * bpp;
    stride = (stride + alignment - 1) / alignment * alignment;
    if (!(pixels = core_unpack_source( pixels, ((size_t)height - 1 + skip_rows) * stride + ((size_t)skip_pixels + width) * bpp, &mapped )))
        return NULL;
    if (!(out = malloc( (size_t)width * height * 4 * sizeof(*out) ))) { core_unpack_done( mapped ); return NULL; }
    for (y = 0; y < height; y++)
    {
        const unsigned char *src = (const unsigned char *)pixels + (size_t)(y + skip_rows) * stride + (size_t)skip_pixels * bpp;
        GLfloat *dst = out + (size_t)y * width * 4;
        for (x = 0; x < width; x++, src += bpp, dst += 4)
        {
            if (bpp == 4)
            {
                unsigned int v;
                GLfloat scale;
                memcpy( &v, src, 4 );
                scale = (GLfloat)(1u << (v >> 27)) / 16777216.0f;
                dst[0] = (v & 0x1ff) * scale; dst[1] = ((v >> 9) & 0x1ff) * scale; dst[2] = ((v >> 18) & 0x1ff) * scale;
            }
            else if (bpp == 12) memcpy( dst, src, 12 );
            else
            {
                unsigned short h[3];
                memcpy( h, src, 6 );
                dst[0] = core_half_to_float( h[0] ); dst[1] = core_half_to_float( h[1] ); dst[2] = core_half_to_float( h[2] );
            }
            dst[3] = 1.0f;
        }
    }
    core_unpack_done( mapped );
    *format = GL_RGBA;
    *type = GL_FLOAT;
    return out;
}

static void core_tex_tight( BOOL begin, GLint saved[6] )
{
    static const GLenum names[6] = { 0x0CF5, 0x0CF2, 0x806E, 0x0CF4, 0x0CF3, 0x806D };
    unsigned int i;

    if (begin)
    {
        for (i = 0; i < 6; i++) es.GetIntegerv( names[i], &saved[i] );
        es.PixelStorei( names[0], 1 );
        for (i = 1; i < 6; i++) es.PixelStorei( names[i], 0 );
    }
    else for (i = 0; i < 6; i++) es.PixelStorei( names[i], saved[i] );
}

static void core_tex_converted( BOOL begin, GLint saved[7] )
{
    if (begin)
    {
        es.GetIntegerv( 0x88EF, &saved[6] );
        if (saved[6]) es.BindBuffer( 0x88EC, 0 );
        core_tex_tight( TRUE, saved );
        return;
    }
    core_tex_tight( FALSE, saved );
    if (saved[6]) es.BindBuffer( 0x88EC, saved[6] );
}

static unsigned int core_format_texel_bytes( const struct core_tex_format *f )
{
    unsigned int channels, size;
    switch (f->format)
    {
    case 0x1903: case 0x8D94: channels = 1; break;
    case 0x8227: case 0x8228: channels = 2; break;
    case GL_RGBA: case 0x8D99: channels = 4; break;
    default: return 0;
    }
    switch (f->type)
    {
    case GL_BYTE: case GL_UNSIGNED_BYTE: size = 1; break;
    case GL_SHORT: case GL_UNSIGNED_SHORT: case 0x140B: size = 2; break;
    case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: size = 4; break;
    default: return 0;
    }
    return channels * size;
}

static void core_buffer_texture_copy( struct core_texture *t, unsigned int gen )
{
    const struct core_tex_format *f = core_tex_format_find( t->buffer_internal );
    unsigned int bytes = f ? core_format_texel_bytes( f ) : 0;
    GLint prev_texture = 0, prev_unpack = 0, size = 0, saved[6], h;
    size_t available, texels, rows, rest;

    t->buffer_gen = gen;
    if (!t->buffer) return;
    if (!bytes)
    {
        static int once;
        if (!once++) ERR( "OpenGL core: a buffer texture of internal format %#x is not provided; it is not updated\n", t->buffer_internal );
        return;
    }
    es.GetIntegerv( 0x8069, &prev_texture );
    es.GetIntegerv( 0x88EF, &prev_unpack );
    es.BindBuffer( 0x88EC, t->buffer );
    es.GetBufferParameteriv( 0x88EC, 0x8764 , &size );
    available = (size_t)size > (size_t)t->buffer_offset ? (size_t)size - t->buffer_offset : 0;
    if (t->buffer_size && (size_t)t->buffer_size < available) available = t->buffer_size;
    texels = available / bytes;
    h = (GLint)((texels + CORE_BUFFER_TEXTURE_WIDTH - 1) / CORE_BUFFER_TEXTURE_WIDTH);
    if (h < 1) h = 1;
    es.BindTexture( GL_TEXTURE_2D, t->name );
    core_tex_tight( TRUE, saved );
    if (t->buffer_w != CORE_BUFFER_TEXTURE_WIDTH || t->buffer_h != h)
    {
        es.BindBuffer( 0x88EC, 0 );
        es.TexImage2D( GL_TEXTURE_2D, 0, t->buffer_internal, CORE_BUFFER_TEXTURE_WIDTH, h, 0, f->format, f->type, NULL );
        es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
        es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
        es.TexParameteri( GL_TEXTURE_2D, 0x813D , 0 );
        es.BindBuffer( 0x88EC, t->buffer );
        t->buffer_w = CORE_BUFFER_TEXTURE_WIDTH;
        t->buffer_h = h;
    }
    rows = texels / CORE_BUFFER_TEXTURE_WIDTH;
    rest = texels % CORE_BUFFER_TEXTURE_WIDTH;
    if (rows) es.TexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, CORE_BUFFER_TEXTURE_WIDTH, (GLsizei)rows, f->format, f->type,
                                (const void *)(size_t)t->buffer_offset );
    if (rest) es.TexSubImage2D( GL_TEXTURE_2D, 0, 0, (GLint)rows, (GLsizei)rest, 1, f->format, f->type,
                                (const void *)((size_t)t->buffer_offset + rows * CORE_BUFFER_TEXTURE_WIDTH * bytes) );
    core_tex_tight( FALSE, saved );
    es.BindTexture( GL_TEXTURE_2D, prev_texture );
    es.BindBuffer( 0x88EC, prev_unpack );
}

static void core_buffer_textures_sync(void)
{
    struct ios_core_share *share = ios_core->share;
    unsigned int gen = __atomic_load_n( &share->buffer_gen, __ATOMIC_SEQ_CST ), i;
    struct core_texture *t;

    pthread_mutex_lock( &share->lock );
    for (i = 0; i < CORE_TEXTURE_BUCKETS; i++)
        for (t = share->textures[i]; t; t = t->next)
            if (t->is_buffer && t->buffer_gen != gen) core_buffer_texture_copy( t, gen );
    pthread_mutex_unlock( &share->lock );
}

static void core_glTexBufferRange( GLenum target, GLenum internal, GLuint buffer, GLintptr offset, GLsizeiptr size )
{
    struct ios_core_share *share = ios_core->share;
    struct core_texture *t;
    GLint name = 0;

    if (target != GL_TEXTURE_BUFFER_) { core_error( GL_INVALID_ENUM ); return; }
    es.GetIntegerv( 0x8069, &name );
    pthread_mutex_lock( &share->lock );
    for (t = share->textures[(GLuint)name % CORE_TEXTURE_BUCKETS]; t; t = t->next) if (t->name == (GLuint)name) break;
    if (!t || t->target != GL_TEXTURE_BUFFER_) core_error( GL_INVALID_OPERATION );
    else
    {
        if (!t->is_buffer) { t->is_buffer = TRUE; share->buffer_textures++; }
        t->buffer = buffer;
        t->buffer_internal = internal;
        t->buffer_offset = offset;
        t->buffer_size = size;
        t->buffer_gen = __atomic_load_n( &share->buffer_gen, __ATOMIC_SEQ_CST ) - 1;
    }
    pthread_mutex_unlock( &share->lock );
}

static void core_glTexBuffer( GLenum target, GLenum internal, GLuint buffer )
{
    core_glTexBufferRange( target, internal, buffer, 0, 0 );
}

static void core_tex_alloc_format( GLint *internal, GLenum *format, GLenum *type, const void *pixels )
{
    const struct core_tex_format *f;
    GLint unpack_buffer = 0;

    if (*internal == 0x1902 && *type == GL_FLOAT) *internal = 0x8CAC;
    if (*internal == 0x80E1 ) *internal = 0x8058;
    if (pixels) return;
    es.GetIntegerv( 0x88EF, &unpack_buffer );
    if (unpack_buffer) return;
    if ((f = core_tex_format_find( *internal ))) { *format = f->format; *type = f->type; }
}

static void core_glTexImage2D( GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height, GLint border,
                               GLenum format, GLenum type, const void *pixels )
{
    GLint saved[7];
    void *converted;

    void *rgba = NULL;

    if (internal == 0x8C3D && ios_core->rgb9e5_as_rgba16f)
    {
        internal = 0x881A;
        es.GetIntegerv( 0x88EF, &saved[6] );
        if (!(rgba = core_tex_convert_rgb_to_rgba_float( &format, &type, width, height, pixels )) && (pixels || saved[6]))
            CORE_DIFFERS( "OpenGL core: data of format %#x type %#x for a GL_RGB9_E5 texture is not converted\n", format, type );
    }
    core_tex_alloc_format( &internal, &format, &type, pixels );
    if ((converted = rgba) ||
        (converted = core_tex_convert( internal, &format, &type, width, height, 0, pixels )) ||
        (converted = core_tex_convert_depth( internal, &format, &type, width, height, pixels )))
    {
        core_tex_converted( TRUE, saved );
        es.TexImage2D( target, level, internal, width, height, border, format, type, converted );
        core_tex_converted( FALSE, saved );
        free( converted );
    }
    else es.TexImage2D( target, level, internal, width, height, border, format, type, pixels );
}

static void core_glTexSubImage2D( GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format,
                                  GLenum type, const void *pixels )
{
    GLint saved[7], internal = 0;
    void *converted;

    if (es.GetTexLevelParameterivANGLE) es.GetTexLevelParameterivANGLE( target, level, 0x1003, &internal );
    if ((internal == 0x881A && ios_core->rgb9e5_as_rgba16f &&
         (converted = core_tex_convert_rgb_to_rgba_float( &format, &type, width, height, pixels ))) ||
        (converted = core_tex_convert( internal, &format, &type, width, height, 0, pixels )) ||
        (converted = core_tex_convert_depth( internal, &format, &type, width, height, pixels )))
    {
        core_tex_converted( TRUE, saved );
        es.TexSubImage2D( target, level, x, y, width, height, format, type, converted );
        core_tex_converted( FALSE, saved );
        free( converted );
    }
    else es.TexSubImage2D( target, level, x, y, width, height, format, type, pixels );
}

static void core_glTexImage3D( GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height, GLsizei depth,
                               GLint border, GLenum format, GLenum type, const void *pixels )
{
    GLint saved[7];
    void *converted;

    core_tex_alloc_format( &internal, &format, &type, pixels );
    if ((converted = core_tex_convert( internal, &format, &type, width, height, depth, pixels )))
    {
        core_tex_converted( TRUE, saved );
        es.TexImage3D( target, level, internal, width, height, depth, border, format, type, converted );
        core_tex_converted( FALSE, saved );
        free( converted );
    }
    else es.TexImage3D( target, level, internal, width, height, depth, border, format, type, pixels );
}

static void core_glTexSubImage3D( GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                                  GLsizei depth, GLenum format, GLenum type, const void *pixels )
{
    GLint saved[7], internal = 0;
    void *converted;

    if (es.GetTexLevelParameterivANGLE) es.GetTexLevelParameterivANGLE( target, level, 0x1003, &internal );
    if ((converted = core_tex_convert( internal, &format, &type, width, height, depth, pixels )))
    {
        core_tex_converted( TRUE, saved );
        es.TexSubImage3D( target, level, x, y, z, width, height, depth, format, type, converted );
        core_tex_converted( FALSE, saved );
        free( converted );
    }
    else es.TexSubImage3D( target, level, x, y, z, width, height, depth, format, type, pixels );
}

static void core_glTexImage1D( GLenum target, GLint level, GLint internal, GLsizei width, GLint border, GLenum format,
                               GLenum type, const void *pixels )
{
    if (target != GL_TEXTURE_1D_) { core_error( GL_INVALID_ENUM ); return; }
    core_glTexImage2D( GL_TEXTURE_2D, level, internal, width, 1, border, format, type, pixels );
}
static void core_glTexSubImage1D( GLenum target, GLint level, GLint x, GLsizei width, GLenum format, GLenum type, const void *pixels )
{
    if (target != GL_TEXTURE_1D_) { core_error( GL_INVALID_ENUM ); return; }
    core_glTexSubImage2D( GL_TEXTURE_2D, level, x, 0, width, 1, format, type, pixels );
}
static void core_glTexStorage1D( GLenum target, GLsizei levels, GLenum internal, GLsizei width )
{
    if (target != GL_TEXTURE_1D_) { core_error( GL_INVALID_ENUM ); return; }
    es.TexStorage2D( GL_TEXTURE_2D, levels, internal, width, 1 );
}
static void core_glCopyTexSubImage1D( GLenum target, GLint level, GLint xoffset, GLint x, GLint y, GLsizei width )
{
    if (target != GL_TEXTURE_1D_) { core_error( GL_INVALID_ENUM ); return; }
    es.CopyTexSubImage2D( GL_TEXTURE_2D, level, xoffset, 0, x, y, width, 1 );
}
static void core_glFramebufferTexture1D( GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level )
{
    es.FramebufferTexture2D( target, attachment, CORE_T1( textarget ), texture, level );
}
static void core_glGetTexParameteriv( GLenum target, GLenum pname, GLint *params ) { es.GetTexParameteriv( CORE_T1( target ), pname, params ); }
static void core_glGetTexParameterfv( GLenum target, GLenum pname, GLfloat *params ) { es.GetTexParameterfv( CORE_T1( target ), pname, params ); }
static void core_glGetTexLevelParameteriv( GLenum target, GLint level, GLenum pname, GLint *params )
{
    if (!es.GetTexLevelParameterivANGLE) { CORE_UNPROVIDED( "glGetTexLevelParameteriv" ); return; }
    es.GetTexLevelParameterivANGLE( CORE_T1( target ), level, pname, params );
}
static void core_glGetTexLevelParameterfv( GLenum target, GLint level, GLenum pname, GLfloat *params )
{
    if (!es.GetTexLevelParameterfvANGLE) { CORE_UNPROVIDED( "glGetTexLevelParameterfv" ); return; }
    es.GetTexLevelParameterfvANGLE( CORE_T1( target ), level, pname, params );
}

static void core_glTexImage2DMultisample( GLenum target, GLsizei samples, GLenum internal, GLsizei width, GLsizei height,
                                          GLboolean fixed_locations )
{
    GLint immutable = 0, max_samples = 0;

    if (target != 0x9100) { CORE_UNPROVIDED( "glTexImage2DMultisample of a multisample array texture" ); return; }
    if (!ios_core->has_texture_multisample) { CORE_UNPROVIDED( "glTexImage2DMultisample (this GPU has no multisample textures; multisampled renderbuffers work)" ); return; }
    es.GetTexParameteriv( 0x9100, 0x912F , &immutable );
    if (immutable) { CORE_UNPROVIDED( "glTexImage2DMultisample on a texture that already has multisample storage" ); return; }
    if (internal == GL_RGBA) internal = 0x8058;
    else if (internal == GL_RGB) internal = 0x8051;
    else if (internal == 0x1902 ) internal = 0x81A6;
    else if (internal == 0x84F9 ) internal = 0x88F0;
    es.GetIntegerv( 0x8D57 , &max_samples );
    if (samples > max_samples) { core_error( GL_INVALID_VALUE ); return; }
    es.TexStorage2DMultisampleANGLE( 0x9100, samples, internal, width, height, fixed_locations );
}

static BOOL core_mipmap_cpu( GLint internal )
{
    GLint texture = 0, width = 0, height = 0, prev_read = 0, prev_buffer = 0, prev_unpack = 0, prev_pack = 0, saved[6], pack[4];
    static const GLenum pack_names[4] = { 0x0D05, 0x0D02, 0x0D03, 0x0D04 };
    unsigned int channels = internal == 0x822E ? 1 : internal == 0x8230 ? 2 : 4, i, c;
    GLenum format = channels == 1 ? 0x1903 : channels == 2 ? 0x8227 : GL_RGBA;
    GLfloat *src, *dst, *upload;
    GLuint fbo = 0;
    GLint level, x, y;
    BOOL ok = FALSE;

    es.GetIntegerv( 0x8069, &texture );
    es.GetTexLevelParameterivANGLE( GL_TEXTURE_2D, 0, 0x1000, &width );
    es.GetTexLevelParameterivANGLE( GL_TEXTURE_2D, 0, 0x1001, &height );
    if (!texture || width <= 0 || height <= 0) return FALSE;
    if (!(src = malloc( (size_t)width * height * 4 * sizeof(*src) * 2 ))) return FALSE;
    dst = src + (size_t)width * height * 4;
    upload = dst;

    es.GetIntegerv( 0x8CAA, &prev_read );
    es.GetIntegerv( 0x0C02, &prev_buffer );
    es.GetIntegerv( 0x88ED, &prev_pack );
    es.GetIntegerv( 0x88EF, &prev_unpack );
    for (i = 0; i < 4; i++) es.GetIntegerv( pack_names[i], &pack[i] );
    es.GenFramebuffers( 1, &fbo );
    es.BindFramebuffer( 0x8CA8, fbo );
    es.FramebufferTexture2D( 0x8CA8, 0x8CE0, GL_TEXTURE_2D, texture, 0 );
    if (es.CheckFramebufferStatus( 0x8CA8 ) != 0x8CD5) goto done;
    if (prev_pack) es.BindBuffer( 0x88EB, 0 );
    if (prev_unpack) es.BindBuffer( 0x88EC, 0 );
    es.ReadBuffer( 0x8CE0 );
    es.PixelStorei( 0x0D05, 1 ); es.PixelStorei( 0x0D02, 0 ); es.PixelStorei( 0x0D03, 0 ); es.PixelStorei( 0x0D04, 0 );
    ios_core->probing = TRUE;
    es.ReadPixels( 0, 0, width, height, GL_RGBA, GL_FLOAT, src );
    ok = !es.GetError();
    ios_core->probing = FALSE;
    for (i = 0; i < 4; i++) es.PixelStorei( pack_names[i], pack[i] );
    if (ok)
    {
        core_tex_tight( TRUE, saved );
        for (level = 1; width > 1 || height > 1; level++)
        {
            GLint w = width > 1 ? width / 2 : 1, h = height > 1 ? height / 2 : 1;
            GLfloat *swap;
            for (y = 0; y < h; y++) for (x = 0; x < w; x++)
            {
                GLint x0 = x * 2 < width ? x * 2 : width - 1, x1 = x * 2 + 1 < width ? x * 2 + 1 : width - 1;
                GLint y0 = y * 2 < height ? y * 2 : height - 1, y1 = y * 2 + 1 < height ? y * 2 + 1 : height - 1;
                for (c = 0; c < 4; c++)
                    dst[((size_t)y * w + x) * 4 + c] = 0.25f * (src[((size_t)y0 * width + x0) * 4 + c] + src[((size_t)y0 * width + x1) * 4 + c] +
                                                                src[((size_t)y1 * width + x0) * 4 + c] + src[((size_t)y1 * width + x1) * 4 + c]);
            }
            upload = dst;
            if (channels != 4)
            {
                upload = src;
                for (i = 0; i < (unsigned int)(w * h); i++) for (c = 0; c < channels; c++) upload[i * channels + c] = dst[i * 4 + c];
            }
            es.TexImage2D( GL_TEXTURE_2D, level, internal, w, h, 0, format, GL_FLOAT, upload );
            swap = src; src = dst; dst = swap;
            width = w; height = h;
        }
        core_tex_tight( FALSE, saved );
    }
    if (prev_pack) es.BindBuffer( 0x88EB, prev_pack );
    if (prev_unpack) es.BindBuffer( 0x88EC, prev_unpack );
done:
    es.BindFramebuffer( 0x8CA8, prev_read );
    es.DeleteFramebuffers( 1, &fbo );
    free( src < dst ? src : dst );
    return ok;
}

static void core_glGenerateMipmap( GLenum target )
{
    GLint internal = 0;

    target = CORE_T1( target );
    if (es.GetTexLevelParameterivANGLE)
        es.GetTexLevelParameterivANGLE( target == 0x8513 ? 0x8515 : target, 0, 0x1003, &internal );
    ios_core->last_mip_format = internal;
    if (ios_core->mip32f_cpu && target == GL_TEXTURE_2D && (internal == 0x822E || internal == 0x8230 || internal == 0x8814) &&
        core_mipmap_cpu( internal ))
        return;
    es.GenerateMipmap( target );
}

static void core_glTexParameteri( GLenum target, GLenum pname, GLint param )
{
    target = CORE_T1( target );
    if (pname == GL_TEXTURE_LOD_BIAS_ && param) { CORE_UNPROVIDED( "glTexParameter(GL_TEXTURE_LOD_BIAS) other than 0" ); return; }
    if (pname == GL_TEXTURE_LOD_BIAS_) return;
    es.TexParameteri( target, pname, param );
}
static void core_glTexParameterf( GLenum target, GLenum pname, GLfloat param )
{
    target = CORE_T1( target );
    if (pname == GL_TEXTURE_LOD_BIAS_ && param != 0.0f) { CORE_UNPROVIDED( "glTexParameter(GL_TEXTURE_LOD_BIAS) other than 0" ); return; }
    if (pname == GL_TEXTURE_LOD_BIAS_) return;
    es.TexParameterf( target, pname, param );
}
static void core_glTexParameteriv( GLenum target, GLenum pname, const GLint *params )
{
    int i;
    target = CORE_T1( target );
    if (pname == GL_TEXTURE_SWIZZLE_RGBA_) { for (i = 0; i < 4; i++) es.TexParameteri( target, GL_TEXTURE_SWIZZLE_R_ + i, params[i] ); return; }
    if (pname == GL_TEXTURE_LOD_BIAS_) { core_glTexParameteri( target, pname, params[0] ); return; }
    es.TexParameteriv( target, pname, params );
}
static void core_glTexParameterfv( GLenum target, GLenum pname, const GLfloat *params )
{
    int i;
    target = CORE_T1( target );
    if (pname == GL_TEXTURE_SWIZZLE_RGBA_) { for (i = 0; i < 4; i++) es.TexParameteri( target, GL_TEXTURE_SWIZZLE_R_ + i, (GLint)params[i] ); return; }
    if (pname == GL_TEXTURE_LOD_BIAS_) { core_glTexParameterf( target, pname, params[0] ); return; }
    es.TexParameterfv( target, pname, params );
}

static void core_glFramebufferTexture( GLenum target, GLenum attachment, GLuint texture, GLint level )
{
    GLenum kind = texture ? core_texture_target( texture ) : GL_TEXTURE_2D;

    if (kind == GL_TEXTURE_2D || kind == GL_TEXTURE_1D_) es.FramebufferTexture2D( target, attachment, GL_TEXTURE_2D, texture, level );
    else if (kind == 0x9100 ) es.FramebufferTexture2D( target, attachment, 0x9100, texture, level );
    else CORE_UNPROVIDED( "glFramebufferTexture with a cube, array or 3D texture (layered rendering)" );
}

static unsigned int core_pack_format( GLenum format, GLenum *type, const unsigned char **order )
{
    static const unsigned char rgba[4] = { 0, 1, 2, 3 }, bgra[4] = { 2, 1, 0, 3 }, abgr[4] = { 3, 2, 1, 0 }, argb[4] = { 3, 0, 1, 2 };
    unsigned int channels;

    *order = rgba;
    switch (format)
    {
    case GL_RGBA: channels = 4; break;
    case 0x80E1 : channels = 4; *order = bgra; break;
    case GL_RGB: channels = 3; break;
    case 0x80E0 : channels = 3; *order = bgra; break;
    case 0x8227 : channels = 2; break;
    case 0x1903 : channels = 1; break;
    default: return 0;
    }
    if (*type == 0x8035 && channels == 4) *order = format == GL_RGBA ? abgr : argb;
    else if (*type != GL_UNSIGNED_BYTE && *type != GL_FLOAT && !(*type == 0x8367 && channels == 4)) return 0;
    if (*type != GL_FLOAT) *type = GL_UNSIGNED_BYTE;
    return channels;
}

static void core_pack_read( GLint x0, GLint y0, GLsizei width, GLsizei height, BOOL as_float, GLenum type, unsigned int channels,
                            const unsigned char *order, void *pixels )
{
    static const GLenum names[4] = { 0x0D05 , 0x0D02 , 0x0D03 , 0x0D04 };
    size_t pixel = channels * (type == GL_FLOAT ? sizeof(GLfloat) : 1), stride, size;
    GLint state[4] = { 4 }, buffer = 0, have = 0;
    unsigned char *target = pixels;
    unsigned int i, c;
    GLsizei x, y;
    GLenum error;
    void *rgba;

    if (width <= 0 || height <= 0) { if (width < 0 || height < 0) core_error( GL_INVALID_VALUE ); return; }
    while ((error = es.GetError())) core_error( error );
    if (!(rgba = calloc( (size_t)width * height, 4 * (as_float ? sizeof(GLfloat) : 1) ))) { core_error( GL_OUT_OF_MEMORY ); return; }
    es.GetIntegerv( 0x88ED , &buffer );
    if (buffer) es.BindBuffer( 0x88EB, 0 );
    for (i = 0; i < 4; i++) { es.GetIntegerv( names[i], &state[i] ); es.PixelStorei( names[i], !i ); }
    es.ReadPixels( x0, y0, width, height, GL_RGBA, as_float ? GL_FLOAT : GL_UNSIGNED_BYTE, rgba );
    error = es.GetError();
    for (i = 0; i < 4; i++) es.PixelStorei( names[i], state[i] );
    if (buffer) es.BindBuffer( 0x88EB, buffer );

    stride = ((size_t)(state[1] > 0 ? state[1] : width) * pixel + state[0] - 1) / state[0] * state[0];
    size = ((size_t)height - 1 + state[2]) * stride + ((size_t)state[3] + width) * pixel;
    if (!error && buffer)
    {
        es.GetBufferParameteriv( 0x88EB, 0x8764 , &have );
        if ((size_t)pixels > (size_t)have || size > (size_t)have - (size_t)pixels) target = NULL;
        else target = es.MapBufferRange( 0x88EB, (GLintptr)pixels, (GLsizeiptr)size, 2 );
    }
    if (error || !target) core_error( error ? error : GL_INVALID_OPERATION );
    else
    {
        for (y = 0; y < height; y++)
        {
            unsigned char *out = target + ((size_t)y + state[2]) * stride + state[3] * pixel;
            for (x = 0; x < width; x++, out += pixel)
            {
                for (c = 0; c < channels; c++)
                {
                    size_t at = ((size_t)y * width + x) * 4 + order[c];
                    GLfloat v = as_float ? ((const GLfloat *)rgba)[at] : 0.0f;
                    unsigned char b = as_float ? 0 : ((const unsigned char *)rgba)[at];

                    if (type == GL_FLOAT)
                    {
                        if (!as_float) v = b / 255.0f;
                        memcpy( out + c * sizeof(v), &v, sizeof(v) );
                    }
                    else out[c] = !as_float ? b : v <= 0.0f ? 0 : v >= 1.0f ? 255 : (unsigned char)(v * 255.0f + 0.5f);
                }
            }
        }
        if (buffer) es.UnmapBuffer( 0x88EB );
    }
    free( rgba );
}

static void core_glReadPixels( GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels )
{
    GLint read_format = 0, read_type = 0;
    const unsigned char *order;
    BOOL as_float, direct;
    unsigned int channels;
    GLenum bytes = type, error;

    if ((channels = core_pack_format( format, &bytes, &order )) && es.CheckFramebufferStatus( 0x8CA8 ) == 0x8CD5)
    {
        while ((error = es.GetError())) core_error( error );
        es.GetIntegerv( 0x8B9B , &read_format );
        es.GetIntegerv( 0x8B9A , &read_type );
        while (es.GetError()) channels = 0;
    }
    else channels = 0;
    as_float = read_type == GL_FLOAT || read_type == 0x140B || read_type == 0x8C3B ;
    direct = !channels || read_type == GL_INT || read_type == GL_UNSIGNED_INT || (format == read_format && type == read_type);
    if (as_float) direct |= format == GL_RGBA && type == GL_FLOAT;
    else if (channels == 4 && bytes == GL_UNSIGNED_BYTE && type != 0x8035 && !direct)
    {
        type = GL_UNSIGNED_BYTE;
        direct = TRUE;
    }
    if (direct) es.ReadPixels( x, y, width, height, format, type, pixels );
    else core_pack_read( x, y, width, height, as_float, bytes, channels, order, pixels );
}

static void core_glGetTexImage( GLenum target, GLint level, GLenum format, GLenum type, void *pixels )
{
    GLint texture = 0, width = 0, height = 0, internal = 0, prev_read = 0, prev_buffer = 0, red_type = 0;
    const unsigned char *order;
    unsigned int channels;
    GLenum binding_name;
    GLuint fbo = 0;

    target = CORE_T1( target );
    if (target == GL_TEXTURE_2D) binding_name = 0x8069;
    else if (target >= 0x8515 && target <= 0x851A) binding_name = 0x8514;
    else { CORE_UNPROVIDED( "glGetTexImage of a texture that is not 2D or a cube face" ); return; }
    if (!(channels = core_pack_format( format, &type, &order )))
    {
        CORE_UNPROVIDED( "glGetTexImage with a format other than RGBA, BGRA, RGB, BGR, RG, RED or a type other than bytes or floats" );
        return;
    }
    if (!es.GetTexLevelParameterivANGLE) { CORE_UNPROVIDED( "glGetTexImage" ); return; }
    es.GetIntegerv( binding_name, &texture );
    es.GetTexLevelParameterivANGLE( target, level, 0x1000 , &width );
    es.GetTexLevelParameterivANGLE( target, level, 0x1001 , &height );
    es.GetTexLevelParameterivANGLE( target, level, 0x1003 , &internal );
    es.GetTexLevelParameterivANGLE( target, level, 0x8C10 , &red_type );
    if (!texture || width <= 0 || height <= 0) { core_error( GL_INVALID_OPERATION ); return; }

    es.GetIntegerv( 0x8CAA , &prev_read );
    es.GetIntegerv( 0x0C02 , &prev_buffer );
    es.GenFramebuffers( 1, &fbo );
    es.BindFramebuffer( 0x8CA8 , fbo );
    es.FramebufferTexture2D( 0x8CA8, 0x8CE0, target, texture, level );
    if (es.CheckFramebufferStatus( 0x8CA8 ) == 0x8CD5)
    {
        es.ReadBuffer( 0x8CE0 );
        core_pack_read( 0, 0, width, height, red_type == GL_FLOAT, type, channels, order, pixels );
    }
    else
    {
        static int once;
        if (!once++) ERR( "OpenGL core: glGetTexImage of a texture with internal format %#x is not provided (the level "
                          "cannot be read through a framebuffer); the call fails with GL_INVALID_OPERATION\n", internal );
        core_error( GL_INVALID_OPERATION );
    }
    es.BindFramebuffer( 0x8CA8, prev_read );
    es.ReadBuffer( prev_buffer );
    es.DeleteFramebuffers( 1, &fbo );
}

static GLenum core_renderbuffer_format( GLenum internal )
{
    switch (internal)
    {
    case 0x1902 : return 0x81A6;
    case 0x81A7 : return 0x8CAC;
    case 0x84F9 : return 0x88F0;
    case 0x1901 : return 0x8D48;
    case GL_RGBA: return 0x8058;
    case GL_RGB: return 0x8051;
    case 0x1903 : return 0x8229;
    case 0x8227 : return 0x822B;
    default: return internal;
    }
}

static void core_glRenderbufferStorage( GLenum target, GLenum internal, GLsizei width, GLsizei height )
{
    es.RenderbufferStorage( target, core_renderbuffer_format( internal ), width, height );
}

static void core_glRenderbufferStorageMultisample( GLenum target, GLsizei samples, GLenum internal, GLsizei width, GLsizei height )
{
    es.RenderbufferStorageMultisample( target, samples, core_renderbuffer_format( internal ), width, height );
}

static void core_glBlitFramebuffer( GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0, GLint dx1, GLint dy1,
                                    GLbitfield mask, GLenum filter )
{
    struct ios_core_ctx *core = ios_core;
    GLint read_fbo = 0, draw_fbo = 0, read_buffer = 0, type = 0, name = 0, prev_rb = 0, samples = 0, format = 0, w = 0, h = 0;
    GLboolean scissor;

    if (!(mask & GL_COLOR_BUFFER_BIT)) goto direct;
    es.GetIntegerv( 0x8CAA , &read_fbo );
    if (!read_fbo) goto direct;
    es.GetIntegerv( 0x0C02 , &read_buffer );
    if (read_buffer < 0x8CE0 || read_buffer > 0x8CEF) goto direct;
    es.GetFramebufferAttachmentParameteriv( 0x8CA8, read_buffer, 0x8CD0 , &type );
    es.GetFramebufferAttachmentParameteriv( 0x8CA8, read_buffer, 0x8CD1 , &name );
    es.GetIntegerv( 0x8CA7 , &prev_rb );
    if (type == 0x8D41 )
    {
        es.BindRenderbuffer( 0x8D41, name );
        es.GetRenderbufferParameteriv( 0x8D41, 0x8CAB , &samples );
        es.GetRenderbufferParameteriv( 0x8D41, 0x8D44 , &format );
        es.GetRenderbufferParameteriv( 0x8D41, 0x8D42 , &w );
        es.GetRenderbufferParameteriv( 0x8D41, 0x8D43 , &h );
    }
    else if (type == 0x1702 && name && core_texture_target( name ) == 0x9100 && es.GetTexLevelParameterivANGLE)
    {
        GLint prev_tex = 0;
        es.GetIntegerv( 0x9104 , &prev_tex );
        es.BindTexture( 0x9100, name );
        es.GetTexLevelParameterivANGLE( 0x9100, 0, 0x9106 , &samples );
        es.GetTexLevelParameterivANGLE( 0x9100, 0, 0x1003, &format );
        es.GetTexLevelParameterivANGLE( 0x9100, 0, 0x1000, &w );
        es.GetTexLevelParameterivANGLE( 0x9100, 0, 0x1001, &h );
        es.BindTexture( 0x9100, prev_tex );
    }
    else goto direct;
    if (samples <= 0 || w <= 0 || h <= 0) { es.BindRenderbuffer( 0x8D41, prev_rb ); goto direct; }

    es.GetIntegerv( 0x8CA6 , &draw_fbo );
    if (!core->resolve_fbo) { es.GenFramebuffers( 1, &core->resolve_fbo ); es.GenRenderbuffers( 1, &core->resolve_rb ); }
    es.BindRenderbuffer( 0x8D41, core->resolve_rb );
    if (core->resolve_format != format || core->resolve_w != w || core->resolve_h != h)
    {
        es.RenderbufferStorage( 0x8D41, format, w, h );
        core->resolve_format = format; core->resolve_w = w; core->resolve_h = h;
    }
    es.BindRenderbuffer( 0x8D41, prev_rb );
    es.BindFramebuffer( 0x8CA9 , core->resolve_fbo );
    es.FramebufferRenderbuffer( 0x8CA9, 0x8CE0, 0x8D41, core->resolve_rb );
    if ((scissor = es.IsEnabled( GL_SCISSOR_TEST ))) es.Disable( GL_SCISSOR_TEST );
    es.BlitFramebuffer( 0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST );
    if (scissor) es.Enable( GL_SCISSOR_TEST );
    es.BindFramebuffer( 0x8CA8, core->resolve_fbo );
    es.BindFramebuffer( 0x8CA9, draw_fbo );
    es.BlitFramebuffer( sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, GL_COLOR_BUFFER_BIT, filter );
    es.BindFramebuffer( 0x8CA8, read_fbo );
    mask &= ~GL_COLOR_BUFFER_BIT;
    if (!mask) return;
direct:
    es.BlitFramebuffer( sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter );
}

static void core_glBeginQuery( GLenum target, GLuint id )
{
    if (target == GL_SAMPLES_PASSED_)
    {
        CORE_DIFFERS( "OpenGL core: GL_SAMPLES_PASSED queries are not provided (only GL_ANY_SAMPLES_PASSED); "
                      "glBeginQuery fails with GL_INVALID_ENUM\n" );
        core_error( GL_INVALID_ENUM );
        return;
    }
    es.BeginQuery( target, id );
}

static void core_glGetQueryObjectiv( GLuint id, GLenum pname, GLint *params )
{
    GLuint value = 0;
    es.GetQueryObjectuiv( id, pname, &value );
    *params = value > 0x7fffffffu ? 0x7fffffff : (GLint)value;
}

static const struct { const char *name; void *func; } core_overrides[] =
{
#define CORE(name) { #name, (void *)core_##name }
    CORE(glGetError), CORE(glGetString), CORE(glGetStringi), CORE(glGetIntegerv), CORE(glGetInteger64v),
    CORE(glGetBooleanv), CORE(glGetFloatv), CORE(glGetDoublev), CORE(glEnable), CORE(glDisable), CORE(glIsEnabled),
    CORE(glCreateShader), CORE(glDeleteShader), CORE(glShaderSource), CORE(glCompileShader), CORE(glGetShaderiv),
    CORE(glGetShaderInfoLog), CORE(glGetShaderSource), CORE(glLinkProgram),
    CORE(glAttachShader), CORE(glDetachShader), CORE(glBindAttribLocation), CORE(glDeleteProgram), CORE(glUseProgram),
    CORE(glGetUniformLocation), CORE(glGetProgramiv), CORE(glGetProgramInfoLog), CORE(glGetActiveUniform), CORE(glGetAttribLocation),
    CORE(glGetActiveAttrib), CORE(glGetUniformBlockIndex), CORE(glUniformBlockBinding), CORE(glGetUniformfv), CORE(glGetUniformiv),
    CORE_GS_UNIFORMS(CORE_GS_UNIFORM_ENTRY)
    CORE(glClearDepth), CORE(glDepthRange), CORE(glDrawBuffer), CORE(glPolygonMode), CORE(glPointSize),
    CORE(glProvokingVertex), CORE(glMapBuffer), CORE(glGetBufferSubData),
    CORE(glDrawElements), CORE(glDrawRangeElements), CORE(glDrawElementsInstanced), CORE(glDrawElementsBaseVertex),
    CORE(glDrawRangeElementsBaseVertex), CORE(glDrawElementsInstancedBaseVertex), CORE(glMultiDrawArrays),
    CORE(glMultiDrawElements), CORE(glMultiDrawElementsBaseVertex), CORE(glPrimitiveRestartIndex),
    CORE(glBindTexture), CORE(glDeleteTextures), CORE(glTexParameteri), CORE(glTexParameterf), CORE(glTexParameteriv),
    CORE(glTexParameterfv), CORE(glFramebufferTexture), CORE(glReadPixels), CORE(glGetTexImage), CORE(glBlitFramebuffer), CORE(glGenerateMipmap), CORE(glTexImage2DMultisample),
    CORE(glRenderbufferStorage), CORE(glRenderbufferStorageMultisample), CORE(glTexBuffer), CORE(glTexBufferRange),
    CORE(glDrawArrays), CORE(glDrawArraysInstanced), CORE(glBufferData), CORE(glBufferSubData), CORE(glUnmapBuffer),
    CORE(glCopyBufferSubData), CORE(glEndTransformFeedback), CORE(glBindBuffer), CORE(glMapBufferRange),
    CORE(glFlushMappedBufferRange), CORE(glGetBufferParameteriv), CORE(glGetBufferParameteri64v), CORE(glGetBufferPointerv),
    CORE(glTexImage1D), CORE(glTexSubImage1D), CORE(glTexStorage1D), CORE(glCopyTexSubImage1D), CORE(glFramebufferTexture1D),
    CORE(glGetTexParameteriv), CORE(glGetTexParameterfv), CORE(glGetTexLevelParameteriv), CORE(glGetTexLevelParameterfv), CORE(glTexImage2D), CORE(glTexSubImage2D),
    CORE(glTexImage3D), CORE(glTexSubImage3D), CORE(glBeginQuery), CORE(glGetQueryObjectiv),
#undef CORE
};

static const struct { const char *name, *es_name; } core_aliases[] =
{
    { "glBindFragDataLocation", "glBindFragDataLocationEXT" },
    { "glBindFragDataLocationIndexed", "glBindFragDataLocationIndexedEXT" },
    { "glGetFragDataIndex", "glGetFragDataIndexEXT" },
    { "glQueryCounter", "glQueryCounterEXT" },
    { "glGetQueryObjecti64v", "glGetQueryObjecti64vEXT" },
    { "glGetQueryObjectui64v", "glGetQueryObjectui64vEXT" },
    { "glEnablei", "glEnableiOES" }, { "glDisablei", "glDisableiOES" }, { "glIsEnabledi", "glIsEnablediOES" },
    { "glColorMaski", "glColorMaskiOES" },
    { "glDebugMessageCallback", "glDebugMessageCallbackKHR" }, { "glDebugMessageControl", "glDebugMessageControlKHR" },
    { "glDebugMessageInsert", "glDebugMessageInsertKHR" }, { "glGetDebugMessageLog", "glGetDebugMessageLogKHR" },
    { "glPushDebugGroup", "glPushDebugGroupKHR" }, { "glPopDebugGroup", "glPopDebugGroupKHR" },
    { "glObjectLabel", "glObjectLabelKHR" }, { "glGetObjectLabel", "glGetObjectLabelKHR" },
    { "glObjectPtrLabel", "glObjectPtrLabelKHR" }, { "glGetObjectPtrLabel", "glGetObjectPtrLabelKHR" },
    { "glGetPointerv", "glGetPointervKHR" },
    { "glGetMultisamplefv", "glGetMultisamplefvANGLE" }, { "glSampleMaski", "glSampleMaskiANGLE" },
};

static void *ios_core_resolve( const char *name )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(core_overrides); i++)
        if (!strcmp( core_overrides[i].name, name )) return core_overrides[i].func;
    for (i = 0; i < ARRAY_SIZE(core_aliases); i++)
        if (!strcmp( core_aliases[i].name, name )) return egl.GetProcAddress( core_aliases[i].es_name );
    return egl.GetProcAddress( name );
}
