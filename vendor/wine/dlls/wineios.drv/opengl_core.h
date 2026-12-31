struct core_shader
{
    struct core_shader *next;
    GLuint name;
    GLenum type;
    char *source;
    char *log;
    BOOL failed;
    BOOL deleted;
    BOOL native;
    struct igxglsl_uniform_init *inits;
    int init_count;
};

struct core_attrib_binding { char *name; GLuint index; };
struct core_emu;
struct core_emu_ctx;
#define CORE_EMU_STAGES 5
#define CORE_HELD 3
struct core_program
{
    struct core_program *next;
    GLuint name;
    GLuint held[CORE_HELD];
    struct core_attrib_binding *attribs;
    int attrib_count;
    struct core_emu *emu;
    char *link_log;
    char *essl[2];
    GLuint sample_program;
    char **tf_names;
    int tf_count;
    GLenum tf_mode;
    GLuint cs;
    struct core_cs *compute;
    BOOL remap;
    struct core_remap_uniform { char *name; GLint location; } *uniforms;
    int uniform_count;
    char *subroutines[2];
    int rect_count;
    GLint rect_loc[8];
};
#define CORE_PROGRAM_BUCKETS 64
#define CORE_VIEWPORTS 16
#define CORE_RECT_UNITS 32

#define CORE_SHADER_BUCKETS 256
#define CORE_TEXTURE_BUCKETS 1024
struct core_texture
{
    struct core_texture *next;
    GLuint name;
    GLenum target;
    GLint compat_depth_mode;
    GLint compat_internal;
    BOOL compat_mipmap;
    BOOL is_buffer;
    GLuint buffer;
    GLenum buffer_internal;
    GLintptr buffer_offset;
    GLsizeiptr buffer_size;
    unsigned int buffer_gen;
    GLint buffer_w, buffer_h;
};

#define CORE_INT_PROGRAMS 128
#define CORE_INT_ATTRIBS 16
struct core_int_program
{
    GLuint program;
    int count;
    GLint location[CORE_INT_ATTRIBS], uniform[CORE_INT_ATTRIBS];
};

static void core_int_program_forget( GLuint program );
struct core_x;
struct core_xs;
struct core_program;
static void core_cs_compile( GLuint shader );
static BOOL core_cs_wants( const char *source );
static const char *core_cs_log( const struct core_cs *c );
static BOOL core_cs_link( GLuint program );
static BOOL core_cs_use( GLuint program );
static BOOL core_cs_programiv( GLuint program, GLenum pname, GLint *params );
static struct core_program *core_cs_program( GLuint name );
static BOOL core_cs_get( GLenum pname, GLint *data );
static GLint core_cs_uniform_location( GLuint program, const GLchar *name );
static BOOL core_cs_get_uniform( GLuint program, GLint location, void *params, BOOL as_float );
static BOOL core_cs_active_uniform( GLuint program, GLuint index, GLsizei size, GLsizei *length, GLint *count,
                                    GLenum *type, GLchar *name );
static GLuint core_cs_block_index( GLuint program, int kind, const GLchar *name );
static void core_cs_block_binding( GLuint program, int kind, GLuint index, GLuint binding );

static void core_x_destroy( struct core_x *x );
static void core_xs_destroy( struct core_xs *xs );
static GLuint *core_x_binding( GLenum target );
static void core_apply_notes( GLuint program );
static void core_dp_program( GLuint program );
static BOOL core_dp_any;
static GLuint core_base_instance(void);
static void core_bi_arrays( GLenum mode, GLint first, GLsizei count, GLsizei instances, GLuint base_instance );
static void core_bi_elements( GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances, GLint base,
                              GLuint base_instance );
static void core_gl4x_add_extensions( struct ios_core_ctx *core );
static void *core_gl4x_resolve( const char *name );

struct ios_core_share
{
    int refs;
    pthread_mutex_t lock;
    void *compat_lists;
    struct core_shader *shaders[CORE_SHADER_BUCKETS];
    struct core_texture *textures[CORE_TEXTURE_BUCKETS];
    struct core_program *programs[CORE_PROGRAM_BUCKETS];
    int buffer_textures;
    unsigned int buffer_gen;
    struct core_int_program int_programs[CORE_INT_PROGRAMS];
    struct core_separable *separables;
    struct core_combined *combined;
    unsigned int uniform_serial;
    struct core_xs *xs;
};

struct ios_core_ctx
{
    struct ios_core_share *share;
    struct compat *compat;
    int major, minor;
    GLint context_flags;
    BOOL ready;
    GLenum error;
    GLenum last_pname;
    GLint last_mip_format;
    struct core_program *gs_program;
    struct core_emu_ctx *emu;
    struct core_viewport *viewports;
    BOOL sample_shading;
    float min_sample_shading_value, min_sample_shading;
    GLint patch_vertices;
    float tess_outer[4], tess_inner[2];
    BOOL has_texture_multisample;
    BOOL probing;
    GLuint texture_buffer_binding, copy_write_binding, copy_write_actual;
    GLuint draw_indirect_binding;
    GLenum rgb9e5_as;
    BOOL mip32f_cpu;
    BOOL primitive_restart;
    GLuint restart_index;
    BOOL framebuffer_srgb, seamless_cube, program_point_size, multisample, line_smooth, polygon_smooth;
    BOOL gles;
    GLenum polygon_mode;
    GLuint tf_bound, tf_count;
    BOOL tf_active, tf_paused;
    struct { GLuint name, vertices; } tf_done[32];
    GLfloat point_size;
    const char **extensions;
    GLint extension_count;
    BOOL has_base_vertex;
    GLuint index_buffer;
    GLuint resolve_fbo, resolve_rb;
    GLint resolve_format, resolve_w, resolve_h;
    struct core_query { GLuint id; GLenum target; } *queries;
    unsigned int query_count, query_capacity;
    GLuint samples_query;
    GLuint conditional_query;
    BOOL discard;
    GLuint rect_binding[32];
    BOOL rect_entered;
    BOOL unpack_swap, pack_swap;
    GLint pack_image_height, pack_skip_images;
    int upload_legacy, pack_legacy;
    GLint pixel_store[10];
    BOOL has_srgb_control;
    struct core_program *rect_program;
    struct core_pipeline *pipelines;
    GLuint pipeline_names, pipeline;
    GLuint user_program;
    GLuint cs_program;
    struct core_x *x;
    struct core_reader *reader;
};

static __thread struct ios_core_ctx *ios_core;

static inline struct core_program *core_emulated(void)
{
    struct core_program *p = ios_core->gs_program;
    return p && p->emu ? p : NULL;
}

static EGLContextT ios_create_context( EGLConfigT config, EGLContextT share, const EGLintT *attribs );
struct compat;
static void cf_destroy( struct compat *c );
static void cf_activated( struct compat *c );

#define CORE_ES_FUNCS \
    ES(void, Scissor, (GLint, GLint, GLsizei, GLsizei)) \
    ES(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) \
    ES(void, EnableVertexAttribArray, (GLuint)) ES(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    ES(void, GetShaderSource, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    ES(void, GetActiveUniformBlockiv, (GLuint, GLuint, GLenum, GLint *)) ES(void, GetUniformuiv, (GLuint, GLint, GLuint *)) \
    ES(void, Hint, (GLenum, GLenum)) \
    ES(void, EndQuery, (GLenum)) ES(void, GetQueryiv, (GLenum, GLenum, GLint *)) ES(GLboolean, IsQuery, (GLuint)) \
    ES(void, Clear, (GLbitfield)) ES(void, ClearBufferfv, (GLenum, GLint, const GLfloat *)) \
    ES(void, ClearBufferiv, (GLenum, GLint, const GLint *)) ES(void, ClearBufferuiv, (GLenum, GLint, const GLuint *)) \
    ES(void, ClearBufferfi, (GLenum, GLint, GLfloat, GLint)) \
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
    ES(GLboolean, IsShader, (GLuint)) ES(GLboolean, IsProgram, (GLuint)) ES(void, DeleteBuffers, (GLsizei, const GLuint *)) \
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
    ES(void, TexStorage3D, (GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei)) \
    ES(void, CopyTexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei)) \
    ES(void, CompressedTexImage2D, (GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void *)) \
    ES(void, CompressedTexImage3D, (GLenum, GLint, GLenum, GLsizei, GLsizei, GLsizei, GLint, GLsizei, const void *)) \
    ES(void, CompressedTexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLsizei, const void *)) \
    ES(void, PauseTransformFeedback, (void)) ES(void, ResumeTransformFeedback, (void)) \
    ES(void, BindBufferBase, (GLenum, GLuint, GLuint)) \
    ES(void, BindVertexArray, (GLuint)) \
    ES(void, GenVertexArrays, (GLsizei, GLuint *)) \
    ES(void, ActiveTexture, (GLenum)) ES(void, Flush, (void)) \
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
    ES(void, PointSize, (GLfloat)) \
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
};
enum { IGXGLSL_P_VERTEX, IGXGLSL_P_CONTROL, IGXGLSL_P_PATCH, IGXGLSL_P_EVALUATION, IGXGLSL_P_GEOMETRY, IGXGLSL_P_FINAL, IGXGLSL_P_COUNT };
struct igxglsl_link_input { const char *source[5]; int compat; const char *const *feedback; int feedback_count; int separate; };
struct igxglsl_link_result
{
    int ok; char *log; char *vs[IGXGLSL_P_COUNT]; char *fs; int words[IGXGLSL_P_COUNT];
    int tessellation, tc_vertices, domain, spacing, ccw, point_mode;
    int gs_input, gs_output, gs_vertices, invocations; unsigned streams; int replay, viewport;
    char **feedback; int feedback_count; struct igxglsl_uniform_init *uniform_inits; int uniform_init_count;
};
static int (*p_igxglsl_link)( const struct igxglsl_link_input *in, struct igxglsl_link_result *out );
static void (*p_igxglsl_link_free)( struct igxglsl_link_result *result );
static int (*p_igxglsl_translate)( unsigned stage, const char *source, struct igxglsl_result *out );
static void (*p_igxglsl_free)( struct igxglsl_result *result );
static void *igxglsl_handle;
#define IGXGLSL_STAGE_COMPAT 0x10000u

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
#define GL_COMPUTE_SHADER_                0x91B9
#define GL_TESS_EVALUATION_SHADER_        0x8E87
#define GL_TESS_CONTROL_SHADER_           0x8E88
#define GL_PATCHES_                       0x000E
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
             "GL_INVALID_OPERATION\n", name, ios_core ? "core (ES 3.0)" : "2.1 (gl4es)" );
    if (ios_core) core_error( GL_INVALID_OPERATION );
    else if (p_gl4es_set_error) p_gl4es_set_error( GL_INVALID_OPERATION );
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
        p_igxglsl_link = dlsym( igxglsl_handle, "igxglsl_link" );
        p_igxglsl_link_free = dlsym( igxglsl_handle, "igxglsl_link_free" );
        if (!p_igxglsl_link_free) p_igxglsl_link = NULL;
    }
    return es.usable;
}

static void core_shader_free_inits( struct core_shader *s )
{
    int i;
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

static void core_emu_free( struct core_emu *emu, GLuint own );
#define core_program_free_record core_program_free
static void core_cs_free( struct core_cs *c );
static void core_program_free( struct core_program *p )
{
    int i;
    core_cs_free( p->compute );
    for (i = 0; i < p->uniform_count; i++) free( p->uniforms[i].name );
    free( p->uniforms );
    free( p->subroutines[0] ); free( p->subroutines[1] );
    for (i = 0; i < p->attrib_count; i++) free( p->attribs[i].name );
    for (i = 0; i < p->tf_count; i++) free( p->tf_names[i] );
    free( p->tf_names );
    free( p->link_log );
    free( p->attribs );
    free( p->essl[0] );
    free( p->essl[1] );
    free( p );
}

static void core_separables_free( struct ios_core_share *share );
static void core_emu_release( struct core_emu *emu );
static void core_pipelines_free( struct ios_core_ctx *core );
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
    core_xs_destroy( share->xs );
    core_separables_free( share );
    for (i = 0; i < CORE_PROGRAM_BUCKETS; i++)
    {
        struct core_program *p = share->programs[i], *next;
        for (; p; p = next) { next = p->next; core_emu_release( p->emu ); core_program_free( p ); }
    }
    pthread_mutex_destroy( &share->lock );
    free( share );
}

static struct ios_core_ctx *ios_core_create( int major, int minor, int flags, struct ios_core_share *share )
{
    struct ios_core_ctx *core = calloc( 1, sizeof(*core) );

    if (!core) return NULL;
    core->share = share;
    __atomic_add_fetch( &share->refs, 1, __ATOMIC_SEQ_CST );
    core->major = major >= 4 ? 4 : 3;
    core->minor = major >= 4 ? minor : 3;
    core->context_flags = flags;
    core->multisample = TRUE;
    core->polygon_mode = GL_FILL_;
    core->point_size = 1.0f;
    core->patch_vertices = 3;
    core->tess_outer[0] = core->tess_outer[1] = core->tess_outer[2] = core->tess_outer[3] = 1;
    core->tess_inner[0] = core->tess_inner[1] = 1;
    return core;
}

