#include <math.h>
#include "opengl_tess.h"

#define CORE_EMU_STAGES 5

struct core_emu_uniform { char *name; GLint loc[IGXGLSL_P_COUNT]; };
struct core_emu_ref { char *name; int program; GLuint index; };
struct core_emu_locations { GLint data0, data1, index, indexed, prims, records, patch_vertices, outer, inner, stream; };

struct core_emu
{
    GLuint prog[IGXGLSL_P_COUNT];
    int words[IGXGLSL_P_COUNT];
    int tessellation, tc_vertices, domain, spacing, ccw, point_mode;
    int gs_input, gs_output, gs_vertices, invocations, replay, viewport;
    struct core_emu_locations at[IGXGLSL_P_COUNT];
    struct core_emu_uniform *uniforms;
    int uniform_count;
    BOOL remap;
    struct core_emu_ref *actives, *blocks;
    int active_count, block_count;
};

static void core_emu_free( struct core_emu *emu, GLuint own )
{
    int i;

    if (!emu) return;
    for (i = 0; i < IGXGLSL_P_COUNT; i++) if (emu->prog[i] && emu->prog[i] != own) es.DeleteProgram( emu->prog[i] );
    for (i = 0; i < emu->uniform_count; i++) free( emu->uniforms[i].name );
    for (i = 0; i < emu->active_count; i++) free( emu->actives[i].name );
    for (i = 0; i < emu->block_count; i++) free( emu->blocks[i].name );
    free( emu->uniforms );
    free( emu->actives );
    free( emu->blocks );
    free( emu );
}

static void core_emu_collect( struct core_emu *emu )
{
    int k, i, j, pass;

    for (pass = 0; pass < IGXGLSL_P_COUNT; pass++)
    {
        GLint count = 0;

        k = pass ? pass - 1 : IGXGLSL_P_FINAL;
        if (!emu->prog[k] || (pass && k == IGXGLSL_P_FINAL)) continue;
        es.GetProgramiv( emu->prog[k], 0x8B86 , &count );
        for (i = 0; i < count; i++)
        {
            char name[256] = "";
            GLint size;
            GLenum type;
            struct core_emu_ref *grown;

            es.GetActiveUniform( emu->prog[k], i, sizeof(name), NULL, &size, &type, name );
            if (!name[0] || !strncmp( name, "igx_t_", 6 )) continue;
            for (j = 0; j < emu->active_count && strcmp( emu->actives[j].name, name ); j++) ;
            if (j < emu->active_count) continue;
            if (!(grown = realloc( emu->actives, (j + 1) * sizeof(*grown) ))) break;
            emu->actives = grown;
            grown[j].name = strdup( name );
            grown[j].program = k;
            grown[j].index = i;
            emu->active_count++;
        }
        count = 0;
        es.GetProgramiv( emu->prog[k], 0x8A36 , &count );
        for (i = 0; i < count; i++)
        {
            char name[256] = "";
            struct core_emu_ref *grown;

            es.GetActiveUniformBlockName( emu->prog[k], i, sizeof(name), NULL, name );
            for (j = 0; j < emu->block_count && strcmp( emu->blocks[j].name, name ); j++) ;
            if (!name[0] || j < emu->block_count) continue;
            if (!(grown = realloc( emu->blocks, (j + 1) * sizeof(*grown) ))) break;
            emu->blocks = grown;
            grown[j].name = strdup( name );
            grown[j].program = k;
            grown[j].index = i;
            emu->block_count++;
        }
    }
}

static GLint core_emu_location( struct core_emu *emu, const char *name )
{
    struct core_emu_uniform *grown, u;
    BOOL any = FALSE;
    size_t length;
    int i, k;

    if (!name || !strncmp( name, "igx_t_", 6 ) || !strncmp( name, "gl_", 3 )) return -1;
    for (i = 0; i < emu->uniform_count; i++) if (emu->uniforms[i].name && !strcmp( emu->uniforms[i].name, name )) return i;
    length = strlen( name );
    if (emu->remap && !strchr( name, '[' ))
        for (i = 0; i < emu->uniform_count; i++)
            if (emu->uniforms[i].name && !strncmp( emu->uniforms[i].name, name, length ) &&
                !strcmp( emu->uniforms[i].name + length, "[0]" )) return i;
    for (k = 0; k < IGXGLSL_P_COUNT; k++)
    {
        u.loc[k] = emu->prog[k] ? core_es_location( emu->prog[k], name ) : -1;
        if (u.loc[k] >= 0) any = TRUE;
    }
    if (!any || !(grown = realloc( emu->uniforms, (emu->uniform_count + 1) * sizeof(*grown) ))) return -1;
    emu->uniforms = grown;
    u.name = strdup( name );
    emu->uniforms[emu->uniform_count] = u;
    return emu->uniform_count++;
}

