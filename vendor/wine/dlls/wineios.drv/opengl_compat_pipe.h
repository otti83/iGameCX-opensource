static void cf_toggle( GLenum cap, GLboolean on );

struct cf_tv { float clip[4], eye[4], color[4], tex[4]; };

static void cf_name_hit( struct compat *c, float z )
{
    double d = z < 0 ? 0 : z > 1 ? 1 : z;
    if (!c->hit) { c->hit = TRUE; c->hit_min = c->hit_max = d; return; }
    if (d < c->hit_min) c->hit_min = d;
    if (d > c->hit_max) c->hit_max = d;
}

static void cf_select_put( struct compat *c, GLuint value )
{
    if (c->select_used < c->select_size) c->select[c->select_used++] = value;
    else c->select_overflow = TRUE;
}

static void cf_flush_hit( struct compat *c )
{
    int i;
    if (!c->hit) return;
    c->hit = FALSE;
    cf_select_put( c, c->name_depth );
    cf_select_put( c, (GLuint)(c->hit_min * 4294967295.0) );
    cf_select_put( c, (GLuint)(c->hit_max * 4294967295.0) );
    for (i = 0; i < c->name_depth; i++) cf_select_put( c, c->names[i] );
    c->hits++;
}

static void cf_glSelectBuffer( GLsizei size, GLuint *buffer )
{
    CF_CHECK();
    if (c->render_mode == 0x1C02 || c->in_begin) { core_error( GL_INVALID_OPERATION ); return; }
    if (size < 0) { core_error( GL_INVALID_VALUE ); return; }
    c->select = buffer;
    c->select_size = size;
}

static void cf_glFeedbackBuffer( GLsizei size, GLenum type, GLfloat *buffer )
{
    CF_CHECK();
    if (c->render_mode == 0x1C01 || c->in_begin) { core_error( GL_INVALID_OPERATION ); return; }
    if (size < 0) { core_error( GL_INVALID_VALUE ); return; }
    if (type < 0x0600 || type > 0x0604) { core_error( GL_INVALID_ENUM ); return; }
    c->feedback = buffer;
    c->feedback_size = size;
    c->feedback_type = type;
}

static GLint cf_glRenderMode( GLenum mode )
{
    GLint result = 0;
    CF_GET( 0 );
    if (mode < 0x1C00 || mode > 0x1C02) { core_error( GL_INVALID_ENUM ); return 0; }
    if (c->in_begin || (mode == 0x1C02 && !c->select) || (mode == 0x1C01 && !c->feedback))
    {
        core_error( GL_INVALID_OPERATION );
        return 0;
    }
    if (c->render_mode == 0x1C02)
    {
        cf_flush_hit( c );
        result = c->select_overflow ? -1 : c->hits;
    }
    else if (c->render_mode == 0x1C01) result = c->feedback_overflow ? -1 : c->feedback_used;
    c->select_used = c->hits = c->name_depth = c->feedback_used = 0;
    c->select_overflow = c->feedback_overflow = c->hit = FALSE;
    c->render_mode = mode;
    return result;
}

static void cf_names( struct compat *c, int op, GLuint name )
{
    CF_LIST_I( c, op, name );
    if (c->in_begin) { core_error( GL_INVALID_OPERATION ); return; }
    if (c->render_mode != 0x1C02) return;
    cf_flush_hit( c );
    switch (op)
    {
    case CFL_INIT_NAMES: c->name_depth = 0; break;
    case CFL_PUSH_NAME:
        if (c->name_depth == (int)ARRAY_SIZE(c->names)) core_error( 0x0503 );
        else c->names[c->name_depth++] = name;
        break;
    case CFL_POP_NAME:
        if (!c->name_depth) core_error( 0x0504 );
        else c->name_depth--;
        break;
    case CFL_LOAD_NAME:
        if (!c->name_depth) core_error( GL_INVALID_OPERATION );
        else c->names[c->name_depth - 1] = name;
        break;
    }
}
static void cf_glInitNames(void) { CF_CHECK(); cf_names( c, CFL_INIT_NAMES, 0 ); }
static void cf_glPushName( GLuint name ) { CF_CHECK(); cf_names( c, CFL_PUSH_NAME, name ); }
static void cf_glPopName(void) { CF_CHECK(); cf_names( c, CFL_POP_NAME, 0 ); }
static void cf_glLoadName( GLuint name ) { CF_CHECK(); cf_names( c, CFL_LOAD_NAME, name ); }

static void cf_feedback_put( struct compat *c, float value )
{
    if (c->feedback_used < c->feedback_size) c->feedback[c->feedback_used++] = value;
    else c->feedback_overflow = TRUE;
}

static void cf_window_coords( const float *clip, float *win )
{
    GLint vp[4];
    GLfloat range[2];
    float w = clip[3] != 0 ? clip[3] : 1;
    es.GetIntegerv( 0x0BA2, vp );
    es.GetFloatv( 0x0B70, range );
    win[0] = vp[0] + (clip[0] / w + 1) * 0.5f * vp[2];
    win[1] = vp[1] + (clip[1] / w + 1) * 0.5f * vp[3];
    win[2] = range[0] + (clip[2] / w + 1) * 0.5f * (range[1] - range[0]);
    win[3] = clip[3];
}

static void cf_feedback_values( struct compat *c, const float *win, const float *color, const float *tex )
{
    int i, coords = c->feedback_type == 0x0600 ? 2 : c->feedback_type == 0x0604 ? 4 : 3;
    for (i = 0; i < coords; i++) cf_feedback_put( c, win[i] );
    if (c->feedback_type >= 0x0602) for (i = 0; i < 4; i++) cf_feedback_put( c, color[i] );
    if (c->feedback_type >= 0x0603) for (i = 0; i < 4; i++) cf_feedback_put( c, tex[i] );
}