static void core_reader_destroy( struct core_reader *r );
static void ios_core_destroy( struct ios_core_ctx *core )
{
    if (!core) return;
    core_reader_destroy( core->reader );
    cf_destroy( core->compat );
    core_pipelines_free( core );
    core_x_destroy( core->x );
    ios_core_share_release( core->share );
    free( core->extensions );
    free( core->queries );
    free( core->emu );
    free( core->viewports );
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
        { "GL_EXT_texture_compression_rgtc", "GL_EXT_texture_compression_rgtc" }, { "GL_ARB_texture_compression_rgtc", "GL_EXT_texture_compression_rgtc" },
        { "GL_EXT_texture_sRGB", "GL_EXT_texture_compression_s3tc_srgb" },
        { "GL_ARB_texture_compression_bptc", "GL_EXT_texture_compression_bptc" },
        { "GL_EXT_texture_filter_anisotropic", "GL_EXT_texture_filter_anisotropic" },
        { "GL_ARB_texture_filter_anisotropic", "GL_EXT_texture_filter_anisotropic" },
        { "GL_KHR_texture_compression_astc_ldr", "GL_KHR_texture_compression_astc_ldr" },
        { "GL_ARB_ES2_compatibility", "GL_OES_texture_npot" },
        { "GL_ARB_sample_shading", "GL_OES_shader_multisample_interpolation" }, { "GL_KHR_debug", "GL_KHR_debug" }, { "GL_ARB_clip_control", "GL_EXT_clip_control" },
    };
    static const char *const own[] =
    {
        "GL_ARB_vertex_array_object", "GL_ARB_framebuffer_object", "GL_ARB_framebuffer_sRGB", "GL_ARB_uniform_buffer_object",
        "GL_ARB_sampler_objects", "GL_ARB_sync", "GL_ARB_map_buffer_range", "GL_ARB_copy_buffer", "GL_ARB_texture_swizzle", "GL_ARB_texture_compression", "GL_ARB_shader_subroutine", "GL_ARB_texture_cube_map_array",
        "GL_ARB_texture_storage", "GL_ARB_texture_rg", "GL_ARB_texture_float", "GL_ARB_color_buffer_float",
        "GL_ARB_depth_buffer_float", "GL_ARB_half_float_vertex", "GL_ARB_draw_instanced", "GL_ARB_instanced_arrays",
        "GL_ARB_draw_elements_base_vertex", "GL_ARB_occlusion_query2", "GL_ARB_seamless_cube_map", "GL_ARB_provoking_vertex",
        "GL_ARB_depth_clamp", "GL_ARB_get_program_binary", "GL_ARB_separate_shader_objects", "GL_ARB_tessellation_shader", "GL_ARB_viewport_array", "GL_ARB_texture_gather", "GL_ARB_texture_query_lod",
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
        if (name && !strcmp( name, "GL_EXT_sRGB_write_control" )) { core->has_srgb_control = TRUE; es.Disable( GL_FRAMEBUFFER_SRGB_ ); }
    }
    if (getenv( "IGAMECX_GL_CORE_NO_BASE_VERTEX" )) core->has_base_vertex = FALSE;
    if (!(core->extensions = calloc( ARRAY_SIZE(map) + ARRAY_SIZE(own) + 1, sizeof(*core->extensions) ))) return;
    for (m = 0; m < ARRAY_SIZE(own); m++) core->extensions[core->extension_count++] = own[m];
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
    core_gl4x_add_extensions( core );
    cf_activated( core->compat );
    if (es.DebugMessageCallbackKHR)
    {
        es.DebugMessageCallbackKHR( (void *)core_debug_message, NULL );
        es.Enable( GL_DEBUG_OUTPUT_ );
        es.Enable( GL_DEBUG_OUTPUT_SYNCHRONOUS_ );
    }
    core->probing = TRUE;
    if (!core_probe_mipmap( 0x8C3D, GL_RGB, 0x8C3E ) || getenv( "IGAMECX_GL_CORE_FORCE_FALLBACKS" ))
        core->rgb9e5_as = core_probe_mipmap( 0x881B, GL_RGB, 0x140B ) ? 0x881B : 0x881A;
    core->mip32f_cpu = !core_probe_mipmap( 0x8814, GL_RGBA, GL_FLOAT );
    core->probing = FALSE;
    if (getenv( "IGAMECX_GL_CORE_FORCE_FALLBACKS" )) core->mip32f_cpu = TRUE;
    if (core->major >= 4)
    {
        static int once;
        if (!once++)
            ERR( "OpenGL %d.%d core: not provided of what 4.x adds over 3.3 (these fail when used): double "
                 "precision, "
                 "64-bit vertex attributes\n",
                 core->major, core->minor );
    }
    ERR( "OpenGL %d.%d core context on %s (%s)%s%s%s\n", core->major, core->minor, (const char *)es.GetString( GL_VERSION ),
         (const char *)es.GetString( GL_RENDERER ),
         core->rgb9e5_as ? "; GL_RGB9_E5 textures are stored as 16-bit floats (this GPU generates no mipmaps for "
                                   "RGB9_E5)" : "",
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
    case GL_VERSION:
        if (ios_core->gles) return (const GLubyte *)"OpenGL ES 3.0 iGameCX (ANGLE Metal)";
        if (ios_core->major >= 4)
        {
            static const char *const versions[3] =
            {
                "4.0.0 iGameCX (OpenGL ES 3.0 ANGLE Metal)", "4.1.0 iGameCX (OpenGL ES 3.0 ANGLE Metal)",
                "4.2.0 iGameCX (OpenGL ES 3.0 ANGLE Metal)",
            };
            return (const GLubyte *)versions[min( ios_core->minor, 2 )];
        }
        return (const GLubyte *)"3.3.0 iGameCX (OpenGL ES 3.0 ANGLE Metal)";
    case GL_SHADING_LANGUAGE_VERSION_:
        if (ios_core->gles) return (const GLubyte *)"OpenGL ES GLSL ES 3.00";
        if (ios_core->major >= 4)
            return (const GLubyte *)(ios_core->minor >= 2 ? "4.20" : ios_core->minor ? "4.10" : "4.00");
        return (const GLubyte *)"3.30";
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

static GLint *core_pixel_store( GLenum pname )
{
    switch (pname)
    {
    case 0x0CF0 : return &ios_core->unpack_swap;
    case 0x0D00 : return &ios_core->pack_swap;
    case 0x806C : return &ios_core->pack_image_height;
    case 0x806B : return &ios_core->pack_skip_images;
    case 0x0CF1 : return &ios_core->pixel_store[0];
    case 0x0D01 : return &ios_core->pixel_store[1];
    }
    if (pname >= 0x9127 && pname <= 0x912E) return &ios_core->pixel_store[pname - 0x9127 + 2];
    return NULL;
}

static BOOL core_get_own( GLenum pname, GLint *value )
{
    struct ios_core_ctx *core = ios_core;
    const GLint *store = core_pixel_store( pname );

    if (store) { *value = *store; return TRUE; }

    switch (pname)
    {
    case 0x87FE :
        if (core->major < 4) return FALSE;
        *value = 0; return TRUE;
    case GL_MAJOR_VERSION_: *value = core->major; return TRUE;
    case GL_MINOR_VERSION_: *value = core->minor; return TRUE;
    case GL_NUM_EXTENSIONS_: *value = core->extension_count; return TRUE;
    case GL_CONTEXT_FLAGS_: *value = core->context_flags; return TRUE;
    case GL_CONTEXT_PROFILE_MASK_: *value = 1; return TRUE;
    case GL_PRIMITIVE_RESTART_: *value = core->primitive_restart; return TRUE;
    case GL_PRIMITIVE_RESTART_INDEX_: *value = (GLint)core->restart_index; return TRUE;
    case GL_FRAMEBUFFER_SRGB_: *value = core->framebuffer_srgb; return TRUE;
    case 0x84F6 :
    {
        GLint unit = 0;
        es.GetIntegerv( 0x84E0, &unit );
        *value = core->rect_binding[(unit - 0x84C0) % CORE_RECT_UNITS];
        return TRUE;
    }
    case GL_TEXTURE_CUBE_MAP_SEAMLESS_: *value = core->seamless_cube; return TRUE;
    case GL_PROGRAM_POINT_SIZE_: *value = core->program_point_size; return TRUE;
    case GL_MULTISAMPLE_: *value = core->multisample; return TRUE;
    case GL_LINE_SMOOTH_: *value = core->line_smooth; return TRUE;
    case GL_POLYGON_SMOOTH_: *value = core->polygon_smooth; return TRUE;
    case GL_POLYGON_MODE_: *value = (GLint)core->polygon_mode; return TRUE;
    case GL_POINT_SIZE_: *value = (GLint)core->point_size; return TRUE;
    case 0x825B : *value = CORE_VIEWPORTS; return TRUE;
    case 0x825D : return FALSE;
    case 0x825C : *value = 0; return TRUE;
    case 0x825E : case 0x825F : *value = 0x8E4E ; return TRUE;
    case 0x8E72 : *value = core->patch_vertices; return TRUE;
    case 0x8E7D : *value = 32; return TRUE;
    case 0x8E7E : *value = 64; return TRUE;
    case 0x8E84 : *value = 100; return TRUE;
    case 0x8E83 : case 0x886C :
    case 0x886D : case 0x8E86 :
    case 0x9123 : case 0x9124 :
        *value = 112; return TRUE;
    case 0x8DE0 : *value = 256; return TRUE;
    case 0x8DE1 : *value = 1024; return TRUE;
    case 0x8E5A : *value = 32; return TRUE;
    default: return FALSE;
    }
}

static void core_glPixelStorei( GLenum pname, GLint param )
{
    GLint *value = core_pixel_store( pname );

    if (!value) { es.PixelStorei( pname, param ); return; }
    if (param < 0) { core_error( GL_INVALID_VALUE ); return; }
    *value = pname <= 0x0D01 ? param != 0 : param;
}

static void core_glPixelStoref( GLenum pname, GLfloat param )
{
    BOOL flag = pname == 0x0CF0 || pname == 0x0CF1 || pname == 0x0D00 || pname == 0x0D01;
    core_glPixelStorei( pname, flag ? param != 0.0f : (GLint)(param < 0.0f ? param - 0.5f : param + 0.5f) );
}

static void core_glGetIntegerv( GLenum pname, GLint *data )
{
    if (core_cs_get( pname, data )) return;
    if (core_get_own( pname, data )) return;
    ios_core->last_pname = pname;
    if (pname == 0x825A ) { *data = ios_core->pipeline; return; }
    if (pname == 0x8B8D && ios_core->pipeline) { *data = ios_core->user_program; return; }
    if (pname == GL_TEXTURE_BUFFER_) { *data = ios_core->texture_buffer_binding; return; }
    es.GetIntegerv( pname == GL_DRAW_BUFFER_ ? GL_DRAW_BUFFER0_ : pname == 0x900A ? 0x8C1D : pname == 0x8068 || pname == 0x8C2C ? 0x8069 :
                    pname == 0x8F43 ? 0x8894 : pname, data );
    if (pname == GL_COPY_WRITE_BUFFER_) *data = ios_core->copy_write_binding;
    else if (pname == 0x8F43 ) *data = ios_core->draw_indirect_binding;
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

typedef void (*core_logic_op_fn)( GLenum );
static core_logic_op_fn core_logic_op_func(void)
{
    static core_logic_op_fn func;
    static int asked;
    if (!asked)
    {
        const char *extensions = (const char *)es.GetString( GL_EXTENSIONS );
        if (extensions && strstr( extensions, "GL_ANGLE_logic_op" )) func = (core_logic_op_fn)egl.GetProcAddress( "glLogicOpANGLE" );
        asked = extensions != NULL;
    }
    return func;
}

static void core_glLogicOp( GLenum op )
{
    core_logic_op_fn func = core_logic_op_func();
    if (func) func( op );
    else if (op != 0x1503 ) CORE_UNPROVIDED( "glLogicOp" );
}

static BOOL core_cap_own( GLenum cap, BOOL set, BOOL value, GLboolean *out )
{
    struct ios_core_ctx *core = ios_core;
    BOOL *field;

    switch (cap)
    {
    case 0x8C36 :
        if (!set) { *out = core->sample_shading; return TRUE; }
        core->sample_shading = value;
        core->min_sample_shading = value ? core->min_sample_shading_value : 0;
        return TRUE;
    case GL_PRIMITIVE_RESTART_:
        if (set)
        {
            core->primitive_restart = value;
            if (value) es.Enable( GL_PRIMITIVE_RESTART_FIXED_INDEX_ ); else es.Disable( GL_PRIMITIVE_RESTART_FIXED_INDEX_ );
        }
        else *out = core->primitive_restart;
        return TRUE;
    case GL_FRAMEBUFFER_SRGB_:
        if (set && core->has_srgb_control) { if (value) es.Enable( GL_FRAMEBUFFER_SRGB_ ); else es.Disable( GL_FRAMEBUFFER_SRGB_ ); }
        field = &core->framebuffer_srgb;
        break;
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
        if (!core_logic_op_func())
        {
            if (set && value) CORE_UNPROVIDED( "glEnable(GL_COLOR_LOGIC_OP)" );
            else if (!set) *out = GL_FALSE;
        }
        else if (!set) *out = es.IsEnabled( GL_COLOR_LOGIC_OP_ );
        else if (value) es.Enable( GL_COLOR_LOGIC_OP_ );
        else es.Disable( GL_COLOR_LOGIC_OP_ );
        return TRUE;
    default:
        return FALSE;
    }
    if (set) *field = value; else *out = *field;
    return TRUE;
}

#include "opengl_viewport.h"

static void core_scissor_all( GLenum cap, BOOL value )
{
    int i;
    if (cap != GL_SCISSOR_TEST || !ios_core->viewports) return;
    for (i = 0; i < CORE_VIEWPORTS; i++) ios_core->viewports[i].test = value;
}
static void core_glEnable( GLenum cap )  { core_scissor_all( cap, TRUE ); if (!core_cap_own( cap, TRUE, TRUE, NULL )) es.Enable( cap ); }
static void core_glDisable( GLenum cap ) { core_scissor_all( cap, FALSE ); if (!core_cap_own( cap, TRUE, FALSE, NULL )) es.Disable( cap ); }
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

static void core_shader_forget( GLuint name )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;

    pthread_mutex_lock( &share->lock );
    s = core_shader_find( name, TRUE );
    pthread_mutex_unlock( &share->lock );
    if (s)
    {
        core_shader_free_inits( s ); free( s->source ); free( s->log ); free( s );
    }
}

static int core_held_stage( GLenum type )
{
    return type == GL_TESS_CONTROL_SHADER_ ? 0 : type == GL_TESS_EVALUATION_SHADER_ ? 1 : type == GL_GEOMETRY_SHADER_ ? 2 : -1;
}

static GLuint core_glCreateShader( GLenum type )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;
    GLuint name;

    if (!(name = es.CreateShader( core_held_stage( type ) >= 0 || type == GL_COMPUTE_SHADER_ ? GL_VERTEX_SHADER : type ))) return 0;
    core_shader_forget( name );
    if (!(s = calloc( 1, sizeof(*s) ))) return name;
    s->name = name;
    s->type = type;
    pthread_mutex_lock( &share->lock );
    s->next = share->shaders[name % CORE_SHADER_BUCKETS];
    share->shaders[name % CORE_SHADER_BUCKETS] = s;
    pthread_mutex_unlock( &share->lock );
    return name;
}

static void core_shader_collect( GLuint shader )
{
    if (!es.IsShader( shader )) core_shader_forget( shader );
}

