static unsigned int cf_texture_bit( GLenum cap )
{
    int t;
    for (t = 0; t < CF_TARGETS; t++) if (cf_targets[t] == cap) return 1u << t;
    return 0;
}

static BOOL cf_cap( struct compat *c, GLenum cap, BOOL **flag, unsigned int **mask, unsigned int *bit )
{
    struct cf_state *s = &c->s;
    struct cf_unit *u = &s->units[c->active_unit < CF_UNITS ? c->active_unit : 0];
    static BOOL ignored;

    *flag = NULL; *mask = NULL; *bit = 0;
    if ((*bit = cf_texture_bit( cap ))) { *mask = &u->enabled; return TRUE; }
    if (cap >= 0x0C60 && cap <= 0x0C63) { *mask = &u->gen_enabled; *bit = 1u << (cap - 0x0C60); return TRUE; }
    if (cap >= 0x4000 && cap < 0x4000 + CF_LIGHTS) { *mask = &s->lights_on; *bit = 1u << (cap - 0x4000); return TRUE; }
    if (cap >= 0x0D90 && cap <= 0x0D98) { *mask = &s->maps_on[0]; *bit = 1u << (cap - 0x0D90); return TRUE; }
    if (cap >= 0x0DB0 && cap <= 0x0DB8) { *mask = &s->maps_on[1]; *bit = 1u << (cap - 0x0DB0); return TRUE; }
    if (cap >= 0x3000 && cap < 0x3000 + CF_CLIPS) { *mask = &s->clips_on; *bit = 1u << (cap - 0x3000); return TRUE; }
    switch (cap)
    {
    case 0x0BC0: *flag = &s->alpha_test; return TRUE;
    case 0x0B50: *flag = &s->lighting; return TRUE;
    case 0x0B57: *flag = &s->color_material; return TRUE;
    case 0x0BA1: *flag = &s->normalize; return TRUE;
    case 0x803A: *flag = &s->rescale; return TRUE;
    case 0x0B60: *flag = &s->fog; return TRUE;
    case 0x8861: *flag = &s->point_sprite; return TRUE;
    case 0x0B24: *flag = &s->line_stipple; return TRUE;
    case 0x0D80: *flag = &s->auto_normal; return TRUE;
    case 0x0B42: *flag = &s->polygon_stipple; return TRUE;
    case 0x0BF2: *flag = &s->color_logic_op; return TRUE;
    case 0x8620: *flag = &s->vertex_program; return TRUE;
    case 0x8804: *flag = &s->fragment_program; return TRUE;
    case 0x8643: *flag = &s->two_side; return TRUE;
    case 0x0B10: case 0x8458: case 0x2A01: case 0x2A02: case 0x0BF1: ignored = FALSE; *flag = &ignored; return TRUE;
    default: return FALSE;
    }
}

static void cf_enable( GLenum cap, BOOL on )
{
    struct compat *c = ios_core->compat;
    unsigned int *mask, bit;
    BOOL *flag;

    if (c)
    {
        CF_LIST_I( c, on ? CFL_ENABLE : CFL_DISABLE, cap );
        if (cf_cap( c, cap, &flag, &mask, &bit ))
        {
            if (flag) *flag = on;
            else if (on) *mask |= bit;
            else *mask &= ~bit;
            CF_DIRTY( c );
            if (cap != 0x0BF2) return;
        }
    }
    if (on) core_glEnable( cap ); else core_glDisable( cap );
}
static void cf_glEnable( GLenum cap ) { cf_enable( cap, TRUE ); }
static void cf_glDisable( GLenum cap ) { cf_enable( cap, FALSE ); }
static GLboolean cf_glIsEnabled( GLenum cap )
{
    struct compat *c = ios_core->compat;
    unsigned int *mask, bit;
    BOOL *flag;
    struct cf_vao *v;

    if (c)
    {
        if (cf_cap( c, cap, &flag, &mask, &bit )) return flag ? *flag : !!(*mask & bit);
        if (cf_client_slot( c, cap ) >= 0 && (v = cf_vao_get( c, c->vao ))) return v->a[cf_client_slot( c, cap )].enabled;
    }
    return core_glIsEnabled( cap );
}

static int cf_param_count( GLenum pname )
{
    switch (pname)
    {
    case 0x1200: case 0x1201: case 0x1202: case 0x1600: case 0x1602: case 0x1203: case 0x0B53: case 0x0B66: case 0x2201: case 0x8129: return 4;
    case 0x1204: return 3;
    case 0x1603: return 3;
    default: return 1;
    }
}
static BOOL cf_param_is_color( GLenum pname )
{
    return pname == 0x1200 || pname == 0x1201 || pname == 0x1202 || pname == 0x1600 || pname == 0x1602 || pname == 0x0B53 ||
           pname == 0x0B66 || pname == 0x2201;
}

static void cf_material( GLenum face, GLenum pname, const float *v )
{
    struct cf_matop op = { 0, face, pname, {0} };
    CF_CHECK();
    if (face != 0x0404 && face != 0x0405 && face != 0x0408) { core_error( GL_INVALID_ENUM ); return; }
    memcpy( op.v, v, cf_param_count( pname ) * sizeof(float) );
    if (c->in_begin)
    {
        if (c->matop_count == c->matop_capacity)
        {
            int capacity = c->matop_capacity ? c->matop_capacity * 2 : 16;
            struct cf_matop *ops = realloc( c->matops, capacity * sizeof(*ops) );
            if (!ops) { core_error( GL_OUT_OF_MEMORY ); return; }
            c->matops = ops;
            c->matop_capacity = capacity;
        }
        op.at = c->imm_count;
        c->matops[c->matop_count++] = op;
        return;
    }
    CF_LIST_IF( c, CFL_MATERIAL, 4, op.v, face, pname );
    cf_material_apply( c, &op );
}