static void cf_glPassThrough( GLfloat token )
{
    CF_CHECK();
    CF_LIST_IF( c, CFL_PASS_THROUGH, 1, &token, 0 );
    if (c->render_mode != 0x1C01) return;
    cf_feedback_put( c, 0x0700 );
    cf_feedback_put( c, token );
}

static void cf_light_vertex( struct compat *c, const float *normal, const float *eye, float *color )
{
    const struct cf_state *s = &c->s;
    struct cf_material m = s->material[0];
    float inv[16], n[3], v[3], len, sum[3];
    int i, k;

    if (s->color_material)
    {
        if (s->cm_mode == 0x1200 || s->cm_mode == 0x1602) memcpy( m.ambient, color, 16 );
        if (s->cm_mode == 0x1201 || s->cm_mode == 0x1602) memcpy( m.diffuse, color, 16 );
        if (s->cm_mode == 0x1202) memcpy( m.specular, color, 16 );
        if (s->cm_mode == 0x1600) memcpy( m.emission, color, 16 );
    }
    cf_mat_inverse( inv, CF_TOP( &c->modelview ) );
    for (i = 0; i < 3; i++) n[i] = inv[i * 4] * normal[0] + inv[i * 4 + 1] * normal[1] + inv[i * 4 + 2] * normal[2];
    if (s->normalize || s->rescale)
    {
        len = sqrtf( n[0] * n[0] + n[1] * n[1] + n[2] * n[2] );
        if (len > 0) for (i = 0; i < 3; i++) n[i] /= len;
    }
    for (i = 0; i < 3; i++) v[i] = eye[i] / (eye[3] != 0 ? eye[3] : 1);
    for (i = 0; i < 3; i++) sum[i] = m.emission[i] + m.ambient[i] * s->model_ambient[i];
    for (k = 0; k < CF_LIGHTS; k++)
    {
        const struct cf_light *l = &s->lights[k];
        float dir[3], h[3], att = 1, nd, sf = 0, d, sc;
        if (!(s->lights_on & (1u << k))) continue;
        if (l->position[3] != 0)
        {
            for (i = 0; i < 3; i++) dir[i] = l->position[i] / l->position[3] - v[i];
            d = sqrtf( dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2] );
            att = 1 / (l->att[0] + l->att[1] * d + l->att[2] * d * d);
        }
        else memcpy( dir, l->position, sizeof(dir) );
        len = sqrtf( dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2] );
        if (len > 0) for (i = 0; i < 3; i++) dir[i] /= len;
        if (l->spot_cutoff != 180)
        {
            len = sqrtf( l->spot_dir[0] * l->spot_dir[0] + l->spot_dir[1] * l->spot_dir[1] + l->spot_dir[2] * l->spot_dir[2] );
            sc = -(dir[0] * l->spot_dir[0] + dir[1] * l->spot_dir[1] + dir[2] * l->spot_dir[2]) / (len > 0 ? len : 1);
            att *= sc < cosf( l->spot_cutoff * (float)M_PI / 180.0f ) ? 0 : powf( sc > 1e-6f ? sc : 1e-6f, l->spot_exp );
        }
        nd = n[0] * dir[0] + n[1] * dir[1] + n[2] * dir[2];
        if (nd < 0) nd = 0;
        memcpy( h, dir, sizeof(h) );
        if (s->local_viewer)
        {
            len = sqrtf( v[0] * v[0] + v[1] * v[1] + v[2] * v[2] );
            if (len > 0) for (i = 0; i < 3; i++) h[i] -= v[i] / len;
        }
        else h[2] += 1;
        len = sqrtf( h[0] * h[0] + h[1] * h[1] + h[2] * h[2] );
        if (len > 0) for (i = 0; i < 3; i++) h[i] /= len;
        if (nd > 0)
        {
            float nh = n[0] * h[0] + n[1] * h[1] + n[2] * h[2];
            sf = m.shininess == 0 ? 1 : powf( nh > 0 ? nh : 0, m.shininess );
        }
        for (i = 0; i < 3; i++)
            sum[i] += att * (m.ambient[i] * l->ambient[i] + nd * m.diffuse[i] * l->diffuse[i] + sf * m.specular[i] * l->specular[i]);
    }
    for (i = 0; i < 3; i++) color[i] = sum[i] < 0 ? 0 : sum[i] > 1 ? 1 : sum[i];
    color[3] = m.diffuse[3] < 0 ? 0 : m.diffuse[3] > 1 ? 1 : m.diffuse[3];
}

static void cf_transform( struct compat *c, const float *data, unsigned int mask, struct cf_tv *out )
{
#define CF_IN(slot) ((mask & (1u << (slot))) ? data + (slot) * 4 : c->s.current[slot])
    const float *color = CF_IN( CF_COLOR );
    cf_mat_vec( out->eye, CF_TOP( &c->modelview ), data );
    cf_mat_vec( out->clip, CF_TOP( &c->projection ), out->eye );
    memcpy( out->color, color, 16 );
    if (c->render_mode == 0x1C01 && c->s.lighting) cf_light_vertex( c, CF_IN( CF_NORMAL ), out->eye, out->color );
    cf_mat_vec( out->tex, CF_TOP( &c->texture[0] ), CF_IN( CF_TEX0 ) );
#undef CF_IN
}

#define CF_CLIP_MAX 64

static float cf_distance( const struct compat *c, const struct cf_tv *v, int p )
{
    if (p < 6) return v->clip[3] + ((p & 1) ? -v->clip[p / 2] : v->clip[p / 2]);
    p -= 6;
    return v->eye[0] * c->s.clip[p][0] + v->eye[1] * c->s.clip[p][1] + v->eye[2] * c->s.clip[p][2] + v->eye[3] * c->s.clip[p][3];
}

static void cf_lerp( const struct cf_tv *a, const struct cf_tv *b, float t, struct cf_tv *out )
{
    const float *x = (const float *)a, *y = (const float *)b;
    float *o = (float *)out;
    unsigned int i;
    for (i = 0; i < sizeof(*a) / sizeof(float); i++) o[i] = x[i] + (y[i] - x[i]) * t;
}