static void core_emu_block_binding( struct core_emu *emu, const char *name, GLuint binding )
{
    int k;
    for (k = 0; k < IGXGLSL_P_COUNT; k++)
    {
        GLuint index;
        if (emu->prog[k] && (index = es.GetUniformBlockIndex( emu->prog[k], name )) != 0xFFFFFFFFu)
            es.UniformBlockBinding( emu->prog[k], index, binding );
    }
}

static BOOL core_emu_program( GLuint program, const char *vs, const char *fs, const struct core_program *p,
                              const char *const *varyings, int varying_count, GLenum varying_mode, BOOL vertex,
                              char *log, int log_size )
{
    GLuint shaders[2], old[8], keeper = es.CreateProgram();
    GLsizei count = 0, i;
    GLint ok = 0;
    char *ints = vertex ? core_int_inputs_source( vs ) : NULL;

    es.GetAttachedShaders( program, ARRAY_SIZE(old), &count, old );
    for (i = 0; i < count; i++) { es.AttachShader( keeper, old[i] ); es.DetachShader( program, old[i] ); }
    shaders[0] = core_es_shader( GL_VERTEX_SHADER, ints ? ints : vs );
    shaders[1] = core_es_shader( GL_FRAGMENT_SHADER, fs );
    free( ints );
    es.AttachShader( program, shaders[0] );
    es.AttachShader( program, shaders[1] );
    if (vertex && p)
        for (i = 0; i < p->attrib_count; i++) es.BindAttribLocation( program, p->attribs[i].index, p->attribs[i].name );
    es.TransformFeedbackVaryings( program, varying_count, varyings, varying_mode );
    es.LinkProgram( program );
    es.GetProgramiv( program, 0x8B82, &ok );
    if (!ok)
    {
        for (i = 0; i < 2; i++)
        {
            GLint status = 0;
            es.GetShaderiv( shaders[i], GL_COMPILE_STATUS_, &status );
            if (!status) es.GetShaderInfoLog( shaders[i], log_size, NULL, log );
        }
        if (!log[0]) es.GetProgramInfoLog( program, log_size, NULL, log );
    }
    for (i = 0; i < 2; i++) { es.DetachShader( program, shaders[i] ); es.DeleteShader( shaders[i] ); }
    for (i = 0; i < count; i++) es.AttachShader( program, old[i] );
    es.DeleteProgram( keeper );
    return ok;
}

static void core_apply_inits( GLuint program, const struct igxglsl_uniform_init *inits, int count );