static void cf_material_apply( struct compat *c, const struct cf_matop *op )
{
    GLenum face = op->face, pname = op->pname;
    const float *v = op->v;
    int i;
    for (i = 0; i < 2; i++)
    {
        struct cf_material *m = &c->s.material[i];
        if ((!i && face == 0x0405) || (i && face == 0x0404)) continue;
        switch (pname)
        {
        case 0x1200: memcpy( m->ambient, v, 16 ); break;
        case 0x1201: memcpy( m->diffuse, v, 16 ); break;
        case 0x1602: memcpy( m->ambient, v, 16 ); memcpy( m->diffuse, v, 16 ); break;
        case 0x1202: memcpy( m->specular, v, 16 ); break;
        case 0x1600: memcpy( m->emission, v, 16 ); break;
        case 0x1601: m->shininess = v[0]; break;
        case 0x1603: break;
        default: core_error( GL_INVALID_ENUM ); return;
        }
    }
    CF_DIRTY( c );
}

static void cf_light( GLenum light, GLenum pname, const float *v )
{
    struct cf_light *l;
    const float *mv;
    CF_CHECK();
    CF_LIST_IF( c, CFL_LIGHT, 4, v, light, pname );
    if (light < 0x4000 || light >= 0x4000 + CF_LIGHTS) { core_error( GL_INVALID_ENUM ); return; }
    l = &c->s.lights[light - 0x4000];
    mv = CF_TOP( &c->modelview );
    switch (pname)
    {
    case 0x1200: memcpy( l->ambient, v, 16 ); break;
    case 0x1201: memcpy( l->diffuse, v, 16 ); break;
    case 0x1202: memcpy( l->specular, v, 16 ); break;
    case 0x1203: cf_mat_vec( l->position, mv, v ); break;
    case 0x1204:
    {
        float d[4] = { v[0], v[1], v[2], 0 };
        cf_mat_vec( l->spot_dir, mv, d );
        break;
    }
    case 0x1205: l->spot_exp = v[0]; break;
    case 0x1206: l->spot_cutoff = v[0]; break;
    case 0x1207: case 0x1208: case 0x1209: l->att[pname - 0x1207] = v[0]; break;
    default: core_error( GL_INVALID_ENUM ); return;
    }
    CF_DIRTY( c );
}

static void cf_light_model( GLenum pname, const float *v )
{
    CF_CHECK();
    CF_LIST_IF( c, CFL_LIGHT_MODEL, 4, v, pname );
    switch (pname)
    {
    case 0x0B53: memcpy( c->s.model_ambient, v, 16 ); break;
    case 0x0B51: c->s.local_viewer = v[0] != 0; break;
    case 0x0B52: c->s.two_side = v[0] != 0; break;
    case 0x81F8: c->s.separate_specular = v[0] == (float)0x81FA; break;
    default: core_error( GL_INVALID_ENUM ); return;
    }
    CF_DIRTY( c );
}

static void cf_fog( GLenum pname, const float *v )
{
    CF_CHECK();
    CF_LIST_IF( c, CFL_FOG, 4, v, pname );
    switch (pname)
    {
    case 0x0B65: c->s.fog_mode = (GLenum)v[0]; break;
    case 0x0B62: c->s.fog_density = v[0]; break;
    case 0x0B63: c->s.fog_start = v[0]; break;
    case 0x0B64: c->s.fog_end = v[0]; break;
    case 0x0B66: memcpy( c->s.fog_color, v, 16 ); break;
    case 0x0B61: break;
    case 0x8450: c->s.fog_coord_src = (GLenum)v[0]; break;
    default: core_error( GL_INVALID_ENUM ); return;
    }
    CF_DIRTY( c );
}

static void cf_tex_env( GLenum target, GLenum pname, const float *v )
{
    struct cf_unit *u;
    struct cf_env *e;
    CF_CHECK();
    CF_LIST_IF( c, CFL_TEX_ENV, 4, v, target, pname );
    if (c->active_unit >= CF_UNITS) return;
    u = &c->s.units[c->active_unit];
    e = &u->env;
    CF_DIRTY( c );
    if (target == 0x8861 ) { u->coord_replace = v[0] != 0; return; }
    if (target == 0x8500 ) { e->lod_bias = v[0]; return; }
    switch (pname)
    {
    case 0x2200: e->mode = (GLenum)v[0]; break;
    case 0x2201: memcpy( e->color, v, 16 ); break;
    case 0x8571: e->combine[0] = (GLenum)v[0]; break;
    case 0x8572: e->combine[1] = (GLenum)v[0]; break;
    case 0x8580: case 0x8581: case 0x8582: e->src[0][pname - 0x8580] = (GLenum)v[0]; break;
    case 0x8588: case 0x8589: case 0x858A: e->src[1][pname - 0x8588] = (GLenum)v[0]; break;
    case 0x8590: case 0x8591: case 0x8592: e->op[0][pname - 0x8590] = (GLenum)v[0]; break;
    case 0x8598: case 0x8599: case 0x859A: e->op[1][pname - 0x8598] = (GLenum)v[0]; break;
    case 0x8573: e->scale[0] = v[0]; break;
    case 0x0D1C: e->scale[1] = v[0]; break;
    default: core_error( GL_INVALID_ENUM ); break;
    }
}