static int cf_clip( const struct compat *c, struct cf_tv *v, int n, BOOL closed )
{
    struct cf_tv out[CF_CLIP_MAX];
    int p, i, count;

    for (p = 0; p < 6 + CF_CLIPS && n; p++)
    {
        if (p >= 6 && !(c->s.clips_on & (1u << (p - 6)))) continue;
        if (n == 1) { if (cf_distance( c, v, p ) < 0) return 0; continue; }
        if (!closed)
        {
            float a = cf_distance( c, v, p ), b = cf_distance( c, v + 1, p );
            struct cf_tv cut;
            if (a < 0 && b < 0) return 0;
            if (a >= 0 && b >= 0) continue;
            cf_lerp( v, v + 1, a / (a - b), &cut );
            v[a < 0 ? 0 : 1] = cut;
            continue;
        }
        for (i = count = 0; i < n && count < CF_CLIP_MAX - 1; i++)
        {
            const struct cf_tv *s = v + i, *e = v + (i + 1) % n;
            float a = cf_distance( c, s, p ), b = cf_distance( c, e, p );
            if (a >= 0) out[count++] = *s;
            if ((a >= 0) != (b >= 0)) cf_lerp( s, e, a / (a - b), &out[count++] );
        }
        memcpy( v, out, count * sizeof(*v) );
        n = count;
    }
    return n;
}

static void cf_feed_primitive( struct compat *c, struct cf_tv *v, int n, BOOL closed, BOOL reset )
{
    float win[CF_CLIP_MAX][4];
    int i, count = n;

    if (!(n = cf_clip( c, v, n, closed ))) return;
    for (i = 0; i < n; i++) cf_window_coords( v[i].clip, win[i] );
    if (closed && count >= 3 && es.IsEnabled( 0x0B44 ))
    {
        GLint face = 0, front = 0;
        float area = 0;
        BOOL is_front;
        es.GetIntegerv( 0x0B45, &face );
        es.GetIntegerv( 0x0B46, &front );
        for (i = 0; i < n; i++) area += win[i][0] * win[(i + 1) % n][1] - win[(i + 1) % n][0] * win[i][1];
        is_front = (area > 0) == (front == 0x0901 );
        if (face == 0x0408 || (face == 0x0404 && is_front) || (face == 0x0405 && !is_front)) return;
    }
    if (c->render_mode == 0x1C02)
    {
        for (i = 0; i < n; i++) cf_name_hit( c, win[i][2] );
        return;
    }
    if (closed && c->s.polygon_mode == 0x1B02 )
    {
        cf_feedback_put( c, 0x0703 );
        cf_feedback_put( c, n );
        for (i = 0; i < n; i++) cf_feedback_values( c, win[i], v[i].color, v[i].tex );
    }
    else if (n == 1 || (closed && c->s.polygon_mode == 0x1B00 ))
    {
        for (i = 0; i < n; i++) { cf_feedback_put( c, 0x0701 ); cf_feedback_values( c, win[i], v[i].color, v[i].tex ); }
    }
    else
    {
        for (i = 0; i < (closed ? n : n - 1); i++)
        {
            cf_feedback_put( c, reset && !i ? 0x0707 : 0x0702 );
            cf_feedback_values( c, win[i], v[i].color, v[i].tex );
            cf_feedback_values( c, win[(i + 1) % n], v[(i + 1) % n].color, v[(i + 1) % n].tex );
        }
    }
}

static int cf_primitive( GLenum mode, int count, int p, int *out )
{
    int i;
    switch (mode)
    {
    case 0x0000: if (p >= count) return 0; out[0] = p; return 1;
    case 0x0001: if (2 * p + 1 >= count) return 0; out[0] = 2 * p; out[1] = 2 * p + 1; return 2;
    case 0x0002: if (count < 2 || p >= count) return 0; out[0] = p; out[1] = (p + 1) % count; return 2;
    case 0x0003: if (p + 1 >= count) return 0; out[0] = p; out[1] = p + 1; return 2;
    case 0x0004: if (3 * p + 2 >= count) return 0; for (i = 0; i < 3; i++) out[i] = 3 * p + i; return 3;
    case 0x0005:
        if (p + 2 >= count) return 0;
        out[0] = p + (p & 1); out[1] = p + !(p & 1); out[2] = p + 2;
        return 3;
    case 0x0006: if (p + 2 >= count) return 0; out[0] = 0; out[1] = p + 1; out[2] = p + 2; return 3;
    case 0x0007: if (4 * p + 3 >= count) return 0; for (i = 0; i < 4; i++) out[i] = 4 * p + i; return 4;
    case 0x0008:
        if (2 * p + 3 >= count) return 0;
        out[0] = 2 * p; out[1] = 2 * p + 1; out[2] = 2 * p + 3; out[3] = 2 * p + 2;
        return 4;
    case 0x0009:
        if (p || count < 3) return 0;
        for (i = 0; i < count && i < CF_CLIP_MAX / 2; i++) out[i] = i;
        return i;
    default: return 0;
    }
}

static void cf_feed( struct compat *c, GLenum mode, unsigned int mask, const float *data, int count,
                     const struct cf_matop *ops, int nops )
{
    struct cf_tv v[CF_CLIP_MAX];
    int index[CF_CLIP_MAX], p, n, i, op = 0;

    if (c->program) CORE_DIFFERS( "OpenGL compatibility: selection and feedback transform by the fixed-function matrices, not by the program\n" );
    for (p = 0; (n = cf_primitive( mode, count, p, index )); p++)
    {
        for (i = 0; i < n; i++)
        {
            while (op < nops && ops[op].at <= index[i]) cf_material_apply( c, &ops[op++] );
            cf_transform( c, data + (size_t)index[i] * CF_VERTEX_FLOATS, mask, &v[i] );
        }
        cf_feed_primitive( c, v, n, mode >= 0x0004, !p || mode == 0x0001 );
    }
    while (op < nops) cf_material_apply( c, &ops[op++] );
}

