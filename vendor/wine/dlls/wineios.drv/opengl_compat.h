#include <math.h>

#define CF_UNITS  8
#define CF_SLOTS  16
#define CF_NORMAL    2
#define CF_COLOR     3
#define CF_SECONDARY 4
#define CF_FOG       5
#define CF_TEX0      8
#define CF_LIGHTS    8
#define CF_CLIPS     6
#define CF_STACK     32
#define CF_VERTEX_FLOATS (CF_SLOTS * 4)
#define CF_EVAL_ORDER 64
#define CF_NAMES 64
#define CF_SLOT_MATERIAL 6
#define CF_MATERIAL_UNIT 31

enum { CF_T1D, CF_T2D, CF_TRECT, CF_T3D, CF_TCUBE, CF_TARGETS };
static const GLenum cf_targets[CF_TARGETS] = { 0x0DE0, 0x0DE1, 0x84F5, 0x806F, 0x8513 };

struct cf_array { BOOL enabled; GLint size; GLenum type; GLsizei stride; const void *pointer; GLuint buffer; };
struct cf_vao { struct cf_vao *next; GLuint name; struct cf_array a[CF_SLOTS]; struct cf_array edge, index; };

struct cf_light
{
    float ambient[4], diffuse[4], specular[4], position[4], spot_dir[4];
    float spot_exp, spot_cutoff, att[3];
};
struct cf_material { float ambient[4], diffuse[4], specular[4], emission[4], shininess; };
struct cf_env
{
    GLenum mode, combine[2], src[2][3], op[2][3];
    float scale[2], color[4], lod_bias;
};
struct cf_gen { GLenum mode[4]; float object[4][4], eye[4][4]; };
struct cf_unit
{
    unsigned int enabled;
    unsigned int gen_enabled;
    struct cf_env env;
    struct cf_gen gen;
    BOOL coord_replace;
};

struct cf_state
{
    BOOL lighting, color_material, normalize, rescale, fog, alpha_test, two_side, local_viewer, separate_specular;
    BOOL point_sprite, line_stipple, polygon_stipple, color_logic_op;
    BOOL vertex_program, fragment_program;
    unsigned int lights_on, clips_on;
    GLenum cm_face, cm_mode, alpha_func, fog_mode, fog_coord_src, shade_model, logic_op, matrix_mode, polygon_mode;
    float alpha_ref, fog_density, fog_start, fog_end, fog_color[4], model_ambient[4];
    float point_size, point_min, point_max, point_att[3];
    struct cf_light lights[CF_LIGHTS];
    struct cf_material material[2];
    float clip[CF_CLIPS][4];
    struct cf_unit units[CF_UNITS];
    float current[CF_SLOTS][4];
    float raster[4], raster_color[4], zoom[2];
    BOOL raster_valid;
    BOOL auto_normal;
    unsigned int maps_on[2];
    struct { int un, vn; float u1, u2, v1, v2; } grid[2];
    int stipple_factor;
    GLushort stipple_pattern;
    GLuint stipple[32];
    float clear_accum[4], index;
};

struct cf_map { int uorder, vorder; float u1, u2, v1, v2, *points; };
struct cf_matop { int at; GLenum face, pname; float v[4]; };

struct cf_stack { float m[CF_STACK][16]; int top; };

struct cf_binding { GLint location; short what, index; };
struct cf_prog
{
    struct cf_prog *next;
    GLuint name;
    unsigned int serial;
    unsigned int slots;
    struct cf_binding *bind;
    int count;
};

struct cf_key
{
    unsigned char lighting, lights, two_side, local_viewer, separate_specular, color_material, cm_face, cm_mode;
    unsigned char normalize, rescale, fog, fog_coord, flat, clips, point_sprite;
    unsigned short fog_mode;
    unsigned char spot, positional;
    unsigned char material_table, line_stipple, polygon_stipple;
    struct
    {
        unsigned char target;
        unsigned char base;
        unsigned char gen, coord_replace;
        short lod_bias;
        unsigned short env, combine[2], src[2][3], op[2][3], gen_mode[4];
    } unit[CF_UNITS];
};
struct cf_fixed { struct cf_fixed *next; struct cf_key key; GLuint program; };

struct cf_saved_es
{
    GLboolean blend, depth_test, cull, scissor_test, stencil_test, poly_offset, dither, depth_mask, color_mask[4];
    GLint blend_src_rgb, blend_dst_rgb, blend_src_a, blend_dst_a, blend_eq_rgb, blend_eq_a, depth_func, cull_face, front_face;
    GLint viewport[4], scissor[4], stencil_func, stencil_ref, stencil_mask, stencil_write, stencil_fail, stencil_zfail, stencil_zpass;
    GLint active_texture;
    GLfloat clear_color[4], line_width, clear_depth, offset_factor, offset_units, blend_color[4], depth_range[2];
};
struct cf_attrib_entry { GLbitfield mask; struct cf_state state; struct cf_saved_es es; GLuint bound[CF_UNITS][CF_TARGETS], list_base; };
struct cf_client_entry { GLbitfield mask; struct cf_vao vao; GLuint array_buffer, element_buffer; int client_unit; GLint pixel[8]; };

struct cf_cmd { unsigned short op; int i[6]; float f[16]; void *blob; size_t size; };
struct cf_list { struct cf_list *next; GLuint name; struct cf_cmd *cmds; int count, capacity; };

struct cf_lists { struct cf_list *list[256]; GLuint next_name; };

struct compat
{
    struct cf_state s;
    struct cf_stack modelview, projection, texture[CF_UNITS], color_matrix;
    unsigned int serial;
    int active_unit, client_unit;
    GLuint program;
    GLuint vao;
    GLuint bound[CF_UNITS][CF_TARGETS];
    struct core_texture own[CF_TARGETS];
    struct cf_vao *vaos;
    struct cf_prog *progs;
    struct cf_fixed *fixed;
    BOOL in_begin;
    GLenum prim;
    unsigned int imm_mask;
    float *imm;
    int imm_count, imm_capacity;
    GLuint imm_vao, imm_buffer, index_buffer, blit_vao, blit_texture, default_vs, default_fs, blit_program;
    struct cf_attrib_entry *attribs[16];
    int attrib_depth;
    struct cf_client_entry clients[16];
    int client_depth;
    struct cf_list *compiling;
    GLenum list_mode;
    int replay_depth;
    GLuint list_base;
    GLuint *mipmapped;
    int mipmapped_count, mipmapped_capacity;
    const char *extension_string;
    GLint proxy[3];
    struct cf_arb *arb;
    GLenum render_mode, feedback_type;
    GLuint *select, names[CF_NAMES];
    GLfloat *feedback;
    int select_size, select_used, feedback_size, feedback_used, name_depth, hits;
    BOOL select_overflow, feedback_overflow, hit;
    double hit_min, hit_max;
    struct cf_map maps[2][9];
    struct cf_matop *matops;
    int matop_count, matop_capacity;
    const struct cf_matop *draw_ops;
    int draw_op_count;
    BOOL material_table;
    GLenum draw_mode;
    BOOL stippled;
    GLuint material_texture, accum_program, accum_texture[2], accum_fbo[2];
    int accum_width, accum_height;
};

#define CF_ES \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    X(void, EnableVertexAttribArray, (GLuint)) X(void, DisableVertexAttribArray, (GLuint)) \
    X(void, VertexAttrib4fv, (GLuint, const GLfloat *)) \
    X(void, VertexAttribDivisor, (GLuint, GLuint)) \
    X(void, BindVertexArray, (GLuint)) X(void, GenVertexArrays, (GLsizei, GLuint *)) X(void, DeleteVertexArrays, (GLsizei, const GLuint *)) \
    X(void, DeleteBuffers, (GLsizei, const GLuint *)) \
    X(void, Uniform1f, (GLint, GLfloat)) X(void, Uniform1i, (GLint, GLint)) X(void, Uniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, GetActiveAttrib, (GLuint, GLuint, GLsizei, GLsizei *, GLint *, GLenum *, GLchar *)) \
    X(GLint, GetAttribLocation, (GLuint, const GLchar *)) \
    X(void, BindAttribLocation, (GLuint, GLuint, const GLchar *)) \
    X(GLuint, CreateProgram, (void)) X(void, DeleteProgram, (GLuint)) X(void, DetachShader, (GLuint, GLuint)) \
    X(void, AttachShader, (GLuint, GLuint)) X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    X(void, ActiveTexture, (GLenum)) X(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) \
    X(void, BlendEquationSeparate, (GLenum, GLenum)) X(void, BlendColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, DepthFunc, (GLenum)) X(void, DepthMask, (GLboolean)) X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, CullFace, (GLenum)) X(void, FrontFace, (GLenum)) X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, Scissor, (GLint, GLint, GLsizei, GLsizei)) X(void, StencilFunc, (GLenum, GLint, GLuint)) \
    X(void, StencilOp, (GLenum, GLenum, GLenum)) X(void, StencilMask, (GLuint)) X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, ClearStencil, (GLint)) X(void, LineWidth, (GLfloat)) X(void, PolygonOffset, (GLfloat, GLfloat)) \
    X(void, Hint, (GLenum, GLenum)) X(void, PixelStorei, (GLenum, GLint)) \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
    X(void, CompressedTexImage2D, (GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void *)) \
    X(void, CompressedTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void *))
#define X(ret, name, args) static ret (*cfes_##name) args;
CF_ES
#undef X

#define CF_DIRTY(c) ((c)->serial++)

#define CF_GET(ret_value) \
    struct compat *c = ios_core->compat; \
    if (!c) { static int once_; ios_gl_unprovided( __func__ + 3, &once_ ); return ret_value; }
#define CF_CHECK() CF_GET()

enum
{
    CFL_BEGIN_END = 1, CFL_ATTRIB, CFL_MATRIX_MODE, CFL_LOAD_MATRIX, CFL_MULT_MATRIX, CFL_PUSH_MATRIX, CFL_POP_MATRIX,
    CFL_ENABLE, CFL_DISABLE, CFL_BIND_TEXTURE, CFL_ACTIVE_TEXTURE, CFL_MATERIAL, CFL_LIGHT, CFL_LIGHT_MODEL, CFL_FOG,
    CFL_TEX_ENV, CFL_TEX_GEN, CFL_BLEND_FUNC, CFL_BLEND_SEPARATE, CFL_ALPHA_FUNC, CFL_DEPTH_FUNC, CFL_DEPTH_MASK,
    CFL_SHADE_MODEL, CFL_POLYGON_MODE, CFL_CULL_FACE, CFL_FRONT_FACE, CFL_LINE_WIDTH, CFL_POINT_SIZE, CFL_TEX_PARAMETER,
    CFL_CALL_LIST, CFL_CALL_OFFSET, CFL_LIST_BASE, CFL_USE_PROGRAM, CFL_CLEAR, CFL_CLEAR_COLOR, CFL_COLOR_MASK,
    CFL_BITMAP, CFL_RASTER_POS, CFL_PUSH_ATTRIB, CFL_POP_ATTRIB, CFL_STENCIL_FUNC, CFL_STENCIL_OP, CFL_STENCIL_MASK,
    CFL_VIEWPORT, CFL_SCISSOR, CFL_POLYGON_OFFSET, CFL_COLOR_MATERIAL, CFL_CLIP_PLANE, CFL_LOAD_IDENTITY, CFL_DRAW_BUFFER,
    CFL_INIT_NAMES, CFL_PUSH_NAME, CFL_POP_NAME, CFL_LOAD_NAME, CFL_PASS_THROUGH, CFL_ACCUM, CFL_CLEAR_ACCUM,
    CFL_LINE_STIPPLE, CFL_LOGIC_OP, CFL_POLYGON_STIPPLE, CFL_MAP_GRID, CFL_MAP, CFL_DRAW_PIXELS, CFL_COPY_PIXELS,
};

static struct cf_cmd *cf_record( struct compat *c, int op )
{
    struct cf_list *list = c->compiling;
    if (list->count == list->capacity)
    {
        int capacity = list->capacity ? list->capacity * 2 : 16;
        struct cf_cmd *cmds = realloc( list->cmds, capacity * sizeof(*cmds) );
        if (!cmds) { core_error( GL_OUT_OF_MEMORY ); return NULL; }
        list->cmds = cmds;
        list->capacity = capacity;
    }
    memset( &list->cmds[list->count], 0, sizeof(*list->cmds) );
    list->cmds[list->count].op = op;
    return &list->cmds[list->count++];
}