static void cf_tex_gen( GLenum coord, GLenum pname, const float *v )
{
    struct cf_gen *g;
    float inv[16];
    int j, i;
    CF_CHECK();
    CF_LIST_IF( c, CFL_TEX_GEN, 4, v, coord, pname );
    if (coord < 0x2000 || coord > 0x2003) { core_error( GL_INVALID_ENUM ); return; }
    if (c->active_unit >= CF_UNITS) return;
    g = &c->s.units[c->active_unit].gen;
    j = coord - 0x2000;
    switch (pname)
    {
    case 0x2500: g->mode[j] = (GLenum)v[0]; break;
    case 0x2501: memcpy( g->object[j], v, 16 ); break;
    case 0x2502:
        cf_mat_inverse( inv, CF_TOP( &c->modelview ) );
        for (i = 0; i < 4; i++) g->eye[j][i] = v[0] * inv[i * 4] + v[1] * inv[i * 4 + 1] + v[2] * inv[i * 4 + 2] + v[3] * inv[i * 4 + 3];
        break;
    default: core_error( GL_INVALID_ENUM ); return;
    }
    CF_DIRTY( c );
}

static void cf_glColorMaterial( GLenum face, GLenum mode )
{
    CF_CHECK();
    CF_LIST_I( c, CFL_COLOR_MATERIAL, face, mode );
    c->s.cm_face = face;
    c->s.cm_mode = mode;
    CF_DIRTY( c );
}

static void cf_glShadeModel( GLenum mode )
{
    CF_CHECK();
    CF_LIST_I( c, CFL_SHADE_MODEL, mode );
    if (mode != 0x1D00 && mode != 0x1D01) { core_error( GL_INVALID_ENUM ); return; }
    c->s.shade_model = mode;
}

static void cf_glAlphaFunc( GLenum func, GLfloat ref )
{
    float r = ref < 0 ? 0 : ref > 1 ? 1 : ref;
    CF_CHECK();
    CF_LIST_IF( c, CFL_ALPHA_FUNC, 1, &r, func );
    if (func < 0x0200 || func > 0x0207) { core_error( GL_INVALID_ENUM ); return; }
    c->s.alpha_func = func;
    c->s.alpha_ref = r;
    CF_DIRTY( c );
}

static void cf_clip_plane( GLenum plane, const float *eq )
{
    float inv[16];
    int i;
    CF_CHECK();
    CF_LIST_IF( c, CFL_CLIP_PLANE, 4, eq, plane );
    if (plane < 0x3000 || plane >= 0x3000 + CF_CLIPS) { core_error( GL_INVALID_ENUM ); return; }
    cf_mat_inverse( inv, CF_TOP( &c->modelview ) );
    for (i = 0; i < 4; i++)
        c->s.clip[plane - 0x3000][i] = eq[0] * inv[i * 4] + eq[1] * inv[i * 4 + 1] + eq[2] * inv[i * 4 + 2] + eq[3] * inv[i * 4 + 3];
    CF_DIRTY( c );
}
static void cf_glClipPlane( GLenum plane, const GLdouble *eq )
{
    float f[4] = { (float)eq[0], (float)eq[1], (float)eq[2], (float)eq[3] };
    cf_clip_plane( plane, f );
}

static void cf_glPointParameterfv( GLenum pname, const GLfloat *v )
{
    struct compat *c = ios_core->compat;
    if (!c) return;
    if (pname == 0x8126) c->s.point_min = v[0];
    else if (pname == 0x8127) c->s.point_max = v[0];
    else if (pname == 0x8129) memcpy( c->s.point_att, v, 12 );
    CF_DIRTY( c );
}
static void cf_glPointParameterf( GLenum pname, GLfloat v ) { GLfloat f[3] = { v, 0, 0 }; if (pname != 0x8129) cf_glPointParameterfv( pname, f ); }
static void cf_glPointParameteri( GLenum pname, GLint v ) { cf_glPointParameterf( pname, (GLfloat)v ); }
static void cf_glPointParameteriv( GLenum pname, const GLint *v )
{
    GLfloat f[3] = { (GLfloat)v[0], 0, 0 };
    if (pname == 0x8129) { f[1] = (GLfloat)v[1]; f[2] = (GLfloat)v[2]; }
    cf_glPointParameterfv( pname, f );
}

static void cf_glPointSize( GLfloat size )
{
    struct compat *c = ios_core->compat;
    if (!c) { core_glPointSize( size ); return; }
    CF_LIST_IF( c, CFL_POINT_SIZE, 1, &size, 0 );
    if (size <= 0) { core_error( GL_INVALID_VALUE ); return; }
    core_glPointSize( size );
    c->s.point_size = size;
    CF_DIRTY( c );
}

static void cf_glLogicOp( GLenum op )
{
    struct compat *c = ios_core->compat;
    if (c)
    {
        CF_LIST_I( c, CFL_LOGIC_OP, op );
        if (op < 0x1500 || op > 0x150F) { core_error( GL_INVALID_ENUM ); return; }
        c->s.logic_op = op;
    }
    core_glLogicOp( op );
}

#define CF_RECORDED_I(name, op, params, args, ...) \
    static void cf_##name params { struct compat *c = ios_core->compat; if (c) CF_LIST_I( c, op, __VA_ARGS__ ); cfes_##name##_ args; }