static struct core_emu *core_emu_build( GLuint program, const char *const sources[CORE_EMU_STAGES],
                                        const struct core_program *p, char *log, int log_size )
{
    static const char dummy_fs[] = "#version 300 es\nprecision mediump float;\nout vec4 o;\nvoid main() { o = vec4(0.0); }\n";
    char names[32][16];
    const char *record[32];
    struct igxglsl_link_input in;
    struct igxglsl_link_result out;
    struct core_emu *emu;
    GLint current = 0;
    int k;

    if (!p_igxglsl_link) { snprintf( log, log_size, "ERROR: libigxglsl has no igxglsl_link\n" ); return NULL; }
    memset( &in, 0, sizeof(in) );
    memset( &out, 0, sizeof(out) );
    for (k = 0; k < CORE_EMU_STAGES; k++) in.source[k] = sources[k];
    in.compat = !!ios_core->compat;
    if (p) { in.feedback = (const char *const *)p->tf_names; in.feedback_count = p->tf_count; in.separate = p->tf_mode == 0x8C8D; }
    for (k = 0; k < 32; k++) { sprintf( names[k], "igx_rec_%d", k ); record[k] = names[k]; }
    if (!p_igxglsl_link( &in, &out ))
    {
        snprintf( log, log_size, "%s", out.log ? out.log : "ERROR: the stages do not link\n" );
        p_igxglsl_link_free( &out );
        return NULL;
    }
    if (!(emu = calloc( 1, sizeof(*emu) ))) { p_igxglsl_link_free( &out ); return NULL; }
    emu->tessellation = out.tessellation; emu->tc_vertices = out.tc_vertices; emu->domain = out.domain;
    emu->spacing = out.spacing; emu->ccw = out.ccw; emu->point_mode = out.point_mode;
    emu->gs_input = out.gs_input; emu->gs_output = out.gs_output; emu->gs_vertices = out.gs_vertices;
    emu->invocations = out.invocations; emu->replay = out.replay;
    emu->viewport = out.viewport;
    if (TRACE_ON(wgl))
    {
        for (k = 0; k < IGXGLSL_P_COUNT; k++) if (out.vs[k]) core_trace_text( "emulated stage", out.vs[k] );
        core_trace_text( "emulated fragment", out.fs );
    }
    for (k = 0; k < IGXGLSL_P_COUNT; k++)
    {
        BOOL final = k == IGXGLSL_P_FINAL;
        struct core_emu_locations *at = &emu->at[k];

        emu->words[k] = out.words[k];
        if (!out.vs[k]) continue;
        emu->prog[k] = final ? program : es.CreateProgram();
        if (!core_emu_program( emu->prog[k], out.vs[k], final ? out.fs : dummy_fs, p,
                               final ? (const char *const *)out.feedback : record, final ? out.feedback_count : out.words[k] / 4,
                               final && p && p->tf_mode ? p->tf_mode : 0x8C8C ,
                               k == IGXGLSL_P_VERTEX, log, log_size ))
        {
            ERR( "OpenGL core: stage %d of an emulated program does not link: %s\n", k, debugstr_a( log ) );
            core_emu_free( emu, program );
            p_igxglsl_link_free( &out );
            return NULL;
        }
        at->data0 = es.GetUniformLocation( emu->prog[k], "igx_t_data0" );
        at->data1 = es.GetUniformLocation( emu->prog[k], "igx_t_data1" );
        at->index = es.GetUniformLocation( emu->prog[k], "igx_t_index" );
        at->indexed = es.GetUniformLocation( emu->prog[k], "igx_t_indexed" );
        at->prims = es.GetUniformLocation( emu->prog[k], "igx_t_prims" );
        at->records = es.GetUniformLocation( emu->prog[k], "igx_t_records" );
        at->patch_vertices = es.GetUniformLocation( emu->prog[k], "igx_t_patch_vertices" );
        at->outer = es.GetUniformLocation( emu->prog[k], "igx_t_outer" );
        at->inner = es.GetUniformLocation( emu->prog[k], "igx_t_inner" );
        at->stream = es.GetUniformLocation( emu->prog[k], "igx_t_stream" );
    }
    es.GetIntegerv( 0x8B8D , &current );
    for (k = 0; k < IGXGLSL_P_COUNT; k++)
        if (emu->prog[k]) core_apply_inits( emu->prog[k], out.uniform_inits, out.uniform_init_count );
    es.UseProgram( current );
    core_emu_collect( emu );
    p_igxglsl_link_free( &out );
    return emu;
}

static void core_emu_texture( GLuint *texture, GLint *rows, size_t words, const GLuint *data )
{
    GLint need = (GLint)((words + CORE_BUFFER_TEXTURE_WIDTH - 1) / CORE_BUFFER_TEXTURE_WIDTH);
    size_t full = words / CORE_BUFFER_TEXTURE_WIDTH, rest = words % CORE_BUFFER_TEXTURE_WIDTH;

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
        GLint unpack = 0;
        es.GetIntegerv( 0x88EF , &unpack );
        es.BindBuffer( 0x88EC , 0 );
        es.TexImage2D( GL_TEXTURE_2D, 0, 0x8236 , CORE_BUFFER_TEXTURE_WIDTH, need, 0, 0x8D94 ,
                       GL_UNSIGNED_INT, NULL );
        es.BindBuffer( 0x88EC, unpack );
        *rows = need;
    }
    if (full) es.TexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, CORE_BUFFER_TEXTURE_WIDTH, (GLsizei)full, 0x8D94, GL_UNSIGNED_INT, data );
    if (rest) es.TexSubImage2D( GL_TEXTURE_2D, 0, 0, (GLint)full, (GLsizei)rest, 1, 0x8D94, GL_UNSIGNED_INT,
                                data ? (const void *)(data + full * CORE_BUFFER_TEXTURE_WIDTH)
                                     : (const void *)(full * CORE_BUFFER_TEXTURE_WIDTH * sizeof(GLuint)) );
}

enum { CORE_EMU_DATA0, CORE_EMU_DATA1, CORE_EMU_INDEX, CORE_EMU_TEXTURES };
enum { CORE_EMU_B_VERTEX, CORE_EMU_B_CONTROL, CORE_EMU_B_PATCH, CORE_EMU_B_EVALUATION, CORE_EMU_B_GEOMETRY,
       CORE_EMU_B_DOMAIN, CORE_EMU_B_ELEMENTS, CORE_EMU_BUFFERS };