#define CF_RECORDING(c) ((c) && (c)->compiling && !(c)->replay_depth)
#define CF_LIST_I(c, op, ...) do { if (CF_RECORDING(c)) { const int a_[] = { __VA_ARGS__ }; struct cf_cmd *cmd_ = cf_record( c, op ); \
    if (cmd_) memcpy( cmd_->i, a_, sizeof(a_) ); if ((c)->list_mode == 0x1300 ) return; } } while (0)
#define CF_LIST_IF(c, op, n, fv, ...) do { if (CF_RECORDING(c)) { const int a_[] = { __VA_ARGS__ }; struct cf_cmd *cmd_ = cf_record( c, op ); \
    if (cmd_) { memcpy( cmd_->i, a_, sizeof(a_) ); memcpy( cmd_->f, fv, (n) * sizeof(float) ); } \
    if ((c)->list_mode == 0x1300) return; } } while (0)

static const float cf_identity[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };

static void cf_mat_mul( float *out, const float *a, const float *b )
{
    float r[16];
    int i, j;
    for (j = 0; j < 4; j++)
        for (i = 0; i < 4; i++)
            r[j * 4 + i] = a[i] * b[j * 4] + a[4 + i] * b[j * 4 + 1] + a[8 + i] * b[j * 4 + 2] + a[12 + i] * b[j * 4 + 3];
    memcpy( out, r, sizeof(r) );
}

static void cf_mat_vec( float *out, const float *m, const float *v )
{
    float r[4];
    int i;
    for (i = 0; i < 4; i++) r[i] = m[i] * v[0] + m[4 + i] * v[1] + m[8 + i] * v[2] + m[12 + i] * v[3];
    memcpy( out, r, sizeof(r) );
}

static BOOL cf_mat_inverse( float *out, const float *m )
{
    float inv[16], det;
    int i;
#define M(a,b,c) (m[a] * m[b] * m[c])
    inv[0]  =  M(5,10,15) - M(5,11,14) - M(9,6,15) + M(9,7,14) + M(13,6,11) - M(13,7,10);
    inv[4]  = -M(4,10,15) + M(4,11,14) + M(8,6,15) - M(8,7,14) - M(12,6,11) + M(12,7,10);
    inv[8]  =  M(4,9,15) - M(4,11,13) - M(8,5,15) + M(8,7,13) + M(12,5,11) - M(12,7,9);
    inv[12] = -M(4,9,14) + M(4,10,13) + M(8,5,14) - M(8,6,13) - M(12,5,10) + M(12,6,9);
    inv[1]  = -M(1,10,15) + M(1,11,14) + M(9,2,15) - M(9,3,14) - M(13,2,11) + M(13,3,10);
    inv[5]  =  M(0,10,15) - M(0,11,14) - M(8,2,15) + M(8,3,14) + M(12,2,11) - M(12,3,10);
    inv[9]  = -M(0,9,15) + M(0,11,13) + M(8,1,15) - M(8,3,13) - M(12,1,11) + M(12,3,9);
    inv[13] =  M(0,9,14) - M(0,10,13) - M(8,1,14) + M(8,2,13) + M(12,1,10) - M(12,2,9);
    inv[2]  =  M(1,6,15) - M(1,7,14) - M(5,2,15) + M(5,3,14) + M(13,2,7) - M(13,3,6);
    inv[6]  = -M(0,6,15) + M(0,7,14) + M(4,2,15) - M(4,3,14) - M(12,2,7) + M(12,3,6);
    inv[10] =  M(0,5,15) - M(0,7,13) - M(4,1,15) + M(4,3,13) + M(12,1,7) - M(12,3,5);
    inv[14] = -M(0,5,14) + M(0,6,13) + M(4,1,14) - M(4,2,13) - M(12,1,6) + M(12,2,5);
    inv[3]  = -M(1,6,11) + M(1,7,10) + M(5,2,11) - M(5,3,10) - M(9,2,7) + M(9,3,6);
    inv[7]  =  M(0,6,11) - M(0,7,10) - M(4,2,11) + M(4,3,10) + M(8,2,7) - M(8,3,6);
    inv[11] = -M(0,5,11) + M(0,7,9) + M(4,1,11) - M(4,3,9) - M(8,1,7) + M(8,3,5);
    inv[15] =  M(0,5,10) - M(0,6,9) - M(4,1,10) + M(4,2,9) + M(8,1,6) - M(8,2,5);
#undef M
    det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (det == 0.0f) { memcpy( out, cf_identity, sizeof(cf_identity) ); return FALSE; }
    for (i = 0; i < 16; i++) out[i] = inv[i] / det;
    return TRUE;
}

static void cf_mat_transpose( float *out, const float *m )
{
    float r[16];
    int i;
    for (i = 0; i < 16; i++) r[i] = m[(i % 4) * 4 + i / 4];
    memcpy( out, r, sizeof(r) );
}

static struct cf_stack *cf_current_stack( struct compat *c )
{
    switch (c->s.matrix_mode)
    {
    case 0x1701: return &c->projection;
    case 0x1702: return &c->texture[c->active_unit < CF_UNITS ? c->active_unit : 0];
    case 0x1800: return &c->color_matrix;
    default: return &c->modelview;
    }
}
#define CF_TOP(stack) ((stack)->m[(stack)->top])

static void cf_glMatrixMode( GLenum mode )
{
    CF_CHECK();
    CF_LIST_I( c, CFL_MATRIX_MODE, mode );
    if (mode != 0x1700 && mode != 0x1701 && mode != 0x1702 && mode != 0x1800) { core_error( GL_INVALID_ENUM ); return; }
    c->s.matrix_mode = mode;
}

static void cf_load_matrix( const float *m )
{
    CF_CHECK();
    CF_LIST_IF( c, CFL_LOAD_MATRIX, 16, m, 0 );
    memcpy( CF_TOP( cf_current_stack( c ) ), m, 16 * sizeof(float) );
    CF_DIRTY( c );
}

static void cf_mult_matrix( const float *m )
{
    struct cf_stack *stack;
    CF_CHECK();
    CF_LIST_IF( c, CFL_MULT_MATRIX, 16, m, 0 );
    stack = cf_current_stack( c );
    cf_mat_mul( CF_TOP( stack ), CF_TOP( stack ), m );
    CF_DIRTY( c );
}

static void cf_glLoadIdentity(void) { cf_load_matrix( cf_identity ); }

static void cf_glPushMatrix(void)
{
    struct cf_stack *stack;
    CF_CHECK();
    CF_LIST_I( c, CFL_PUSH_MATRIX, 0 );
    stack = cf_current_stack( c );
    if (stack->top == CF_STACK - 1) { core_error( 0x0503 ); return; }
    memcpy( stack->m[stack->top + 1], stack->m[stack->top], 16 * sizeof(float) );
    stack->top++;
}

static void cf_glPopMatrix(void)
{
    struct cf_stack *stack;
    CF_CHECK();
    CF_LIST_I( c, CFL_POP_MATRIX, 0 );
    stack = cf_current_stack( c );
    if (!stack->top) { core_error( 0x0504 ); return; }
    stack->top--;
    CF_DIRTY( c );
}

static void cf_translate( float x, float y, float z )
{
    float m[16];
    memcpy( m, cf_identity, sizeof(m) );
    m[12] = x; m[13] = y; m[14] = z;
    cf_mult_matrix( m );
}
static void cf_scale( float x, float y, float z )
{
    float m[16];
    memcpy( m, cf_identity, sizeof(m) );
    m[0] = x; m[5] = y; m[10] = z;
    cf_mult_matrix( m );
}
static void cf_rotate( float angle, float x, float y, float z )
{
    float m[16], len = sqrtf( x * x + y * y + z * z ), s = sinf( angle * (float)M_PI / 180.0f ),
          k = cosf( angle * (float)M_PI / 180.0f ), ic = 1.0f - k;
    if (len == 0.0f) return;
    x /= len; y /= len; z /= len;
    memcpy( m, cf_identity, sizeof(m) );
    m[0] = x * x * ic + k;     m[4] = x * y * ic - z * s; m[8] = x * z * ic + y * s;
    m[1] = y * x * ic + z * s; m[5] = y * y * ic + k;     m[9] = y * z * ic - x * s;
    m[2] = x * z * ic - y * s; m[6] = y * z * ic + x * s; m[10] = z * z * ic + k;
    cf_mult_matrix( m );
}
static void cf_glOrtho( GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f )
{
    float m[16];
    if (l == r || b == t || n == f) { core_error( GL_INVALID_VALUE ); return; }
    memcpy( m, cf_identity, sizeof(m) );
    m[0] = (float)(2.0 / (r - l)); m[5] = (float)(2.0 / (t - b)); m[10] = (float)(-2.0 / (f - n));
    m[12] = (float)(-(r + l) / (r - l)); m[13] = (float)(-(t + b) / (t - b)); m[14] = (float)(-(f + n) / (f - n));
    cf_mult_matrix( m );
}
static void cf_glFrustum( GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f )
{
    float m[16];
    if (l == r || b == t || n <= 0 || f <= 0 || n == f) { core_error( GL_INVALID_VALUE ); return; }
    memset( m, 0, sizeof(m) );
    m[0] = (float)(2.0 * n / (r - l)); m[5] = (float)(2.0 * n / (t - b));
    m[8] = (float)((r + l) / (r - l)); m[9] = (float)((t + b) / (t - b));
    m[10] = (float)(-(f + n) / (f - n)); m[11] = -1.0f; m[14] = (float)(-2.0 * f * n / (f - n));
    cf_mult_matrix( m );
}

static void cf_array_element_now( struct compat *c, GLint index );
static void cf_draw_immediate( struct compat *c, GLenum mode, unsigned int mask, const float *data, GLuint buffer, int count );
static BOOL cf_on_cpu( const struct compat *c, GLenum mode );
static void cf_feed( struct compat *c, GLenum mode, unsigned int mask, const float *data, int count,
                     const struct cf_matop *ops, int nops );
static float *cf_stipple_lines( struct compat *c, GLenum mode, unsigned int mask, const float *data, int count, int *out_count );
static void cf_material_apply( struct compat *c, const struct cf_matop *op );
static void cf_name_hit( struct compat *c, float z );
static void cf_feed_raster( struct compat *c, GLenum token );
static void cf_clear_accum( struct compat *c );

static void cf_attrib( int slot, float x, float y, float z, float w )
{
    float v[4] = { x, y, z, w };
    CF_CHECK();
    if (!c->in_begin)
    {
        CF_LIST_IF( c, CFL_ATTRIB, 4, v, slot );
        CF_DIRTY( c );
        if (slot) cfes_VertexAttrib4fv( slot, v );
    }
    else c->imm_mask |= 1u << slot;
    memcpy( c->s.current[slot], v, sizeof(v) );
}

static void cf_vertex( float x, float y, float z, float w )
{
    float *dst;
    CF_CHECK();
    if (!c->in_begin) return;
    if (c->imm_count == c->imm_capacity)
    {
        int capacity = c->imm_capacity ? c->imm_capacity * 2 : 256;
        float *imm = realloc( c->imm, (size_t)capacity * CF_VERTEX_FLOATS * sizeof(float) );
        if (!imm) { core_error( GL_OUT_OF_MEMORY ); return; }
        c->imm = imm;
        c->imm_capacity = capacity;
    }
    dst = c->imm + (size_t)c->imm_count++ * CF_VERTEX_FLOATS;
    memcpy( dst, c->s.current, CF_VERTEX_FLOATS * sizeof(float) );
    dst[0] = x; dst[1] = y; dst[2] = z; dst[3] = w;
}

static void cf_generic( GLuint index, float x, float y, float z, float w )
{
    float v[4] = { x, y, z, w };
    struct compat *c = ios_core->compat;
    if (index >= CF_SLOTS) { core_error( GL_INVALID_VALUE ); return; }
    if (!c) { cfes_VertexAttrib4fv( index, v ); return; }
    if (!index && c->in_begin) cf_vertex( x, y, z, w );
    else if (!index) { memcpy( c->s.current[0], v, sizeof(v) ); cfes_VertexAttrib4fv( 0, v ); }
    else cf_attrib( index, x, y, z, w );
}