#define cfes_glBlendFunc_( s, d ) cfes_BlendFuncSeparate( s, d, s, d )
#define cfes_glBlendFuncSeparate_ cfes_BlendFuncSeparate
#define cfes_glDepthFunc_ cfes_DepthFunc
#define cfes_glDepthMask_ cfes_DepthMask
#define cfes_glCullFace_ cfes_CullFace
#define cfes_glFrontFace_ cfes_FrontFace
#define cfes_glColorMask_ cfes_ColorMask
#define cfes_glStencilFunc_ cfes_StencilFunc
#define cfes_glStencilOp_ cfes_StencilOp
#define cfes_glStencilMask_ cfes_StencilMask
#define cfes_glViewport_ core_glViewport
#define cfes_glScissor_ core_glScissor
CF_RECORDED_I( glBlendFunc, CFL_BLEND_FUNC, (GLenum s, GLenum d), (s, d), s, d )
CF_RECORDED_I( glBlendFuncSeparate, CFL_BLEND_SEPARATE, (GLenum a, GLenum b, GLenum d, GLenum e), (a, b, d, e), a, b, d, e )
CF_RECORDED_I( glDepthFunc, CFL_DEPTH_FUNC, (GLenum f), (f), f )
CF_RECORDED_I( glDepthMask, CFL_DEPTH_MASK, (GLboolean f), (f), f )
CF_RECORDED_I( glCullFace, CFL_CULL_FACE, (GLenum f), (f), f )
CF_RECORDED_I( glFrontFace, CFL_FRONT_FACE, (GLenum f), (f), f )
CF_RECORDED_I( glColorMask, CFL_COLOR_MASK, (GLboolean r, GLboolean g, GLboolean b, GLboolean a), (r, g, b, a), r, g, b, a )
CF_RECORDED_I( glStencilFunc, CFL_STENCIL_FUNC, (GLenum f, GLint r, GLuint m), (f, r, m), f, r, m )
CF_RECORDED_I( glStencilOp, CFL_STENCIL_OP, (GLenum a, GLenum b, GLenum d), (a, b, d), a, b, d )
CF_RECORDED_I( glStencilMask, CFL_STENCIL_MASK, (GLuint m), (m), m )
CF_RECORDED_I( glViewport, CFL_VIEWPORT, (GLint x, GLint y, GLsizei w, GLsizei h), (x, y, w, h), x, y, w, h )
CF_RECORDED_I( glScissor, CFL_SCISSOR, (GLint x, GLint y, GLsizei w, GLsizei h), (x, y, w, h), x, y, w, h )

static void cf_glLineWidth( GLfloat width )
{
    struct compat *c = ios_core->compat;
    if (c) CF_LIST_IF( c, CFL_LINE_WIDTH, 1, &width, 0 );
    cfes_LineWidth( width );
}
static void cf_glPolygonOffset( GLfloat factor, GLfloat units )
{
    struct compat *c = ios_core->compat;
    float f[2] = { factor, units };
    if (c) CF_LIST_IF( c, CFL_POLYGON_OFFSET, 2, f, 0 );
    cfes_PolygonOffset( factor, units );
}
static void cf_glClearColor( GLfloat r, GLfloat g, GLfloat b, GLfloat a )
{
    struct compat *c = ios_core->compat;
    float f[4] = { r, g, b, a };
    if (c) CF_LIST_IF( c, CFL_CLEAR_COLOR, 4, f, 0 );
    cfes_ClearColor( r, g, b, a );
}
static void cf_glClear( GLbitfield mask )
{
    struct compat *c = ios_core->compat;
    if (c)
    {
        CF_LIST_I( c, CFL_CLEAR, mask );
        if (c->render_mode != 0x1C00) return;
        if ((mask & 0x0200 ) && !ios_core->discard) cf_clear_accum( c );
        mask &= ~0x0200;
    }
    core_glClear( mask );
}
static void cf_glPolygonMode( GLenum face, GLenum mode )
{
    struct compat *c = ios_core->compat;
    if (!c) { core_glPolygonMode( face, mode ); return; }
    CF_LIST_I( c, CFL_POLYGON_MODE, face, mode );
    if (face != 0x0405) c->s.polygon_mode = mode;
    if (face == 0x0405 ) return;
    core_glPolygonMode( GL_FRONT_AND_BACK_, mode );
}
static void cf_glDrawBuffer( GLenum buf )
{
    struct compat *c = ios_core->compat;
    if (c) CF_LIST_I( c, CFL_DRAW_BUFFER, buf );
    core_glDrawBuffer( buf );
}

static void cf_glActiveTexture( GLenum texture )
{
    struct compat *c = ios_core->compat;
    if (c)
    {
        CF_LIST_I( c, CFL_ACTIVE_TEXTURE, texture );
        if (texture >= 0x84C0 && texture < 0x84C0 + 32) c->active_unit = texture - 0x84C0;
    }
    cfes_ActiveTexture( texture );
}

static void cf_glUseProgram( GLuint program )
{
    struct compat *c = ios_core->compat;
    if (c)
    {
        CF_LIST_I( c, CFL_USE_PROGRAM, program );
        c->program = program;
    }
    core_glUseProgram( program );
}