static void cf_feed_raster( struct compat *c, GLenum token )
{
    float tex[4] = { 0, 0, 0, 1 };
    if (c->render_mode != 0x1C01 || !c->s.raster_valid) return;
    cf_feedback_put( c, token );
    cf_feedback_values( c, c->s.raster, c->s.raster_color, tex );
}

static const int cf_map_size[9] = { 4, 1, 3, 1, 2, 3, 4, 3, 4 };

static void cf_define_map( GLenum target, float u1, float u2, int uorder, float v1, float v2, int vorder, const float *points )
{
    int two = target >= 0x0DB0, t = target - (two ? 0x0DB0 : 0x0D90), size;
    struct cf_map *map;
    float *copy;
    CF_CHECK();
    if (t < 0 || t > 8) { core_error( GL_INVALID_ENUM ); return; }
    size = cf_map_size[t];
    if (CF_RECORDING(c))
    {
        struct cf_cmd *cmd = cf_record( c, CFL_MAP );
        if (cmd && (cmd->blob = malloc( (size_t)uorder * vorder * size * sizeof(float) )))
        {
            memcpy( cmd->blob, points, (size_t)uorder * vorder * size * sizeof(float) );
            cmd->i[0] = target; cmd->i[1] = uorder; cmd->i[2] = vorder;
            cmd->f[0] = u1; cmd->f[1] = u2; cmd->f[2] = v1; cmd->f[3] = v2;
        }
        if (c->list_mode == 0x1300) return;
    }
    if (!(copy = malloc( (size_t)uorder * vorder * size * sizeof(float) ))) { core_error( GL_OUT_OF_MEMORY ); return; }
    memcpy( copy, points, (size_t)uorder * vorder * size * sizeof(float) );
    map = &c->maps[two][t];
    free( map->points );
    map->points = copy;
    map->uorder = uorder; map->vorder = vorder;
    map->u1 = u1; map->u2 = u2; map->v1 = v1; map->v2 = v2;
}

static void cf_map_points( GLenum target, double u1, double u2, int ustride, int uorder, double v1, double v2,
                           int vstride, int vorder, const void *points, BOOL doubles, BOOL two )
{
    int t = target - (two ? 0x0DB0 : 0x0D90), size, i, j, k;
    float *packed;
    if (t < 0 || t > 8) { core_error( GL_INVALID_ENUM ); return; }
    size = cf_map_size[t];
    if (u1 == u2 || v1 == v2 || uorder < 1 || uorder > CF_EVAL_ORDER || vorder < 1 || vorder > CF_EVAL_ORDER ||
        ustride < size || (two && vstride < size))
    {
        core_error( GL_INVALID_VALUE );
        return;
    }
    if (!points || !(packed = malloc( (size_t)uorder * vorder * size * sizeof(float) ))) return;
    for (i = 0; i < uorder; i++)
        for (j = 0; j < vorder; j++)
            for (k = 0; k < size; k++)
            {
                size_t at = (size_t)i * ustride + (size_t)j * vstride + k;
                packed[((size_t)i * vorder + j) * size + k] = doubles ? (float)((const double *)points)[at] : ((const float *)points)[at];
            }
    cf_define_map( target, (float)u1, (float)u2, uorder, (float)v1, (float)v2, vorder, packed );
    free( packed );
}
static void cf_glMap1f( GLenum target, GLfloat u1, GLfloat u2, GLint stride, GLint order, const GLfloat *points )
{ cf_map_points( target, u1, u2, stride, order, 0, 1, 0, 1, points, FALSE, FALSE ); }
static void cf_glMap1d( GLenum target, GLdouble u1, GLdouble u2, GLint stride, GLint order, const GLdouble *points )
{ cf_map_points( target, u1, u2, stride, order, 0, 1, 0, 1, points, TRUE, FALSE ); }
static void cf_glMap2f( GLenum target, GLfloat u1, GLfloat u2, GLint ustride, GLint uorder, GLfloat v1, GLfloat v2,
                        GLint vstride, GLint vorder, const GLfloat *points )
{ cf_map_points( target, u1, u2, ustride, uorder, v1, v2, vstride, vorder, points, FALSE, TRUE ); }
static void cf_glMap2d( GLenum target, GLdouble u1, GLdouble u2, GLint ustride, GLint uorder, GLdouble v1, GLdouble v2,
                        GLint vstride, GLint vorder, const GLdouble *points )
{ cf_map_points( target, u1, u2, ustride, uorder, v1, v2, vstride, vorder, points, TRUE, TRUE ); }

static void cf_get_map( GLenum target, GLenum query, double *out, int *n )
{
    int two = target >= 0x0DB0, t = target - (two ? 0x0DB0 : 0x0D90), i, count;
    const struct cf_map *map;
    struct compat *c = ios_core->compat;
    *n = 0;
    if (!c) return;
    if (t < 0 || t > 8) { core_error( GL_INVALID_ENUM ); return; }
    map = &c->maps[two][t];
    switch (query)
    {
    case 0x0A01: out[0] = map->uorder ? map->uorder : 1; out[1] = map->vorder ? map->vorder : 1; *n = two ? 2 : 1; break;
    case 0x0A02: out[0] = map->u1; out[1] = map->u2; out[2] = map->v1; out[3] = map->v2; *n = two ? 4 : 2; break;
    case 0x0A00:
        count = map->uorder * map->vorder * cf_map_size[t];
        for (i = 0; i < count; i++) out[i] = map->points[i];
        *n = count;
        break;
    default: core_error( GL_INVALID_ENUM );
    }
}
#define CF_GET_MAP(name, type) \
    static void cf_##name( GLenum target, GLenum query, type *v ) \
    { \
        double *out = malloc( (size_t)CF_EVAL_ORDER * CF_EVAL_ORDER * 4 * sizeof(*out) ); \
        int i, n = 0; \
        if (out) cf_get_map( target, query, out, &n ); \
        for (i = 0; i < n; i++) v[i] = (type)out[i]; \
        free( out ); \
    }