static void cf_glEdgeFlag( GLboolean flag ) { (void)flag; }
static void cf_glEdgeFlagv( const GLboolean *flag ) { (void)flag; }

static void cf_glBegin( GLenum mode )
{
    CF_CHECK();
    if (c->in_begin) { core_error( GL_INVALID_OPERATION ); return; }
    if (mode > 0x000D ) { core_error( GL_INVALID_ENUM ); return; }
    c->in_begin = TRUE;
    c->prim = mode;
    c->imm_count = 0;
    c->imm_mask = 1;
    c->matop_count = 0;
}

static void cf_glEnd(void)
{
    int i;
    CF_CHECK();
    if (!c->in_begin) { core_error( GL_INVALID_OPERATION ); return; }
    c->in_begin = FALSE;
    CF_DIRTY( c );
    if (CF_RECORDING(c))
    {
        struct cf_cmd *cmd = cf_record( c, CFL_BEGIN_END );
        if (cmd)
        {
            size_t size = ((size_t)c->imm_count + 1) * CF_VERTEX_FLOATS * sizeof(float);
            float *data = malloc( size + c->matop_count * sizeof(*c->matops) );
            if (data)
            {
                memcpy( data, c->imm, size - CF_VERTEX_FLOATS * sizeof(float) );
                memcpy( data + (size_t)c->imm_count * CF_VERTEX_FLOATS, c->s.current, CF_VERTEX_FLOATS * sizeof(float) );
                if (c->matop_count) memcpy( (char *)data + size, c->matops, c->matop_count * sizeof(*c->matops) );
                cmd->i[4] = c->matop_count;
                cmd->blob = data;
                cmd->size = size;
                cmd->i[0] = c->prim;
                cmd->i[1] = c->imm_mask;
                cmd->i[2] = c->imm_count;
            }
        }
        if (c->list_mode == 0x1300) return;
    }
    for (i = 1; i < CF_SLOTS; i++) if (c->imm_mask & (1u << i)) cfes_VertexAttrib4fv( i, c->s.current[i] );
    c->draw_ops = c->matops;
    c->draw_op_count = c->matop_count;
    cf_draw_immediate( c, c->prim, c->imm_mask, c->imm, 0, c->imm_count );
    c->matop_count = 0;
}

static void cf_glPrimitiveRestartNV(void) { CORE_UNPROVIDED( "glPrimitiveRestartNV" ); }

static void cf_rect( float x1, float y1, float x2, float y2 )
{
    cf_glBegin( 0x0009 );
    cf_vertex( x1, y1, 0, 1 ); cf_vertex( x2, y1, 0, 1 ); cf_vertex( x2, y2, 0, 1 ); cf_vertex( x1, y2, 0, 1 );
    cf_glEnd();
}

static struct cf_vao *cf_vao_get( struct compat *c, GLuint name )
{
    struct cf_vao *v;
    for (v = c->vaos; v; v = v->next) if (v->name == name) return v;
    if (!(v = calloc( 1, sizeof(*v) ))) return NULL;
    v->name = name;
    v->next = c->vaos;
    c->vaos = v;
    return v;
}

static void cf_set_array( int slot, GLint size, GLenum type, GLsizei stride, const void *pointer )
{
    struct cf_array *a;
    struct cf_vao *v;
    GLint buffer = 0;
    CF_CHECK();
    if (stride < 0) { core_error( GL_INVALID_VALUE ); return; }
    if (!(v = cf_vao_get( c, c->vao ))) return;
    es.GetIntegerv( 0x8894 , &buffer );
    a = &v->a[slot];
    a->size = size; a->type = type; a->stride = stride; a->pointer = pointer; a->buffer = buffer;
}
static void cf_glVertexPointer( GLint size, GLenum type, GLsizei stride, const void *p ) { cf_set_array( 0, size, type, stride, p ); }
static void cf_glNormalPointer( GLenum type, GLsizei stride, const void *p ) { cf_set_array( CF_NORMAL, 3, type, stride, p ); }
static void cf_glColorPointer( GLint size, GLenum type, GLsizei stride, const void *p ) { cf_set_array( CF_COLOR, size, type, stride, p ); }
static void cf_glSecondaryColorPointer( GLint size, GLenum type, GLsizei stride, const void *p ) { cf_set_array( CF_SECONDARY, size, type, stride, p ); }
static void cf_glFogCoordPointer( GLenum type, GLsizei stride, const void *p ) { cf_set_array( CF_FOG, 1, type, stride, p ); }
static void cf_glTexCoordPointer( GLint size, GLenum type, GLsizei stride, const void *p )
{
    CF_CHECK();
    cf_set_array( CF_TEX0 + c->client_unit, size, type, stride, p );
}
static void cf_glVertexPointerEXT( GLint size, GLenum type, GLsizei stride, GLsizei count, const void *p ) { (void)count; cf_glVertexPointer( size, type, stride, p ); }
static void cf_glNormalPointerEXT( GLenum type, GLsizei stride, GLsizei count, const void *p ) { (void)count; cf_glNormalPointer( type, stride, p ); }
static void cf_glColorPointerEXT( GLint size, GLenum type, GLsizei stride, GLsizei count, const void *p ) { (void)count; cf_glColorPointer( size, type, stride, p ); }
static void cf_glTexCoordPointerEXT( GLint size, GLenum type, GLsizei stride, GLsizei count, const void *p ) { (void)count; cf_glTexCoordPointer( size, type, stride, p ); }
static void cf_glEdgeFlagPointer( GLsizei stride, const void *p ) { (void)stride; (void)p; }
static void cf_glIndexPointer( GLenum type, GLsizei stride, const void *p ) { (void)type; (void)stride; (void)p; }

static int cf_client_slot( struct compat *c, GLenum array )
{
    switch (array)
    {
    case 0x8074: return 0;
    case 0x8075: return CF_NORMAL;
    case 0x8076: return CF_COLOR;
    case 0x8078: return CF_TEX0 + c->client_unit;
    case 0x845E: return CF_SECONDARY;
    case 0x8457: return CF_FOG;
    default: return -1;
    }
}

static void cf_client_state( GLenum array, BOOL on )
{
    struct cf_vao *v;
    int slot;
    CF_CHECK();
    if (array == 0x8077 || array == 0x8079 ) return;
    if ((slot = cf_client_slot( c, array )) < 0) { core_error( GL_INVALID_ENUM ); return; }
    if (!(v = cf_vao_get( c, c->vao ))) return;
    v->a[slot].enabled = on;
    if (!on) cfes_DisableVertexAttribArray( slot );
    if (!on && slot) cfes_VertexAttrib4fv( slot, c->s.current[slot] );
}
static void cf_glEnableClientState( GLenum array ) { cf_client_state( array, TRUE ); }
static void cf_glDisableClientState( GLenum array ) { cf_client_state( array, FALSE ); }

static void cf_glClientActiveTexture( GLenum texture )
{
    CF_CHECK();
    if (texture < 0x84C0 || texture >= 0x84C0 + CF_UNITS) { core_error( GL_INVALID_ENUM ); return; }
    c->client_unit = texture - 0x84C0;
}

static void cf_glInterleavedArrays( GLenum format, GLsizei stride, const void *pointer )
{
    static const struct { char t, c, color_bytes, n, v; } f[] =
    {
        {0,0,0,0,2}, {0,0,0,0,3}, {0,4,1,0,2}, {0,4,1,0,3}, {0,3,0,0,3}, {0,0,0,1,3}, {0,4,0,1,3},
        {2,0,0,0,3}, {4,0,0,0,4}, {2,4,1,0,3}, {2,3,0,0,3}, {2,0,0,1,3}, {2,4,0,1,3}, {4,4,0,1,4},
    };
    const char *p = pointer;
    int t, col, normal, vertex, at_color, at_normal, at_vertex, size;
    CF_CHECK();
    if (format < 0x2A20 || format > 0x2A2D || stride < 0) { core_error( GL_INVALID_ENUM ); return; }
    t = f[format - 0x2A20].t; col = f[format - 0x2A20].c; normal = f[format - 0x2A20].n; vertex = f[format - 0x2A20].v;
    at_color = t * 4;
    at_normal = at_color + (col ? (f[format - 0x2A20].color_bytes ? 4 : col * 4) : 0);
    at_vertex = at_normal + (normal ? 12 : 0);
    size = at_vertex + vertex * 4;
    if (!stride) stride = size;
    cf_client_state( 0x8078, !!t );
    if (t) cf_glTexCoordPointer( t, GL_FLOAT, stride, p );
    cf_client_state( 0x8076, !!col );
    if (col) cf_glColorPointer( col, f[format - 0x2A20].color_bytes ? GL_UNSIGNED_BYTE : GL_FLOAT, stride, p + at_color );
    cf_client_state( 0x8075, normal );
    if (normal) cf_glNormalPointer( GL_FLOAT, stride, p + at_normal );
    cf_client_state( 0x8074, TRUE );
    cf_glVertexPointer( vertex, GL_FLOAT, stride, p + at_vertex );
}

static unsigned int cf_type_bytes( GLenum type )
{
    switch (type)
    {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: case 0x140B : return 2;
    case 0x140A : return 8;
    default: return 4;
    }
}

static float cf_component( const unsigned char *p, GLenum type, BOOL normalized )
{
    switch (type)
    {
    case GL_BYTE: return normalized ? *(const signed char *)p / 127.0f : *(const signed char *)p;
    case GL_UNSIGNED_BYTE: return normalized ? *p / 255.0f : *p;
    case GL_SHORT: return normalized ? *(const short *)p / 32767.0f : *(const short *)p;
    case GL_UNSIGNED_SHORT: return normalized ? *(const unsigned short *)p / 65535.0f : *(const unsigned short *)p;
    case GL_INT: return normalized ? (float)(*(const int *)p / 2147483647.0) : (float)*(const int *)p;
    case GL_UNSIGNED_INT: return normalized ? (float)(*(const unsigned int *)p / 4294967295.0) : (float)*(const unsigned int *)p;
    case 0x140A: return (float)*(const double *)p;
    case 0x140B: return core_half_to_float( *(const unsigned short *)p );
    default: return *(const float *)p;
    }
}

static BOOL cf_slot_normalized( int slot ) { return slot == CF_NORMAL || slot == CF_COLOR || slot == CF_SECONDARY; }

static void cf_array_element_now( struct compat *c, GLint index )
{
    struct cf_vao *v = cf_vao_get( c, c->vao );
    GLint saved = 0;
    int slot, k;

    if (!v) return;
    es.GetIntegerv( 0x8894, &saved );
    for (slot = CF_SLOTS - 1; slot >= 0; slot--)
    {
        struct cf_array *a = &v->a[slot];
        float value[4] = { 0, 0, 0, 1 };
        unsigned int bytes, stride;
        int size;
        const unsigned char *p;
        BOOL mapped = FALSE;

        if (!a->enabled) continue;
        size = a->size == 0x80E1 ? 4 : a->size;
        bytes = cf_type_bytes( a->type );
        stride = a->stride ? a->stride : size * bytes;
        p = (const unsigned char *)a->pointer + (size_t)index * stride;
        if (a->buffer)
        {
            es.BindBuffer( 0x8892, a->buffer );
            p = es.MapBufferRange( 0x8892, (GLintptr)p, size * bytes, 1 );
            if (!p) continue;
            mapped = TRUE;
        }
        for (k = 0; k < size && k < 4; k++) value[k] = cf_component( p + k * bytes, a->type, cf_slot_normalized( slot ) );
        if (a->size == 0x80E1) { float t = value[0]; value[0] = value[2]; value[2] = t; }
        if (mapped) es.UnmapBuffer( 0x8892 );
        if (slot) cf_attrib( slot, value[0], value[1], value[2], value[3] );
        else cf_vertex( value[0], value[1], value[2], value[3] );
    }
    es.BindBuffer( 0x8892, saved );
}

static void cf_glArrayElement( GLint i )
{
    CF_CHECK();
    cf_array_element_now( c, i );
}