static const char cf_default_vs[] =
    "#version 300 es\nprecision highp float;\nlayout(location=0) in vec4 igx_Vertex;\nlayout(location=3) in vec4 igx_Color;\n"
    "layout(location=4) in vec4 igx_SecondaryColor;\nlayout(location=8) in vec4 igx_MultiTexCoord0;\n"
    "layout(location=9) in vec4 igx_MultiTexCoord1;\nuniform mat4 igx_ModelViewProjectionMatrix, igx_ModelViewMatrix, igx_TextureMatrix[8];\n"
    "out vec4 igx_FrontColor;\nout vec4 igx_FrontSecondaryColor;\nout vec4 igx_TexCoord[8];\nout float igx_FogFragCoord;\n"
    "void main()\n{\n  gl_Position = igx_ModelViewProjectionMatrix * igx_Vertex;\n  igx_FrontColor = igx_Color;\n"
    "  igx_FrontSecondaryColor = igx_SecondaryColor;\n  for (int i = 2; i < 8; i++) igx_TexCoord[i] = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "  igx_TexCoord[0] = igx_TextureMatrix[0] * igx_MultiTexCoord0;\n  igx_TexCoord[1] = igx_TextureMatrix[1] * igx_MultiTexCoord1;\n"
    "  igx_FogFragCoord = abs((igx_ModelViewMatrix * igx_Vertex).z);\n}\n";
static const char cf_default_fs[] =
    "#version 300 es\nprecision highp float;\nin vec4 igx_FrontColor;\nin vec4 igx_TexCoord[8];\nuniform sampler2D igx_Sampler0;\n"
    "uniform int igx_AlphaFunc;\nuniform float igx_AlphaRef;\nout vec4 igx_FragColor;\n"
    "void main()\n{\n  vec4 color = igx_FrontColor * textureProj(igx_Sampler0, igx_TexCoord[0].stq);\n"
    "  if (igx_AlphaFunc != 0) {\n    float a = color.a, r = igx_AlphaRef;\n"
    "    bool pass = igx_AlphaFunc == 2 ? a < r : igx_AlphaFunc == 3 ? a == r : igx_AlphaFunc == 4 ? a <= r :\n"
    "                igx_AlphaFunc == 5 ? a > r : igx_AlphaFunc == 6 ? a != r : igx_AlphaFunc == 7 ? a >= r : igx_AlphaFunc == 8;\n"
    "    if (!pass) discard;\n  }\n  igx_FragColor = color;\n}\n";

static void cf_glLinkProgram( GLuint program )
{
    struct compat *c = ios_core->compat;
    GLuint shaders[8], added = 0;
    GLsizei count = 0, i;
    BOOL vs = FALSE, fs = FALSE;
    GLint type;

    if (!c) { core_glLinkProgram( program ); return; }
    cf_prog_forget( c, program );
    es.GetAttachedShaders( program, ARRAY_SIZE(shaders), &count, shaders );
    for (i = 0; i < count; i++)
    {
        es.GetShaderiv( shaders[i], 0x8B4F , &type );
        if (type == 0x8B31) vs = TRUE;
        else fs = TRUE;
    }
    if (vs != fs)
    {
        GLuint *cached = vs ? &c->default_fs : &c->default_vs;
        if (!*cached) *cached = cf_compile( vs ? 0x8B30 : 0x8B31, vs ? cf_default_fs : cf_default_vs );
        cfes_AttachShader( program, added = *cached );
    }
    core_glLinkProgram( program );
    if (added) cfes_DetachShader( program, added );
    CF_DIRTY( c );
}

static void cf_glDeleteProgram( GLuint program )
{
    struct compat *c = ios_core->compat;
    if (c) cf_prog_forget( c, program );
    core_glDeleteProgram( program );
}

static void cf_glBindVertexArray( GLuint array )
{
    struct compat *c = ios_core->compat;
    if (c) c->vao = array;
    cfes_BindVertexArray( array );
}
static void cf_glDeleteVertexArrays( GLsizei n, const GLuint *arrays )
{
    struct compat *c = ios_core->compat;
    GLsizei i;
    cfes_DeleteVertexArrays( n, arrays );
    for (i = 0; c && i < n; i++)
    {
        struct cf_vao **at, *v;
        if (!arrays[i]) continue;
        if (c->vao == arrays[i]) c->vao = 0;
        for (at = &c->vaos; (v = *at); at = &v->next)
            if (v->name == arrays[i]) { *at = v->next; free( v ); break; }
    }
}

static struct core_texture *cf_texture_record( GLuint name )
{
    struct ios_core_share *share = ios_core->share;
    struct core_texture *t;
    pthread_mutex_lock( &share->lock );
    for (t = share->textures[name % CORE_TEXTURE_BUCKETS]; t; t = t->next) if (t->name == name) break;
    pthread_mutex_unlock( &share->lock );
    return t;
}
static GLint cf_texture_internal( GLuint name )
{
    struct core_texture *t = name ? cf_texture_record( name ) : NULL;
    return t ? t->compat_internal : 0;
}

static int cf_target_index( GLenum target )
{
    int t;
    for (t = 0; t < CF_TARGETS; t++) if (cf_targets[t] == target) return t;
    if (target >= 0x8515 && target <= 0x851A) return CF_TCUBE;
    return -1;
}
static struct core_texture *cf_bound_record( struct compat *c, GLenum target )
{
    int t = cf_target_index( target );
    if (t < 0 || c->active_unit >= CF_UNITS) return NULL;
    if (!c->bound[c->active_unit][t]) return t == CF_T2D || t == CF_T3D || t == CF_TCUBE ? &c->own[t] : NULL;
    return cf_texture_record( c->bound[c->active_unit][t] );
}