CF_GET_MAP( glGetMapfv, GLfloat )
CF_GET_MAP( glGetMapdv, GLdouble )
CF_GET_MAP( glGetMapiv, GLint )

static void cf_bernstein( int order, float t, float *b, float *d )
{
    int i, k, n = order - 1;
    b[0] = 1;
    for (k = 1; k <= n; k++)
    {
        if (k == n && d)
            for (i = 0; i <= n; i++) d[i] = n * ((i ? b[i - 1] : 0) - (i < n ? b[i] : 0));
        b[k] = b[k - 1] * t;
        for (i = k - 1; i > 0; i--) b[i] = b[i - 1] * t + b[i] * (1 - t);
        b[0] *= 1 - t;
    }
    if (!n && d) d[0] = 0;
}

static void cf_evaluate( const struct cf_map *map, int size, float u, float v, float *out, float *du, float *dv )
{
    float bu[CF_EVAL_ORDER], dbu[CF_EVAL_ORDER], bv[CF_EVAL_ORDER], dbv[CF_EVAL_ORDER];
    float us = map->u2 - map->u1, vs = map->v2 - map->v1;
    const float *p = map->points;
    int i, j, k;

    cf_bernstein( map->uorder, (u - map->u1) / us, bu, dbu );
    cf_bernstein( map->vorder, map->vorder > 1 ? (v - map->v1) / vs : 0, bv, dbv );
    for (k = 0; k < size; k++) { out[k] = 0; if (du) du[k] = dv[k] = 0; }
    for (i = 0; i < map->uorder; i++)
        for (j = 0; j < map->vorder; j++, p += size)
            for (k = 0; k < size; k++)
            {
                out[k] += bu[i] * bv[j] * p[k];
                if (du) { du[k] += dbu[i] * bv[j] * p[k] / us; dv[k] += bu[i] * dbv[j] * p[k] / vs; }
            }
}

static void cf_eval( struct compat *c, int two, float u, float v )
{
    unsigned int on = c->s.maps_on[two];
    float saved[CF_SLOTS][4], value[4], du[4], dv[4], vertex[4] = { 0, 0, 0, 1 };
    const struct cf_map *m = c->maps[two];
    int t, vt = -1;

    if (!c->in_begin) return;
    if ((on & (1u << 8)) && m[8].points) vt = 8;
    else if ((on & (1u << 7)) && m[7].points) vt = 7;
    if (vt < 0) return;
    memcpy( saved, c->s.current, sizeof(saved) );
    if ((on & 1) && m[0].points)
    {
        cf_evaluate( &m[0], 4, u, v, value, NULL, NULL );
        memcpy( c->s.current[CF_COLOR], value, 16 );
        c->imm_mask |= 1u << CF_COLOR;
    }
    if ((on & (1u << 2)) && m[2].points)
    {
        cf_evaluate( &m[2], 3, u, v, c->s.current[CF_NORMAL], NULL, NULL );
        c->imm_mask |= 1u << CF_NORMAL;
    }
    for (t = 6; t >= 3; t--)
        if ((on & (1u << t)) && m[t].points)
        {
            float tc[4] = { 0, 0, 0, 1 };
            cf_evaluate( &m[t], t - 2, u, v, tc, NULL, NULL );
            memcpy( c->s.current[CF_TEX0], tc, 16 );
            c->imm_mask |= 1u << CF_TEX0;
            break;
        }
    cf_evaluate( &m[vt], vt == 8 ? 4 : 3, u, v, vertex, two && c->s.auto_normal ? du : NULL, dv );
    if (two && c->s.auto_normal)
    {
        float n[3], len;
        if (vt == 8)
        {
            int k;
            for (k = 0; k < 3; k++) { du[k] = du[k] * vertex[3] - vertex[k] * du[3]; dv[k] = dv[k] * vertex[3] - vertex[k] * dv[3]; }
        }
        n[0] = du[1] * dv[2] - du[2] * dv[1];
        n[1] = du[2] * dv[0] - du[0] * dv[2];
        n[2] = du[0] * dv[1] - du[1] * dv[0];
        len = sqrtf( n[0] * n[0] + n[1] * n[1] + n[2] * n[2] );
        if (len > 0) { n[0] /= len; n[1] /= len; n[2] /= len; }
        memcpy( c->s.current[CF_NORMAL], n, sizeof(n) );
        c->imm_mask |= 1u << CF_NORMAL;
    }
    cf_vertex( vertex[0], vertex[1], vertex[2], vertex[3] );
    memcpy( c->s.current, saved, sizeof(saved) );
}

static void cf_glEvalCoord1f( GLfloat u ) { CF_CHECK(); cf_eval( c, 0, u, 0 ); }
static void cf_glEvalCoord1d( GLdouble u ) { cf_glEvalCoord1f( (float)u ); }
static void cf_glEvalCoord1fv( const GLfloat *u ) { cf_glEvalCoord1f( u[0] ); }
static void cf_glEvalCoord1dv( const GLdouble *u ) { cf_glEvalCoord1f( (float)u[0] ); }
static void cf_glEvalCoord2f( GLfloat u, GLfloat v ) { CF_CHECK(); cf_eval( c, 1, u, v ); }
static void cf_glEvalCoord2d( GLdouble u, GLdouble v ) { cf_glEvalCoord2f( (float)u, (float)v ); }
static void cf_glEvalCoord2fv( const GLfloat *u ) { cf_glEvalCoord2f( u[0], u[1] ); }
static void cf_glEvalCoord2dv( const GLdouble *u ) { cf_glEvalCoord2f( (float)u[0], (float)u[1] ); }