static BOOL core_gs_held( GLuint shader )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    struct core_shader *s;
    BOOL held = FALSE;
    unsigned int i;

    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )) && (core_held_stage( s->type ) >= 0 || s->type == GL_COMPUTE_SHADER_))
        for (i = 0; !held && i < CORE_PROGRAM_BUCKETS; i++)
            for (p = share->programs[i]; !held && p; p = p->next)
                held = s->type == GL_COMPUTE_SHADER_ ? p->cs == shader : p->held[core_held_stage( s->type )] == shader;
    if (held) s->deleted = TRUE;
    pthread_mutex_unlock( &share->lock );
    return held;
}

static void core_gs_release( GLuint shader )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;
    BOOL deleted;

    pthread_mutex_lock( &share->lock );
    deleted = (s = core_shader_find( shader, FALSE )) && s->deleted;
    pthread_mutex_unlock( &share->lock );
    if (deleted && !core_gs_held( shader )) { es.DeleteShader( shader ); core_shader_collect( shader ); }
}

static void core_glDeleteShader( GLuint shader )
{
    if (shader && core_gs_held( shader )) return;
    es.DeleteShader( shader );
    if (shader) core_shader_collect( shader );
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

static char *core_int_inputs_source( const char *essl )
{
    const char *line = essl, *end;
    char *out, *at;
    size_t size = strlen( essl ) + 1, extra = CORE_INT_ATTRIBS * 256;

    if (!(out = at = malloc( size + extra ))) return NULL;
    for (; *line; line = end)
    {
        char text[256], name[96], member[100], *decl;
        size_t length;
        int used = 0;

        end = strchr( line, '\n' );
        end = end ? end + 1 : line + strlen( line );
        length = end - line;
        memcpy( at, line, length );
        at += length;
        if (length >= sizeof(text) || !extra) continue;
        memcpy( text, line, length );
        text[length] = 0;
        decl = text;
        if (!strncmp( decl, "layout(", 7 ) && (decl = strchr( decl, ')' ))) decl += 2;
        if (!decl || strncmp( decl, "in ", 3 )) continue;
        decl += 3;
        if (!strncmp( decl, "highp ", 6 )) decl += 6;
        else if (!strncmp( decl, "mediump ", 8 )) decl += 8;
        else if (!strncmp( decl, "lowp ", 5 )) decl += 5;
        if (!strncmp( decl, "int ", 4 )) decl += 4;
        else if (!strncmp( decl, "ivec", 4 ) && decl[4] && decl[5] == ' ') decl += 6;
        else continue;
        if (sscanf( decl, "%95[A-Za-z0-9_]%n", name, &used ) != 1 || decl[used] != ';') continue;
        snprintf( member, sizeof(member), ".%s", name );
        if (strstr( essl, member )) continue;
        used = snprintf( at, extra, "uniform highp int igx_aclear_%s;\n#define %s (%s & ~igx_aclear_%s)\n",
                         name, name, name, name );
        if (used < 0 || (size_t)used >= extra) { extra = 0; continue; }
        at += used;
        extra -= used;
    }
    *at = 0;
    return out;
}

static void core_int_program_forget( GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct core_int_program *p = &share->int_programs[program % CORE_INT_PROGRAMS];

    pthread_mutex_lock( &share->lock );
    if (p->program == program) p->program = 0;
    pthread_mutex_unlock( &share->lock );
}

static void core_int_program_get( GLuint program, struct core_int_program *ret )
{
    struct ios_core_share *share = ios_core->share;
    struct core_int_program *p = &share->int_programs[program % CORE_INT_PROGRAMS];
    GLint i, count = 0;

    pthread_mutex_lock( &share->lock );
    if (p->program != program)
    {
        p->program = program;
        p->count = 0;
        es.GetProgramiv( program, 0x8B89 , &count );
        for (i = 0; i < count && p->count < CORE_INT_ATTRIBS; i++)
        {
            char name[96], uniform[112];
            GLsizei length = 0;
            GLint array = 0, location, clear;
            GLenum type = 0;

            es.GetActiveAttrib( program, i, sizeof(name), &length, &array, &type, name );
            if (type != 0x1404 && (type < 0x8B53 || type > 0x8B55)) continue;
            snprintf( uniform, sizeof(uniform), "igx_aclear_%s", name );
            location = es.GetAttribLocation( program, name );
            clear = es.GetUniformLocation( program, uniform );
            if (location < 0 || clear < 0) continue;
            p->location[p->count] = location;
            p->uniform[p->count++] = clear;
        }
    }
    *ret = *p;
    pthread_mutex_unlock( &share->lock );
}

struct core_int_swap
{
    int count;
    struct { GLint location, size, stride, buffer; GLenum type; void *pointer; } attrib[CORE_INT_ATTRIBS];
};

static void core_int_respecify( const struct core_int_swap *swap, int i, GLenum type )
{
    static void (*pointer)( GLuint, GLint, GLenum, GLsizei, const void * );

    if (!pointer) pointer = (void *)egl.GetProcAddress( "glVertexAttribIPointer" );
    es.BindBuffer( 0x8892 , swap->attrib[i].buffer );
    pointer( swap->attrib[i].location, swap->attrib[i].size, type, swap->attrib[i].stride, swap->attrib[i].pointer );
}

static void core_int_draw_begin( struct core_int_swap *swap )
{
    static void (*get)( GLuint, GLenum, GLint * );
    static void (*get_pointer)( GLuint, GLenum, void ** );
    struct core_int_program program;
    GLint current = 0, bound = 0;
    int i;

    swap->count = 0;
    es.GetIntegerv( 0x8B8D , &current );
    if (!current || core_emulated()) return;
    core_int_program_get( current, &program );
    if (!program.count) return;
    if (!get) get = (void *)egl.GetProcAddress( "glGetVertexAttribiv" );
    if (!get_pointer) get_pointer = (void *)egl.GetProcAddress( "glGetVertexAttribPointerv" );
    es.GetIntegerv( 0x8894 , &bound );
    for (i = 0; i < program.count; i++)
    {
        GLuint location = program.location[i];
        GLint enabled = 0, integer = 0, type = 0, clear = 0;

        get( location, 0x8622 , &enabled );
        get( location, 0x88FD , &integer );
        get( location, 0x8625 , &type );
        if (enabled && integer && (type == GL_UNSIGNED_BYTE || type == GL_UNSIGNED_SHORT))
        {
            clear = type == GL_UNSIGNED_BYTE ? ~0xff : ~0xffff;
        }
        if (enabled && integer && (type == GL_UNSIGNED_BYTE || type == GL_UNSIGNED_SHORT || type == GL_UNSIGNED_INT))
        {
            int n = swap->count++;
            swap->attrib[n].location = location;
            swap->attrib[n].type = type;
            get( location, 0x8623 , &swap->attrib[n].size );
            get( location, 0x8624 , &swap->attrib[n].stride );
            get( location, 0x889F , &swap->attrib[n].buffer );
            get_pointer( location, 0x8645 , &swap->attrib[n].pointer );
            core_int_respecify( swap, n, type - 1 );
        }
        es.Uniform1i( program.uniform[i], clear );
    }
    if (swap->count) es.BindBuffer( 0x8892, bound );
}

static void core_int_draw_end( const struct core_int_swap *swap )
{
    GLint bound = 0;
    int i;

    if (!swap->count) return;
    es.GetIntegerv( 0x8894, &bound );
    for (i = 0; i < swap->count; i++) core_int_respecify( swap, i, swap->attrib[i].type );
    es.BindBuffer( 0x8892, bound );
}

static void core_glCompileShader( GLuint shader )
{
    struct ios_core_share *share = ios_core->share;
    struct igxglsl_result result;
    struct core_shader *s;
    char *source = NULL, *essl = NULL;
    GLenum type = 0;
    BOOL translated;

    if (ios_core->gles)
    {
        pthread_mutex_lock( &share->lock );
        if ((s = core_shader_find( shader, FALSE )) && s->source) source = strdup( s->source );
        pthread_mutex_unlock( &share->lock );
        if (source)
        {
            const GLchar *text = source;
            es.ShaderSource( shader, 1, &text, NULL );
        }
        es.CompileShader( shader );
        free( source );
        return;
    }
    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )) && s->source)
    {
        source = strdup( s->source );
        type = s->type;
    }
    pthread_mutex_unlock( &share->lock );
    if (!s) { es.CompileShader( shader ); return; }
    if (type == GL_COMPUTE_SHADER_) { free( source ); core_cs_compile( shader ); return; }

    memset( &result, 0, sizeof(result) );
    if (source) p_igxglsl_translate( type | (ios_core->compat ? IGXGLSL_STAGE_COMPAT : 0), source, &result );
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
    if (result.ok && type == 0x8B31 ) essl = core_int_inputs_source( result.essl );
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
        s->native = FALSE;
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
    }
    pthread_mutex_unlock( &share->lock );
    translated = result.ok;
    if (result.ok)
    {
        const GLchar *text = essl ? essl : result.essl;
        GLint status = 0;

        es.ShaderSource( shader, 1, &text, NULL );
        es.CompileShader( shader );
        es.GetShaderiv( shader, GL_COMPILE_STATUS_, &status );
        if (!status && !(source && (type == GL_VERTEX_SHADER || type == GL_FRAGMENT_SHADER) && core_cs_wants( source )))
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
    if (source && (type == GL_VERTEX_SHADER || type == GL_FRAGMENT_SHADER) && core_cs_wants( source ))
    {
        GLint status = 0;

        if (translated) es.GetShaderiv( shader, GL_COMPILE_STATUS_, &status );
        if (!status) core_cs_compile( shader );
    }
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
        else if ((s->native || s->type == GL_COMPUTE_SHADER_) && pname == GL_COMPILE_STATUS_) { *params = s->native && !s->failed; done = TRUE; }
        else if ((s->native || s->type == GL_COMPUTE_SHADER_) && pname == GL_INFO_LOG_LENGTH_) { *params = s->log ? (GLint)strlen( s->log ) + 1 : 0; done = TRUE; }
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
    if ((s = core_shader_find( shader, FALSE )) && (s->failed || s->native))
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
    return p && p->emu ? p : NULL;
}

static struct core_program *core_own_program( GLuint name )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;

    pthread_mutex_lock( &share->lock );
    p = core_program_find( name, FALSE );
    pthread_mutex_unlock( &share->lock );
    return p && (p->emu || p->remap) ? p : NULL;
}

static BOOL core_program_held( GLuint name )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    BOOL held;

    pthread_mutex_lock( &share->lock );
    p = core_program_find( name, FALSE );
    held = p && (p->held[0] || p->held[1] || p->held[2]);
    pthread_mutex_unlock( &share->lock );
    return held;
}

static void core_glAttachShader( GLuint program, GLuint shader )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;
    struct core_program *p;
    BOOL held = FALSE;

    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )) && core_held_stage( s->type ) >= 0 && (p = core_program_find( program, TRUE )))
    {
        p->held[core_held_stage( s->type )] = shader;
        held = TRUE;
    }
    else if (s && s->type == GL_COMPUTE_SHADER_ && (p = core_program_find( program, TRUE )))
    {
        p->cs = shader;
        held = TRUE;
    }
    pthread_mutex_unlock( &share->lock );
    if (!held) es.AttachShader( program, shader );
}

static void core_glDetachShader( GLuint program, GLuint shader )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    BOOL held = FALSE;
    int i;

    pthread_mutex_lock( &share->lock );
    if (shader && (p = core_program_find( program, FALSE )))
        for (i = 0; i < CORE_HELD; i++) if (p->held[i] == shader) { p->held[i] = 0; held = TRUE; }
    if (shader && p && p->cs == shader) { p->cs = 0; held = TRUE; }
    pthread_mutex_unlock( &share->lock );
    if (!held) { es.DetachShader( program, shader ); core_shader_collect( shader ); }
    else core_gs_release( shader );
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

static void core_separable_forget( GLuint program );
static BOOL core_separable_deferred( GLuint program );
static void core_delete_program( GLuint program );
static void core_glDeleteProgram( GLuint program )
{
    if (program && ios_core->share->separables && core_separable_deferred( program )) return;
    core_delete_program( program );
}

static void core_delete_program( GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program **at, *p = NULL;
    GLuint gs[CORE_HELD] = { 0 }, cs_shader = 0;

    GLuint attached[8];
    GLsizei count = 0, i;

    core_int_program_forget( program );
    if (program) core_separable_forget( program );
    if (program) es.GetAttachedShaders( program, ARRAY_SIZE(attached), &count, attached );
    pthread_mutex_lock( &share->lock );
    for (at = &share->programs[program % CORE_PROGRAM_BUCKETS]; (p = *at); at = &p->next)
        if (p->name == program) { *at = p->next; break; }
    pthread_mutex_unlock( &share->lock );
    if (p)
    {
        memcpy( gs, p->held, sizeof(gs) );
        cs_shader = p->cs;
        if (ios_core->cs_program == program) ios_core->cs_program = 0;
        if (ios_core->gs_program == p) ios_core->gs_program = NULL;
        core_emu_free( p->emu, program );
        core_program_free( p );
    }
    es.DeleteProgram( program );
    for (i = 0; i < count; i++) core_shader_collect( attached[i] );
    for (i = 0; i < CORE_HELD; i++) if (gs[i]) core_gs_release( gs[i] );
    if (cs_shader) core_gs_release( cs_shader );
}

static void core_rect_uniforms( GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    struct core_shader *sh;
    GLuint shaders[8];
    GLsizei count = 0, i;
    GLint locs[8];
    int n = 0;

    es.GetAttachedShaders( program, 8, &count, shaders );
    for (i = 0; i < count; i++)
    {
        const char *at, *end;
        char *source = NULL;

        pthread_mutex_lock( &share->lock );
        if ((sh = core_shader_find( shaders[i], FALSE )) && sh->source && strstr( sh->source, "sampler2DRect" ))
            source = strdup( sh->source );
        pthread_mutex_unlock( &share->lock );
        for (at = source; at && (at = strstr( at, "sampler2DRect" )); at = end)
        {
            char name[96];
            int len, elements, e;

            end = at + 13;
            if (!strncmp( end, "Shadow", 6 )) end += 6;
            while (*end && *end != ';' && *end != ')' && *end != '(')
            {
                while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r' || *end == ',') end++;
                for (len = 0; (isalnum( (unsigned char)end[len] ) || end[len] == '_') && len < 80; len++) name[len] = end[len];
                if (!len) break;
                end += len;
                name[len] = 0;
                elements = 1;
                if (*end == '[') { elements = atoi( end + 1 ); while (*end && *end != ']') end++; if (*end) end++; }
                for (e = 0; e < (elements > 0 ? elements : 8) && n < 8; e++)
                {
                    char element[112];
                    GLint location;
                    snprintf( element, sizeof(element), elements == 1 ? "%s" : "%s[%d]", name, e );
                    location = es.GetUniformLocation( program, element );
                    if (location >= 0) locs[n++] = location;
                }
            }
        }
        free( source );
    }
    pthread_mutex_lock( &share->lock );
    if ((p = core_program_find( program, n > 0 )))
    {
        p->rect_count = n;
        memcpy( p->rect_loc, locs, n * sizeof(*locs) );
    }
    pthread_mutex_unlock( &share->lock );
}