static void cf_glBindTexture( GLenum target, GLuint texture )
{
    struct compat *c = ios_core->compat;
    int t;
    if (c)
    {
        CF_LIST_I( c, CFL_BIND_TEXTURE, target, texture );
        if ((t = cf_target_index( target )) >= 0 && c->active_unit < CF_UNITS) c->bound[c->active_unit][t] = texture;
        CF_DIRTY( c );
    }
    core_glBindTexture( target, texture );
}
static void cf_glDeleteTextures( GLsizei n, const GLuint *textures )
{
    struct compat *c = ios_core->compat;
    GLsizei i;
    int u, t;
    for (i = 0; c && i < n; i++)
        for (u = 0; u < CF_UNITS; u++)
            for (t = 0; t < CF_TARGETS; t++) if (c->bound[u][t] == textures[i]) c->bound[u][t] = 0;
    core_glDeleteTextures( n, textures );
}

static void cf_depth_mode( struct core_texture *t, GLenum target )
{
    static const GLint swizzles[4][4] = { { 0x1903, 0x1903, 0x1903, 1 }, { 0x1903, 0x1903, 0x1903, 0x1903 }, { 0, 0, 0, 0x1903 }, { 0x1903, 0, 0, 1 } };
    const struct core_tex_format *f = t ? core_tex_upload_format( core_tex_internal( t->compat_internal, GL_UNSIGNED_BYTE ) ) : NULL;
    int mode, i;

    if (!f || (f->format != 0x1902 && f->format != 0x84F9)) return;
    mode = t->compat_depth_mode == 0x8049 ? 1 : t->compat_depth_mode == 0x1906 ? 2 : t->compat_depth_mode == 0x1903 ? 3 : 0;
    if (target >= 0x8515 && target <= 0x851A) target = 0x8513;
    for (i = 0; i < 4; i++) es.TexParameteri( target == 0x84F5 || target == GL_TEXTURE_1D_ ? GL_TEXTURE_2D : target, 0x8E42 + i, swizzles[mode][i] );
}

static void cf_tex_parameter( GLenum target, GLenum pname, GLint value )
{
    struct compat *c = ios_core->compat;
    struct core_texture *t;
    if (c)
    {
        if (pname == 0x8191 )
        {
            if ((t = cf_bound_record( c, target ))) t->compat_mipmap = !!value;
            return;
        }
        if (pname == 0x8066 || pname == 0x1004 ) return;
        if (pname == 0x884B )
        {
            if (value != 0x1909 && value != 0x8049 && value != 0x1906 && value != 0x1903) { core_error( GL_INVALID_ENUM ); return; }
            if ((t = cf_bound_record( c, target ))) { t->compat_depth_mode = value; cf_depth_mode( t, target ); }
            return;
        }
        if ((pname == 0x2802 || pname == 0x2803 || pname == 0x8072) && value == 0x2900 ) value = GL_CLAMP_TO_EDGE;
    }
    core_glTexParameteri( target, pname, value );
}
static void cf_glTexParameteri( GLenum target, GLenum pname, GLint value )
{
    struct compat *c = ios_core->compat;
    if (c) CF_LIST_I( c, CFL_TEX_PARAMETER, target, pname, value );
    cf_tex_parameter( target, pname, value );
}
static void cf_glTexParameterf( GLenum target, GLenum pname, GLfloat value )
{
    struct compat *c = ios_core->compat;
    if (c && (pname == 0x8191 || pname == 0x2800 || pname == 0x2801 || pname == 0x2802 || pname == 0x2803 || pname == 0x8072))
        cf_glTexParameteri( target, pname, (GLint)value );
    else if (c && pname == 0x884B) cf_glTexParameteri( target, pname, (GLint)value );
    else if (!c || pname != 0x8066) core_glTexParameterf( target, pname, value );
}
static void cf_glTexParameteriv( GLenum target, GLenum pname, const GLint *v )
{
    struct compat *c = ios_core->compat;
    if (!c || pname == 0x1004) { if (!c) core_glTexParameteriv( target, pname, v ); else core_glTexParameteriv( target, pname, v ); }
    else cf_glTexParameteri( target, pname, v[0] );
}
static void cf_glTexParameterfv( GLenum target, GLenum pname, const GLfloat *v )
{
    struct compat *c = ios_core->compat;
    if (!c || pname == 0x1004) core_glTexParameterfv( target, pname, v );
    else cf_glTexParameterf( target, pname, v[0] );
}

static int cf_legacy_format( GLint internal, GLenum *stored )
{
    static const struct { unsigned short internal, kind, stored; } formats[] =
    {
        { 0x1906 , 1, 0x8058 }, { 0x803B , 1, 0x8058 }, { 0x803C , 1, 0x8058 }, { 0x84E9 , 1, 0x8058 },
        { 0x803D , 1, 0x805B }, { 0x803E , 1, 0x805B }, { 0x8816 , 1, 0x8814 }, { 0x881C , 1, 0x881A },
        { 1, 2, 0x8058 }, { 0x1909 , 2, 0x8058 }, { 0x803F , 2, 0x8058 }, { 0x8040 , 2, 0x8058 },
        { 0x84EA , 2, 0x8058 }, { 0x8041 , 2, 0x805B }, { 0x8042 , 2, 0x805B },
        { 0x8818 , 2, 0x8814 }, { 0x881E , 2, 0x881A },
        { 0x8C46 , 2, 0x8C43 }, { 0x8C47 , 2, 0x8C43 }, { 0x8C4A , 2, 0x8C43 },
        { 2, 3, 0x8058 }, { 0x190A , 3, 0x8058 }, { 0x8043 , 3, 0x8058 }, { 0x8044 , 3, 0x8058 },
        { 0x8045 , 3, 0x8058 }, { 0x84EB , 3, 0x8058 }, { 0x8046 , 3, 0x805B },
        { 0x8047 , 3, 0x805B }, { 0x8048 , 3, 0x805B }, { 0x8819 , 3, 0x8814 },
        { 0x881F , 3, 0x881A }, { 0x8C44 , 3, 0x8C43 }, { 0x8C45 , 3, 0x8C43 },
        { 0x8C4B , 3, 0x8C43 },
        { 0x8049 , 4, 0x8058 }, { 0x804A , 4, 0x8058 }, { 0x804B , 4, 0x8058 }, { 0x84EC , 4, 0x8058 },
        { 0x804C , 4, 0x805B }, { 0x804D , 4, 0x805B }, { 0x8817 , 4, 0x8814 }, { 0x881D , 4, 0x881A },
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(formats); i++) if (formats[i].internal == internal)
    {
        if (stored) *stored = formats[i].stored;
        return formats[i].kind;
    }
    return 0;
}