static void cf_apply_arrays( struct compat *c, unsigned int slots, int need, void **temps )
{
    struct cf_vao *v = cf_vao_get( c, c->vao );
    GLint saved = 0;
    int slot, i, k;

    if (!v) return;
    es.GetIntegerv( 0x8894, &saved );
    for (slot = 0; slot < CF_SLOTS; slot++)
    {
        struct cf_array *a = &v->a[slot];
        BOOL normalized = cf_slot_normalized( slot );
        if (!(slots & (1u << slot)) || !a->enabled) continue;
        if (a->type == 0x140A || a->size == 0x80E1 )
        {
            int size = a->size == 0x80E1 ? 4 : a->size;
            unsigned int bytes = cf_type_bytes( a->type ), stride = a->stride ? a->stride : size * bytes;
            const unsigned char *src = a->pointer;
            float *out;
            BOOL mapped = FALSE;
            if (need <= 0) continue;
            if (!(out = malloc( (size_t)need * size * sizeof(float) ))) continue;
            if (a->buffer)
            {
                es.BindBuffer( 0x8892, a->buffer );
                src = es.MapBufferRange( 0x8892, (GLintptr)a->pointer, (GLsizeiptr)(need - 1) * stride + size * bytes, 1 );
                if (!src) { free( out ); continue; }
                mapped = TRUE;
            }
            for (i = 0; i < need; i++)
            {
                for (k = 0; k < size; k++) out[i * size + k] = cf_component( src + (size_t)i * stride + k * bytes, a->type, normalized );
                if (a->size == 0x80E1) { float t = out[i * 4]; out[i * 4] = out[i * 4 + 2]; out[i * 4 + 2] = t; }
            }
            if (mapped) es.UnmapBuffer( 0x8892 );
            es.BindBuffer( 0x8892, 0 );
            if (c->vao) { CORE_UNPROVIDED( "double or BGRA vertex arrays in a vertex array object" ); free( out ); continue; }
            cfes_VertexAttribPointer( slot, size, GL_FLOAT, GL_FALSE, 0, out );
            temps[slot] = out;
        }
        else
        {
            es.BindBuffer( 0x8892, a->buffer );
            cfes_VertexAttribPointer( slot, a->size, a->type,
                                      normalized && a->type != GL_FLOAT && a->type != 0x140B, a->stride, a->pointer );
        }
        cfes_EnableVertexAttribArray( slot );
    }
    es.BindBuffer( 0x8892, saved );
}

struct cf_string { char *p; size_t len, size; };
static void cf_printf( struct cf_string *s, const char *fmt, ... ) __attribute__((format(printf, 2, 3)));
static void cf_printf( struct cf_string *s, const char *fmt, ... )
{
    va_list args;
    int n;
    for (;;)
    {
        va_start( args, fmt );
        n = vsnprintf( s->p ? s->p + s->len : NULL, s->p ? s->size - s->len : 0, fmt, args );
        va_end( args );
        if (s->p && s->len + n < s->size) break;
        s->size = (s->size + n) * 2 + 1024;
        s->p = realloc( s->p, s->size );
        if (!s->p) { s->size = s->len = 0; return; }
    }
    s->len += n;
}

static void cf_vertex_source( struct cf_string *s, const struct cf_key *k )
{
    int i, j;

    cf_printf( s, "#version 300 es\nprecision highp float;\n"
                  "layout(location=0) in vec4 igx_Vertex;\nlayout(location=2) in vec3 igx_Normal;\nlayout(location=3) in vec4 igx_Color;\n"
                  "layout(location=4) in vec4 igx_SecondaryColor;\nlayout(location=5) in float igx_FogCoord;\n" );
    for (i = 0; i < CF_UNITS; i++) cf_printf( s, "layout(location=%d) in vec4 igx_MultiTexCoord%d;\n", 8 + i, i );
    cf_printf( s, "uniform mat4 igx_ModelViewMatrix, igx_ProjectionMatrix, igx_ModelViewProjectionMatrix, igx_TextureMatrix[8];\n"
                  "uniform mat3 igx_NormalMatrix;\nuniform float igx_NormalScale;\n"
                  "struct igx_M { vec4 emission; vec4 ambient; vec4 diffuse; vec4 specular; float shininess; };\n"
                  "struct igx_L { vec4 ambient; vec4 diffuse; vec4 specular; vec4 position; vec4 halfVector; vec3 spotDirection;\n"
                  "  float spotExponent; float spotCutoff; float spotCosCutoff; float constantAttenuation; float linearAttenuation; float quadraticAttenuation; };\n"
                  "struct igx_LM { vec4 ambient; };\n"
                  "uniform igx_M igx_FrontMaterial, igx_BackMaterial;\nuniform igx_L igx_LightSource[8];\nuniform igx_LM igx_LightModel;\n"
                  "struct igx_PT { float size; float sizeMin; float sizeMax; float fadeThresholdSize; float distanceConstantAttenuation; float distanceLinearAttenuation; float distanceQuadraticAttenuation; };\n"
                  "uniform igx_PT igx_Point;\n"
                  "uniform mat4 igx_TexGenObject[8], igx_TexGenEye[8];\n"
                  "%sout vec4 igx_FrontColor;\n%sout vec4 igx_FrontSecondaryColor;\nout vec4 igx_TexCoord[8];\nout float igx_FogFragCoord;\n",
               k->flat ? "flat " : "", k->flat ? "flat " : "" );
    if (k->two_side) cf_printf( s, "%sout vec4 igx_BackLit;\n%sout vec4 igx_BackLitSecondary;\n", k->flat ? "flat " : "", k->flat ? "flat " : "" );
    if (k->clips) cf_printf( s, "uniform vec4 igx_ClipPlane[6];\nout float igx_Clip[6];\n" );
    if (k->line_stipple) cf_printf( s, "layout(location=7) in vec4 igx_Length;\nout vec2 igx_StippleAt;\n" );
    if (k->material_table)
        cf_printf( s, "layout(location=6) in vec4 igx_MaterialRow;\nuniform highp sampler2D igx_Materials;\n"
                      "igx_M igx_material( int face )\n{\n  ivec2 at = ivec2(face * 5, int(igx_MaterialRow.x + 0.5));\n"
                      "  return igx_M(texelFetch(igx_Materials, at, 0), texelFetch(igx_Materials, at + ivec2(1, 0), 0), "
                      "texelFetch(igx_Materials, at + ivec2(2, 0), 0), texelFetch(igx_Materials, at + ivec2(3, 0), 0), "
                      "texelFetch(igx_Materials, at + ivec2(4, 0), 0).x);\n}\n" );
    if (k->lighting)
    {
        cf_printf( s, "void igx_light( vec3 N, vec3 V, igx_M m, out vec4 primary, out vec4 secondary )\n{\n"
                      "  vec4 ma = m.ambient, md = m.diffuse, ms = m.specular, me = m.emission;\n" );
        if (k->color_material)
        {
            if (k->cm_mode == 0 || k->cm_mode == 2) cf_printf( s, "  ma = igx_Color;\n" );
            if (k->cm_mode == 1 || k->cm_mode == 2) cf_printf( s, "  md = igx_Color;\n" );
            if (k->cm_mode == 3) cf_printf( s, "  ms = igx_Color;\n" );
            if (k->cm_mode == 4) cf_printf( s, "  me = igx_Color;\n" );
        }
        cf_printf( s, "  vec3 c = me.rgb + ma.rgb * igx_LightModel.ambient.rgb, sp = vec3(0.0), L, H;\n  float att, nd, d, sc, sf;\n" );
        for (i = 0; i < CF_LIGHTS; i++)
        {
            if (!(k->lights & (1 << i))) continue;
            if (k->positional & (1 << i))
                cf_printf( s, "  L = igx_LightSource[%d].position.xyz / igx_LightSource[%d].position.w - V; d = length(L); L /= d;\n"
                              "  att = 1.0 / (igx_LightSource[%d].constantAttenuation + igx_LightSource[%d].linearAttenuation * d + igx_LightSource[%d].quadraticAttenuation * d * d);\n",
                           i, i, i, i, i );
            else cf_printf( s, "  L = normalize(igx_LightSource[%d].position.xyz); att = 1.0;\n", i );
            if (k->spot & (1 << i))
                cf_printf( s, "  sc = dot(-L, normalize(igx_LightSource[%d].spotDirection));\n"
                              "  att *= sc < igx_LightSource[%d].spotCosCutoff ? 0.0 : pow(max(sc, 1e-6), igx_LightSource[%d].spotExponent);\n", i, i, i );
            cf_printf( s, "  nd = max(dot(N, L), 0.0);\n  H = normalize(L + %s);\n"
                          "  sf = nd > 0.0 ? (m.shininess == 0.0 ? 1.0 : pow(max(dot(N, H), 0.0), m.shininess)) : 0.0;\n"
                          "  c += att * (ma.rgb * igx_LightSource[%d].ambient.rgb + nd * md.rgb * igx_LightSource[%d].diffuse.rgb);\n"
                          "  sp += att * sf * ms.rgb * igx_LightSource[%d].specular.rgb;\n",
                       k->local_viewer ? "normalize(-V)" : "vec3(0.0, 0.0, 1.0)", i, i, i );
        }
        if (k->separate_specular) cf_printf( s, "  primary = clamp(vec4(c, md.a), 0.0, 1.0); secondary = vec4(clamp(sp, 0.0, 1.0), 0.0);\n}\n" );
        else cf_printf( s, "  primary = clamp(vec4(c + sp, md.a), 0.0, 1.0); secondary = vec4(0.0);\n}\n" );
    }
    cf_printf( s, "void main()\n{\n  gl_Position = igx_ModelViewProjectionMatrix * igx_Vertex;\n"
                  "  vec4 eye = igx_ModelViewMatrix * igx_Vertex;\n  vec3 V = eye.xyz / eye.w;\n  vec3 N = igx_NormalMatrix * igx_Normal;\n" );
    if (k->rescale) cf_printf( s, "  N *= igx_NormalScale;\n" );
    if (k->normalize) cf_printf( s, "  N = normalize(N);\n" );
    if (k->lighting)
    {
        cf_printf( s, "  igx_light(N, V, %s, igx_FrontColor, igx_FrontSecondaryColor);\n", k->material_table ? "igx_material(0)" : "igx_FrontMaterial" );
        if (k->two_side) cf_printf( s, "  igx_light(-N, V, %s, igx_BackLit, igx_BackLitSecondary);\n", k->material_table ? "igx_material(1)" : "igx_BackMaterial" );
    }
    else cf_printf( s, "  igx_FrontColor = clamp(igx_Color, 0.0, 1.0);\n  igx_FrontSecondaryColor = clamp(igx_SecondaryColor, 0.0, 1.0);\n" );
    cf_printf( s, "  float fc = %s;\n  igx_FogFragCoord = fc;\n", k->fog_coord ? "igx_FogCoord" : "abs(V.z)" );
    for (i = 0; i < CF_UNITS; i++)
    {
        if (!k->unit[i].gen) { cf_printf( s, "  igx_TexCoord[%d] = igx_TextureMatrix[%d] * igx_MultiTexCoord%d;\n", i, i, i ); continue; }
        cf_printf( s, "  {\n    vec4 t = igx_MultiTexCoord%d;\n", i );
        for (j = 0; j < 4; j++)
        {
            static const char comp[] = "stpq", row[] = "xyzw";
            if (!(k->unit[i].gen & (1 << j))) continue;
            switch (k->unit[i].gen_mode[j])
            {
            case 0x2401:
                cf_printf( s, "    t.%c = dot(igx_Vertex, igx_TexGenObject[%d][%d]);\n", comp[j], i, j ); break;
            case 0x2400:
                cf_printf( s, "    t.%c = dot(eye, igx_TexGenEye[%d][%d]);\n", comp[j], i, j ); break;
            case 0x2402:
                cf_printf( s, "    { vec3 r = reflect(normalize(V), N); float m = 2.0 * length(r + vec3(0.0, 0.0, 1.0)); t.%c = r.%c / m + 0.5; }\n", comp[j], row[j] ); break;
            case 0x8512:
                cf_printf( s, "    t.%c = reflect(normalize(V), N).%c;\n", comp[j], row[j] ); break;
            case 0x8511:
                cf_printf( s, "    t.%c = N.%c;\n", comp[j], row[j] ); break;
            }
        }
        cf_printf( s, "    igx_TexCoord[%d] = igx_TextureMatrix[%d] * t;\n  }\n", i, i );
    }
    for (i = 0; i < CF_CLIPS; i++)
        if (k->clips) cf_printf( s, "  igx_Clip[%d] = %s;\n", i, (k->clips & (1 << i)) ? "dot(eye, igx_ClipPlane[" : "1.0" ),
                      (void)0;
    if (k->line_stipple) cf_printf( s, "  igx_StippleAt = igx_Length.xy;\n" );
    cf_printf( s, "  float dist = length(V);\n  gl_PointSize = clamp(igx_Point.size * inversesqrt(igx_Point.distanceConstantAttenuation + "
                  "igx_Point.distanceLinearAttenuation * dist + igx_Point.distanceQuadraticAttenuation * dist * dist), "
                  "max(igx_Point.sizeMin, 1.0), max(igx_Point.sizeMax, 1.0));\n}\n" );
}