static void cf_map_grid( int two, int un, float u1, float u2, int vn, float v1, float v2 )
{
    float f[4] = { u1, u2, v1, v2 };
    CF_CHECK();
    CF_LIST_IF( c, CFL_MAP_GRID, 4, f, two, un, vn );
    if (un < 1 || vn < 1) { core_error( GL_INVALID_VALUE ); return; }
    c->s.grid[two].un = un; c->s.grid[two].vn = vn;
    c->s.grid[two].u1 = u1; c->s.grid[two].u2 = u2; c->s.grid[two].v1 = v1; c->s.grid[two].v2 = v2;
}
static void cf_glMapGrid1f( GLint un, GLfloat u1, GLfloat u2 ) { cf_map_grid( 0, un, u1, u2, 1, 0, 1 ); }
static void cf_glMapGrid1d( GLint un, GLdouble u1, GLdouble u2 ) { cf_map_grid( 0, un, (float)u1, (float)u2, 1, 0, 1 ); }
static void cf_glMapGrid2f( GLint un, GLfloat u1, GLfloat u2, GLint vn, GLfloat v1, GLfloat v2 ) { cf_map_grid( 1, un, u1, u2, vn, v1, v2 ); }
static void cf_glMapGrid2d( GLint un, GLdouble u1, GLdouble u2, GLint vn, GLdouble v1, GLdouble v2 )
{ cf_map_grid( 1, un, (float)u1, (float)u2, vn, (float)v1, (float)v2 ); }

static float cf_grid_at( float a, float b, int n, int i ) { return i == n ? b : a + i * (b - a) / n; }

static void cf_glEvalPoint1( GLint i )
{
    CF_CHECK();
    cf_eval( c, 0, cf_grid_at( c->s.grid[0].u1, c->s.grid[0].u2, c->s.grid[0].un, i ), 0 );
}
static void cf_glEvalPoint2( GLint i, GLint j )
{
    CF_CHECK();
    cf_eval( c, 1, cf_grid_at( c->s.grid[1].u1, c->s.grid[1].u2, c->s.grid[1].un, i ),
             cf_grid_at( c->s.grid[1].v1, c->s.grid[1].v2, c->s.grid[1].vn, j ) );
}
static void cf_glEvalMesh1( GLenum mode, GLint i1, GLint i2 )
{
    GLint i;
    CF_CHECK();
    if (mode != 0x1B00 && mode != 0x1B01) { core_error( GL_INVALID_ENUM ); return; }
    cf_glBegin( mode == 0x1B00 ? 0x0000 : 0x0003 );
    for (i = i1; i <= i2; i++) cf_glEvalPoint1( i );
    cf_glEnd();
}
static void cf_glEvalMesh2( GLenum mode, GLint i1, GLint i2, GLint j1, GLint j2 )
{
    GLint i, j;
    CF_CHECK();
    if (mode == 0x1B02)
        for (j = j1; j < j2; j++)
        {
            cf_glBegin( 0x0008 );
            for (i = i1; i <= i2; i++) { cf_glEvalPoint2( i, j ); cf_glEvalPoint2( i, j + 1 ); }
            cf_glEnd();
        }
    else if (mode == 0x1B01)
    {
        for (j = j1; j <= j2; j++) { cf_glBegin( 0x0003 ); for (i = i1; i <= i2; i++) cf_glEvalPoint2( i, j ); cf_glEnd(); }
        for (i = i1; i <= i2; i++) { cf_glBegin( 0x0003 ); for (j = j1; j <= j2; j++) cf_glEvalPoint2( i, j ); cf_glEnd(); }
    }
    else if (mode == 0x1B00)
    {
        cf_glBegin( 0x0000 );
        for (j = j1; j <= j2; j++) for (i = i1; i <= i2; i++) cf_glEvalPoint2( i, j );
        cf_glEnd();
    }
    else core_error( GL_INVALID_ENUM );
}

static const char cf_accum_fs[] =
    "#version 300 es\nprecision highp float;\nin vec2 uv;\nuniform sampler2D tex;\nuniform float value;\n"
    "uniform int constant;\nuniform vec2 scale;\nout vec4 o;\nvoid main()\n{\n"
    "  o = constant != 0 ? vec4(value) : texture(tex, uv * scale) * value;\n}\n";

static void cf_accum_pass( struct compat *c, GLuint target, GLuint source, float value, BOOL constant,
                           int width, int height )
{
    es.BindFramebuffer( 0x8CA9 , target );
    es.BindTexture( GL_TEXTURE_2D, source );
    cfes_Uniform1f( es.GetUniformLocation( c->accum_program, "value" ), value );
    cfes_Uniform1i( es.GetUniformLocation( c->accum_program, "constant" ), constant );
    es.Uniform2fv( es.GetUniformLocation( c->accum_program, "scale" ), 1, (const float[2]){ 1, 1 } );
    cfes_Viewport( 0, 0, width, height );
    es.DrawArrays( 0x0005, 0, 4 );
}

static void cf_accum_texture( GLuint texture, GLenum internal, GLenum type, int width, int height )
{
    es.BindTexture( GL_TEXTURE_2D, texture );
    es.TexImage2D( GL_TEXTURE_2D, 0, internal, width, height, 0, GL_RGBA, type, NULL );
    es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
    es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
}