static void *cf_to_rgba8( GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels )
{
    void *data;
    ios_core->upload_legacy = CORE_TEX_COPY;
    data = core_tex_convert( 0x8058, &format, &type, width, height, 0, pixels );
    ios_core->upload_legacy = 0;
    return data;
}

static void cf_upload_rgba8( GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, const void *data, BOOL sub )
{
    GLint saved[7];
    core_tex_converted( TRUE, saved );
    if (sub) es.TexSubImage2D( target, level, x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, data );
    else es.TexImage2D( target, level, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data );
    core_tex_converted( FALSE, saved );
}

static void cf_clear_level( GLenum target, GLint level, int kind, GLenum stored, GLsizei width, GLsizei height, GLsizei depth )
{
    void *data = kind == 2 && width > 0 && height > 0 ? calloc( (size_t)width * height, depth ? depth : 1 ) : NULL;
    GLint saved[7];

    core_tex_converted( TRUE, saved );
    ios_core->upload_legacy = kind;
    if (depth) core_glTexImage3D( target, level, stored, width, height, depth, 0, data ? 0x1909 : GL_RGBA, GL_UNSIGNED_BYTE, data );
    else core_glTexImage2D( target, level, stored, width, height, 0, data ? 0x1909 : GL_RGBA, GL_UNSIGNED_BYTE, data );
    ios_core->upload_legacy = 0;
    core_tex_converted( FALSE, saved );
    free( data );
}

static BOOL cf_unpack_buffer(void)
{
    GLint buffer = 0;
    es.GetIntegerv( 0x88EF , &buffer );
    return buffer != 0;
}

static void cf_after_upload( struct core_texture *t, GLenum target, GLint level )
{
    if (t && t->compat_mipmap && !level) core_glGenerateMipmap( target == 0x84F5 ? GL_TEXTURE_2D : target );
}