struct core_emu_ctx
{
    GLuint tfo, vao, domain_vao, buffer[CORE_EMU_BUFFERS], texture[CORE_EMU_TEXTURES];
    GLint rows[CORE_EMU_TEXTURES], unit, max_rows;
};

static void core_emu_upload( struct core_emu_ctx *c, int which, GLuint buffer, const GLuint *data, size_t words )
{
    es.ActiveTexture( 0x84C0 + c->unit - which );
    es.BindBuffer( 0x88EC, data ? 0 : buffer );
    core_emu_texture( &c->texture[which], &c->rows[which], words, data );
    es.BindBuffer( 0x88EC, 0 );
}

static void core_emu_capture( struct core_emu_ctx *c, int target, int words, GLint first, GLsizei count, GLsizei instances )
{
    es.BindTransformFeedback( 0x8E22, c->tfo );
    es.BindBufferBase( 0x8C8E, 0, c->buffer[target] );
    es.BufferData( 0x8C8E, (GLsizeiptr)count * instances * words * 4, NULL, 0x88E2 );
    es.BeginTransformFeedback( GL_POINTS );
    if (target == CORE_EMU_B_VERTEX && core_base_instance())
        core_bi_arrays( GL_POINTS, first, count, instances, core_base_instance() );
    else if (instances > 1) es.DrawArraysInstanced( GL_POINTS, first, count, instances );
    else es.DrawArrays( GL_POINTS, first, count );
    es.EndTransformFeedback();
    es.BindBufferBase( 0x8C8E, 0, 0 );
}

static void core_emu_use( const struct core_emu *emu, const struct core_emu_ctx *c, int k, BOOL indexed, int prims, int records )
{
    const struct core_emu_locations *at = &emu->at[k];

    es.UseProgram( emu->prog[k] );
    if (at->data0 >= 0) es.Uniform1i( at->data0, c->unit - CORE_EMU_DATA0 );
    if (at->data1 >= 0) es.Uniform1i( at->data1, c->unit - CORE_EMU_DATA1 );
    if (at->index >= 0) es.Uniform1i( at->index, c->unit - CORE_EMU_INDEX );
    if (at->indexed >= 0) es.Uniform1i( at->indexed, indexed );
    if (at->prims >= 0) es.Uniform1i( at->prims, prims ? prims : 1 );
    if (at->records >= 0) es.Uniform1i( at->records, records );
}

static size_t core_emu_assemble( GLenum mode, const GLuint *v, GLsizei n, GLuint *out, int nv )
{
    size_t prims = 0, k = 0;
    GLsizei i;

#define PUT(x) out[k++] = v ? v[x] : (GLuint)(x)
    switch (mode)
    {
    case GL_LINE_STRIP: case GL_LINE_LOOP:
        for (i = 0; i + 1 < n; i++) { PUT( i ); PUT( i + 1 ); prims++; }
        if (mode == GL_LINE_LOOP && n > 1) { PUT( n - 1 ); PUT( 0 ); prims++; }
        break;
    case GL_TRIANGLE_STRIP:
        for (i = 0; i + 2 < n; i++) { PUT( (i & 1) ? i + 1 : i ); PUT( (i & 1) ? i : i + 1 ); PUT( i + 2 ); prims++; }
        break;
    case GL_TRIANGLE_FAN:
        for (i = 0; i + 2 < n; i++) { PUT( 0 ); PUT( i + 1 ); PUT( i + 2 ); prims++; }
        break;
    case 0x000B :
        for (i = 0; i + 3 < n; i++) { PUT( i ); PUT( i + 1 ); PUT( i + 2 ); PUT( i + 3 ); prims++; }
        break;
    case 0x000D :
    {
        GLsizei count = (n - 4) / 2, t;
        for (t = 1; t <= count; t++)
        {
            GLsizei v1 = 2 * t - 1, v2 = 2 * t + 1, v3 = 2 * t + 3, a12, a23, a31;
            if (!(t & 1)) { v1 = 2 * t + 1; v2 = 2 * t - 1; }
            if (t == 1) { a12 = 2; a23 = count == 1 ? 6 : 7; a31 = 4; }
            else
            {
                a12 = 2 * t - 3;
                if (t & 1) { a23 = t == count ? 2 * t + 4 : 2 * t + 5; a31 = 2 * t + 2; }
                else { a23 = 2 * t + 2; a31 = t == count ? 2 * t + 4 : 2 * t + 5; }
            }
            PUT( v1 - 1 ); PUT( a12 - 1 ); PUT( v2 - 1 ); PUT( a23 - 1 ); PUT( v3 - 1 ); PUT( a31 - 1 );
            prims++;
        }
        break;
    }
    default:
        for (i = 0; i + nv <= n; i += nv)
        {
            int j;
            for (j = 0; j < nv; j++) PUT( i + j );
            prims++;
        }
        break;
    }
#undef PUT
    return prims;
}