static void cf_accum( struct compat *c, GLenum op, float value )
{
    GLint draw = 0, read = 0, unit = 0, texture = 0, vp[4], vao = c->vao, pbo = 0, sampler = 0;
    EGLintT width = 0, height = 0;
    GLboolean mask[4], cull, depth, stencil, blend, scissor;
    GLint src_rgb, dst_rgb, src_a, dst_a, eq_rgb, eq_a;
    EGLSurfaceT surface = egl.GetCurrentSurface( 0x3059 );

    es.GetIntegerv( 0x8CA6, &draw );
    es.GetIntegerv( 0x8CAA, &read );
    if (draw) { core_error( GL_INVALID_OPERATION ); return; }
    if (!egl.QuerySurface( egl_display, surface, EGL_WIDTH_, &width ) ||
        !egl.QuerySurface( egl_display, surface, EGL_HEIGHT_, &height ) || width <= 0 || height <= 0) return;
    es.GetIntegerv( 0x0BA2, vp );
    es.GetIntegerv( 0x84E0, &unit );
    cfes_ActiveTexture( 0x84C0 );
    es.GetIntegerv( 0x8069, &texture );
    es.GetIntegerv( 0x8919, &sampler );
    if (sampler) es.BindSampler( 0, 0 );
    es.GetIntegerv( 0x88EF , &pbo );
    if (pbo) es.BindBuffer( 0x88EC, 0 );
    if (!c->accum_program)
    {
        c->accum_program = cf_link_pair( cf_blit_vs, cf_accum_fs );
        if (!c->blit_vao) { cfes_GenVertexArrays( 1, &c->blit_vao ); es.GenTextures( 1, &c->blit_texture ); c->blit_program = cf_link_pair( cf_blit_vs, cf_blit_fs ); }
        es.GenTextures( 2, c->accum_texture );
        es.GenFramebuffers( 2, c->accum_fbo );
    }
    if (c->accum_width != width || c->accum_height != height)
    {
        cf_accum_texture( c->accum_texture[0], 0x881A , 0x140B , width, height );
        cf_accum_texture( c->accum_texture[1], 0x8058 , GL_UNSIGNED_BYTE, width, height );
        es.BindFramebuffer( 0x8CA9, c->accum_fbo[0] );
        es.FramebufferTexture2D( 0x8CA9, 0x8CE0, GL_TEXTURE_2D, c->accum_texture[0], 0 );
        es.BindFramebuffer( 0x8CA9, c->accum_fbo[1] );
        es.FramebufferTexture2D( 0x8CA9, 0x8CE0, GL_TEXTURE_2D, c->accum_texture[1], 0 );
        c->accum_width = width;
        c->accum_height = height;
    }
    blend = es.IsEnabled( 0x0BE2 ); cull = es.IsEnabled( 0x0B44 ); depth = es.IsEnabled( 0x0B71 );
    stencil = es.IsEnabled( 0x0B90 ); scissor = es.IsEnabled( 0x0C11 );
    es.GetBooleanv( 0x0C23, mask );
    es.GetIntegerv( 0x80C9, &src_rgb ); es.GetIntegerv( 0x80C8, &dst_rgb );
    es.GetIntegerv( 0x80CB, &src_a ); es.GetIntegerv( 0x80CA, &dst_a );
    es.GetIntegerv( 0x8009, &eq_rgb ); es.GetIntegerv( 0x883D, &eq_a );
    es.Disable( 0x0BE2 ); es.Disable( 0x0B44 ); es.Disable( 0x0B71 ); es.Disable( 0x0B90 );
    cfes_ColorMask( 1, 1, 1, 1 );
    cfes_BlendEquationSeparate( 0x8006, 0x8006 );
    es.UseProgram( c->accum_program );
    cfes_BindVertexArray( c->blit_vao );

    if (op == 0x0100 || op == 0x0101 )
    {
        if (scissor) es.Disable( 0x0C11 );
        es.BindFramebuffer( 0x8CA9, c->accum_fbo[1] );
        es.BlitFramebuffer( 0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST );
        if (scissor) es.Enable( 0x0C11 );
        if (op == 0x0100) { es.Enable( 0x0BE2 ); cfes_BlendFuncSeparate( 1, 1, 1, 1 ); }
        cf_accum_pass( c, c->accum_fbo[0], c->accum_texture[1], value, FALSE, width, height );
    }
    else if (op == 0x0104 || op == 0x0103 )
    {
        es.Enable( 0x0BE2 );
        if (op == 0x0104) cfes_BlendFuncSeparate( 1, 1, 1, 1 );
        else cfes_BlendFuncSeparate( 0, 0x0300 , 0, 0x0302 );
        cf_accum_pass( c, c->accum_fbo[0], 0, value, TRUE, width, height );
    }
    else
    {
        cfes_ColorMask( mask[0], mask[1], mask[2], mask[3] );
        cf_accum_pass( c, 0, c->accum_texture[0], value, FALSE, width, height );
    }

    cfes_BindVertexArray( vao );
    es.UseProgram( c->program );
    es.BindFramebuffer( 0x8CA9, draw );
    es.BindTexture( GL_TEXTURE_2D, texture );
    if (sampler) es.BindSampler( 0, sampler );
    if (pbo) es.BindBuffer( 0x88EC, pbo );
    cfes_ActiveTexture( unit );
    cfes_Viewport( vp[0], vp[1], vp[2], vp[3] );
    cf_toggle( 0x0BE2, blend ); cf_toggle( 0x0B44, cull ); cf_toggle( 0x0B71, depth ); cf_toggle( 0x0B90, stencil );
    cfes_ColorMask( mask[0], mask[1], mask[2], mask[3] );
    cfes_BlendFuncSeparate( src_rgb, dst_rgb, src_a, dst_a );
    cfes_BlendEquationSeparate( eq_rgb, eq_a );
}

static void cf_glAccum( GLenum op, GLfloat value )
{
    CF_CHECK();
    CF_LIST_IF( c, CFL_ACCUM, 1, &value, op );
    if (op < 0x0100 || op > 0x0104) { core_error( GL_INVALID_ENUM ); return; }
    if (c->in_begin) { core_error( GL_INVALID_OPERATION ); return; }
    if (c->render_mode != 0x1C00 || ios_core->discard) return;
    cf_accum( c, op, value );
}
static void cf_glClearAccum( GLfloat r, GLfloat g, GLfloat b, GLfloat a )
{
    float f[4] = { r, g, b, a };
    int i;
    CF_CHECK();
    CF_LIST_IF( c, CFL_CLEAR_ACCUM, 4, f, 0 );
    for (i = 0; i < 4; i++) c->s.clear_accum[i] = f[i] < -1 ? -1 : f[i] > 1 ? 1 : f[i];
}