static void cf_glTexImage2D( GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height, GLint border,
                             GLenum format, GLenum type, const void *pixels )
{
    struct compat *c = ios_core->compat;
    struct core_texture *t = c ? cf_bound_record( c, target ) : NULL;
    GLenum stored;
    int kind;

    CORE_RECT( cf_glTexImage2D( target, level, internal, width, height, border, format, type, pixels ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    if (!c) { core_glTexImage2D( target, level, internal, width, height, border, format, type, pixels ); return; }
    if (target == 0x8064 || target == 0x8063)
    {
        GLint limit = 0;
        es.GetIntegerv( 0x0D33, &limit );
        c->proxy[0] = c->proxy[1] = c->proxy[2] = 0;
        if (width <= limit && height <= limit && width >= 0 && height >= 0)
        {
            c->proxy[0] = width; c->proxy[1] = height; c->proxy[2] = internal;
        }
        return;
    }
    if (t && !level) { t->compat_internal = internal; CF_DIRTY( c ); }
    if (internal == 3) internal = 0x1907;
    else if (internal == 4) internal = 0x1908;
    if ((kind = cf_legacy_format( internal, &stored )))
    {
        if (!pixels && !cf_unpack_buffer()) cf_clear_level( target, level, kind, stored, width, height, 0 );
        else
        {
            ios_core->upload_legacy = kind;
            core_glTexImage2D( target, level, stored, width, height, 0, format, type, pixels );
            ios_core->upload_legacy = 0;
        }
    }
    else core_glTexImage2D( target, level, internal, width, height, 0, format, type, pixels );
    if (!level) cf_depth_mode( t, target );
    cf_after_upload( t, target, level );
}

static void cf_glTexSubImage2D( GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format,
                                GLenum type, const void *pixels )
{
    struct compat *c = ios_core->compat;
    struct core_texture *t = c ? cf_bound_record( c, target ) : NULL;

    CORE_RECT( cf_glTexSubImage2D( target, level, x, y, width, height, format, type, pixels ) )
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    ios_core->upload_legacy = t ? cf_legacy_format( t->compat_internal, NULL ) : 0;
    core_glTexSubImage2D( target, level, x, y, width, height, format, type, pixels );
    ios_core->upload_legacy = 0;
    cf_after_upload( t, target, level );
}

static void cf_glTexSubImage1D( GLenum target, GLint level, GLint x, GLsizei width, GLenum format, GLenum type, const void *pixels )
{
    if (!ios_core->compat) { core_glTexSubImage1D( target, level, x, width, format, type, pixels ); return; }
    if (target != GL_TEXTURE_1D_) { core_error( GL_INVALID_ENUM ); return; }
    cf_glTexSubImage2D( target, level, x, 0, width, 1, format, type, pixels );
}

static void cf_glCopyTexSubImage2D( GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height )
{
    struct compat *c = ios_core->compat;
    struct core_texture *t = c ? cf_bound_record( c, target ) : NULL;
    int kind = t ? cf_legacy_format( t->compat_internal, NULL ) : 0;

    if (kind)
    {
        ios_core->upload_legacy = kind;
        core_copy_pixels( target == 0x84F5 ? GL_TEXTURE_2D : target, level, xoffset, yoffset, x, y, width, height );
        ios_core->upload_legacy = 0;
    }
    else core_glCopyTexSubImage2D( target, level, xoffset, yoffset, x, y, width, height );
    cf_after_upload( t, target, level );
}

static void cf_glCopyTexImage2D( GLenum target, GLint level, GLenum internal, GLint x, GLint y, GLsizei width, GLsizei height, GLint border )
{
    struct compat *c = ios_core->compat;
    struct core_texture *t = c ? cf_bound_record( c, target ) : NULL;

    if (t && !level) { t->compat_internal = internal; CF_DIRTY( c ); }
    if (!c || !cf_legacy_format( internal, NULL ))
    {
        core_glCopyTexImage2D( target, level, internal, x, y, width, height, border );
        if (!level) cf_depth_mode( t, target );
        cf_after_upload( t, target, level );
        return;
    }
    cf_glTexImage2D( target, level, internal, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL );
    cf_glCopyTexSubImage2D( target, level, 0, 0, x, y, width, height );
}

static void cf_glGetTexImage( GLenum target, GLint level, GLenum format, GLenum type, void *pixels )
{
    struct compat *c = ios_core->compat;
    struct core_texture *t = c ? cf_bound_record( c, target ) : NULL;

    ios_core->pack_legacy = t ? cf_legacy_format( t->compat_internal, NULL ) : 0;
    core_glGetTexImage( target, level, format, type, pixels );
    ios_core->pack_legacy = 0;
}

static void cf_glGetTexLevelParameteriv( GLenum target, GLint level, GLenum pname, GLint *params )
{
    struct compat *c = ios_core->compat;
    if (c && (target == 0x8064 || target == 0x8063))
    {
        *params = pname == 0x1000 ? c->proxy[0] : pname == 0x1001 ? c->proxy[1] : pname == 0x1003 ? c->proxy[2] : 0;
        return;
    }
    core_glGetTexLevelParameteriv( target == 0x84F5 ? GL_TEXTURE_2D : target, level, pname, params );
}
static void cf_glTexImage3D( GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height, GLsizei depth,
                             GLint border, GLenum format, GLenum type, const void *pixels )
{
    struct compat *c = ios_core->compat;
    struct core_texture *t = c ? cf_bound_record( c, target ) : NULL;
    GLenum stored = internal;
    int kind = c ? cf_legacy_format( internal, &stored ) : 0;

    if (t && !level) { t->compat_internal = internal; CF_DIRTY( c ); }
    if (kind && !pixels && !cf_unpack_buffer()) { cf_clear_level( target, level, kind, stored, width, height, depth ); return; }
    ios_core->upload_legacy = kind;
    core_glTexImage3D( target, level, stored, width, height, depth, border, format, type, pixels );
    ios_core->upload_legacy = 0;
}
static void cf_glTexSubImage3D( GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                                GLsizei depth, GLenum format, GLenum type, const void *pixels )
{
    struct compat *c = ios_core->compat;
    struct core_texture *t = c ? cf_bound_record( c, target ) : NULL;

    ios_core->upload_legacy = t ? cf_legacy_format( t->compat_internal, NULL ) : 0;
    core_glTexSubImage3D( target, level, x, y, z, width, height, depth, format, type, pixels );
    ios_core->upload_legacy = 0;
}
static void cf_glFramebufferTexture3D( GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level, GLint layer )
{
    void (*attach)( GLenum, GLenum, GLuint, GLint, GLint ) = (void *)egl.GetProcAddress( "glFramebufferTextureLayer" );
    (void)textarget;
    if (attach) attach( target, attachment, texture, level, layer );
}

static void cf_glTexImage1D( GLenum target, GLint level, GLint internal, GLsizei width, GLint border, GLenum format,
                             GLenum type, const void *pixels )
{
    struct compat *c = ios_core->compat;
    if (!c) { core_glTexImage1D( target, level, internal, width, border, format, type, pixels ); return; }
    if (target != GL_TEXTURE_1D_) { core_error( GL_INVALID_ENUM ); return; }
    cf_glTexImage2D( target, level, internal, width, 1, 0, format, type, pixels );
}

static void cf_glCompressedTexImage2D( GLenum target, GLint level, GLenum internal, GLsizei width, GLsizei height,
                                       GLint border, GLsizei size, const void *data )
{
    struct compat *c = ios_core->compat;
    struct core_texture *t = c ? cf_bound_record( c, target ) : NULL;
    if (t && !level) { t->compat_internal = internal; CF_DIRTY( c ); }
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    cfes_CompressedTexImage2D( target, level, internal, width, height, border, size, data );
}
static void cf_glCompressedTexSubImage2D( GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height,
                                          GLenum format, GLsizei size, const void *data )
{
    if (target == 0x84F5) target = GL_TEXTURE_2D;
    cfes_CompressedTexSubImage2D( target, level, x, y, width, height, format, size, data );
}

static GLboolean cf_glAreTexturesResident( GLsizei n, const GLuint *textures, GLboolean *residences )
{
    (void)n; (void)textures; (void)residences;
    return GL_TRUE;
}
static void cf_glPrioritizeTextures( GLsizei n, const GLuint *textures, const GLfloat *priorities ) { (void)n; (void)textures; (void)priorities; }

#include "opengl_compat_misc.h"