static void cf_combine_arg( char *out, size_t size, const struct cf_key *k, int unit, int part, int arg )
{
    char src[32];
    unsigned int source = k->unit[unit].src[part][arg], operand = k->unit[unit].op[part][arg];

    if (source == 0x1702) snprintf( src, sizeof(src), "t%d", unit );
    else if (source >= 0x84C0 && source < 0x84C0 + CF_UNITS) snprintf( src, sizeof(src), "t%d", source - 0x84C0 );
    else if (source == 0x8576) snprintf( src, sizeof(src), "igx_TextureEnvColor[%d]", unit );
    else if (source == 0x8577) strcpy( src, "primary" );
    else strcpy( src, "color" );
    switch (operand)
    {
    case 0x0300: snprintf( out, size, "%s.rgb", src ); break;
    case 0x0301: snprintf( out, size, "(1.0 - %s.rgb)", src ); break;
    case 0x0303: snprintf( out, size, part ? "(1.0 - %s.a)" : "vec3(1.0 - %s.a)", src ); break;
    default: snprintf( out, size, part ? "%s.a" : "vec3(%s.a)", src ); break;
    }
}

static void cf_fragment_source( struct cf_string *s, const struct cf_key *k )
{
    static const char *const samplers[CF_TARGETS] = { "sampler2D", "sampler2D", "sampler2D", "sampler3D", "samplerCube" };
    int i, part, a;

    cf_printf( s, "#version 300 es\nprecision highp float;\nprecision highp sampler3D;\n"
                  "%sin vec4 igx_FrontColor;\n%sin vec4 igx_FrontSecondaryColor;\nin vec4 igx_TexCoord[8];\nin float igx_FogFragCoord;\n"
                  "struct igx_F { vec4 color; float density; float start; float end; float scale; };\nuniform igx_F igx_Fog;\n"
                  "uniform int igx_AlphaFunc;\nuniform float igx_AlphaRef;\nuniform vec4 igx_TextureEnvColor[8];\nout vec4 igx_FragColor;\n",
               k->flat ? "flat " : "", k->flat ? "flat " : "" );
    if (k->two_side) cf_printf( s, "%sin vec4 igx_BackLit;\n%sin vec4 igx_BackLitSecondary;\n", k->flat ? "flat " : "", k->flat ? "flat " : "" );
    if (k->clips) cf_printf( s, "in float igx_Clip[6];\n" );
    if (k->line_stipple) cf_printf( s, "in vec2 igx_StippleAt;\nuniform int igx_LineFactor, igx_LinePattern;\n" );
    if (k->polygon_stipple) cf_printf( s, "uniform highp uint igx_Stipple[32];\n" );
    for (i = 0; i < CF_UNITS; i++)
        if (k->unit[i].target) cf_printf( s, "uniform %s igx_Sampler%d;\n", samplers[k->unit[i].target - 1], i );
    cf_printf( s, "void main()\n{\n" );
    if (k->clips)
        for (i = 0; i < CF_CLIPS; i++) if (k->clips & (1 << i)) cf_printf( s, "  if (igx_Clip[%d] < 0.0) discard;\n", i );
    if (k->line_stipple)
        cf_printf( s, "  if (((igx_LinePattern >> (int(igx_StippleAt.x / igx_StippleAt.y / float(igx_LineFactor)) & 15)) & 1) == 0) discard;\n" );
    if (k->polygon_stipple)
        cf_printf( s, "  { ivec2 p = ivec2(gl_FragCoord.xy) & 31; if (((igx_Stipple[p.y] >> uint(31 - p.x)) & 1u) == 0u) discard; }\n" );
    cf_printf( s, "  vec4 primary = igx_FrontColor;\n  vec4 sec = igx_FrontSecondaryColor;\n" );
    if (k->two_side) cf_printf( s, "  if (!gl_FrontFacing) { primary = igx_BackLit; sec = igx_BackLitSecondary; }\n" );
    cf_printf( s, "  vec4 color = primary;\n" );
    for (i = 0; i < CF_UNITS; i++)
    {
        char coord[96];
        if (!k->unit[i].target) continue;
        if (k->unit[i].coord_replace) strcpy( coord, "vec4(gl_PointCoord, 0.0, 1.0)" );
        else snprintf( coord, sizeof(coord), "igx_TexCoord[%d]", i );
        {
            char bias[32] = "";
            if (k->unit[i].lod_bias) snprintf( bias, sizeof(bias), ", %f", k->unit[i].lod_bias / 256.0 );
            switch (k->unit[i].target - 1)
            {
            case CF_T3D: cf_printf( s, "  vec4 t%d = textureProj(igx_Sampler%d, %s%s);\n", i, i, coord, bias ); break;
            case CF_TCUBE: cf_printf( s, "  vec4 t%d = texture(igx_Sampler%d, (%s).xyz%s);\n", i, i, coord, bias ); break;
            case CF_TRECT:
                cf_printf( s, "  vec4 t%d = texture(igx_Sampler%d, (%s).xy / (%s).q / vec2(textureSize(igx_Sampler%d, 0)));\n", i, i, coord, coord, i ); break;
            case CF_T1D: cf_printf( s, "  vec4 t%d = textureProj(igx_Sampler%d, vec3((%s).s, 0.0, (%s).q)%s);\n", i, i, coord, coord, bias ); break;
            default: cf_printf( s, "  vec4 t%d = textureProj(igx_Sampler%d, (%s).stq%s);\n", i, i, coord, bias ); break;
            }
        }
    }
    for (i = 0; i < CF_UNITS; i++)
    {
        unsigned int base = k->unit[i].base;
        if (!k->unit[i].target) continue;
        switch (k->unit[i].env)
        {
        case 0x1E01:
            if (base != 1) cf_printf( s, "  color.rgb = t%d.rgb;\n", i );
            if (base != 2) cf_printf( s, "  color.a = t%d.a;\n", i );
            break;
        case 0x2101:
            if (base == 0) cf_printf( s, "  color.rgb = mix(color.rgb, t%d.rgb, t%d.a);\n", i, i );
            else cf_printf( s, "  color.rgb = t%d.rgb;\n", i );
            break;
        case 0x0BE2:
            if (base != 1) cf_printf( s, "  color.rgb = mix(color.rgb, igx_TextureEnvColor[%d].rgb, t%d.rgb);\n", i, i );
            if (base == 3) cf_printf( s, "  color.a = mix(color.a, igx_TextureEnvColor[%d].a, t%d.a);\n", i, i );
            else cf_printf( s, "  color.a *= t%d.a;\n", i );
            break;
        case 0x0104:
            if (base != 1) cf_printf( s, "  color.rgb = min(color.rgb + t%d.rgb, 1.0);\n", i );
            if (base == 3) cf_printf( s, "  color.a = min(color.a + t%d.a, 1.0);\n", i );
            else cf_printf( s, "  color.a *= t%d.a;\n", i );
            break;
        case 0x8570:
            cf_printf( s, "  {\n    vec3 c; float al;\n" );
            for (part = 0; part < 2; part++)
            {
                char arg[3][64];
                unsigned int fn = k->unit[i].combine[part];
                for (a = 0; a < 3; a++) cf_combine_arg( arg[a], sizeof(arg[a]), k, i, part, a );
                cf_printf( s, "    %s = ", part ? "al" : "c" );
                switch (fn)
                {
                case 0x1E01: cf_printf( s, "%s;\n", arg[0] ); break;
                case 0x0104: cf_printf( s, "%s + %s;\n", arg[0], arg[1] ); break;
                case 0x8574: cf_printf( s, "%s + %s - 0.5;\n", arg[0], arg[1] ); break;
                case 0x8575: cf_printf( s, "mix(%s, %s, %s);\n", arg[1], arg[0], arg[2] ); break;
                case 0x84E7: cf_printf( s, "%s - %s;\n", arg[0], arg[1] ); break;
                case 0x86AE: case 0x86AF: cf_printf( s, "vec3(4.0 * dot(%s - 0.5, %s - 0.5));\n", arg[0], arg[1] ); break;
                default: cf_printf( s, "%s * %s;\n", arg[0], arg[1] ); break;
                }
            }
            cf_printf( s, "    color = clamp(vec4(c, %s) * vec4(vec3(igx_EnvScale%d.x), igx_EnvScale%d.y), 0.0, 1.0);\n  }\n",
                       k->unit[i].combine[0] == 0x86AF ? "c.r" : "al", i, i );
            break;
        default:
            if (base != 1) cf_printf( s, "  color.rgb *= t%d.rgb;\n", i );
            cf_printf( s, "  color.a *= t%d.a;\n", i );
            break;
        }
    }
    cf_printf( s, "  color.rgb = min(color.rgb + sec.rgb, 1.0);\n" );
    if (k->fog)
    {
        if (k->fog_mode == 0x2601) cf_printf( s, "  float f = (igx_Fog.end - igx_FogFragCoord) * igx_Fog.scale;\n" );
        else if (k->fog_mode == 0x0801) cf_printf( s, "  float f = exp(-pow(igx_Fog.density * igx_FogFragCoord, 2.0));\n" );
        else cf_printf( s, "  float f = exp(-igx_Fog.density * igx_FogFragCoord);\n" );
        cf_printf( s, "  color.rgb = mix(igx_Fog.color.rgb, color.rgb, clamp(f, 0.0, 1.0));\n" );
    }
    cf_printf( s, "  if (igx_AlphaFunc != 0) {\n    float a = color.a, r = igx_AlphaRef;\n"
                  "    bool pass = igx_AlphaFunc == 2 ? a < r : igx_AlphaFunc == 3 ? a == r : igx_AlphaFunc == 4 ? a <= r :\n"
                  "                igx_AlphaFunc == 5 ? a > r : igx_AlphaFunc == 6 ? a != r : igx_AlphaFunc == 7 ? a >= r : igx_AlphaFunc == 8;\n"
                  "    if (!pass) discard;\n  }\n  igx_FragColor = color;\n}\n" );
}

static GLuint cf_compile( GLenum type, const char *source )
{
    GLuint shader = es.CreateShader( type );
    GLint ok = 0;

    es.ShaderSource( shader, 1, &source, NULL );
    es.CompileShader( shader );
    es.GetShaderiv( shader, GL_COMPILE_STATUS_, &ok );
    if (!ok)
    {
        char log[1024] = "";
        es.GetShaderInfoLog( shader, sizeof(log), NULL, log );
        ERR( "fixed function: ANGLE refused a generated shader: %s\n", debugstr_a( log ) );
        if (TRACE_ON(wgl)) core_trace_text( "fixed function", source );
    }
    return shader;
}

static GLuint cf_link_pair( const char *vs_source, const char *fs_source )
{
    GLuint vs = cf_compile( 0x8B31, vs_source ), fs = cf_compile( 0x8B30, fs_source ), program = cfes_CreateProgram();
    GLint ok = 0;

    cfes_AttachShader( program, vs );
    cfes_AttachShader( program, fs );
    es.LinkProgram( program );
    es.GetProgramiv( program, 0x8B82 , &ok );
    if (!ok)
    {
        char log[1024] = "";
        cfes_GetProgramInfoLog( program, sizeof(log), NULL, log );
        ERR( "fixed function: a generated program does not link: %s\n", debugstr_a( log ) );
    }
    es.DeleteShader( vs );
    es.DeleteShader( fs );
    return program;
}

static int cf_legacy_format( GLint internal, GLenum *stored );