static void cf_clear_accum( struct compat *c )
{
    GLint draw = 0;
    GLfloat color[4];
    es.GetIntegerv( 0x8CA6, &draw );
    if (draw) return;
    cf_accum( c, 0x0103, 0 );
    if (!c->accum_program) return;
    es.GetFloatv( 0x0C22, color );
    es.BindFramebuffer( 0x8CA9, c->accum_fbo[0] );
    cfes_ClearColor( c->s.clear_accum[0], c->s.clear_accum[1], c->s.clear_accum[2], c->s.clear_accum[3] );
    es.Clear( GL_COLOR_BUFFER_BIT );
    cfes_ClearColor( color[0], color[1], color[2], color[3] );
    es.BindFramebuffer( 0x8CA9, 0 );
}

static void cf_glLineStipple( GLint factor, GLushort pattern )
{
    CF_CHECK();
    CF_LIST_I( c, CFL_LINE_STIPPLE, factor, pattern );
    c->s.stipple_factor = factor < 1 ? 1 : factor > 256 ? 256 : factor;
    c->s.stipple_pattern = pattern;
    CF_DIRTY( c );
}

static void cf_stipple_rows( struct compat *c, const GLuint *rows )
{
    memcpy( c->s.stipple, rows, sizeof(c->s.stipple) );
    CF_DIRTY( c );
}

static void cf_glPolygonStipple( const GLubyte *mask )
{
    GLubyte *bits;
    GLuint rows[32];
    int y;
    CF_CHECK();
    if (!(bits = cf_bitmap_pixels( 32, 32, mask ))) return;
    for (y = 0; y < 32; y++)
    {
        int x;
        rows[y] = 0;
        for (x = 0; x < 32; x++) if (bits[(y * 32 + x) * 4 + 3]) rows[y] |= 0x80000000u >> x;
    }
    free( bits );
    if (CF_RECORDING(c))
    {
        struct cf_cmd *cmd = cf_record( c, CFL_POLYGON_STIPPLE );
        if (cmd && (cmd->blob = malloc( sizeof(rows) ))) memcpy( cmd->blob, rows, sizeof(rows) );
        if (c->list_mode == 0x1300) return;
    }
    cf_stipple_rows( c, rows );
}

static void cf_glGetPolygonStipple( GLubyte *mask )
{
    int i;
    CF_CHECK();
    for (i = 0; i < 128; i++) mask[i] = c->s.stipple[i / 4] >> (24 - 8 * (i % 4));
}

static float *cf_stipple_lines( struct compat *c, GLenum mode, unsigned int mask, const float *data, int count, int *out_count )
{
    float *out, length = 0, mvp[16], clip[4], from[4], to[4];
    int index[CF_CLIP_MAX], p, n = 0;

    if (!(out = malloc( ((size_t)count * 2 + 2) * CF_VERTEX_FLOATS * sizeof(float) ))) return NULL;
    cf_mat_mul( mvp, CF_TOP( &c->projection ), CF_TOP( &c->modelview ) );
    for (p = 0; cf_primitive( mode, count, p, index ) == 2; p++)
    {
        float *a = out + (size_t)n * CF_VERTEX_FLOATS, *b = a + CF_VERTEX_FLOATS, wa, wb;
        int i;
        memcpy( a, data + (size_t)index[0] * CF_VERTEX_FLOATS, CF_VERTEX_FLOATS * sizeof(float) );
        memcpy( b, data + (size_t)index[1] * CF_VERTEX_FLOATS, CF_VERTEX_FLOATS * sizeof(float) );
        for (i = 1; i < CF_SLOTS; i++)
            if (!(mask & (1u << i))) { memcpy( a + i * 4, c->s.current[i], 16 ); memcpy( b + i * 4, c->s.current[i], 16 ); }
        cf_mat_vec( clip, mvp, a );
        cf_window_coords( clip, from );
        wa = clip[3];
        cf_mat_vec( clip, mvp, b );
        cf_window_coords( clip, to );
        wb = clip[3];
        if (mode == 0x0001) length = 0;
        a[28] = length * wa; a[29] = wa;
        length += fmaxf( fabsf( to[0] - from[0] ), fabsf( to[1] - from[1] ) );
        b[28] = length * wb; b[29] = wb;
        n += 2;
    }
    *out_count = n;
    return out;
}

static BOOL cf_on_cpu( const struct compat *c, GLenum mode )
{
    if (c->render_mode != 0x1C00) return TRUE;
    return c->s.line_stipple && mode >= 0x0001 && mode <= 0x0003 && !c->program &&
           !c->s.vertex_program && !c->s.fragment_program;
}

static void cf_index( double v ) { CF_CHECK(); c->s.index = (float)v; }
static void cf_glIndexd( GLdouble v ) { cf_index( v ); }
static void cf_glIndexf( GLfloat v ) { cf_index( v ); }
static void cf_glIndexi( GLint v ) { cf_index( v ); }
static void cf_glIndexs( GLshort v ) { cf_index( v ); }
static void cf_glIndexub( GLubyte v ) { cf_index( v ); }
static void cf_glIndexdv( const GLdouble *v ) { cf_index( v[0] ); }
static void cf_glIndexfv( const GLfloat *v ) { cf_index( v[0] ); }
static void cf_glIndexiv( const GLint *v ) { cf_index( v[0] ); }
static void cf_glIndexsv( const GLshort *v ) { cf_index( v[0] ); }
static void cf_glIndexubv( const GLubyte *v ) { cf_index( v[0] ); }
static void cf_glIndexMask( GLuint mask ) { (void)mask; }
static void cf_glClearIndex( GLfloat v ) { (void)v; }