struct core_rect_draw { GLuint restore; int count; GLenum active; GLint unit[8], bound[8]; };

static GLuint core_sample_begin(void);
static void core_sample_linked( GLuint program );

static void core_rect_bind( struct core_rect_draw *draw )
{
    struct core_program *p = ios_core->rect_program;
    GLint current = 0, unit;
    int i;

    draw->count = 0;
    if (!p) return;
    es.GetIntegerv( 0x8B8D , &current );
    if (current != (GLint)p->name) return;
    es.GetIntegerv( 0x84E0, (GLint *)&draw->active );
    for (i = 0; i < p->rect_count; i++)
    {
        unit = 0;
        es.GetUniformiv( current, p->rect_loc[i], &unit );
        if (unit < 0 || unit >= CORE_RECT_UNITS) continue;
        es.ActiveTexture( 0x84C0 + unit );
        es.GetIntegerv( 0x8069, &draw->bound[draw->count] );
        es.BindTexture( GL_TEXTURE_2D, ios_core->rect_binding[unit] );
        draw->unit[draw->count++] = unit;
    }
}

static void core_rect_draw_begin( struct core_rect_draw *draw )
{
    core_rect_bind( draw );
    draw->restore = ios_core->min_sample_shading > 0 ? core_sample_begin() : 0;
}

static void core_rect_draw_end( const struct core_rect_draw *draw )
{
    if (draw->restore) es.UseProgram( draw->restore );
    int i;
    if (!draw->count) return;
    for (i = draw->count - 1; i >= 0; i--)
    {
        es.ActiveTexture( 0x84C0 + draw->unit[i] );
        es.BindTexture( GL_TEXTURE_2D, draw->bound[i] );
    }
    es.ActiveTexture( draw->active );
}

static BOOL core_is_combined( GLuint program );
static void core_glUseProgram( GLuint program )
{
    struct core_program *p = NULL;
    if (program && ios_core->share->combined && core_is_combined( program )) program = 0;
    if (core_cs_use( program )) return;
    ios_core->user_program = program;
    es.UseProgram( program );
    if (program)
    {
        pthread_mutex_lock( &ios_core->share->lock );
        if (!(p = core_program_find( program, FALSE )) || !p->rect_count) p = NULL;
        pthread_mutex_unlock( &ios_core->share->lock );
    }
    ios_core->rect_program = p;
    ios_core->gs_program = program ? core_own_program( program ) : NULL;
    core_dp_program( program );
}

static BOOL core_separable_deferred_already( GLuint program );
static BOOL core_separable_is( GLuint program );
static BOOL core_separable_holder( GLuint program, struct core_program *p );
static void core_link_by_location( GLuint program );
static GLuint core_es_shader( GLenum type, const char *source );
static GLint core_es_location( GLuint program, const char *name );

static void core_apply_inits( GLuint program, const struct igxglsl_uniform_init *inits, int count )
{
    int n;

    if (!count) return;
    es.UseProgram( program );
    for (n = 0; n < count; n++)
    {
        const struct igxglsl_uniform_init *u = &inits[n];
        GLint location = u->name ? es.GetUniformLocation( program, u->name ) : -1;

        if (location < 0) continue;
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

#include "opengl_emu.h"

static void core_emu_release( struct core_emu *emu )
{
    int i;
    if (emu) for (i = 0; i < IGXGLSL_P_COUNT; i++) emu->prog[i] = 0;
    core_emu_free( emu, 0 );
}

static char *core_shader_source( GLuint shader, GLenum *type, BOOL *failed )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;
    char *source = NULL;

    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )) && s->source)
    {
        source = strdup( s->source );
        *type = s->type;
        *failed = s->failed;
    }
    pthread_mutex_unlock( &share->lock );
    return source;
}

static BOOL core_program_sources( GLuint program, const struct core_program *p, char *sources[CORE_EMU_STAGES] )
{
    GLuint shaders[8];
    GLsizei count = 0, i;
    BOOL usable = TRUE;

    es.GetAttachedShaders( program, ARRAY_SIZE(shaders) - CORE_HELD, &count, shaders );
    for (i = 0; p && i < CORE_HELD; i++) if (p->held[i]) shaders[count++] = p->held[i];
    for (i = 0; i < count; i++)
    {
        GLenum type = 0;
        BOOL failed = FALSE;
        char *source = core_shader_source( shaders[i], &type, &failed );
        int at = type == GL_VERTEX_SHADER ? 0 : type == GL_FRAGMENT_SHADER ? 4 : core_held_stage( type ) + 1;

        if (!source) continue;
        if (failed) usable = FALSE;
        if (sources[at]) free( source );
        else sources[at] = source;
    }
    return usable;
}

static void core_emu_drop( GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    int i;

    pthread_mutex_lock( &share->lock );
    p = core_program_find( program, FALSE );
    pthread_mutex_unlock( &share->lock );
    if (!p) return;
    if (ios_core->gs_program == p) ios_core->gs_program = NULL;
    core_emu_free( p->emu, program );
    p->emu = NULL;
    for (i = 0; i < p->uniform_count; i++) free( p->uniforms[i].name );
    free( p->uniforms );
    p->uniforms = NULL;
    p->uniform_count = 0;
    p->remap = FALSE;
}

static BOOL core_link( GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    char *sources[CORE_EMU_STAGES] = { NULL }, log[2048] = "";
    struct core_emu *emu = NULL;
    BOOL held, usable;
    GLint ok = 0;
    int i;

    pthread_mutex_lock( &share->lock );
    p = core_program_find( program, FALSE );
    pthread_mutex_unlock( &share->lock );
    held = p && (p->held[0] || p->held[1] || p->held[2]);
    if (p)
    {
        core_emu_drop( program );
        free( p->link_log );
        p->link_log = NULL;
        if (p->tf_mode) es.TransformFeedbackVaryings( program, p->tf_count, (const char *const *)p->tf_names, p->tf_mode );
    }
    if (!held)
    {
        es.LinkProgram( program );
        es.GetProgramiv( program, 0x8B82 , &ok );
        if (!ok) core_link_by_location( program );
        return FALSE;
    }
    usable = core_program_sources( program, p, sources );
    if (usable && !sources[0] && core_separable_is( program ))
    {
        for (i = 0; i < CORE_EMU_STAGES; i++) free( sources[i] );
        core_separable_holder( program, p );
        return TRUE;
    }
    if (!usable) snprintf( log, sizeof(log), "ERROR: a shader of the program did not compile\n" );
    else emu = core_emu_build( program, (const char *const *)sources, p, log, sizeof(log) );
    for (i = 0; i < CORE_EMU_STAGES; i++) free( sources[i] );
    p->emu = emu;
    if (!emu)
    {
        p->link_log = strdup( log );
        ERR( "OpenGL core: a program with tessellation or geometry shaders does not link: %s\n", debugstr_a( log ) );
    }
    return emu != NULL;
}

static GLint core_es_location( GLuint program, const char *name )
{
    char other[128];
    GLint location = es.GetUniformLocation( program, name );

    if (location >= 0 || !name || !strncmp( name, "gl_", 3 )) return location;
    snprintf( other, sizeof(other), "_%s", name );
    if ((location = es.GetUniformLocation( program, other )) >= 0) return location;
    snprintf( other, sizeof(other), "igx_id_%s", name );
    return es.GetUniformLocation( program, other );
}