static unsigned int cf_base_class( GLint internal )
{
    const struct core_tex_format *f;

    switch (cf_legacy_format( internal, NULL ))
    {
    case 1: return 1;
    case 2: return 2;
    case 3: return 0;
    case 4: return 3;
    }
    if (internal == 3) return 2;
    if (internal == 4 || !internal) return 0;
    f = core_tex_upload_format( core_tex_internal( internal, GL_UNSIGNED_BYTE ) );
    return f && f->format != GL_RGBA ? 2 : 0;
}

static int cf_unit_target( const struct compat *c, int unit )
{
    int t;
    if (!c->s.units[unit].enabled) return -1;
    for (t = CF_TARGETS - 1; t >= 0; t--) if (c->s.units[unit].enabled & (1u << t)) break;
    return t >= 0 && (c->bound[unit][t] || c->own[t].compat_internal) ? t : -1;
}

static GLint cf_texture_internal( GLuint name );

static void cf_make_key( struct compat *c, struct cf_key *k )
{
    const struct cf_state *s = &c->s;
    int i, j;

    memset( k, 0, sizeof(*k) );
    k->lighting = s->lighting;
    if (s->lighting)
    {
        k->lights = s->lights_on;
        for (i = 0; i < CF_LIGHTS; i++)
        {
            if (!(s->lights_on & (1 << i))) continue;
            if (s->lights[i].position[3] != 0.0f) k->positional |= 1 << i;
            if (s->lights[i].spot_cutoff != 180.0f) k->spot |= 1 << i;
        }
        k->two_side = s->two_side;
        k->local_viewer = s->local_viewer;
        k->separate_specular = s->separate_specular;
        if ((k->color_material = s->color_material))
        {
            k->cm_face = s->cm_face == 0x0404 ? 0 : s->cm_face == 0x0405 ? 1 : 2;
            k->cm_mode = s->cm_mode == 0x1200 ? 0 : s->cm_mode == 0x1201 ? 1 : s->cm_mode == 0x1602 ? 2 : s->cm_mode == 0x1202 ? 3 : 4;
        }
    }
    k->normalize = s->normalize;
    k->rescale = s->rescale;
    if ((k->fog = s->fog)) k->fog_mode = s->fog_mode;
    k->fog_coord = s->fog_coord_src == 0x8451;
    k->flat = s->shade_model == 0x1D00;
    k->clips = s->clips_on;
    k->point_sprite = s->point_sprite;
    k->material_table = c->material_table && s->lighting;
    k->line_stipple = c->stippled;
    k->polygon_stipple = s->polygon_stipple && c->draw_mode >= 0x0004 && s->polygon_mode == 0x1B02;
    for (i = 0; i < CF_UNITS; i++)
    {
        const struct cf_unit *u = &s->units[i];
        int t = cf_unit_target( c, i );

        if ((k->unit[i].gen = u->gen_enabled))
            for (j = 0; j < 4; j++) if (u->gen_enabled & (1 << j)) k->unit[i].gen_mode[j] = u->gen.mode[j];
        if (t < 0) continue;
        k->unit[i].target = t + 1;
        k->unit[i].base = cf_base_class( c->bound[i][t] ? cf_texture_internal( c->bound[i][t] ) : c->own[t].compat_internal );
        k->unit[i].env = u->env.mode;
        k->unit[i].coord_replace = s->point_sprite && u->coord_replace;
        k->unit[i].lod_bias = (short)(fminf( fmaxf( u->env.lod_bias, -16.0f ), 16.0f ) * 256.0f);
        if (u->env.mode == 0x8570)
        {
            for (j = 0; j < 2; j++)
            {
                int a;
                k->unit[i].combine[j] = u->env.combine[j];
                for (a = 0; a < 3; a++) { k->unit[i].src[j][a] = u->env.src[j][a]; k->unit[i].op[j][a] = u->env.op[j][a]; }
            }
        }
    }
}

static GLuint cf_fixed_program( struct compat *c )
{
    struct cf_string vs = {0}, fs = {0};
    struct cf_fixed *f;
    struct cf_key key;
    int i;

    cf_make_key( c, &key );
    for (f = c->fixed; f; f = f->next) if (!memcmp( &f->key, &key, sizeof(key) )) return f->program;
    if (!(f = calloc( 1, sizeof(*f) ))) return 0;
    f->key = key;
    cf_vertex_source( &vs, &key );
    cf_fragment_source( &fs, &key );
    for (i = 0; fs.p && i < CF_UNITS; i++)
    {
        if (!key.unit[i].target || key.unit[i].env != 0x8570) continue;
        {
            struct cf_string with = {0};
            const char *at = strstr( fs.p, "out vec4 igx_FragColor;\n" );
            cf_printf( &with, "%.*suniform vec2 igx_EnvScale%d;\n%s", (int)(at - fs.p), fs.p, i, at );
            free( fs.p );
            fs = with;
        }
    }
    if (vs.p && fs.p) f->program = cf_link_pair( vs.p, fs.p );
    free( vs.p );
    free( fs.p );
    f->next = c->fixed;
    c->fixed = f;
    return f->program;
}

enum
{
    CFU_MV, CFU_PROJ, CFU_MVP, CFU_MV_I, CFU_PROJ_I, CFU_MVP_I, CFU_MV_T, CFU_PROJ_T, CFU_MVP_T, CFU_MV_IT, CFU_PROJ_IT,
    CFU_NORMAL, CFU_NORMAL_SCALE, CFU_TEXMAT, CFU_MATERIAL, CFU_MODEL_AMBIENT, CFU_SCENE, CFU_LIGHT, CFU_PRODUCT,
    CFU_FOG, CFU_POINT, CFU_ENV_COLOR, CFU_ALPHA_FUNC, CFU_ALPHA_REF, CFU_CLIP, CFU_GEN_OBJECT, CFU_GEN_EYE, CFU_SAMPLER,
    CFU_ENV_SCALE,
};

static void cf_bind_add( struct cf_prog *p, const char *name, int what, int index )
{
    GLint location = es.GetUniformLocation( p->name, name );
    struct cf_binding *b;
    if (location < 0) return;
    if (!(b = realloc( p->bind, (p->count + 1) * sizeof(*b) ))) return;
    p->bind = b;
    b[p->count].location = location; b[p->count].what = what; b[p->count].index = index;
    p->count++;
}

static void cf_prog_forget( struct compat *c, GLuint name )
{
    struct cf_prog **at, *p;
    for (at = &c->progs; (p = *at); at = &p->next)
        if (p->name == name) { *at = p->next; free( p->bind ); free( p ); return; }
}

static struct cf_prog *cf_prog_get( struct compat *c, GLuint name )
{
    static const char *const matrices[] = { "igx_ModelViewMatrix", "igx_ProjectionMatrix", "igx_ModelViewProjectionMatrix",
        "igx_ModelViewMatrixInverse", "igx_ProjectionMatrixInverse", "igx_ModelViewProjectionMatrixInverse",
        "igx_ModelViewMatrixTranspose", "igx_ProjectionMatrixTranspose", "igx_ModelViewProjectionMatrixTranspose",
        "igx_ModelViewMatrixInverseTranspose", "igx_ProjectionMatrixInverseTranspose" };
    static const char *const material[] = { "emission", "ambient", "diffuse", "specular", "shininess" };
    static const char *const light[] = { "ambient", "diffuse", "specular", "position", "halfVector", "spotDirection",
        "spotExponent", "spotCutoff", "spotCosCutoff", "constantAttenuation", "linearAttenuation", "quadraticAttenuation" };
    static const char *const fog[] = { "color", "density", "start", "end", "scale" };
    static const char *const point[] = { "size", "sizeMin", "sizeMax", "fadeThresholdSize", "distanceConstantAttenuation",
        "distanceLinearAttenuation", "distanceQuadraticAttenuation" };
    struct cf_prog *p;
    GLint count = 0, i;
    char n[96];
    int j, k;

    for (p = c->progs; p; p = p->next) if (p->name == name) return p;
    if (!(p = calloc( 1, sizeof(*p) ))) return NULL;
    p->name = name;
    p->serial = c->serial - 1;
    es.GetProgramiv( name, 0x8B89 , &count );
    for (i = 0; i < count; i++)
    {
        GLint size;
        GLenum type;
        n[0] = 0;
        cfes_GetActiveAttrib( name, i, sizeof(n), NULL, &size, &type, n );
        if (!strcmp( n, "igx_Vertex" )) p->slots |= 1;
        else if (!strcmp( n, "igx_Normal" )) p->slots |= 1 << CF_NORMAL;
        else if (!strcmp( n, "igx_Color" )) p->slots |= 1 << CF_COLOR;
        else if (!strcmp( n, "igx_SecondaryColor" )) p->slots |= 1 << CF_SECONDARY;
        else if (!strcmp( n, "igx_FogCoord" )) p->slots |= 1 << CF_FOG;
        else if (!strncmp( n, "igx_MultiTexCoord", 17 )) p->slots |= 1 << (CF_TEX0 + atoi( n + 17 ));
    }
    for (j = 0; j < (int)ARRAY_SIZE(matrices); j++) cf_bind_add( p, matrices[j], CFU_MV + j, 0 );
    cf_bind_add( p, "igx_NormalMatrix", CFU_NORMAL, 0 );
    cf_bind_add( p, "igx_NormalScale", CFU_NORMAL_SCALE, 0 );
    for (j = 0; j < CF_UNITS; j++)
    {
        snprintf( n, sizeof(n), "igx_TextureMatrix[%d]", j ); cf_bind_add( p, n, CFU_TEXMAT, j );
        snprintf( n, sizeof(n), "igx_TextureEnvColor[%d]", j ); cf_bind_add( p, n, CFU_ENV_COLOR, j );
        snprintf( n, sizeof(n), "igx_TexGenObject[%d]", j ); cf_bind_add( p, n, CFU_GEN_OBJECT, j );
        snprintf( n, sizeof(n), "igx_TexGenEye[%d]", j ); cf_bind_add( p, n, CFU_GEN_EYE, j );
        snprintf( n, sizeof(n), "igx_Sampler%d", j ); cf_bind_add( p, n, CFU_SAMPLER, j );
        snprintf( n, sizeof(n), "igx_EnvScale%d", j ); cf_bind_add( p, n, CFU_ENV_SCALE, j );
    }
    for (j = 0; j < 2; j++)
        for (k = 0; k < 5; k++)
        {
            snprintf( n, sizeof(n), "igx_%sMaterial.%s", j ? "Back" : "Front", material[k] );
            cf_bind_add( p, n, CFU_MATERIAL, j * 5 + k );
        }
    cf_bind_add( p, "igx_LightModel.ambient", CFU_MODEL_AMBIENT, 0 );
    cf_bind_add( p, "igx_FrontLightModelProduct.sceneColor", CFU_SCENE, 0 );
    for (j = 0; j < CF_LIGHTS; j++)
    {
        for (k = 0; k < 12; k++) { snprintf( n, sizeof(n), "igx_LightSource[%d].%s", j, light[k] ); cf_bind_add( p, n, CFU_LIGHT, j * 16 + k ); }
        for (k = 0; k < 3; k++) { snprintf( n, sizeof(n), "igx_FrontLightProduct[%d].%s", j, light[k] ); cf_bind_add( p, n, CFU_PRODUCT, j * 16 + k ); }
    }
    for (k = 0; k < 5; k++) { snprintf( n, sizeof(n), "igx_Fog.%s", fog[k] ); cf_bind_add( p, n, CFU_FOG, k ); }
    for (k = 0; k < 7; k++) { snprintf( n, sizeof(n), "igx_Point.%s", point[k] ); cf_bind_add( p, n, CFU_POINT, k ); }
    cf_bind_add( p, "igx_AlphaFunc", CFU_ALPHA_FUNC, 0 );
    cf_bind_add( p, "igx_AlphaRef", CFU_ALPHA_REF, 0 );
    for (j = 0; j < CF_CLIPS; j++) { snprintf( n, sizeof(n), "igx_ClipPlane[%d]", j ); cf_bind_add( p, n, CFU_CLIP, j ); }
    p->next = c->progs;
    c->progs = p;
    return p;
}

static void cf_uniform4( GLint location, const float *v ) { cfes_Uniform4f( location, v[0], v[1], v[2], v[3] ); }