static void core_tf_count( GLenum mode, GLsizei count, GLsizei instances );
static void core_tex_tight( BOOL begin, GLint saved[6] );

static void core_emu_draw( GLenum mode, GLint first, GLsizei count, GLenum type, const void *indices, GLint base,
                           GLsizei instances )
{
    struct ios_core_ctx *core = ios_core;
    struct core_program *p = core->gs_program;
    struct core_emu *emu = p->emu;
    struct core_emu_ctx *c;
    GLint prev_tfo = 0, prev_tfb = 0, prev_vao = 0, prev_active = 0, prev_unpack = 0, prev_array = 0;
    GLint prev_tex[CORE_EMU_TEXTURES], prev_sampler[CORE_EMU_TEXTURES], element_buffer = 0, saved[6];
    GLboolean discard;
    GLuint *draw = NULL, *list = NULL, low = 0, high = 0;
    GLsizei capture_first = first, capture_count = count, prims, patch = core->patch_vertices;
    struct core_mesh mesh;
    BOOL indexed, paused = FALSE, strip = FALSE;
    int nv, needs, i, k;

    memset( &mesh, 0, sizeof(mesh) );
    if (count < 0 || instances < 0) { core_error( GL_INVALID_VALUE ); return; }
    if (emu->tessellation != (mode == GL_PATCHES_)) { core_error( GL_INVALID_OPERATION ); return; }
    switch (mode)
    {
    case GL_PATCHES_: nv = patch; needs = 0; break;
    case GL_POINTS: nv = 1; needs = 1; break;
    case GL_LINES: nv = 2; needs = 2; break;
    case GL_LINE_STRIP: case GL_LINE_LOOP: nv = 2; needs = 2; strip = TRUE; break;
    case GL_TRIANGLES: nv = 3; needs = 4; break;
    case GL_TRIANGLE_STRIP: case GL_TRIANGLE_FAN: nv = 3; needs = 4; strip = TRUE; break;
    case 0x000A : nv = 4; needs = 3; break;
    case 0x000B: nv = 4; needs = 3; strip = TRUE; break;
    case 0x000C : nv = 6; needs = 5; break;
    case 0x000D: nv = 6; needs = 5; strip = TRUE; break;
    default: core_error( GL_INVALID_ENUM ); return;
    }
    if (!emu->tessellation && needs != emu->gs_input) { core_error( GL_INVALID_OPERATION ); return; }
    if (!count || !instances) return;
    indexed = type != 0 || strip;

    if (type)
    {
        unsigned int size = type == GL_UNSIGNED_BYTE ? 1 : type == GL_UNSIGNED_SHORT ? 2 : 4;
        GLuint fixed = type == GL_UNSIGNED_BYTE ? 0xffu : type == GL_UNSIGNED_SHORT ? 0xffffu : 0xffffffffu;
        GLuint restart = core->primitive_restart ? core->restart_index : fixed;
        const unsigned char *src;
        GLuint *run;
        GLsizei n = 0;

        es.GetIntegerv( 0x8895, &element_buffer );
        if (!element_buffer) { core_error( GL_INVALID_OPERATION ); return; }
        if (!(draw = malloc( (size_t)count * sizeof(*draw) )) || !(list = malloc( ((size_t)count + 1) * nv * sizeof(*list) )))
        {
            core_error( GL_OUT_OF_MEMORY );
            goto free_lists;
        }
        if (!(src = es.MapBufferRange( 0x8893, (GLintptr)indices, (GLsizeiptr)count * size, 1 )))
            goto free_lists;
        run = draw;
        prims = 0;
        low = 0xffffffffu;
        for (i = 0; i <= count; i++)
        {
            GLuint index = i == count ? 0 : size == 1 ? src[i] : size == 2 ? ((const GLushort *)src)[i] : ((const GLuint *)src)[i];
            if (i == count || (core->primitive_restart && index == restart))
            {
                prims += core_emu_assemble( mode, run, n, list + (size_t)prims * nv, nv );
                run += n;
                n = 0;
                continue;
            }
            index += (GLuint)base;
            if (index < low) low = index;
            if (index > high) high = index;
            run[n++] = index;
        }
        es.UnmapBuffer( 0x8893 );
        if (!prims) goto free_lists;
        for (i = 0; i < prims * nv; i++) list[i] -= low;
        capture_first = (GLint)low;
        capture_count = (GLsizei)(high - low + 1);
    }
    else if (strip)
    {
        if (!(list = malloc( ((size_t)count + 1) * nv * sizeof(*list) ))) { core_error( GL_OUT_OF_MEMORY ); return; }
        prims = core_emu_assemble( mode, NULL, count, list, nv );
        if (!prims) goto free_lists;
    }
    else if (!(prims = count / nv)) return;

    if (!(c = core->emu))
    {
        GLint units = 0, size = 0;
        if (!(c = core->emu = calloc( 1, sizeof(*c) ))) goto free_lists;
        es.GetIntegerv( 0x8B4D , &units );
        es.GetIntegerv( 0x0D33 , &size );
        c->unit = units - 1;
        c->max_rows = size;
        es.GenTransformFeedbacks( 1, &c->tfo );
        es.GenBuffers( CORE_EMU_BUFFERS, c->buffer );
        es.GenVertexArrays( 1, &c->vao );
        es.GenVertexArrays( 1, &c->domain_vao );
    }
    es.GetIntegerv( 0x8E25 , &prev_tfo );
    es.GetIntegerv( 0x8C8F , &prev_tfb );
    es.GetIntegerv( 0x85B5 , &prev_vao );
    es.GetIntegerv( 0x8894 , &prev_array );
    es.GetIntegerv( 0x84E0 , &prev_active );
    es.GetIntegerv( 0x88EF , &prev_unpack );
    discard = es.IsEnabled( 0x8C89 );
    for (k = 0; k < CORE_EMU_TEXTURES; k++)
    {
        es.ActiveTexture( 0x84C0 + c->unit - k );
        es.GetIntegerv( 0x8069, &prev_tex[k] );
        es.GetIntegerv( 0x8919 , &prev_sampler[k] );
        es.BindSampler( c->unit - k, 0 );
    }
    core_tex_tight( TRUE, saved );
    if (core->tf_active && !core->tf_paused) { es.PauseTransformFeedback(); paused = TRUE; }
    es.Enable( 0x8C89 );

    {
        struct core_int_swap swap;
        struct core_program *current = core->gs_program;

        core_emu_use( emu, c, IGXGLSL_P_VERTEX, FALSE, 1, 0 );
        core->gs_program = NULL;
        core_int_draw_begin( &swap );
        core_emu_capture( c, CORE_EMU_B_VERTEX, emu->words[IGXGLSL_P_VERTEX], capture_first, capture_count, instances );
        core_int_draw_end( &swap );
        core->gs_program = current;
    }
    es.BindVertexArray( c->vao );
    core_emu_upload( c, CORE_EMU_DATA0, c->buffer[CORE_EMU_B_VERTEX], NULL,
                     (size_t)capture_count * instances * emu->words[IGXGLSL_P_VERTEX] );
    if (indexed) core_emu_upload( c, CORE_EMU_INDEX, 0, list, (size_t)prims * nv );

    if (emu->tessellation)
    {
        GLsizei patches = prims * instances;
        const GLuint *levels = NULL;
        int records = capture_count;

        if (emu->tc_vertices)
        {
            core_emu_use( emu, c, IGXGLSL_P_CONTROL, indexed, prims, records );
            if (emu->at[IGXGLSL_P_CONTROL].patch_vertices >= 0) es.Uniform1i( emu->at[IGXGLSL_P_CONTROL].patch_vertices, patch );
            core_emu_capture( c, CORE_EMU_B_CONTROL, emu->words[IGXGLSL_P_CONTROL], 0, patches * emu->tc_vertices, 1 );
            core_emu_use( emu, c, IGXGLSL_P_PATCH, indexed, prims, records );
            if (emu->at[IGXGLSL_P_PATCH].patch_vertices >= 0) es.Uniform1i( emu->at[IGXGLSL_P_PATCH].patch_vertices, patch );
            core_emu_capture( c, CORE_EMU_B_PATCH, emu->words[IGXGLSL_P_PATCH], 0, patches, 1 );
            core_emu_upload( c, CORE_EMU_DATA0, c->buffer[CORE_EMU_B_CONTROL], NULL,
                             (size_t)patches * emu->tc_vertices * emu->words[IGXGLSL_P_CONTROL] );
            core_emu_upload( c, CORE_EMU_DATA1, c->buffer[CORE_EMU_B_PATCH], NULL,
                             (size_t)patches * emu->words[IGXGLSL_P_PATCH] );
            es.BindBuffer( 0x8892, c->buffer[CORE_EMU_B_PATCH] );
            levels = es.MapBufferRange( 0x8892, 0, (GLsizeiptr)patches * emu->words[IGXGLSL_P_PATCH] * 4, 1 );
            if (!levels) goto restore;
        }
        for (i = 0; i < patches; i++)
        {
            float outer[4], inner[2];

            if (levels)
            {
                memcpy( outer, levels + (size_t)i * emu->words[IGXGLSL_P_PATCH], sizeof(outer) );
                memcpy( inner, levels + (size_t)i * emu->words[IGXGLSL_P_PATCH] + 4, sizeof(inner) );
            }
            else
            {
                memcpy( outer, core->tess_outer, sizeof(outer) );
                memcpy( inner, core->tess_inner, sizeof(inner) );
            }
            core_tessellate( &mesh, outer, inner, emu->domain, emu->spacing, emu->ccw, emu->point_mode, i );
        }
        if (levels) es.UnmapBuffer( 0x8892 );
        if (mesh.failed) core_error( GL_OUT_OF_MEMORY );
        if (mesh.failed || !mesh.element_count) goto restore;
        k = emu->prog[IGXGLSL_P_EVALUATION] ? IGXGLSL_P_EVALUATION : IGXGLSL_P_FINAL;
        core_emu_use( emu, c, k, indexed, prims, records );
        if (emu->at[k].patch_vertices >= 0) es.Uniform1i( emu->at[k].patch_vertices, patch );
        if (emu->at[k].outer >= 0) es.Uniform4f( emu->at[k].outer, core->tess_outer[0], core->tess_outer[1],
                                                 core->tess_outer[2], core->tess_outer[3] );
        if (emu->at[k].inner >= 0)
        {
            float two[2] = { core->tess_inner[0], core->tess_inner[1] };
            es.Uniform2fv( emu->at[k].inner, 1, two );
        }
    }

    if (emu->tessellation && !emu->gs_input)
    {
        GLenum out = emu->point_mode ? GL_POINTS : emu->domain == 2 ? GL_LINES : GL_TRIANGLES;
        BOOL capturing = paused;
        float (*points)[4] = mesh.points;

        if (capturing)
        {
            if (!(points = malloc( (size_t)mesh.element_count * sizeof(*points) ))) goto restore;
            for (i = 0; i < (int)mesh.element_count; i++) memcpy( points[i], mesh.points[mesh.elements[i]], sizeof(*points) );
        }
        es.BindVertexArray( c->domain_vao );
        es.BindBuffer( 0x8892, c->buffer[CORE_EMU_B_DOMAIN] );
        es.BufferData( 0x8892, (GLsizeiptr)(capturing ? mesh.element_count : mesh.point_count) * sizeof(*points), points, 0x88E0 );
        es.EnableVertexAttribArray( 0 );
        es.VertexAttribPointer( 0, 4, GL_FLOAT, GL_FALSE, 0, NULL );
        if (!capturing)
        {
            es.BindBuffer( 0x8893, c->buffer[CORE_EMU_B_ELEMENTS] );
            es.BufferData( 0x8893, (GLsizeiptr)mesh.element_count * 4, mesh.elements, 0x88E0 );
        }
        else free( points );
        if (!discard) es.Disable( 0x8C89 );
        if (paused) { es.BindTransformFeedback( 0x8E22, prev_tfo ); es.ResumeTransformFeedback(); paused = FALSE; }
        if (capturing) es.DrawArrays( out, 0, mesh.element_count );
        else es.DrawElements( out, mesh.element_count, GL_UNSIGNED_INT, NULL );
        core_tf_count( out, mesh.element_count, 1 );
    }
    else
    {
        GLsizei primitives = prims * instances, expanded;
        int records = capture_count, per_prims = prims;
        BOOL gs_indexed = indexed;
        GLenum out = emu->gs_output == 2 ? GL_TRIANGLES : emu->gs_output == 1 ? GL_LINES : GL_POINTS;

        if (emu->tessellation)
        {
            int each = emu->point_mode ? 1 : emu->domain == 2 ? 2 : 3;
            if (emu->gs_input != (each == 1 ? 1 : each == 2 ? 2 : 4)) { core_error( GL_INVALID_OPERATION ); goto restore; }
            es.BindVertexArray( c->domain_vao );
            es.BindBuffer( 0x8892, c->buffer[CORE_EMU_B_DOMAIN] );
            es.BufferData( 0x8892, (GLsizeiptr)mesh.point_count * sizeof(*mesh.points), mesh.points, 0x88E0 );
            es.EnableVertexAttribArray( 0 );
            es.VertexAttribPointer( 0, 4, GL_FLOAT, GL_FALSE, 0, NULL );
            core_emu_capture( c, CORE_EMU_B_EVALUATION, emu->words[IGXGLSL_P_EVALUATION], 0, mesh.point_count, 1 );
            es.BindVertexArray( c->vao );
            core_emu_upload( c, CORE_EMU_DATA0, c->buffer[CORE_EMU_B_EVALUATION], NULL,
                             (size_t)mesh.point_count * emu->words[IGXGLSL_P_EVALUATION] );
            core_emu_upload( c, CORE_EMU_INDEX, 0, mesh.elements, mesh.element_count );
            primitives = per_prims = mesh.element_count / each;
            records = 0;
            gs_indexed = TRUE;
        }
        expanded = primitives * emu->invocations * emu->gs_vertices;
        es.BindVertexArray( c->vao );
        if (emu->replay)
        {
            int words = emu->words[IGXGLSL_P_GEOMETRY];
            const GLuint *record;
            GLuint *kept = NULL;
            GLsizei valid = 0;

            core_emu_use( emu, c, IGXGLSL_P_GEOMETRY, gs_indexed, per_prims, records );
            if (emu->at[IGXGLSL_P_GEOMETRY].stream >= 0) es.Uniform1i( emu->at[IGXGLSL_P_GEOMETRY].stream, 0 );
            core_emu_capture( c, CORE_EMU_B_GEOMETRY, words, 0, expanded, 1 );
            es.BindBuffer( 0x8892, c->buffer[CORE_EMU_B_GEOMETRY] );
            if ((record = es.MapBufferRange( 0x8892, 0, (GLsizeiptr)expanded * words * 4, 1 )))
            {
                if ((kept = malloc( (size_t)expanded * words * 4 )))
                    for (i = 0; i < expanded; i++)
                        if (record[(size_t)i * words + words - 4])
                            memcpy( kept + (size_t)valid++ * words, record + (size_t)i * words, words * 4 );
                es.UnmapBuffer( 0x8892 );
            }
            if (valid)
            {
                core_emu_upload( c, CORE_EMU_DATA0, 0, kept, (size_t)valid * words );
                core_emu_use( emu, c, IGXGLSL_P_FINAL, FALSE, 1, 0 );
            }
            free( kept );
            if (!valid) goto restore;
            expanded = valid;
        }
        else
        {
            core_emu_use( emu, c, IGXGLSL_P_FINAL, gs_indexed, per_prims, records );
            if (emu->at[IGXGLSL_P_FINAL].stream >= 0) es.Uniform1i( emu->at[IGXGLSL_P_FINAL].stream, 0 );
        }
        if (!discard) es.Disable( 0x8C89 );
        if (paused) { es.BindTransformFeedback( 0x8E22, prev_tfo ); es.ResumeTransformFeedback(); paused = FALSE; }
        if (emu->viewport)
        {
            GLint at = es.GetUniformLocation( emu->prog[IGXGLSL_P_FINAL], "igx_viewport_mask" );
            unsigned done = 0, mask;
            BOOL feeding = core->tf_active && !core->tf_paused, fed = FALSE;

            while ((mask = core_viewport_pass( &done )))
            {
                if (feeding && fed) es.PauseTransformFeedback();
                es.Uniform1ui( at, mask );
                es.DrawArrays( out, 0, expanded );
                if (feeding && fed) es.ResumeTransformFeedback();
                fed = TRUE;
            }
        }
        else es.DrawArrays( out, 0, expanded );
        core_tf_count( out, expanded, 1 );
    }

restore:
    if (paused) { es.UseProgram( p->name ); es.BindTransformFeedback( 0x8E22, prev_tfo ); es.ResumeTransformFeedback(); }
    else if (!core->tf_active || core->tf_paused) es.BindTransformFeedback( 0x8E22, prev_tfo );
    if (discard) es.Enable( 0x8C89 ); else es.Disable( 0x8C89 );
    es.BindBuffer( 0x8C8E, prev_tfb );
    if (!core->tf_active || core->tf_paused) es.UseProgram( p->name );
    es.BindVertexArray( prev_vao );
    es.BindBuffer( 0x8892, prev_array );
    core_tex_tight( FALSE, saved );
    for (k = 0; k < CORE_EMU_TEXTURES; k++)
    {
        es.ActiveTexture( 0x84C0 + c->unit - k );
        es.BindTexture( GL_TEXTURE_2D, prev_tex[k] );
        es.BindSampler( c->unit - k, prev_sampler[k] );
    }
    es.ActiveTexture( prev_active );
    es.BindBuffer( 0x88EC, prev_unpack );
free_lists:
    free( mesh.points );
    free( mesh.elements );
    free( draw );
    free( list );
}