static GLint core_glGetUniformLocation( GLuint program, const GLchar *name )
{
    struct core_program *p;
    struct core_remap_uniform *grown;
    GLint location;
    size_t length;
    int i;

    if (core_cs_program( program )) return core_cs_uniform_location( program, name );
    if (!(p = core_own_program( program ))) return core_es_location( program, name );
    if (p->emu) return core_emu_location( p->emu, name );
    if (!name) return -1;
    for (i = 0; i < p->uniform_count; i++) if (p->uniforms[i].name && !strcmp( p->uniforms[i].name, name )) return i;
    length = strlen( name );
    if (!strchr( name, '[' ))
        for (i = 0; i < p->uniform_count; i++)
            if (p->uniforms[i].name && !strncmp( p->uniforms[i].name, name, length ) && !strcmp( p->uniforms[i].name + length, "[0]" ))
                return i;
    if ((location = core_es_location( program, name )) < 0) return -1;
    if (!(grown = realloc( p->uniforms, (p->uniform_count + 1) * sizeof(*grown) ))) return -1;
    p->uniforms = grown;
    p->uniforms[p->uniform_count].name = strdup( name );
    p->uniforms[p->uniform_count].location = location;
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

#define CORE_CS_UNIFORM_DECL(suffix, params, args) static void core_cs_uniform##suffix params;
CORE_GS_UNIFORMS(CORE_CS_UNIFORM_DECL)

static GLint core_remapped( const struct core_program *p, GLint location )
{
    if (location == -1) return -1;
    if (location < 0 || location >= p->uniform_count) { core_error( GL_INVALID_OPERATION ); return -1; }
    return p->uniforms[location].location;
}

struct core_pipeline_active { GLint current; struct core_program *emulated; };
static void core_pipeline_end( const struct core_pipeline_active *active );
static BOOL core_pipeline_begin( struct core_pipeline_active *active );

#define CORE_GS_UNIFORM_FUNC(suffix, params, args) \
static void core_glUniform##suffix params \
{ \
    struct core_program *p = ios_core->gs_program; \
    const struct core_emu_uniform *u; \
    int k; \
    if (ios_core->cs_program) { core_cs_uniform##suffix args; return; } \
    if (ios_core->share->separables) \
    { \
        __atomic_add_fetch( &ios_core->share->uniform_serial, 1, __ATOMIC_SEQ_CST ); \
        if (ios_core->pipeline && !ios_core->user_program) \
        { \
            struct core_pipeline_active active; \
            if (core_pipeline_begin( &active )) \
            { \
                GLuint pipeline = ios_core->pipeline; \
                ios_core->pipeline = 0; \
                core_glUniform##suffix args; \
                ios_core->pipeline = pipeline; \
                core_pipeline_end( &active ); \
            } \
            return; \
        } \
    } \
    if (!p) { es.Uniform##suffix args; return; } \
    if (!p->emu) { if ((location = core_remapped( p, location )) != -1) es.Uniform##suffix args; return; } \
    if (location < 0 || location >= p->emu->uniform_count) { if (location != -1) core_error( GL_INVALID_OPERATION ); return; } \
    u = &p->emu->uniforms[location]; \
    for (k = 0; k < IGXGLSL_P_COUNT; k++) \
    { \
        if (u->loc[k] < 0) continue; \
        es.UseProgram( p->emu->prog[k] ); \
        location = u->loc[k]; \
        es.Uniform##suffix args; \
    } \
    es.UseProgram( p->name ); \
}
CORE_GS_UNIFORMS(CORE_GS_UNIFORM_FUNC)
#define CORE_GS_UNIFORM_ENTRY(suffix, params, args) CORE(glUniform##suffix),

static BOOL core_emu_get( const struct core_emu *emu, GLint location, GLuint *program, GLint *at )
{
    int k;
    if (location < 0 || location >= emu->uniform_count) { core_error( GL_INVALID_OPERATION ); return FALSE; }
    for (k = IGXGLSL_P_COUNT - 1; k >= 0; k--)
    {
        if ((*at = emu->uniforms[location].loc[k]) < 0) continue;
        *program = emu->prog[k];
        return TRUE;
    }
    return FALSE;
}
static BOOL core_own_get( const struct core_program *p, GLint location, GLuint *program, GLint *at )
{
    if (p->emu) return core_emu_get( p->emu, location, program, at );
    if (location < 0 || location >= p->uniform_count) { core_error( GL_INVALID_OPERATION ); return FALSE; }
    return (*at = p->uniforms[location].location) >= 0;
}
static void core_glGetUniformfv( GLuint program, GLint location, GLfloat *params )
{
    struct core_program *p = core_own_program( program );
    if (core_cs_get_uniform( program, location, params, TRUE )) return;
    if (p && !core_own_get( p, location, &program, &location )) return;
    es.GetUniformfv( program, location, params );
}
static void core_glGetUniformiv( GLuint program, GLint location, GLint *params )
{
    struct core_program *p = core_own_program( program );
    if (core_cs_get_uniform( program, location, params, FALSE )) return;
    if (p && !core_own_get( p, location, &program, &location )) return;
    es.GetUniformiv( program, location, params );
}

static void core_glTransformFeedbackVaryings( GLuint program, GLsizei count, const GLchar *const *varyings, GLenum mode )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    char **names = NULL;
    int i;

    es.TransformFeedbackVaryings( program, count, varyings, mode );
    if (count < 0 || (count && !(names = calloc( count, sizeof(*names) )))) return;
    for (i = 0; i < count; i++) names[i] = strdup( varyings[i] );
    pthread_mutex_lock( &share->lock );
    if ((p = core_program_find( program, TRUE )))
    {
        for (i = 0; i < p->tf_count; i++) free( p->tf_names[i] );
        free( p->tf_names );
        p->tf_names = names;
        p->tf_count = count;
        p->tf_mode = mode;
        names = NULL;
    }
    pthread_mutex_unlock( &share->lock );
    if (names) for (i = 0; i < count; i++) free( names[i] );
    free( names );
}

static void core_glGetTransformFeedbackVarying( GLuint program, GLuint index, GLsizei size, GLsizei *length, GLsizei *count,
                                                GLenum *type, GLchar *name )
{
    static void (*get)( GLuint, GLuint, GLsizei, GLsizei *, GLsizei *, GLenum *, GLchar * );
    struct core_program *p = core_gs_program( program );

    if (!get) get = (void *)egl.GetProcAddress( "glGetTransformFeedbackVarying" );
    get( program, index, size, length, count, type, name );
    if (!p || index >= (GLuint)p->tf_count || !name || size <= 0) return;
    snprintf( name, size, "%s", p->tf_names[index] );
    if (length) *length = strlen( name );
}

static void core_glGetProgramiv( GLuint program, GLenum pname, GLint *params )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    struct core_emu *emu;
    int i, max = 0;

    pthread_mutex_lock( &share->lock );
    p = core_program_find( program, FALSE );
    pthread_mutex_unlock( &share->lock );
    if (pname == 0x8B80 && share->separables && core_separable_deferred_already( program ))
    {
        *params = GL_TRUE;
        return;
    }
    if (p && core_cs_programiv( program, pname, params )) return;
    if (p && p->link_log)
    {
        if (pname == 0x8B82 ) { *params = GL_FALSE; return; }
        if (pname == GL_INFO_LOG_LENGTH_) { *params = strlen( p->link_log ) + 1; return; }
    }
    if (p && pname == 0x8B85 )
    {
        es.GetProgramiv( program, pname, params );
        for (i = 0; i < CORE_HELD; i++) if (p->held[i]) ++*params;
        return;
    }
    if (!p || !(emu = p->emu)) { es.GetProgramiv( program, pname, params ); return; }
    switch (pname)
    {
    case 0x8B86 : *params = emu->active_count; break;
    case 0x8B87 :
        for (i = 0; i < emu->active_count; i++) if ((int)strlen( emu->actives[i].name ) >= max) max = strlen( emu->actives[i].name ) + 1;
        *params = max;
        break;
    case 0x8A36 : *params = emu->block_count; break;
    case 0x8A35 :
        for (i = 0; i < emu->block_count; i++) if ((int)strlen( emu->blocks[i].name ) >= max) max = strlen( emu->blocks[i].name ) + 1;
        *params = max;
        break;
    case 0x8B89 : case 0x8B8A :
        es.GetProgramiv( emu->prog[IGXGLSL_P_VERTEX], pname, params );
        break;
    case 0x8C83 : *params = p->tf_count; break;
    case 0x8E75 : *params = emu->tc_vertices; break;
    case 0x8E76 : *params = emu->domain == 1 ? 0x0007 : emu->domain == 2 ? 0x8E7A : GL_TRIANGLES; break;
    case 0x8E77 : *params = emu->spacing == 1 ? 0x8E7B : emu->spacing == 2 ? 0x8E7C : 0x0202; break;
    case 0x8E78 : *params = emu->ccw ? 0x0901 : 0x0900; break;
    case 0x8E79 : *params = emu->point_mode; break;
    case 0x8916 :
        *params = emu->gs_output == 2 ? emu->gs_vertices / 3 + 2 : emu->gs_output == 1 ? emu->gs_vertices / 2 + 1 : emu->gs_vertices;
        break;
    case 0x8917 :
        *params = emu->gs_input == 1 ? GL_POINTS : emu->gs_input == 2 ? GL_LINES : emu->gs_input == 3 ? 0x000A :
                  emu->gs_input == 4 ? GL_TRIANGLES : 0x000C;
        break;
    case 0x8918 :
        *params = emu->gs_output == 2 ? GL_TRIANGLE_STRIP : emu->gs_output == 1 ? GL_LINE_STRIP : GL_POINTS;
        break;
    case 0x887F : *params = emu->invocations; break;
    default: es.GetProgramiv( program, pname, params ); break;
    }
}

static void core_copy_string( const char *text, GLsizei size, GLsizei *length, GLchar *out );

static void core_glGetProgramInfoLog( GLuint program, GLsizei size, GLsizei *length, GLchar *log )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;

    pthread_mutex_lock( &share->lock );
    p = core_program_find( program, FALSE );
    pthread_mutex_unlock( &share->lock );
    if (p && p->compute) { core_copy_string( core_cs_log( p->compute ), size, length, log ); return; }
    if (!p || !p->link_log) { es.GetProgramInfoLog( program, size, length, log ); return; }
    core_copy_string( p->link_log, size, length, log );
}

static void core_glGetActiveUniform( GLuint program, GLuint index, GLsizei size, GLsizei *length, GLint *count, GLenum *type, GLchar *name )
{
    struct core_program *p = core_gs_program( program );
    if (core_cs_active_uniform( program, index, size, length, count, type, name )) return;
    if (!p) { es.GetActiveUniform( program, index, size, length, count, type, name ); return; }
    if (index >= (GLuint)p->emu->active_count) { core_error( GL_INVALID_VALUE ); return; }
    es.GetActiveUniform( p->emu->prog[p->emu->actives[index].program], p->emu->actives[index].index, size, length, count, type, name );
}

static void core_glGetUniformIndices( GLuint program, GLsizei n, const GLchar *const *names, GLuint *indices )
{
    static void (*get)( GLuint, GLsizei, const GLchar *const *, GLuint * );
    struct core_program *p = core_gs_program( program );
    GLsizei i;
    int k;

    if (!get) get = (void *)egl.GetProcAddress( "glGetUniformIndices" );
    if (!p) { get( program, n, names, indices ); return; }
    for (i = 0; i < n; i++)
    {
        char first[300];
        snprintf( first, sizeof(first), "%s[0]", names[i] );
        indices[i] = 0xFFFFFFFFu;
        for (k = 0; k < p->emu->active_count; k++)
            if (!strcmp( p->emu->actives[k].name, names[i] ) || !strcmp( p->emu->actives[k].name, first )) { indices[i] = k; break; }
    }
}

static void core_glGetActiveUniformsiv( GLuint program, GLsizei n, const GLuint *indices, GLenum pname, GLint *params )
{
    static void (*get)( GLuint, GLsizei, const GLuint *, GLenum, GLint * );
    struct core_program *p = core_gs_program( program );
    GLsizei i;
    int k;

    if (!get) get = (void *)egl.GetProcAddress( "glGetActiveUniformsiv" );
    if (!p) { get( program, n, indices, pname, params ); return; }
    for (i = 0; i < n; i++)
    {
        const struct core_emu_ref *r;
        if (indices[i] >= (GLuint)p->emu->active_count) { core_error( GL_INVALID_VALUE ); return; }
        r = &p->emu->actives[indices[i]];
        get( p->emu->prog[r->program], 1, &r->index, pname, &params[i] );
        if (pname == 0x8A3A && params[i] >= 0)
        {
            char name[256] = "";
            es.GetActiveUniformBlockName( p->emu->prog[r->program], params[i], sizeof(name), NULL, name );
            for (k = 0; k < p->emu->block_count; k++) if (!strcmp( p->emu->blocks[k].name, name )) params[i] = k;
        }
    }
}

static GLint core_glGetAttribLocation( GLuint program, const GLchar *name )
{
    struct core_program *p = core_gs_program( program );
    return es.GetAttribLocation( p ? p->emu->prog[IGXGLSL_P_VERTEX] : program, name );
}

static void core_glGetActiveAttrib( GLuint program, GLuint index, GLsizei size, GLsizei *length, GLint *count, GLenum *type, GLchar *name )
{
    struct core_program *p = core_gs_program( program );
    es.GetActiveAttrib( p ? p->emu->prog[IGXGLSL_P_VERTEX] : program, index, size, length, count, type, name );
}

static GLuint core_glGetUniformBlockIndex( GLuint program, const GLchar *name )
{
    struct core_program *p = core_gs_program( program );
    int k;

    if (core_cs_program( program )) return core_cs_block_index( program, 1, name );
    if (!p) return es.GetUniformBlockIndex( program, name );
    for (k = 0; k < p->emu->block_count; k++) if (!strcmp( p->emu->blocks[k].name, name )) return k;
    return 0xFFFFFFFFu;
}

static void core_glUniformBlockBinding( GLuint program, GLuint index, GLuint binding )
{
    struct core_program *p = core_gs_program( program );

    if (core_cs_program( program )) { core_cs_block_binding( program, 1, index, binding ); return; }
    if (ios_core->share->separables) __atomic_add_fetch( &ios_core->share->uniform_serial, 1, __ATOMIC_SEQ_CST );
    if (!p) { es.UniformBlockBinding( program, index, binding ); return; }
    if (index >= (GLuint)p->emu->block_count) { core_error( GL_INVALID_VALUE ); return; }
    core_emu_block_binding( p->emu, p->emu->blocks[index].name, binding );
}

static void core_glGetActiveUniformBlockName( GLuint program, GLuint index, GLsizei size, GLsizei *length, GLchar *name )
{
    struct core_program *p = core_gs_program( program );
    if (!p) { es.GetActiveUniformBlockName( program, index, size, length, name ); return; }
    if (index >= (GLuint)p->emu->block_count) { core_error( GL_INVALID_VALUE ); return; }
    core_copy_string( p->emu->blocks[index].name, size, length, name );
}

static void core_glGetActiveUniformBlockiv( GLuint program, GLuint index, GLenum pname, GLint *params )
{
    struct core_program *p = core_gs_program( program );
    const struct core_emu_ref *r;
    GLint i, count = 0, k;

    if (!p) { es.GetActiveUniformBlockiv( program, index, pname, params ); return; }
    if (index >= (GLuint)p->emu->block_count) { core_error( GL_INVALID_VALUE ); return; }
    r = &p->emu->blocks[index];
    es.GetActiveUniformBlockiv( p->emu->prog[r->program], r->index, pname, params );
    if (pname != 0x8A43 ) return;
    es.GetActiveUniformBlockiv( p->emu->prog[r->program], r->index, 0x8A42 , &count );
    for (i = 0; i < count; i++)
    {
        char name[256] = "";
        GLint size;
        GLenum type;
        es.GetActiveUniform( p->emu->prog[r->program], params[i], sizeof(name), NULL, &size, &type, name );
        for (k = 0; k < p->emu->active_count; k++) if (!strcmp( p->emu->actives[k].name, name )) params[i] = k;
    }
}

static GLuint core_separable_prepare( GLuint program );
static void core_separable_linked( GLuint program, GLuint stand_in );
static void core_subroutine_linked( GLuint program );
static void core_glLinkProgram( GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct igxglsl_uniform_init *inits = NULL;
    GLuint shaders[8];
    GLsizei count = 0, i;
    GLint linked = 0, current = 0;
    BOOL emulated;
    int total = 0, n;

    es.GetIntegerv( 0x8B8D , &current );
    if (core_cs_link( program ))
    {
        core_emu_drop( program );
        if (ios_core->cs_program == program) core_glUseProgram( program );
        return;
    }
    core_int_program_forget( program );
    GLuint stand_in = core_separable_prepare( program );
    emulated = core_link( program );
    core_separable_linked( program, stand_in );
    core_subroutine_linked( program );
    if (!emulated) core_sample_linked( program );
    core_apply_notes( program );

    es.GetProgramiv( program, 0x8B82 , &linked );
    if (!linked) { es.UseProgram( current ); return; }
    es.UseProgram( current );
    if (current == (GLint)program) core_glUseProgram( program );
    if (emulated) return;
    core_rect_uniforms( program );
    es.GetAttachedShaders( program, ARRAY_SIZE(shaders), &count, shaders );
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
    core_apply_inits( program, inits, total );
    for (n = 0; n < total; n++) free( inits[n].name );
    free( inits );
    es.UseProgram( current );
}

static void core_glClearDepth( GLdouble depth ) { es.ClearDepthf( (GLfloat)depth ); }

static void core_glDrawBuffer( GLenum buf )
{
    if (buf == 0x0404 || buf == 0x0406 || buf == 0x0408 ||
        buf == 0x0402 || buf == 0x0400 )
        buf = 0x0405;
    es.DrawBuffers( 1, &buf );
}

static GLenum core_point_mode( GLenum mode )
{
    if (ios_core->polygon_mode != GL_POINT_ || mode < 0x0004 || mode > 0x0009 ) return mode;
    if (es.IsEnabled( 0x0B44 ))
        CORE_DIFFERS( "OpenGL core: glPolygonMode(GL_POINT) draws the vertices of culled faces too\n" );
    return 0x0000;
}

static void core_glPolygonMode( GLenum face, GLenum mode )
{
    if (face != GL_FRONT_AND_BACK_) { core_error( GL_INVALID_ENUM ); return; }
    if (!es.PolygonModeANGLE)
    {
        if (mode == 0x1B01 ) { CORE_UNPROVIDED( "glPolygonMode(GL_LINE)" ); return; }
    }
    else es.PolygonModeANGLE( face, mode == GL_POINT_ ? GL_FILL_ : mode );
    ios_core->polygon_mode = mode;
}

static void core_glPointSize( GLfloat size )
{
    if (size <= 0.0f) { core_error( GL_INVALID_VALUE ); return; }
    ios_core->point_size = size;
    if (es.PointSize) es.PointSize( size );
    else if (size != 1.0f) CORE_UNPROVIDED( "glPointSize" );
}

static void core_glProvokingVertex( GLenum mode )
{
    if (es.ProvokingVertexANGLE) es.ProvokingVertexANGLE( mode );
    else if (mode != 0x8E4E ) CORE_UNPROVIDED( "glProvokingVertex(GL_FIRST_VERTEX_CONVENTION)" );
}

static GLuint *core_shared_binding( GLenum target )
{
    switch (target)
    {
    case GL_TEXTURE_BUFFER_: return &ios_core->texture_buffer_binding;
    case GL_COPY_WRITE_BUFFER_: return &ios_core->copy_write_binding;
    case 0x8F3F : return &ios_core->draw_indirect_binding;
    default: return core_x_binding( target );
    }
}

static GLenum core_buffer_target( GLenum target )
{
    struct ios_core_ctx *core = ios_core;
    GLuint *want = core_shared_binding( target );

    if (!want) return target;
    if (core->copy_write_actual != *want) { es.BindBuffer( GL_COPY_WRITE_BUFFER_, *want ); core->copy_write_actual = *want; }
    return GL_COPY_WRITE_BUFFER_;
}

static void core_glBindBuffer( GLenum target, GLuint buffer )
{
    GLuint *binding = core_shared_binding( target );

    if (!binding) { es.BindBuffer( target, buffer ); return; }
    *binding = buffer;
    es.BindBuffer( GL_COPY_WRITE_BUFFER_, buffer );
    ios_core->copy_write_actual = buffer;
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

static GLuint core_pipeline_use(void);

static inline void core_pre_draw(void)
{
    if (ios_core->pipeline && !ios_core->user_program) core_pipeline_use();
    if (ios_core->share->buffer_textures) core_buffer_textures_sync();
}

static void core_tf_count( GLenum mode, GLsizei count, GLsizei instances );

static void core_glDrawArrays( GLenum mode, GLint first, GLsizei count )
{
    struct core_int_swap swap;
    struct core_rect_draw rect;
    if (ios_core->discard) return;
    core_pre_draw();
    if (core_emulated()) { core_emu_draw( mode, first, count, 0, NULL, 0, 1 ); return; }
    if (mode == GL_PATCHES_) { core_error( GL_INVALID_OPERATION ); return; }
    core_int_draw_begin( &swap );
    core_rect_draw_begin( &rect );
    es.DrawArrays( core_point_mode( mode ), first, count );
    core_tf_count( mode, count, 1 );
    core_rect_draw_end( &rect );
    core_int_draw_end( &swap );
}
static void core_glDrawArraysInstanced( GLenum mode, GLint first, GLsizei count, GLsizei instances )
{
    struct core_int_swap swap;
    struct core_rect_draw rect;
    if (ios_core->discard) return;
    core_pre_draw();
    if (core_emulated()) { core_emu_draw( mode, first, count, 0, NULL, 0, instances ); return; }
    if (mode == GL_PATCHES_) { core_error( GL_INVALID_OPERATION ); return; }
    core_int_draw_begin( &swap );
    core_rect_draw_begin( &rect );
    if (core_base_instance()) core_bi_arrays( core_point_mode( mode ), first, count, instances, core_base_instance() );
    else es.DrawArraysInstanced( core_point_mode( mode ), first, count, instances );
    core_tf_count( mode, count, instances );
    core_rect_draw_end( &rect );
    core_int_draw_end( &swap );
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
    if (core_shared_binding( read ) && core_shared_binding( write ) && read != write)
    {
        GLint prev_read = 0;
        GLuint source = *core_shared_binding( read );
        es.GetIntegerv( 0x8F36 , &prev_read );
        es.BindBuffer( 0x8F36, source );
        es.CopyBufferSubData( 0x8F36, core_buffer_target( write ), read_offset, write_offset, size );
        es.BindBuffer( 0x8F36, prev_read );
        return;
    }
    read = core_buffer_target( read );
    es.CopyBufferSubData( read, core_buffer_target( write ), read_offset, write_offset, size );
}
static void core_tf_count( GLenum mode, GLsizei count, GLsizei instances )
{
    struct ios_core_ctx *core = ios_core;
    GLuint n;

    if (!core->tf_active || core->tf_paused || count <= 0 || !instances) return;
    switch (mode)
    {
    case 0x0000: n = count; break;
    case 0x0001: n = count / 2 * 2; break;
    case 0x0002: n = count > 1 ? count * 2 : 0; break;
    case 0x0003: n = count > 1 ? (count - 1) * 2 : 0; break;
    case 0x0004: n = count / 3 * 3; break;
    default: n = count > 2 ? (count - 2) * 3 : 0; break;
    }
    core->tf_count += instances > 0 ? n * instances : n;
}
static void core_glBeginTransformFeedback( GLenum mode )
{
    es.BeginTransformFeedback( mode );
    ios_core->tf_active = TRUE;
    ios_core->tf_paused = FALSE;
    ios_core->tf_count = 0;
}
static void core_glPauseTransformFeedback(void) { es.PauseTransformFeedback(); ios_core->tf_paused = TRUE; }
static void core_glResumeTransformFeedback(void) { es.ResumeTransformFeedback(); ios_core->tf_paused = FALSE; }
static void core_glBindTransformFeedback( GLenum target, GLuint name )
{
    es.BindTransformFeedback( target, name );
    ios_core->tf_bound = name;
}
static void core_glDrawTransformFeedback( GLenum mode, GLuint name )
{
    unsigned int i;
    for (i = 0; i < ARRAYSIZE(ios_core->tf_done); i++)
        if (ios_core->tf_done[i].name == name && ios_core->tf_done[i].vertices)
        {
            core_glDrawArrays( mode, 0, ios_core->tf_done[i].vertices );
            return;
        }
}
static void core_glDrawTransformFeedbackInstanced( GLenum mode, GLuint name, GLsizei instances )
{
    unsigned int i;
    for (i = 0; i < ARRAYSIZE(ios_core->tf_done); i++)
        if (ios_core->tf_done[i].name == name && ios_core->tf_done[i].vertices)
        {
            core_glDrawArraysInstanced( mode, 0, ios_core->tf_done[i].vertices, instances );
            return;
        }
}
static void core_tf_store(void)
{
    struct ios_core_ctx *core = ios_core;
    unsigned int i, slot = ARRAYSIZE(core->tf_done);

    core->tf_active = FALSE;
    for (i = 0; i < ARRAYSIZE(core->tf_done); i++)
    {
        if (core->tf_done[i].name == core->tf_bound) { slot = i; if (core->tf_done[i].vertices) break; }
        else if (slot == ARRAYSIZE(core->tf_done) && !core->tf_done[i].vertices) slot = i;
    }
    if (slot == ARRAYSIZE(core->tf_done))
    {
        CORE_DIFFERS( "OpenGL core: glDrawTransformFeedback counts are kept for 32 feedback objects\n" );
        return;
    }
    core->tf_done[slot].name = core->tf_bound;
    core->tf_done[slot].vertices = core->tf_count;
}

static void core_glEndTransformFeedback(void)
{
    __atomic_add_fetch( &ios_core->share->buffer_gen, 1, __ATOMIC_SEQ_CST );
    es.EndTransformFeedback();
    core_tf_store();
}

static void core_draw_elements_now( GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances, GLint base )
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
    if (core_emulated())
    {
        core_emu_draw( mode, 0, count, type, indices, base, instances < 0 ? 1 : instances );
        return;
    }
    if (mode == GL_PATCHES_) { core_error( GL_INVALID_OPERATION ); return; }
    core_tf_count( mode, count, instances < 0 ? 1 : instances );
    mode = core_point_mode( mode );
    if (core_base_instance() && !remap_restart)
    {
        core_bi_elements( mode, count, type, indices, instances, base, core_base_instance() );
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
    if (core_base_instance()) core_bi_elements( mode, count, GL_UNSIGNED_INT, NULL, instances, 0, core_base_instance() );
    else if (instances >= 0) es.DrawElementsInstanced( mode, count, GL_UNSIGNED_INT, NULL, instances );
    else es.DrawElements( mode, count, GL_UNSIGNED_INT, NULL );
    es.BindBuffer( 0x8893, element_buffer );
    free( out );
}

static void core_draw_elements( GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances, GLint base )
{
    struct core_int_swap swap;
    struct core_rect_draw rect;

    if (ios_core->discard) return;
    core_int_draw_begin( &swap );
    core_rect_draw_begin( &rect );
    core_draw_elements_now( mode, count, type, indices, instances, base );
    core_rect_draw_end( &rect );
    core_int_draw_end( &swap );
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

#define CORE_CA(target) ((target) == 0x9009 ? 0x8C1A : (target))
#define CORE_T1(target) ((target) == GL_TEXTURE_1D_ || (target) == GL_TEXTURE_BUFFER_ ? GL_TEXTURE_2D : CORE_CA(target))

struct core_rect_save { GLenum unit; GLint bound; };

static void core_rect_enter( struct core_rect_save *save )
{
    es.GetIntegerv( 0x84E0 , (GLint *)&save->unit );
    es.GetIntegerv( 0x8069 , &save->bound );
    es.BindTexture( GL_TEXTURE_2D, ios_core->rect_binding[(save->unit - 0x84C0) % CORE_RECT_UNITS] );
    ios_core->rect_entered = TRUE;
}

static void core_rect_leave( const struct core_rect_save *save )
{
    es.BindTexture( GL_TEXTURE_2D, save->bound );
    ios_core->rect_entered = FALSE;
}

#define CORE_RECT(call) \
    if (target == 0x84F5 && !ios_core->rect_entered) \
    { \
        struct core_rect_save rect_save; \
        core_rect_enter( &rect_save ); \
        call; \
        core_rect_leave( &rect_save ); \
        return; \
    }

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
    if (target == 0x84F5 )
    {
        GLint unit = 0;
        es.GetIntegerv( 0x84E0, &unit );
        ios_core->rect_binding[(unit - 0x84C0) % CORE_RECT_UNITS] = texture;
    }
    else es.BindTexture( CORE_T1( target ), texture );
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
    for (i = 0; i < n; i++)
    {
        int u;
        for (u = 0; u < CORE_RECT_UNITS; u++) if (textures[i] && ios_core->rect_binding[u] == textures[i]) ios_core->rect_binding[u] = 0;
    }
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

#include "opengl_pixels.h"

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

    *internal = core_tex_internal( *internal, *type );
    if (pixels) return;
    es.GetIntegerv( 0x88EF, &unpack_buffer );
    if (unpack_buffer) return;
    if ((f = core_tex_upload_format( *internal ))) { *format = f->format; *type = f->type; }
}

static void core_glHint( GLenum target, GLenum mode )
{
    if (mode != 0x1100 && mode != 0x1101 && mode != 0x1102) { core_error( GL_INVALID_ENUM ); return; }
    if ((target >= 0x0C50 && target <= 0x0C54) || target == 0x84EF) return;
    es.Hint( target, mode );
}

static void core_glTexImage2D( GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height, GLint border,
                               GLenum format, GLenum type, const void *pixels );
static BOOL core_tex_blocks( GLenum target, GLint level, GLenum internal, GLsizei width, GLsizei height, GLsizei depth, GLint border,
                             const void *pixels )
{
    unsigned int block = core_tex_block( internal );
    GLint saved[7], unpack_buffer = 0;
    size_t size;
    void *data;

    if (!block || pixels || width <= 0 || height <= 0) return FALSE;
    es.GetIntegerv( 0x88EF, &unpack_buffer );
    if (unpack_buffer) return FALSE;
    size = (size_t)((width + 3) / 4) * ((height + 3) / 4) * (depth ? depth : 1) * block;
    if (!(data = calloc( 1, size ))) { core_error( GL_OUT_OF_MEMORY ); return TRUE; }
    core_tex_converted( TRUE, saved );
    if (depth) es.CompressedTexImage3D( target, level, internal, width, height, depth, border, size, data );
    else es.CompressedTexImage2D( target, level, internal, width, height, border, size, data );
    core_tex_converted( FALSE, saved );
    free( data );
    return TRUE;
}

static GLint core_tex_uncompress( GLenum target, GLint level )
{
    BOOL cube = target >= 0x8515 && target <= 0x851A;
    GLint fixed = 0, i, face, kept = 0, largest = 0;

    es.GetTexParameteriv( cube ? 0x8513 : target, 0x912F , &fixed );
    CORE_DIFFERS( "OpenGL core: plain pixels for a compressed texture: %s\n", fixed ? "not compressed, refused" : "the texture is uncompressed" );
    es.GetTexLevelParameterivANGLE( target, level, 0x1003, &kept );
    if (fixed) return kept;
    es.GetIntegerv( 0x0D33 , &largest );
    for (i = 0; largest >> i; i++) for (face = 0; face < (cube ? 6 : 1); face++)
    {
        GLenum t = cube ? 0x8515 + face : target;
        GLint w = 0, h = 0, internal = 0;
        es.GetTexLevelParameterivANGLE( t, i, 0x1003, &internal );
        if (!core_tex_block( internal )) continue;
        es.GetTexLevelParameterivANGLE( t, i, 0x1000, &w );
        es.GetTexLevelParameterivANGLE( t, i, 0x1001, &h );
        core_glTexImage2D( t, i, core_tex_plain( internal ), w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL );
    }
    es.GetTexLevelParameterivANGLE( target, level, 0x1003, &kept );
    return kept;
}

static void core_glTexImage2D( GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height, GLint border,
                               GLenum format, GLenum type, const void *pixels )
{
    CORE_RECT( core_glTexImage2D( target, level, internal, width, height, border, format, type, pixels ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    GLint saved[7];
    void *converted;

    if (internal == 0x8C3D && ios_core->rgb9e5_as) internal = ios_core->rgb9e5_as;
    if (core_tex_blocks( target, level, internal, width, height, 0, border, pixels )) return;
    core_tex_alloc_format( &internal, &format, &type, pixels );
    if ((converted = core_tex_convert( internal, &format, &type, width, height, 0, pixels )))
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
    CORE_RECT( core_glTexSubImage2D( target, level, x, y, width, height, format, type, pixels ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    GLint saved[7], internal = 0;
    void *converted;

    if (es.GetTexLevelParameterivANGLE) es.GetTexLevelParameterivANGLE( target, level, 0x1003, &internal );
    if (core_tex_block( internal )) internal = core_tex_uncompress( target, level );
    if ((converted = core_tex_convert( internal, &format, &type, width, height, 0, pixels )))
    {
        core_tex_converted( TRUE, saved );
        es.TexSubImage2D( target, level, x, y, width, height, format, type, converted );
        core_tex_converted( FALSE, saved );
        free( converted );
    }
    else es.TexSubImage2D( target, level, x, y, width, height, format, type, pixels );
}

static void core_cube_array_allocated(void)
{
    es.TexParameteri( 0x8C1A, 0x2802 , 0x812F );
    es.TexParameteri( 0x8C1A, 0x2803 , 0x812F );
}
static void core_glTexStorage3D( GLenum target, GLsizei levels, GLenum internal, GLsizei width, GLsizei height, GLsizei depth )
{
    if (target == 0x9009) core_cube_array_allocated();
    es.TexStorage3D( CORE_CA( target ), levels, core_tex_sized( internal ), width, height, depth );
}
static void core_glCopyTexSubImage3D( GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLint x,
                                      GLint y, GLsizei width, GLsizei height )
{
    es.CopyTexSubImage3D( CORE_CA( target ), level, xoffset, yoffset, zoffset, x, y, width, height );
}
static void core_glCompressedTexImage3D( GLenum target, GLint level, GLenum internal, GLsizei width, GLsizei height,
                                         GLsizei depth, GLint border, GLsizei size, const void *data )
{
    if (target == 0x9009) core_cube_array_allocated();
    es.CompressedTexImage3D( CORE_CA( target ), level, internal, width, height, depth, border, size, data );
}
static void core_glCompressedTexSubImage3D( GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset,
                                            GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLsizei size,
                                            const void *data )
{
    es.CompressedTexSubImage3D( CORE_CA( target ), level, xoffset, yoffset, zoffset, width, height, depth, format, size, data );
}

static void core_glTexImage3D( GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height, GLsizei depth,
                               GLint border, GLenum format, GLenum type, const void *pixels )
{
    GLint saved[7];
    void *converted;

    if (target == 0x9009) core_cube_array_allocated();
    target = CORE_CA( target );
    if (core_tex_blocks( target, level, internal, width, height, depth, border, pixels )) return;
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

    target = CORE_CA( target );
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
    es.TexStorage2D( GL_TEXTURE_2D, levels, core_tex_sized( internal ), width, 1 );
}
static BOOL core_copy_depth( GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height );
static void core_pack_tight( BOOL begin, GLint state[5] );
static void core_glReadPixels( GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels );

static void core_copy_pixels( GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height )
{
    GLint saved[7], pack[5], swap = ios_core->pack_swap, unpack = ios_core->unpack_swap;
    GLfloat *data;

    if (width <= 0 || height <= 0) return;
    if (!(data = calloc( (size_t)width * height, 16 ))) { core_error( GL_OUT_OF_MEMORY ); return; }
    CORE_DIFFERS( "OpenGL core: a glCopyTex*Image2D between formats OpenGL ES does not copy goes through memory\n" );
    core_pack_tight( TRUE, pack );
    ios_core->pack_swap = ios_core->unpack_swap = FALSE;
    core_glReadPixels( x, y, width, height, GL_RGBA, GL_FLOAT, data );
    core_pack_tight( FALSE, pack );
    core_tex_converted( TRUE, saved );
    core_glTexSubImage2D( target, level, xoffset, yoffset, width, height, GL_RGBA, GL_FLOAT, data );
    core_tex_converted( FALSE, saved );
    ios_core->pack_swap = swap;
    ios_core->unpack_swap = unpack;
    free( data );
}

static void core_glCopyTexSubImage2D( GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height )
{
    GLenum error;
    CORE_RECT( core_glCopyTexSubImage2D( target, level, xoffset, yoffset, x, y, width, height ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    while ((error = es.GetError())) core_error( error );
    if (core_copy_depth( target, level, xoffset, yoffset, x, y, width, height )) return;
    ios_core->probing = TRUE;
    es.CopyTexSubImage2D( target, level, xoffset, yoffset, x, y, width, height );
    error = es.GetError();
    ios_core->probing = FALSE;
    if (!error) return;
    if (error == GL_INVALID_OPERATION && es.CheckFramebufferStatus( 0x8CA8 ) == 0x8CD5)
        core_copy_pixels( target, level, xoffset, yoffset, x, y, width, height );
    else core_error( error );
}

static void core_glCopyTexImage2D( GLenum target, GLint level, GLenum internal, GLint x, GLint y, GLsizei width, GLsizei height, GLint border )
{
    static void (*copy)( GLenum, GLint, GLenum, GLint, GLint, GLsizei, GLsizei, GLint );
    GLenum error, format, sized = core_tex_internal( internal, GL_UNSIGNED_BYTE );
    CORE_RECT( core_glCopyTexImage2D( target, level, internal, x, y, width, height, border ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    if (!copy) copy = (void *)egl.GetProcAddress( "glCopyTexImage2D" );
    while ((error = es.GetError())) core_error( error );
    format = core_tex_upload_format( sized ) ? core_tex_upload_format( sized )->format : 0;
    if (format != 0x1902 && format != 0x84F9)
    {
        ios_core->probing = TRUE;
        copy( target, level, sized, x, y, width, height, border );
        error = es.GetError();
        ios_core->probing = FALSE;
        if (!error) return;
        if (!format || error != GL_INVALID_OPERATION || es.CheckFramebufferStatus( 0x8CA8 ) != 0x8CD5) { core_error( error ); return; }
    }
    core_glTexImage2D( target, level, sized, width, height, border, format, GL_UNSIGNED_BYTE, NULL );
    core_glCopyTexSubImage2D( target, level, 0, 0, x, y, width, height );
}

static void core_glCopyTexImage1D( GLenum target, GLint level, GLenum internal, GLint x, GLint y, GLsizei width, GLint border )
{
    if (target != GL_TEXTURE_1D_) { core_error( GL_INVALID_ENUM ); return; }
    core_glCopyTexImage2D( GL_TEXTURE_2D, level, internal, x, y, width, 1, border );
}
static void core_glTexStorage2D( GLenum target, GLsizei levels, GLenum internal, GLsizei width, GLsizei height )
{
    CORE_RECT( core_glTexStorage2D( target, levels, internal, width, height ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    es.TexStorage2D( target, levels, core_tex_sized( internal ), width, height );
}
static void core_glFramebufferTexture2D( GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level )
{
    static void (*attach)( GLenum, GLenum, GLenum, GLuint, GLint );
    if (textarget == 0x84F5) textarget = GL_TEXTURE_2D;
    if (!attach) attach = (void *)egl.GetProcAddress( "glFramebufferTexture2D" );
    attach( target, attachment, textarget, texture, level );
}

static void core_glCopyTexSubImage1D( GLenum target, GLint level, GLint xoffset, GLint x, GLint y, GLsizei width )
{
    if (target != GL_TEXTURE_1D_) { core_error( GL_INVALID_ENUM ); return; }
    core_glCopyTexSubImage2D( GL_TEXTURE_2D, level, xoffset, 0, x, y, width, 1 );
}
static void core_glFramebufferTexture1D( GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level )
{
    es.FramebufferTexture2D( target, attachment, CORE_T1( textarget ), texture, level );
}
static void core_glGetTexParameteriv( GLenum target, GLenum pname, GLint *params )
{
    CORE_RECT( core_glGetTexParameteriv( target, pname, params ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    es.GetTexParameteriv( CORE_T1( target ), pname, params );
}
static void core_glGetTexParameterfv( GLenum target, GLenum pname, GLfloat *params )
{
    CORE_RECT( core_glGetTexParameterfv( target, pname, params ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    es.GetTexParameterfv( CORE_T1( target ), pname, params );
}
static void core_glGetTexLevelParameteriv( GLenum target, GLint level, GLenum pname, GLint *params )
{
    CORE_RECT( core_glGetTexLevelParameteriv( target, level, pname, params ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    if (!es.GetTexLevelParameterivANGLE) { CORE_UNPROVIDED( "glGetTexLevelParameteriv" ); return; }
    es.GetTexLevelParameterivANGLE( CORE_T1( target ), level, pname, params );
}
static void core_glGetTexLevelParameterfv( GLenum target, GLint level, GLenum pname, GLfloat *params )
{
    CORE_RECT( core_glGetTexLevelParameterfv( target, level, pname, params ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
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
    if (target == 0x9009 && (pname == 0x2802 || pname == 0x2803)) return;
    CORE_RECT( core_glTexParameteri( target, pname, param ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    target = CORE_T1( target );
    if (pname == GL_TEXTURE_LOD_BIAS_ && param) { CORE_UNPROVIDED( "glTexParameter(GL_TEXTURE_LOD_BIAS) other than 0" ); return; }
    if (pname == GL_TEXTURE_LOD_BIAS_) return;
    es.TexParameteri( target, pname, param );
}
static void core_glTexParameterf( GLenum target, GLenum pname, GLfloat param )
{
    if (target == 0x9009 && (pname == 0x2802 || pname == 0x2803)) return;
    CORE_RECT( core_glTexParameterf( target, pname, param ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    target = CORE_T1( target );
    if (pname == GL_TEXTURE_LOD_BIAS_ && param != 0.0f) { CORE_UNPROVIDED( "glTexParameter(GL_TEXTURE_LOD_BIAS) other than 0" ); return; }
    if (pname == GL_TEXTURE_LOD_BIAS_) return;
    es.TexParameterf( target, pname, param );
}
static void core_glTexParameteriv( GLenum target, GLenum pname, const GLint *params )
{
    CORE_RECT( core_glTexParameteriv( target, pname, params ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    int i;
    target = CORE_T1( target );
    if (pname == GL_TEXTURE_SWIZZLE_RGBA_) { for (i = 0; i < 4; i++) es.TexParameteri( target, GL_TEXTURE_SWIZZLE_R_ + i, params[i] ); return; }
    if (pname == GL_TEXTURE_LOD_BIAS_) { core_glTexParameteri( target, pname, params[0] ); return; }
    es.TexParameteriv( target, pname, params );
}
static void core_glTexParameterfv( GLenum target, GLenum pname, const GLfloat *params )
{
    CORE_RECT( core_glTexParameterfv( target, pname, params ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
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
    else
    {
        static void (*attach)( GLenum, GLenum, GLuint, GLint );
        if (!attach) attach = (void *)egl.GetProcAddress( "glFramebufferTextureEXT" );
        if (attach) attach( target, attachment, texture, level );
        else CORE_UNPROVIDED( "glFramebufferTexture with a cube, array or 3D texture (layered rendering)" );
    }
}

#include "opengl_readback.h"

static GLenum core_renderbuffer_format( GLenum internal )
{
    switch (internal)
    {
    case 0x1902 : return 0x81A6;
    case 0x84F9 : return 0x88F0;
    case 0x1901 : return 0x8D48;
    case GL_RGBA: return 0x8058;
    case GL_RGB: return 0x8051;
    case 0x1903 : return 0x8229;
    case 0x8227 : return 0x822B;
    default: return core_tex_sized( internal );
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

static struct core_query *core_query_find( GLuint id, BOOL create )
{
    struct ios_core_ctx *core = ios_core;
    unsigned int i;

    for (i = 0; i < core->query_count; i++) if (core->queries[i].id == id) return &core->queries[i];
    if (!create) return NULL;
    if (core->query_count == core->query_capacity)
    {
        unsigned int capacity = core->query_capacity ? core->query_capacity * 2 : 64;
        struct core_query *queries = realloc( core->queries, capacity * sizeof(*queries) );
        if (!queries) return NULL;
        core->queries = queries;
        core->query_capacity = capacity;
    }
    core->queries[core->query_count].id = id;
    core->queries[core->query_count].target = 0;
    return &core->queries[core->query_count++];
}

static void core_glBeginQuery( GLenum target, GLuint id )
{
    struct core_query *query;
    GLint other = 0;

    if (target == GL_SAMPLES_PASSED_ || target == 0x8C2F || target == 0x8D6A)
    {
        es.GetQueryiv( 0x8C2F, 0x8865 , &other );
        if (!other) es.GetQueryiv( 0x8D6A, 0x8865, &other );
        if (other) { core_error( GL_INVALID_OPERATION ); return; }
    }
    es.BeginQuery( target == GL_SAMPLES_PASSED_ ? 0x8D6A : target, id );
    if (!(query = core_query_find( id, TRUE ))) { core_error( GL_OUT_OF_MEMORY ); return; }
    query->target = target;
    if (target == GL_SAMPLES_PASSED_) ios_core->samples_query = id;
}

static void core_glEndQuery( GLenum target )
{
    if (target == GL_SAMPLES_PASSED_)
    {
        if (!ios_core->samples_query) { core_error( GL_INVALID_OPERATION ); return; }
        ios_core->samples_query = 0;
        es.EndQuery( 0x8D6A );
        return;
    }
    if (target == 0x8D6A && ios_core->samples_query) { core_error( GL_INVALID_OPERATION ); return; }
    es.EndQuery( target );
}

static void core_glGetQueryiv( GLenum target, GLenum pname, GLint *params )
{
    if (target == GL_SAMPLES_PASSED_)
    {
        if (pname == 0x8865 ) *params = ios_core->samples_query;
        else if (pname == 0x8864 ) *params = 32;
        else core_error( GL_INVALID_ENUM );
        return;
    }
    if (target == 0x8D6A && pname == 0x8865 && ios_core->samples_query) { *params = 0; return; }
    es.GetQueryiv( target, pname, params );
}

static GLuint64 core_query_value( GLuint id, GLenum pname, GLuint64 value )
{
    struct core_query *query;

    if (pname == 0x8866 && (query = core_query_find( id, FALSE )) &&
        (query->target == 0x8C2F || query->target == 0x8D6A))
        return !!value;
    return value;
}

static void core_glGetQueryObjectuiv( GLuint id, GLenum pname, GLuint *params )
{
    GLuint value = *params;
    es.GetQueryObjectuiv( id, pname, &value );
    *params = core_query_value( id, pname, value );
}

static void core_glGetQueryObjectiv( GLuint id, GLenum pname, GLint *params )
{
    GLuint value = *params;
    es.GetQueryObjectuiv( id, pname, &value );
    value = core_query_value( id, pname, value );
    *params = value > 0x7fffffffu ? 0x7fffffff : (GLint)value;
}

static void core_glGetQueryObjectui64v( GLuint id, GLenum pname, GLuint64 *params )
{
    void (*get)( GLuint, GLenum, GLuint64 * ) = (void *)egl.GetProcAddress( "glGetQueryObjectui64vEXT" );
    if (!get) { CORE_UNPROVIDED( "glGetQueryObjectui64v" ); return; }
    get( id, pname, params );
    *params = core_query_value( id, pname, *params );
}

static void core_glGetQueryObjecti64v( GLuint id, GLenum pname, GLint64 *params )
{
    core_glGetQueryObjectui64v( id, pname, (GLuint64 *)params );
}

static void core_glBeginConditionalRender( GLuint id, GLenum mode )
{
    struct core_query *query = core_query_find( id, FALSE );
    GLuint value = 0;

    if (mode < 0x8E13 || mode > 0x8E16) { core_error( GL_INVALID_ENUM ); return; }
    if (!es.IsQuery( id )) { core_error( GL_INVALID_VALUE ); return; }
    if (ios_core->conditional_query || id == ios_core->samples_query || !query ||
        (query->target != GL_SAMPLES_PASSED_ && query->target != 0x8C2F && query->target != 0x8D6A))
    {
        core_error( GL_INVALID_OPERATION );
        return;
    }
    es.GetQueryObjectuiv( id, 0x8866, &value );
    ios_core->conditional_query = id;
    ios_core->discard = !value;
}

static void core_glEndConditionalRender(void)
{
    if (!ios_core->conditional_query) { core_error( GL_INVALID_OPERATION ); return; }
    ios_core->conditional_query = 0;
    ios_core->discard = FALSE;
}

static void core_glClear( GLbitfield mask ) { if (!ios_core->discard) es.Clear( mask ); }
static void core_glClearBufferfv( GLenum buffer, GLint index, const GLfloat *value )
{ if (!ios_core->discard) es.ClearBufferfv( buffer, index, value ); }
static void core_glClearBufferiv( GLenum buffer, GLint index, const GLint *value )
{ if (!ios_core->discard) es.ClearBufferiv( buffer, index, value ); }
static void core_glClearBufferuiv( GLenum buffer, GLint index, const GLuint *value )
{ if (!ios_core->discard) es.ClearBufferuiv( buffer, index, value ); }
static void core_glClearBufferfi( GLenum buffer, GLint index, GLfloat depth, GLint stencil )
{ if (!ios_core->discard) es.ClearBufferfi( buffer, index, depth, stencil ); }

static BOOL core_indirect_command( const void *indirect, GLuint *command, unsigned int words )
{
    GLenum target;
    const GLuint *src;

    if (!ios_core->draw_indirect_binding || ((GLintptr)indirect & 3)) { core_error( GL_INVALID_OPERATION ); return FALSE; }
    target = core_buffer_target( 0x8F3F );
    if (!(src = es.MapBufferRange( target, (GLintptr)indirect, words * sizeof(*command), 1 )))
        return FALSE;
    memcpy( command, src, words * sizeof(*command) );
    es.UnmapBuffer( target );
    return TRUE;
}

static void core_glDrawArraysIndirect( GLenum mode, const void *indirect )
{
    GLuint command[4];

    if (!core_indirect_command( indirect, command, 4 ) || !command[0] || !command[1]) return;
    if (command[3]) { CORE_UNPROVIDED( "a base instance in an indirect draw (4.2)" ); return; }
    core_glDrawArraysInstanced( mode, command[2], command[0], command[1] );
}

static void core_glDrawElementsIndirect( GLenum mode, GLenum type, const void *indirect )
{
    GLuint command[5];
    GLintptr size = type == GL_UNSIGNED_BYTE ? 1 : type == GL_UNSIGNED_SHORT ? 2 : 4;

    if (!core_indirect_command( indirect, command, 5 ) || !command[0] || !command[1]) return;
    if (command[4]) { CORE_UNPROVIDED( "a base instance in an indirect draw (4.2)" ); return; }
    core_draw_elements( mode, command[0], type, (const void *)((GLintptr)command[2] * size), command[1], command[3] );
}

#define CORE_PROGRAM_PARAMS(...) ( GLuint program, __VA_ARGS__ )
#define CORE_PROGRAM_UNIFORM_FUNC(suffix, params, args) \
static void core_glProgramUniform##suffix CORE_PROGRAM_PARAMS params \
{ \
    struct core_program *saved = ios_core->gs_program; \
    GLint current = 0, linked = 0; \
    if (core_cs_program( program )) \
    { \
        GLuint used = ios_core->cs_program; \
        ios_core->cs_program = program; \
        core_cs_uniform##suffix args; \
        ios_core->cs_program = used; \
        return; \
    } \
    es.GetProgramiv( program, 0x8B82 , &linked ); \
    if (!linked) { core_error( GL_INVALID_OPERATION ); return; } \
    es.GetIntegerv( 0x8B8D , &current ); \
    es.UseProgram( program ); \
    ios_core->gs_program = core_own_program( program ); \
    { \
        GLuint pipeline = ios_core->pipeline; \
        ios_core->pipeline = 0; \
        core_glUniform##suffix args; \
        ios_core->pipeline = pipeline; \
    } \
    es.UseProgram( current ); \
    ios_core->gs_program = saved; \
}
CORE_GS_UNIFORMS(CORE_PROGRAM_UNIFORM_FUNC)
#define CORE_PROGRAM_UNIFORM_ENTRY(suffix, params, args) CORE(glProgramUniform##suffix),

static void core_glPatchParameteri( GLenum pname, GLint value )
{
    if (pname != 0x8E72 ) { core_error( GL_INVALID_ENUM ); return; }
    if (value < 1 || value > 32) { core_error( GL_INVALID_VALUE ); return; }
    ios_core->patch_vertices = value;
}

static void core_glPatchParameterfv( GLenum pname, const GLfloat *values )
{
    if (pname == 0x8E74 ) memcpy( ios_core->tess_outer, values, sizeof(ios_core->tess_outer) );
    else if (pname == 0x8E73 ) memcpy( ios_core->tess_inner, values, sizeof(ios_core->tess_inner) );
    else core_error( GL_INVALID_ENUM );
}

#include "opengl_pipeline.h"
#include "opengl_sample.h"
#include "opengl_subroutine.h"

static BOOL core_pipeline_begin( struct core_pipeline_active *active )
{
    struct core_pipeline *p = core_pipeline_find( ios_core->pipeline );
    if (!p || !p->active) { core_error( GL_INVALID_OPERATION ); return FALSE; }
    es.GetIntegerv( 0x8B8D , &active->current );
    active->emulated = ios_core->gs_program;
    es.UseProgram( p->active );
    ios_core->gs_program = core_own_program( p->active );
    return TRUE;
}

static void core_pipeline_end( const struct core_pipeline_active *active )
{
    es.UseProgram( active->current );
    ios_core->gs_program = active->emulated;
}

static const struct { const char *name; void *func; } core_overrides[] =
{
#define CORE(name) { #name, (void *)core_##name }
    CORE_PIPELINE_OVERRIDES
    CORE_SUBROUTINE_OVERRIDES
    CORE(glGetError), CORE(glGetString), CORE(glGetStringi), CORE(glGetIntegerv), CORE(glGetInteger64v),
    CORE(glGetBooleanv), CORE(glGetFloatv), CORE(glGetDoublev), CORE(glEnable), CORE(glDisable), CORE(glIsEnabled),
    CORE(glCreateShader), CORE(glDeleteShader), CORE(glShaderSource), CORE(glCompileShader), CORE(glGetShaderiv),
    CORE(glGetShaderInfoLog), CORE(glGetShaderSource), CORE(glLinkProgram),
    CORE(glViewport), CORE(glScissor), CORE(glDepthRangef), CORE(glViewportArrayv), CORE(glViewportIndexedf),
    CORE(glViewportIndexedfv), CORE(glScissorArrayv), CORE(glScissorIndexed), CORE(glScissorIndexedv),
    CORE(glDepthRangeArrayv), CORE(glDepthRangeIndexed), CORE(glEnablei), CORE(glDisablei), CORE(glIsEnabledi),
    CORE(glGetFloati_v), CORE(glGetDoublei_v), CORE(glGetIntegeri_v),
    CORE(glMinSampleShading), CORE(glPatchParameteri), CORE(glPatchParameterfv), CORE(glTransformFeedbackVaryings), CORE(glGetTransformFeedbackVarying),
    CORE(glGetActiveUniformBlockName), CORE(glGetActiveUniformBlockiv), CORE(glGetUniformIndices), CORE(glGetActiveUniformsiv),
    CORE(glAttachShader), CORE(glDetachShader), CORE(glBindAttribLocation), CORE(glDeleteProgram), CORE(glUseProgram),
    CORE(glGetUniformLocation), CORE(glGetProgramiv), CORE(glGetProgramInfoLog), CORE(glGetActiveUniform), CORE(glGetAttribLocation),
    CORE(glGetActiveAttrib), CORE(glGetUniformBlockIndex), CORE(glUniformBlockBinding), CORE(glGetUniformfv), CORE(glGetUniformiv),
    CORE_GS_UNIFORMS(CORE_GS_UNIFORM_ENTRY)
    CORE_GS_UNIFORMS(CORE_PROGRAM_UNIFORM_ENTRY)
    CORE(glDrawArraysIndirect), CORE(glDrawElementsIndirect),
    CORE(glCopyTexImage2D), CORE(glCopyTexSubImage2D), CORE(glTexStorage2D), CORE(glFramebufferTexture2D),
    CORE(glClearDepth), CORE(glDepthRange), CORE(glDrawBuffer), CORE(glPolygonMode), CORE(glPointSize), CORE(glLogicOp),
    CORE(glHint), CORE(glProvokingVertex), CORE(glMapBuffer), CORE(glGetBufferSubData),
    CORE(glDrawElements), CORE(glDrawRangeElements), CORE(glDrawElementsInstanced), CORE(glDrawElementsBaseVertex),
    CORE(glDrawRangeElementsBaseVertex), CORE(glDrawElementsInstancedBaseVertex), CORE(glMultiDrawArrays),
    CORE(glMultiDrawElements), CORE(glMultiDrawElementsBaseVertex), CORE(glPrimitiveRestartIndex),
    CORE(glBindTexture), CORE(glDeleteTextures), CORE(glTexParameteri), CORE(glTexParameterf), CORE(glTexParameteriv),
    CORE(glPixelStorei), CORE(glPixelStoref), CORE(glTexParameterfv), CORE(glFramebufferTexture), CORE(glReadPixels), CORE(glGetTexImage), CORE(glBlitFramebuffer), CORE(glGenerateMipmap), CORE(glTexImage2DMultisample),
    CORE(glRenderbufferStorage), CORE(glRenderbufferStorageMultisample), CORE(glTexBuffer), CORE(glTexBufferRange),
    CORE(glDrawArrays), CORE(glDrawArraysInstanced), CORE(glBufferData), CORE(glBufferSubData), CORE(glUnmapBuffer),
    CORE(glCopyBufferSubData), CORE(glEndTransformFeedback), CORE(glBeginTransformFeedback),
    CORE(glPauseTransformFeedback), CORE(glResumeTransformFeedback), CORE(glBindTransformFeedback), CORE(glDrawTransformFeedback),
    CORE(glDrawTransformFeedbackInstanced), CORE(glBindBuffer), CORE(glMapBufferRange),
    CORE(glFlushMappedBufferRange), CORE(glGetBufferParameteriv), CORE(glGetBufferParameteri64v), CORE(glGetBufferPointerv),
    CORE(glTexImage1D), CORE(glTexSubImage1D), CORE(glTexStorage1D), CORE(glCopyTexSubImage1D), CORE(glCopyTexImage1D), CORE(glFramebufferTexture1D),
    CORE(glGetTexParameteriv), CORE(glGetTexParameterfv), CORE(glGetTexLevelParameteriv), CORE(glGetTexLevelParameterfv), CORE(glTexImage2D), CORE(glTexSubImage2D),
    CORE(glTexImage3D), CORE(glTexSubImage3D), CORE(glTexStorage3D), CORE(glCopyTexSubImage3D),
    CORE(glCompressedTexImage3D), CORE(glCompressedTexSubImage3D), CORE(glBeginQuery), CORE(glEndQuery), CORE(glGetQueryiv),
    CORE(glGetQueryObjectiv), CORE(glGetQueryObjectuiv), CORE(glGetQueryObjecti64v), CORE(glGetQueryObjectui64v),
    CORE(glBeginConditionalRender), CORE(glEndConditionalRender), CORE(glClear), CORE(glClearBufferfv),
    CORE(glClearBufferiv), CORE(glClearBufferuiv), CORE(glClearBufferfi),
#undef CORE
};

static const struct { const char *name, *es_name; } core_aliases[] =
{
    { "glBindFragDataLocation", "glBindFragDataLocationEXT" },
    { "glBindFragDataLocationIndexed", "glBindFragDataLocationIndexedEXT" },
    { "glGetFragDataIndex", "glGetFragDataIndexEXT" },
    { "glQueryCounter", "glQueryCounterEXT" }, { "glClipControl", "glClipControlEXT" },
    { "glColorMaski", "glColorMaskiOES" },
    { "glBlendFunci", "glBlendFunciOES" }, { "glBlendFunciARB", "glBlendFunciOES" },
    { "glBlendFuncSeparatei", "glBlendFuncSeparateiOES" }, { "glBlendFuncSeparateiARB", "glBlendFuncSeparateiOES" },
    { "glBlendEquationi", "glBlendEquationiOES" }, { "glBlendEquationiARB", "glBlendEquationiOES" },
    { "glBlendEquationSeparatei", "glBlendEquationSeparateiOES" }, { "glBlendEquationSeparateiARB", "glBlendEquationSeparateiOES" },
    { "glDebugMessageCallback", "glDebugMessageCallbackKHR" }, { "glDebugMessageControl", "glDebugMessageControlKHR" },
    { "glDebugMessageInsert", "glDebugMessageInsertKHR" }, { "glGetDebugMessageLog", "glGetDebugMessageLogKHR" },
    { "glPushDebugGroup", "glPushDebugGroupKHR" }, { "glPopDebugGroup", "glPopDebugGroupKHR" },
    { "glObjectLabel", "glObjectLabelKHR" }, { "glGetObjectLabel", "glGetObjectLabelKHR" },
    { "glObjectPtrLabel", "glObjectPtrLabelKHR" }, { "glGetObjectPtrLabel", "glGetObjectPtrLabelKHR" },
    { "glGetPointerv", "glGetPointervKHR" },
    { "glGetMultisamplefv", "glGetMultisamplefvANGLE" }, { "glSampleMaski", "glSampleMaskiANGLE" },
};

#include "opengl_compat.h"
static void *ios_core_resolve( const char *name );
#include "opengl_gl4x.h"

static void *ios_core_resolve( const char *name )
{
    unsigned int i;

    char base[80];
    size_t len = strlen( name );

    for (i = 0; i < ARRAY_SIZE(compat_overrides); i++)
        if (!strcmp( compat_overrides[i].name, name )) return compat_overrides[i].func;
    void *proc_x;

    if ((proc_x = core_gl4x_resolve( name ))) return proc_x;
    for (i = 0; i < ARRAY_SIZE(core_overrides); i++)
        if (!strcmp( core_overrides[i].name, name )) return core_overrides[i].func;
    for (i = 0; i < ARRAY_SIZE(core_aliases); i++)
        if (!strcmp( core_aliases[i].name, name )) return egl.GetProcAddress( core_aliases[i].es_name );
    if (len > 3 && len < sizeof(base) && (!strcmp( name + len - 3, "ARB" ) || !strcmp( name + len - 3, "EXT" )) &&
        strncmp( name, "glTexture", 9 ) && strncmp( name, "glNamed", 7 ) && strncmp( name, "glMatrix", 8 ) &&
        strncmp( name, "glMultiTexImage", 15 ) && strncmp( name, "glBindProgram", 13 ) && strncmp( name, "glProgram", 9 ))
    {
        void *proc;
        memcpy( base, name, len - 3 );
        base[len - 3] = 0;
        if ((proc = ios_core_resolve( base ))) return proc;
    }
    return egl.GetProcAddress( name );
}