static void cf_set_uniforms( struct compat *c, struct cf_prog *p )
{
    const struct cf_state *s = &c->s;
    const float *mv = CF_TOP( &c->modelview ), *proj = CF_TOP( &c->projection );
    float m[16], mvp[16];
    int i, j;

    if (p->serial == c->serial) return;
    p->serial = c->serial;
    cf_mat_mul( mvp, proj, mv );
    for (i = 0; i < p->count; i++)
    {
        const struct cf_binding *b = &p->bind[i];
        GLint at = b->location;
        int index = b->index;
        switch (b->what)
        {
        case CFU_MV: es.UniformMatrix4fv( at, 1, GL_FALSE, mv ); break;
        case CFU_PROJ: es.UniformMatrix4fv( at, 1, GL_FALSE, proj ); break;
        case CFU_MVP: es.UniformMatrix4fv( at, 1, GL_FALSE, mvp ); break;
        case CFU_MV_I: case CFU_PROJ_I: case CFU_MVP_I: case CFU_MV_IT: case CFU_PROJ_IT:
            cf_mat_inverse( m, b->what == CFU_MV_I || b->what == CFU_MV_IT ? mv : b->what == CFU_MVP_I ? mvp : proj );
            es.UniformMatrix4fv( at, 1, b->what == CFU_MV_IT || b->what == CFU_PROJ_IT, m );
            break;
        case CFU_MV_T: es.UniformMatrix4fv( at, 1, GL_TRUE, mv ); break;
        case CFU_PROJ_T: es.UniformMatrix4fv( at, 1, GL_TRUE, proj ); break;
        case CFU_MVP_T: es.UniformMatrix4fv( at, 1, GL_TRUE, mvp ); break;
        case CFU_NORMAL:
        {
            float n[9];
            int col, row;
            cf_mat_inverse( m, mv );
            for (col = 0; col < 3; col++) for (row = 0; row < 3; row++) n[col * 3 + row] = m[row * 4 + col];
            es.UniformMatrix3fv( at, 1, GL_FALSE, n );
            break;
        }
        case CFU_NORMAL_SCALE:
        {
            float len;
            cf_mat_inverse( m, mv );
            len = sqrtf( m[2] * m[2] + m[6] * m[6] + m[10] * m[10] );
            cfes_Uniform1f( at, len > 0 ? 1.0f / len : 1.0f );
            break;
        }
        case CFU_TEXMAT: es.UniformMatrix4fv( at, 1, GL_FALSE, CF_TOP( &c->texture[index] ) ); break;
        case CFU_MATERIAL:
        {
            const struct cf_material *mat = &s->material[index / 5];
            switch (index % 5)
            {
            case 0: cf_uniform4( at, mat->emission ); break;
            case 1: cf_uniform4( at, mat->ambient ); break;
            case 2: cf_uniform4( at, mat->diffuse ); break;
            case 3: cf_uniform4( at, mat->specular ); break;
            default: cfes_Uniform1f( at, mat->shininess ); break;
            }
            break;
        }
        case CFU_MODEL_AMBIENT: cf_uniform4( at, s->model_ambient ); break;
        case CFU_SCENE:
        {
            float v[4];
            for (j = 0; j < 3; j++) v[j] = s->material[0].emission[j] + s->material[0].ambient[j] * s->model_ambient[j];
            v[3] = s->material[0].diffuse[3];
            cf_uniform4( at, v );
            break;
        }
        case CFU_LIGHT:
        {
            const struct cf_light *l = &s->lights[index / 16];
            switch (index % 16)
            {
            case 0: cf_uniform4( at, l->ambient ); break;
            case 1: cf_uniform4( at, l->diffuse ); break;
            case 2: cf_uniform4( at, l->specular ); break;
            case 3: cf_uniform4( at, l->position ); break;
            case 4:
            {
                float h[4] = { l->position[0], l->position[1], l->position[2], 0 };
                float len = sqrtf( h[0] * h[0] + h[1] * h[1] + h[2] * h[2] );
                if (len > 0) for (j = 0; j < 3; j++) h[j] /= len;
                h[2] += 1.0f;
                len = sqrtf( h[0] * h[0] + h[1] * h[1] + h[2] * h[2] );
                if (len > 0) for (j = 0; j < 3; j++) h[j] /= len;
                h[3] = 1.0f;
                cf_uniform4( at, h );
                break;
            }
            case 5: es.Uniform3fv( at, 1, l->spot_dir ); break;
            case 6: cfes_Uniform1f( at, l->spot_exp ); break;
            case 7: cfes_Uniform1f( at, l->spot_cutoff ); break;
            case 8: cfes_Uniform1f( at, cosf( l->spot_cutoff * (float)M_PI / 180.0f ) ); break;
            default: cfes_Uniform1f( at, l->att[index % 16 - 9] ); break;
            }
            break;
        }
        case CFU_PRODUCT:
        {
            const struct cf_light *l = &s->lights[index / 16];
            const float *lv = index % 16 == 0 ? l->ambient : index % 16 == 1 ? l->diffuse : l->specular;
            const float *mc = index % 16 == 0 ? s->material[0].ambient : index % 16 == 1 ? s->material[0].diffuse : s->material[0].specular;
            float v[4];
            for (j = 0; j < 4; j++) v[j] = lv[j] * mc[j];
            v[3] = mc[3];
            cf_uniform4( at, v );
            break;
        }
        case CFU_FOG:
            if (!index) cf_uniform4( at, s->fog_color );
            else cfes_Uniform1f( at, index == 1 ? s->fog_density : index == 2 ? s->fog_start : index == 3 ? s->fog_end :
                                     s->fog_end != s->fog_start ? 1.0f / (s->fog_end - s->fog_start) : 1.0f );
            break;
        case CFU_POINT:
            cfes_Uniform1f( at, index == 0 ? s->point_size : index == 1 ? s->point_min : index == 2 ? s->point_max :
                                index == 3 ? 1.0f : s->point_att[index - 4] );
            break;
        case CFU_ENV_COLOR: cf_uniform4( at, s->units[index].env.color ); break;
        case CFU_ALPHA_FUNC: cfes_Uniform1i( at, s->alpha_test && s->alpha_func != 0x0207 ? (int)s->alpha_func - 0x0200 + 1 : 0 ); break;
        case CFU_ALPHA_REF: cfes_Uniform1f( at, s->alpha_ref ); break;
        case CFU_CLIP: cf_uniform4( at, s->clip[index] ); break;
        case CFU_GEN_OBJECT: es.UniformMatrix4fv( at, 1, GL_FALSE, &s->units[index].gen.object[0][0] ); break;
        case CFU_GEN_EYE: es.UniformMatrix4fv( at, 1, GL_FALSE, &s->units[index].gen.eye[0][0] ); break;
        case CFU_SAMPLER: cfes_Uniform1i( at, index ); break;
        case CFU_ENV_SCALE:
        {
            float v[2] = { s->units[index].env.scale[0], s->units[index].env.scale[1] };
            es.Uniform2fv( at, 1, v );
            break;
        }
        }
    }
}

struct cf_draw { GLuint program; BOOL fixed; void *temps[CF_SLOTS]; struct core_rect_draw rect; };
static GLuint cf_arb_use( struct compat *c, BOOL vp, BOOL fp );

static BOOL cf_draw_begin( struct compat *c, struct cf_draw *d, BOOL arrays, int need )
{
    struct cf_prog *p;

    memset( d, 0, sizeof(*d) );
    if (!(d->program = c->program) && (c->s.vertex_program || c->s.fragment_program))
    {
        if (!(d->program = cf_arb_use( c, c->s.vertex_program, c->s.fragment_program ))) return FALSE;
        d->fixed = TRUE;
        if ((p = cf_prog_get( c, d->program ))) p->serial = c->serial - 1;
    }
    if (!d->program && ios_core->pipeline && !(d->program = core_pipeline_use())) return FALSE;
    if (!d->program)
    {
        if (!(d->program = cf_fixed_program( c ))) return FALSE;
        d->fixed = TRUE;
        es.UseProgram( d->program );
        es.GetIntegerv( 0x84E0, (GLint *)&d->rect.active );
        for (int u = 0; u < CF_UNITS && d->rect.count < 8; u++)
        {
            if (cf_unit_target( c, u ) != CF_TRECT) continue;
            es.ActiveTexture( 0x84C0 + u );
            es.GetIntegerv( 0x8069, &d->rect.bound[d->rect.count] );
            es.BindTexture( GL_TEXTURE_2D, c->bound[u][CF_TRECT] );
            d->rect.unit[d->rect.count++] = u;
        }
        if (d->rect.count) es.ActiveTexture( d->rect.active );
    }
    else core_rect_draw_begin( &d->rect );
    if (!d->fixed)
        for (int i = 0; i < CF_CLIPS; i++) if (c->s.clips_on & (1u << i)) es.Enable( 0x3000 + i );
    if ((p = cf_prog_get( c, d->program )))
    {
        cf_set_uniforms( c, p );
        if (arrays) cf_apply_arrays( c, p->slots, need, d->temps );
    }
    if (d->fixed && !c->program)
    {
        if (c->stippled)
        {
            cfes_Uniform1i( es.GetUniformLocation( d->program, "igx_LineFactor" ), c->s.stipple_factor );
            cfes_Uniform1i( es.GetUniformLocation( d->program, "igx_LinePattern" ), c->s.stipple_pattern );
        }
        if (c->s.polygon_stipple)
        {
            GLint at = es.GetUniformLocation( d->program, "igx_Stipple" );
            if (at >= 0) es.Uniform1uiv( at, 32, c->s.stipple );
        }
        if (c->material_table) cfes_Uniform1i( es.GetUniformLocation( d->program, "igx_Materials" ), CF_MATERIAL_UNIT );
    }
    else if (c->s.polygon_stipple && c->draw_mode >= 0x0004)
        CORE_DIFFERS( "OpenGL compatibility: polygon stipple is not applied to draws of a program\n" );
    return TRUE;
}

static void cf_draw_end( struct compat *c, struct cf_draw *d )
{
    int i;
    (void)c;
    core_rect_draw_end( &d->rect );
    if (d->fixed) es.UseProgram( 0 );
    else for (i = 0; i < CF_CLIPS; i++) if (c->s.clips_on & (1u << i)) es.Disable( 0x3000 + i );
    for (i = 0; i < CF_SLOTS; i++) free( d->temps[i] );
}

static GLuint *cf_quad_indices( const GLuint *in, GLuint first, GLsizei count, GLsizei *out_count )
{
    GLsizei quads = count / 4, i, n = 0;
    GLuint *out = malloc( ((size_t)quads * 6 + 1) * sizeof(*out) );
    static const unsigned char order[6] = { 0, 1, 3, 1, 2, 3 };
    int k;

    if (!out) return NULL;
    for (i = 0; i < quads; i++)
        for (k = 0; k < 6; k++) { GLuint v = i * 4 + order[k]; out[n++] = in ? in[v] : first + v; }
    *out_count = n;
    return out;
}

static GLenum cf_es_mode( GLenum mode )
{
    switch (mode)
    {
    case 0x0007: return 0x0004;
    case 0x0008: return 0x0005;
    case 0x0009: return 0x0006;
    default: return mode;
    }
}

static void cf_draw_indices( struct compat *c, GLenum mode, const GLuint *indices, GLsizei count, GLsizei instances )
{
    GLint saved = 0;

    es.GetIntegerv( 0x8895 , &saved );
    if (!c->index_buffer) es.GenBuffers( 1, &c->index_buffer );
    es.BindBuffer( 0x8893, c->index_buffer );
    es.BufferData( 0x8893, (GLsizeiptr)count * sizeof(*indices), indices, 0x88E0 );
    if (instances >= 0) es.DrawElementsInstanced( core_point_mode( mode ), count, GL_UNSIGNED_INT, NULL, instances );
    else es.DrawElements( core_point_mode( mode ), count, GL_UNSIGNED_INT, NULL );
    es.BindBuffer( 0x8893, saved );
}

static float *cf_material_table( struct compat *c, const float *data, int count, const struct cf_matop *ops, int nops )
{
    float *out = malloc( (size_t)count * CF_VERTEX_FLOATS * sizeof(float) );
    float *rows = malloc( ((size_t)nops + 1) * 40 * sizeof(float) );
    GLint unit = 0, pbo = 0, align = 4, length = 0;
    int i = 0, op = 0, n = 0, face;

    if (!out || !rows) { free( out ); free( rows ); return NULL; }
    memcpy( out, data, (size_t)count * CF_VERTEX_FLOATS * sizeof(float) );
    for (;;)
    {
        for (face = 0; face < 2; face++)
        {
            const struct cf_material *m = &c->s.material[face];
            float *at = rows + (size_t)n * 40 + face * 20;
            memcpy( at, m->emission, 16 ); memcpy( at + 4, m->ambient, 16 );
            memcpy( at + 8, m->diffuse, 16 ); memcpy( at + 12, m->specular, 16 );
            at[16] = m->shininess; at[17] = at[18] = at[19] = 0;
        }
        for (; i < count && (op >= nops || i < ops[op].at); i++) out[(size_t)i * CF_VERTEX_FLOATS + CF_SLOT_MATERIAL * 4] = n;
        if (op >= nops) break;
        for (face = ops[op].at; op < nops && ops[op].at == face; op++) cf_material_apply( c, &ops[op] );
        n++;
    }
    es.GetIntegerv( 0x84E0, &unit );
    es.GetIntegerv( 0x88EF, &pbo );
    es.GetIntegerv( 0x0CF5, &align );
    es.GetIntegerv( 0x0CF2, &length );
    cfes_ActiveTexture( 0x84C0 + CF_MATERIAL_UNIT );
    if (!c->material_texture) es.GenTextures( 1, &c->material_texture );
    if (pbo) es.BindBuffer( 0x88EC, 0 );
    cfes_PixelStorei( 0x0CF5, 4 );
    cfes_PixelStorei( 0x0CF2, 0 );
    es.BindTexture( GL_TEXTURE_2D, c->material_texture );
    es.TexImage2D( GL_TEXTURE_2D, 0, 0x8814 , 10, n + 1, 0, GL_RGBA, GL_FLOAT, rows );
    es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
    es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
    cfes_PixelStorei( 0x0CF5, align );
    cfes_PixelStorei( 0x0CF2, length );
    if (pbo) es.BindBuffer( 0x88EC, pbo );
    cfes_ActiveTexture( unit );
    free( rows );
    c->material_table = TRUE;
    return out;
}

static void cf_draw_immediate( struct compat *c, GLenum mode, unsigned int mask, const float *data, GLuint buffer, int count )
{
    struct cf_draw d;
    GLint saved_vao = c->vao, saved_buffer = 0;
    int i;

    const struct cf_matop *ops = c->draw_ops;
    int nops = c->draw_op_count, op = 0;
    float *temp = NULL;

    c->draw_ops = NULL;
    c->draw_op_count = 0;
    if (c->render_mode != 0x1C00) { cf_feed( c, mode, mask, data, count, ops, nops ); return; }
    while (op < nops && ops[op].at <= 0) cf_material_apply( c, &ops[op++] );
    if (ios_core->discard || count <= 0)
    {
        while (op < nops) cf_material_apply( c, &ops[op++] );
        return;
    }
    if (op < nops && ops[op].at < count && c->s.lighting && !c->program &&
        (temp = cf_material_table( c, data, count, ops + op, nops - op )))
    {
        data = temp;
        buffer = 0;
        mask |= 1u << CF_SLOT_MATERIAL;
    }
    else while (op < nops) cf_material_apply( c, &ops[op++] );
    if (cf_on_cpu( c, mode ))
    {
        float *lines = cf_stipple_lines( c, mode, mask, data, count, &count );
        free( temp );
        if (!(temp = lines) || !count) { free( temp ); return; }
        data = temp;
        buffer = 0;
        mode = 0x0001;
        mask |= 1u << 7;
        c->stippled = TRUE;
    }
    c->draw_mode = mode;
    if (!cf_draw_begin( c, &d, FALSE, 0 )) { c->material_table = c->stippled = FALSE; free( temp ); return; }
    es.GetIntegerv( 0x8894, &saved_buffer );
    if (!c->imm_vao) { cfes_GenVertexArrays( 1, &c->imm_vao ); es.GenBuffers( 1, &c->imm_buffer ); }
    cfes_BindVertexArray( c->imm_vao );
    if (buffer) es.BindBuffer( 0x8892, buffer );
    else
    {
        es.BindBuffer( 0x8892, c->imm_buffer );
        es.BufferData( 0x8892, (GLsizeiptr)count * CF_VERTEX_FLOATS * sizeof(float), data, 0x88E0 );
    }
    for (i = 0; i < CF_SLOTS; i++)
    {
        if (mask & (1u << i))
        {
            cfes_VertexAttribPointer( i, 4, GL_FLOAT, GL_FALSE, CF_VERTEX_FLOATS * sizeof(float), (void *)(intptr_t)(i * 16) );
            cfes_EnableVertexAttribArray( i );
        }
        else cfes_DisableVertexAttribArray( i );
    }
    if (mode == 0x0007)
    {
        GLsizei n = 0;
        GLuint *indices = cf_quad_indices( NULL, 0, count, &n );
        if (indices && n) cf_draw_indices( c, 0x0004, indices, n, -1 );
        free( indices );
    }
    else es.DrawArrays( core_point_mode( cf_es_mode( mode ) ), 0, count );
    cfes_BindVertexArray( saved_vao );
    es.BindBuffer( 0x8892, saved_buffer );
    cf_draw_end( c, &d );
    c->material_table = c->stippled = FALSE;
    free( temp );
}

static void cf_draw_arrays( struct compat *c, GLenum mode, GLint first, GLsizei count, GLsizei instances )
{
    struct cf_draw d;

    if (first < 0 || count < 0) { core_error( GL_INVALID_VALUE ); return; }
    if (CF_RECORDING(c) || cf_on_cpu( c, mode ))
    {
        GLsizei i;
        cf_glBegin( mode );
        for (i = 0; i < count; i++) cf_array_element_now( c, first + i );
        cf_glEnd();
        return;
    }
    if (ios_core->discard || !count) return;
    c->draw_mode = mode;
    if (!cf_draw_begin( c, &d, TRUE, first + count )) return;
    if (mode == 0x0007)
    {
        GLsizei n = 0;
        GLuint *indices = cf_quad_indices( NULL, first, count, &n );
        if (indices && n) { core_pre_draw(); cf_draw_indices( c, 0x0004, indices, n, instances ); }
        free( indices );
    }
    else if (instances >= 0) core_glDrawArraysInstanced( cf_es_mode( mode ), first, count, instances );
    else core_glDrawArrays( cf_es_mode( mode ), first, count );
    cf_draw_end( c, &d );
}

static void cf_draw_elements( struct compat *c, GLenum mode, GLsizei count, GLenum type, const void *indices,
                              GLsizei instances, GLint base )
{
    struct cf_vao *v = cf_vao_get( c, c->vao );
    unsigned int size = type == GL_UNSIGNED_BYTE ? 1 : type == GL_UNSIGNED_SHORT ? 2 : 4;
    GLint element = 0;
    GLuint *read = NULL;
    const unsigned char *src = indices;
    BOOL mapped = FALSE, client_arrays = FALSE, rewrite;
    struct cf_draw d;
    int i, need = 0;

    if (type != GL_UNSIGNED_BYTE && type != GL_UNSIGNED_SHORT && type != GL_UNSIGNED_INT) { core_error( GL_INVALID_ENUM ); return; }
    if (count <= 0) { if (count < 0) core_error( GL_INVALID_VALUE ); return; }
    for (i = 0; v && i < CF_SLOTS; i++)
        if (v->a[i].enabled && !v->a[i].buffer) client_arrays = TRUE;
    es.GetIntegerv( 0x8895, &element );
    rewrite = mode == 0x0007 || CF_RECORDING(c) || cf_on_cpu( c, mode ) || (base && !element);
    for (i = 0; v && i < CF_SLOTS; i++)
        if (v->a[i].enabled && (v->a[i].type == 0x140A || v->a[i].size == 0x80E1)) rewrite = TRUE;
    (void)client_arrays;
    if (rewrite)
    {
        if (element)
        {
            if (!(src = es.MapBufferRange( 0x8893, (GLintptr)indices, (GLsizeiptr)count * size, 1 ))) return;
            mapped = TRUE;
        }
        if ((read = malloc( (size_t)count * sizeof(*read) )))
            for (i = 0; i < count; i++)
            {
                read[i] = (size == 1 ? src[i] : size == 2 ? ((const GLushort *)src)[i] : ((const GLuint *)src)[i]) + base;
                if ((int)read[i] >= need) need = read[i] + 1;
            }
        if (mapped) es.UnmapBuffer( 0x8893 );
        if (!read) return;
    }
    if (CF_RECORDING(c) || cf_on_cpu( c, mode ))
    {
        cf_glBegin( mode );
        for (i = 0; i < count; i++) cf_array_element_now( c, read[i] );
        cf_glEnd();
        free( read );
        return;
    }
    if (ios_core->discard) { free( read ); return; }
    c->draw_mode = mode;
    if (!cf_draw_begin( c, &d, TRUE, need )) { free( read ); return; }
    core_pre_draw();
    if (mode == 0x0007)
    {
        GLsizei n = 0;
        GLuint *quads = cf_quad_indices( read, 0, count, &n );
        if (quads && n) cf_draw_indices( c, 0x0004, quads, n, instances );
        free( quads );
    }
    else if (rewrite) cf_draw_indices( c, cf_es_mode( mode ), read, count, instances );
    else if (!element)
    {
        if (instances >= 0) es.DrawElementsInstanced( core_point_mode( cf_es_mode( mode ) ), count, type, indices, instances );
        else es.DrawElements( core_point_mode( cf_es_mode( mode ) ), count, type, indices );
    }
    else core_draw_elements( cf_es_mode( mode ), count, type, indices, instances, base );
    free( read );
    cf_draw_end( c, &d );
}

static void cf_glDrawArrays( GLenum mode, GLint first, GLsizei count )
{
    struct compat *c = ios_core->compat;
    if (!c) core_glDrawArrays( mode, first, count );
    else cf_draw_arrays( c, mode, first, count, -1 );
}
static void cf_glDrawArraysInstanced( GLenum mode, GLint first, GLsizei count, GLsizei instances )
{
    struct compat *c = ios_core->compat;
    if (!c) core_glDrawArraysInstanced( mode, first, count, instances );
    else if (instances >= 0) cf_draw_arrays( c, mode, first, count, instances );
    else core_error( GL_INVALID_VALUE );
}
static void cf_elements( GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances, GLint base )
{
    struct compat *c = ios_core->compat;
    if (!c) core_draw_elements( mode, count, type, indices, instances, base );
    else cf_draw_elements( c, mode, count, type, indices, instances, base );
}
static void cf_glDrawElements( GLenum mode, GLsizei count, GLenum type, const void *indices ) { cf_elements( mode, count, type, indices, -1, 0 ); }
static void cf_glDrawRangeElements( GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const void *indices )
{
    (void)start; (void)end;
    cf_elements( mode, count, type, indices, -1, 0 );
}
static void cf_glDrawElementsInstanced( GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances )
{
    if (instances < 0) { core_error( GL_INVALID_VALUE ); return; }
    cf_elements( mode, count, type, indices, instances, 0 );
}
static void cf_glDrawElementsBaseVertex( GLenum mode, GLsizei count, GLenum type, const void *indices, GLint base ) { cf_elements( mode, count, type, indices, -1, base ); }
static void cf_glDrawRangeElementsBaseVertex( GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const void *indices, GLint base )
{
    (void)start; (void)end;
    cf_elements( mode, count, type, indices, -1, base );
}
static void cf_glDrawElementsInstancedBaseVertex( GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances, GLint base )
{
    if (instances < 0) { core_error( GL_INVALID_VALUE ); return; }
    cf_elements( mode, count, type, indices, instances, base );
}
static void cf_glMultiDrawArrays( GLenum mode, const GLint *first, const GLsizei *count, GLsizei drawcount )
{
    GLsizei i;
    for (i = 0; i < drawcount; i++) if (count[i] > 0) cf_glDrawArrays( mode, first[i], count[i] );
}
static void cf_glMultiDrawElements( GLenum mode, const GLsizei *count, GLenum type, const void *const *indices, GLsizei drawcount )
{
    GLsizei i;
    for (i = 0; i < drawcount; i++) if (count[i] > 0) cf_elements( mode, count[i], type, indices[i], -1, 0 );
}

#include "opengl_compat_state.h"
