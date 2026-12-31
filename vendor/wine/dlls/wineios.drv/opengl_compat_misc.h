static void cf_raster_pos( float x, float y, float z, float w )
{
    float v[4] = { x, y, z, w }, eye[4], clip[4], f[4];
    GLint vp[4];
    GLfloat range[2];
    int i;
    CF_CHECK();
    CF_LIST_IF( c, CFL_RASTER_POS, 4, v, 0 );
    cf_mat_vec( eye, CF_TOP( &c->modelview ), v );
    cf_mat_vec( clip, CF_TOP( &c->projection ), eye );
    for (i = 0; i < 3; i++) if (clip[i] < -clip[3] || clip[i] > clip[3]) { c->s.raster_valid = FALSE; return; }
    if (clip[3] == 0) { c->s.raster_valid = FALSE; return; }
    es.GetIntegerv( 0x0BA2 , vp );
    es.GetFloatv( 0x0B70 , range );
    for (i = 0; i < 3; i++) f[i] = clip[i] / clip[3];
    c->s.raster[0] = vp[0] + (f[0] + 1) * 0.5f * vp[2];
    c->s.raster[1] = vp[1] + (f[1] + 1) * 0.5f * vp[3];
    c->s.raster[2] = range[0] + (f[2] + 1) * 0.5f * (range[1] - range[0]);
    c->s.raster[3] = 1;
    c->s.raster_valid = TRUE;
    memcpy( c->s.raster_color, c->s.current[CF_COLOR], 16 );
    if (c->render_mode == 0x1C02) cf_name_hit( c, c->s.raster[2] );
}

static void cf_window_pos( float x, float y, float z, float w )
{
    (void)w;
    CF_CHECK();
    c->s.raster[0] = x; c->s.raster[1] = y; c->s.raster[2] = z < 0 ? 0 : z > 1 ? 1 : z; c->s.raster[3] = 1;
    c->s.raster_valid = TRUE;
    memcpy( c->s.raster_color, c->s.current[CF_COLOR], 16 );
    if (c->render_mode == 0x1C02) cf_name_hit( c, c->s.raster[2] );
}

static const char cf_blit_vs[] =
    "#version 300 es\nout vec2 uv;\nuniform float depth;\nvoid main()\n{\n  vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
    "  uv = p;\n  gl_Position = vec4(p * 2.0 - 1.0, depth, 1.0);\n}\n";
static const char cf_blit_fs[] =
    "#version 300 es\nprecision highp float;\nin vec2 uv;\nuniform sampler2D tex;\nuniform vec4 color;\nuniform int bitmap;\n"
    "uniform int igx_AlphaFunc;\nuniform float igx_AlphaRef;\nout vec4 o;\nvoid main()\n{\n  vec4 t = texture(tex, uv);\n"
    "  if (bitmap != 0) { if (t.a < 0.5) discard; t = color; }\n"
    "  if (igx_AlphaFunc != 0) {\n    float a = t.a, r = igx_AlphaRef;\n"
    "    bool pass = igx_AlphaFunc == 2 ? a < r : igx_AlphaFunc == 3 ? a == r : igx_AlphaFunc == 4 ? a <= r :\n"
    "                igx_AlphaFunc == 5 ? a > r : igx_AlphaFunc == 6 ? a != r : igx_AlphaFunc == 7 ? a >= r : igx_AlphaFunc == 8;\n"
    "    if (!pass) discard;\n  }\n  o = t;\n}\n";

static void cf_blit( struct compat *c, const void *rgba, int width, int height, float x, float y, float w, float h, BOOL bitmap )
{
    GLint vp[4], unit = 0, texture = 0, vao = c->vao, sampler_unit = 0;
    GLboolean cull = es.IsEnabled( 0x0B44 );

    if (ios_core->discard || width <= 0 || height <= 0) return;
    if (!c->blit_program)
    {
        c->blit_program = cf_link_pair( cf_blit_vs, cf_blit_fs );
        cfes_GenVertexArrays( 1, &c->blit_vao );
        es.GenTextures( 1, &c->blit_texture );
    }
    es.GetIntegerv( 0x0BA2, vp );
    es.GetIntegerv( 0x84E0 , &unit );
    cfes_ActiveTexture( 0x84C0 );
    es.GetIntegerv( 0x8069, &texture );
    es.GetIntegerv( 0x8919 , &sampler_unit );
    if (sampler_unit) es.BindSampler( 0, 0 );
    es.BindTexture( GL_TEXTURE_2D, c->blit_texture );
    cf_upload_rgba8( GL_TEXTURE_2D, 0, 0, 0, width, height, rgba, FALSE );
    es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
    es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
    es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
    es.TexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
    es.UseProgram( c->blit_program );
    cfes_Uniform1f( es.GetUniformLocation( c->blit_program, "depth" ), c->s.raster[2] * 2 - 1 );
    cf_uniform4( es.GetUniformLocation( c->blit_program, "color" ), c->s.raster_color );
    cfes_Uniform1i( es.GetUniformLocation( c->blit_program, "bitmap" ), bitmap );
    cfes_Uniform1i( es.GetUniformLocation( c->blit_program, "igx_AlphaFunc" ),
                    c->s.alpha_test && c->s.alpha_func != 0x0207 ? (int)c->s.alpha_func - 0x0200 + 1 : 0 );
    cfes_Uniform1f( es.GetUniformLocation( c->blit_program, "igx_AlphaRef" ), c->s.alpha_ref );
    if (w < 0) { x += w; w = -w; }
    if (h < 0) { y += h; h = -h; }
    cfes_Viewport( (GLint)floorf( x + 0.5f ), (GLint)floorf( y + 0.5f ), (GLsizei)(w + 0.5f), (GLsizei)(h + 0.5f) );
    if (cull) es.Disable( 0x0B44 );
    cfes_BindVertexArray( c->blit_vao );
    es.DrawArrays( 0x0005, 0, 4 );
    cfes_BindVertexArray( vao );
    if (cull) es.Enable( 0x0B44 );
    cfes_Viewport( vp[0], vp[1], vp[2], vp[3] );
    es.UseProgram( c->program );
    es.BindTexture( GL_TEXTURE_2D, texture );
    if (sampler_unit) es.BindSampler( 0, sampler_unit );
    cfes_ActiveTexture( unit );
}

static unsigned char *cf_bitmap_pixels( GLsizei width, GLsizei height, const GLubyte *bitmap )
{
    GLint align = 4, row_length = 0;
    unsigned char *out;
    size_t stride;
    BOOL mapped = FALSE;
    const unsigned char *src;
    int x, y;

    es.GetIntegerv( 0x0CF5, &align );
    es.GetIntegerv( 0x0CF2, &row_length );
    stride = (((size_t)(row_length ? row_length : width) + 7) / 8 + align - 1) / align * align;
    if (width <= 0 || height <= 0 || !(src = core_unpack_source( bitmap, stride * height, &mapped ))) return NULL;
    if ((out = calloc( (size_t)width * height, 4 )))
        for (y = 0; y < height; y++)
            for (x = 0; x < width; x++)
                if (src[y * stride + x / 8] & (0x80 >> (x & 7))) out[((size_t)y * width + x) * 4 + 3] = 255;
    core_unpack_done( mapped );
    return out;
}

static void cf_bitmap_rgba( struct compat *c, int width, int height, const float *f, const void *pixels )
{
    if (!c->s.raster_valid) return;
    if (c->render_mode != 0x1C00) cf_feed_raster( c, 0x0704 );
    else if (pixels) cf_blit( c, pixels, width, height, floorf( c->s.raster[0] - f[0] ), floorf( c->s.raster[1] - f[1] ), width, height, TRUE );
    c->s.raster[0] += f[2];
    c->s.raster[1] += f[3];
}

static void cf_glBitmap( GLsizei width, GLsizei height, GLfloat xorig, GLfloat yorig, GLfloat xmove, GLfloat ymove,
                         const GLubyte *bitmap )
{
    float f[4] = { xorig, yorig, xmove, ymove };
    unsigned char *pixels;
    CF_CHECK();
    if (width < 0 || height < 0) { core_error( GL_INVALID_VALUE ); return; }
    pixels = bitmap ? cf_bitmap_pixels( width, height, bitmap ) : NULL;
    if (CF_RECORDING(c))
    {
        struct cf_cmd *cmd = cf_record( c, CFL_BITMAP );
        if (cmd)
        {
            cmd->i[0] = width; cmd->i[1] = height;
            memcpy( cmd->f, f, sizeof(f) );
            if (pixels && (cmd->blob = malloc( (size_t)width * height * 4 ))) memcpy( cmd->blob, pixels, (size_t)width * height * 4 );
        }
        if (c->list_mode == 0x1300) { free( pixels ); return; }
    }
    cf_bitmap_rgba( c, width, height, f, pixels );
    free( pixels );
}

static void cf_glPixelZoom( GLfloat x, GLfloat y ) { CF_CHECK(); c->s.zoom[0] = x; c->s.zoom[1] = y; }

static void cf_draw_pixels( struct compat *c, int width, int height, const void *rgba )
{
    if (!c->s.raster_valid) return;
    if (c->render_mode != 0x1C00) cf_feed_raster( c, 0x0705 );
    else cf_blit( c, rgba, width, height, c->s.raster[0], c->s.raster[1], width * c->s.zoom[0], height * c->s.zoom[1], FALSE );
}

static void cf_glDrawPixels( GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels )
{
    unsigned char *data;
    CF_CHECK();
    if (width < 0 || height < 0) { core_error( GL_INVALID_VALUE ); return; }
    if (!width || !height || (!c->s.raster_valid && !CF_RECORDING(c))) return;
    if (!(data = cf_to_rgba8( width, height, format, type, pixels )))
    {
        CORE_UNPROVIDED( "glDrawPixels of depth, stencil or this pixel type" );
        return;
    }
    if (CF_RECORDING(c))
    {
        struct cf_cmd *cmd = cf_record( c, CFL_DRAW_PIXELS );
        if (cmd)
        {
            cmd->i[0] = width; cmd->i[1] = height;
            if ((cmd->blob = malloc( (size_t)width * height * 4 ))) memcpy( cmd->blob, data, (size_t)width * height * 4 );
        }
        if (c->list_mode == 0x1300) { free( data ); return; }
    }
    cf_draw_pixels( c, width, height, data );
    free( data );
}

static void cf_glCopyPixels( GLint x, GLint y, GLsizei width, GLsizei height, GLenum type )
{
    GLint row = 0, align = 4, pack = 0;
    void *data;
    CF_CHECK();
    CF_LIST_I( c, CFL_COPY_PIXELS, x, y, width, height, type );
    if (type != 0x1800 ) { CORE_UNPROVIDED( "glCopyPixels of depth or stencil" ); return; }
    if (width <= 0 || height <= 0 || !c->s.raster_valid) return;
    if (c->render_mode != 0x1C00) { cf_feed_raster( c, 0x0706 ); return; }
    if (!(data = malloc( (size_t)width * height * 4 ))) return;
    es.GetIntegerv( 0x0D02, &row ); es.GetIntegerv( 0x0D05, &align ); es.GetIntegerv( 0x88ED , &pack );
    cfes_PixelStorei( 0x0D02, 0 ); cfes_PixelStorei( 0x0D05, 4 );
    if (pack) es.BindBuffer( 0x88EB, 0 );
    cfes_ReadPixels( x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, data );
    if (pack) es.BindBuffer( 0x88EB, pack );
    cfes_PixelStorei( 0x0D02, row ); cfes_PixelStorei( 0x0D05, align );
    cf_blit( c, data, width, height, c->s.raster[0], c->s.raster[1], width * c->s.zoom[0], height * c->s.zoom[1], FALSE );
    free( data );
}

#include "opengl_compat_pipe.h"

static void cf_save_es( struct cf_saved_es *e )
{
    GLint i;
    e->blend = es.IsEnabled( 0x0BE2 ); e->depth_test = es.IsEnabled( 0x0B71 ); e->cull = es.IsEnabled( 0x0B44 );
    e->scissor_test = es.IsEnabled( 0x0C11 ); e->stencil_test = es.IsEnabled( 0x0B90 ); e->poly_offset = es.IsEnabled( 0x8037 );
    e->dither = es.IsEnabled( 0x0BD0 );
    es.GetBooleanv( 0x0B72, &e->depth_mask ); es.GetBooleanv( 0x0C23, e->color_mask );
    es.GetIntegerv( 0x80C9, &e->blend_src_rgb ); es.GetIntegerv( 0x80C8, &e->blend_dst_rgb );
    es.GetIntegerv( 0x80CB, &e->blend_src_a ); es.GetIntegerv( 0x80CA, &e->blend_dst_a );
    es.GetIntegerv( 0x8009, &e->blend_eq_rgb ); es.GetIntegerv( 0x883D, &e->blend_eq_a );
    es.GetIntegerv( 0x0B74, &e->depth_func ); es.GetIntegerv( 0x0B45, &e->cull_face ); es.GetIntegerv( 0x0B46, &e->front_face );
    es.GetIntegerv( 0x0BA2, e->viewport ); es.GetIntegerv( 0x0C10, e->scissor );
    es.GetIntegerv( 0x0B92, &e->stencil_func ); es.GetIntegerv( 0x0B97, &e->stencil_ref ); es.GetIntegerv( 0x0B93, &e->stencil_mask );
    es.GetIntegerv( 0x0B98, &e->stencil_write ); es.GetIntegerv( 0x0B94, &e->stencil_fail ); es.GetIntegerv( 0x0B95, &e->stencil_zfail );
    es.GetIntegerv( 0x0B96, &e->stencil_zpass );
    es.GetFloatv( 0x0C22, e->clear_color ); es.GetFloatv( 0x0B21, &e->line_width ); es.GetFloatv( 0x0B73, &e->clear_depth );
    es.GetFloatv( 0x8038, &e->offset_factor ); es.GetFloatv( 0x2A00, &e->offset_units );
    es.GetFloatv( 0x8005, e->blend_color ); es.GetFloatv( 0x0B70, e->depth_range );
    es.GetIntegerv( 0x84E0, &e->active_texture );
}

static void cf_toggle( GLenum cap, GLboolean on ) { if (on) es.Enable( cap ); else es.Disable( cap ); }

static void cf_glPushAttrib( GLbitfield mask )
{
    struct cf_attrib_entry *e;
    CF_CHECK();
    CF_LIST_I( c, CFL_PUSH_ATTRIB, mask );
    if (c->attrib_depth == (int)ARRAY_SIZE(c->attribs)) { core_error( 0x0503 ); return; }
    if (!(e = c->attribs[c->attrib_depth]) && !(e = c->attribs[c->attrib_depth] = malloc( sizeof(*e) ))) return;
    e->mask = mask;
    e->state = c->s;
    cf_save_es( &e->es );
    memcpy( e->bound, c->bound, sizeof(e->bound) );
    e->list_base = c->list_base;
    c->attrib_depth++;
}

static void cf_glPopAttrib(void)
{
    struct cf_attrib_entry *a;
    const struct cf_state *o;
    const struct cf_saved_es *e;
    struct cf_state *s;
    GLbitfield m;
    int i;
    CF_CHECK();
    CF_LIST_I( c, CFL_POP_ATTRIB, 0 );
    if (!c->attrib_depth) { core_error( 0x0504 ); return; }
    a = c->attribs[--c->attrib_depth];
    m = a->mask; o = &a->state; e = &a->es; s = &c->s;
#define KEEP(f) s->f = o->f
#define KEEPA(f) memcpy( s->f, o->f, sizeof(s->f) )
    if (m & 0x1) { KEEPA(current); KEEPA(raster); KEEPA(raster_color); KEEP(raster_valid); for (i = 1; i < CF_SLOTS; i++) cfes_VertexAttrib4fv( i, s->current[i] ); }
    if (m & 0x2) { KEEP(point_size); KEEP(point_min); KEEP(point_max); KEEPA(point_att); KEEP(point_sprite); core_glPointSize( s->point_size ); }
    if (m & 0x4) { KEEP(line_stipple); KEEP(stipple_factor); KEEP(stipple_pattern); cfes_LineWidth( e->line_width ); }
    if (m & 0x10) KEEPA(stipple);
    if (m & 0x200) KEEPA(clear_accum);
    if (m & 0x10000) { KEEPA(maps_on); KEEPA(grid); KEEP(auto_normal); }
    if (m & 0x20000) c->list_base = a->list_base;
    if (m & 0x8)
    {
        KEEP(polygon_mode); KEEP(polygon_stipple);
        cf_toggle( 0x0B44, e->cull ); cfes_CullFace( e->cull_face ); cfes_FrontFace( e->front_face );
        cf_toggle( 0x8037, e->poly_offset ); cfes_PolygonOffset( e->offset_factor, e->offset_units );
        core_glPolygonMode( GL_FRONT_AND_BACK_, s->polygon_mode );
    }
    if (m & 0x20) KEEPA(zoom);
    if (m & 0x40)
    {
        KEEP(lighting); KEEP(color_material); KEEP(cm_face); KEEP(cm_mode); KEEP(lights_on); KEEPA(lights); KEEPA(material);
        KEEPA(model_ambient); KEEP(two_side); KEEP(local_viewer); KEEP(separate_specular); KEEP(shade_model);
    }
    if (m & 0x80) { KEEP(fog); KEEP(fog_mode); KEEP(fog_density); KEEP(fog_start); KEEP(fog_end); KEEPA(fog_color); KEEP(fog_coord_src); }
    if (m & 0x100) { cf_toggle( 0x0B71, e->depth_test ); cfes_DepthFunc( e->depth_func ); cfes_DepthMask( e->depth_mask ); es.ClearDepthf( e->clear_depth ); }
    if (m & 0x400)
    {
        cf_toggle( 0x0B90, e->stencil_test ); cfes_StencilFunc( e->stencil_func, e->stencil_ref, e->stencil_mask );
        cfes_StencilOp( e->stencil_fail, e->stencil_zfail, e->stencil_zpass ); cfes_StencilMask( e->stencil_write );
    }
    if (m & 0x800) { core_glViewport( e->viewport[0], e->viewport[1], e->viewport[2], e->viewport[3] ); core_depth_range_all( e->depth_range[0], e->depth_range[1] ); }
    if (m & 0x1000) { KEEP(matrix_mode); KEEP(normalize); KEEP(rescale); KEEP(clips_on); KEEPA(clip); }
    if (m & 0x2000)
    {
        KEEP(lighting); KEEP(color_material); KEEP(normalize); KEEP(rescale); KEEP(fog); KEEP(alpha_test); KEEP(two_side);
        KEEP(point_sprite); KEEP(line_stipple); KEEP(polygon_stipple); KEEP(color_logic_op); KEEP(lights_on); KEEP(clips_on);
        KEEP(vertex_program); KEEP(fragment_program); KEEP(auto_normal); KEEPA(maps_on);
        for (i = 0; i < CF_UNITS; i++) { s->units[i].enabled = o->units[i].enabled; s->units[i].gen_enabled = o->units[i].gen_enabled; }
        cf_toggle( 0x0BE2, e->blend ); cf_toggle( 0x0B71, e->depth_test ); cf_toggle( 0x0B44, e->cull );
        cf_toggle( 0x0C11, e->scissor_test ); cf_toggle( 0x0B90, e->stencil_test ); cf_toggle( 0x8037, e->poly_offset );
        cf_toggle( 0x0BD0, e->dither );
    }
    if (m & 0x4000)
    {
        KEEP(alpha_test); KEEP(alpha_func); KEEP(alpha_ref); KEEP(color_logic_op); KEEP(logic_op);
        core_glLogicOp( s->logic_op );
        cf_toggle( 0x0BE2, e->blend ); cf_toggle( 0x0BD0, e->dither );
        cfes_BlendFuncSeparate( e->blend_src_rgb, e->blend_dst_rgb, e->blend_src_a, e->blend_dst_a );
        cfes_BlendEquationSeparate( e->blend_eq_rgb, e->blend_eq_a );
        cfes_BlendColor( e->blend_color[0], e->blend_color[1], e->blend_color[2], e->blend_color[3] );
        cfes_ColorMask( e->color_mask[0], e->color_mask[1], e->color_mask[2], e->color_mask[3] );
        cfes_ClearColor( e->clear_color[0], e->clear_color[1], e->clear_color[2], e->clear_color[3] );
    }
    if (m & 0x80000) { cf_toggle( 0x0C11, e->scissor_test ); core_glScissor( e->scissor[0], e->scissor[1], e->scissor[2], e->scissor[3] ); }
    if (m & 0x40000)
    {
        KEEPA(units);
        for (i = 0; i < CF_UNITS; i++)
        {
            for (int t = 0; t < CF_TARGETS; t++)
            {
                if (c->bound[i][t] == a->bound[i][t]) continue;
                cfes_ActiveTexture( 0x84C0 + i );
                c->active_unit = i;
                core_glBindTexture( cf_targets[t], a->bound[i][t] );
                c->bound[i][t] = a->bound[i][t];
            }
        }
        cfes_ActiveTexture( e->active_texture );
        c->active_unit = e->active_texture - 0x84C0;
    }
#undef KEEP
#undef KEEPA
    if (m & (0x2000 | 0x4000)) core_cap_own( 0x0BF2, TRUE, s->color_logic_op, NULL );
    CF_DIRTY( c );
}

static void cf_glPushClientAttrib( GLbitfield mask )
{
    static const GLenum pixel[8] = { 0x0CF5, 0x0CF2, 0x0CF3, 0x0CF4, 0x0D05, 0x0D02, 0x0D03, 0x0D04 };
    struct cf_client_entry *e;
    struct cf_vao *v;
    int i;
    CF_CHECK();
    if (c->client_depth == (int)ARRAY_SIZE(c->clients)) { core_error( 0x0503 ); return; }
    e = &c->clients[c->client_depth++];
    e->mask = mask;
    if ((v = cf_vao_get( c, c->vao ))) e->vao = *v;
    es.GetIntegerv( 0x8894, (GLint *)&e->array_buffer );
    es.GetIntegerv( 0x8895, (GLint *)&e->element_buffer );
    e->client_unit = c->client_unit;
    for (i = 0; i < 8; i++) es.GetIntegerv( pixel[i], &e->pixel[i] );
}

static void cf_glPopClientAttrib(void)
{
    static const GLenum pixel[8] = { 0x0CF5, 0x0CF2, 0x0CF3, 0x0CF4, 0x0D05, 0x0D02, 0x0D03, 0x0D04 };
    struct cf_client_entry *e;
    struct cf_vao *v;
    int i;
    CF_CHECK();
    if (!c->client_depth) { core_error( 0x0504 ); return; }
    e = &c->clients[--c->client_depth];
    if (e->mask & 0x1) for (i = 0; i < 8; i++) cfes_PixelStorei( pixel[i], e->pixel[i] );
    if (!(e->mask & 0x2)) return;
    c->vao = e->vao.name;
    cfes_BindVertexArray( c->vao );
    if ((v = cf_vao_get( c, c->vao )))
    {
        for (i = 0; i < CF_SLOTS; i++)
        {
            if (v->a[i].enabled && !e->vao.a[i].enabled) cfes_DisableVertexAttribArray( i );
            v->a[i] = e->vao.a[i];
        }
    }
    es.BindBuffer( 0x8892, e->array_buffer );
    es.BindBuffer( 0x8893, e->element_buffer );
    c->client_unit = e->client_unit;
}

static struct cf_lists *cf_share_lists(void)
{
    struct ios_core_share *share = ios_core->share;
    pthread_mutex_lock( &share->lock );
    if (!share->compat_lists && (share->compat_lists = calloc( 1, sizeof(struct cf_lists) )))
        ((struct cf_lists *)share->compat_lists)->next_name = 1;
    pthread_mutex_unlock( &share->lock );
    return share->compat_lists;
}

static struct cf_list *cf_find_list( GLuint name, BOOL create )
{
    struct cf_lists *lists = cf_share_lists();
    struct cf_list *l;
    if (!lists) return NULL;
    pthread_mutex_lock( &ios_core->share->lock );
    for (l = lists->list[name % 256]; l; l = l->next) if (l->name == name) break;
    if (!l && create && (l = calloc( 1, sizeof(*l) )))
    {
        l->name = name;
        l->next = lists->list[name % 256];
        lists->list[name % 256] = l;
        if (name >= lists->next_name) lists->next_name = name + 1;
    }
    pthread_mutex_unlock( &ios_core->share->lock );
    return l;
}

static void cf_list_clear( struct cf_list *l )
{
    int i;
    for (i = 0; i < l->count; i++)
    {
        if (l->cmds[i].op == CFL_BEGIN_END && l->cmds[i].i[3]) es.DeleteBuffers( 1, (GLuint *)&l->cmds[i].i[3] );
        free( l->cmds[i].blob );
    }
    free( l->cmds );
    l->cmds = NULL;
    l->count = l->capacity = 0;
}

static GLuint cf_glGenLists( GLsizei range )
{
    struct cf_lists *lists;
    GLuint first, i;
    CF_GET( 0 );
    if (range <= 0 || !(lists = cf_share_lists())) return 0;
    first = lists->next_name;
    for (i = 0; i < (GLuint)range; i++) if (!cf_find_list( first + i, TRUE )) return 0;
    return first;
}
static GLboolean cf_glIsList( GLuint list )
{
    CF_GET( GL_FALSE );
    return !!cf_find_list( list, FALSE );
}
static void cf_glDeleteLists( GLuint first, GLsizei range )
{
    struct cf_lists *lists;
    GLsizei i;
    CF_CHECK();
    if (!(lists = cf_share_lists())) return;
    for (i = 0; i < range; i++)
    {
        struct cf_list **at, *l;
        pthread_mutex_lock( &ios_core->share->lock );
        for (at = &lists->list[(first + i) % 256]; (l = *at); at = &l->next)
            if (l->name == first + i) { *at = l->next; break; }
        pthread_mutex_unlock( &ios_core->share->lock );
        if (l) { cf_list_clear( l ); free( l ); }
    }
}
static void cf_glNewList( GLuint list, GLenum mode )
{
    CF_CHECK();
    if (!list) { core_error( GL_INVALID_VALUE ); return; }
    if (mode != 0x1300 && mode != 0x1301) { core_error( GL_INVALID_ENUM ); return; }
    if (c->compiling || c->in_begin) { core_error( GL_INVALID_OPERATION ); return; }
    if (!(c->compiling = calloc( 1, sizeof(*c->compiling) ))) return;
    c->compiling->name = list;
    c->list_mode = mode;
}
static void cf_glEndList(void)
{
    struct cf_list *l, *done;
    CF_CHECK();
    if (!(done = c->compiling)) { core_error( GL_INVALID_OPERATION ); return; }
    c->compiling = NULL;
    if ((l = cf_find_list( done->name, TRUE )))
    {
        cf_list_clear( l );
        l->cmds = done->cmds; l->count = done->count; l->capacity = done->capacity;
    }
    free( done );
}
static void cf_glListBase( GLuint base )
{
    CF_CHECK();
    CF_LIST_I( c, CFL_LIST_BASE, base );
    c->list_base = base;
}

static void cf_replay( struct compat *c, struct cf_cmd *m )
{
    const int *i = m->i;
    const float *f = m->f;
    switch (m->op)
    {
    case CFL_BEGIN_END:
    {
        const float *data = m->blob, *last = data + (size_t)i[2] * CF_VERTEX_FLOATS;
        int s;
        if (!m->i[3] && i[2])
        {
            GLint saved = 0;
            GLuint buffer = 0;
            es.GetIntegerv( 0x8894, &saved );
            es.GenBuffers( 1, &buffer );
            es.BindBuffer( 0x8892, buffer );
            es.BufferData( 0x8892, (GLsizeiptr)i[2] * CF_VERTEX_FLOATS * sizeof(float), data, 0x88E4 );
            es.BindBuffer( 0x8892, saved );
            m->i[3] = buffer;
        }
        for (s = 1; s < CF_SLOTS; s++) if (!(i[1] & (1u << s))) cfes_VertexAttrib4fv( s, c->s.current[s] );
        c->draw_ops = (const struct cf_matop *)(data + ((size_t)i[2] + 1) * CF_VERTEX_FLOATS);
        c->draw_op_count = i[4];
        cf_draw_immediate( c, i[0], i[1], data, m->i[3], i[2] );
        for (s = 1; s < CF_SLOTS; s++)
            if (i[1] & (1u << s)) { memcpy( c->s.current[s], last + s * 4, 16 ); cfes_VertexAttrib4fv( s, c->s.current[s] ); }
        CF_DIRTY( c );
        break;
    }
    case CFL_ATTRIB: cf_attrib( i[0], f[0], f[1], f[2], f[3] ); break;
    case CFL_MATRIX_MODE: cf_glMatrixMode( i[0] ); break;
    case CFL_LOAD_MATRIX: cf_load_matrix( f ); break;
    case CFL_MULT_MATRIX: cf_mult_matrix( f ); break;
    case CFL_PUSH_MATRIX: cf_glPushMatrix(); break;
    case CFL_POP_MATRIX: cf_glPopMatrix(); break;
    case CFL_ENABLE: cf_enable( i[0], TRUE ); break;
    case CFL_DISABLE: cf_enable( i[0], FALSE ); break;
    case CFL_BIND_TEXTURE: cf_glBindTexture( i[0], i[1] ); break;
    case CFL_ACTIVE_TEXTURE: cf_glActiveTexture( i[0] ); break;
    case CFL_MATERIAL: cf_material( i[0], i[1], f ); break;
    case CFL_LIGHT: cf_light( i[0], i[1], f ); break;
    case CFL_LIGHT_MODEL: cf_light_model( i[0], f ); break;
    case CFL_FOG: cf_fog( i[0], f ); break;
    case CFL_TEX_ENV: cf_tex_env( i[0], i[1], f ); break;
    case CFL_TEX_GEN: cf_tex_gen( i[0], i[1], f ); break;
    case CFL_BLEND_FUNC: cf_glBlendFunc( i[0], i[1] ); break;
    case CFL_BLEND_SEPARATE: cf_glBlendFuncSeparate( i[0], i[1], i[2], i[3] ); break;
    case CFL_ALPHA_FUNC: cf_glAlphaFunc( i[0], f[0] ); break;
    case CFL_DEPTH_FUNC: cf_glDepthFunc( i[0] ); break;
    case CFL_DEPTH_MASK: cf_glDepthMask( i[0] ); break;
    case CFL_SHADE_MODEL: cf_glShadeModel( i[0] ); break;
    case CFL_POLYGON_MODE: cf_glPolygonMode( i[0], i[1] ); break;
    case CFL_CULL_FACE: cf_glCullFace( i[0] ); break;
    case CFL_FRONT_FACE: cf_glFrontFace( i[0] ); break;
    case CFL_LINE_WIDTH: cf_glLineWidth( f[0] ); break;
    case CFL_POINT_SIZE: cf_glPointSize( f[0] ); break;
    case CFL_TEX_PARAMETER: cf_tex_parameter( i[0], i[1], i[2] ); break;
    case CFL_USE_PROGRAM: cf_glUseProgram( i[0] ); break;
    case CFL_CLEAR: cf_glClear( i[0] ); break;
    case CFL_CLEAR_COLOR: cf_glClearColor( f[0], f[1], f[2], f[3] ); break;
    case CFL_COLOR_MASK: cf_glColorMask( i[0], i[1], i[2], i[3] ); break;
    case CFL_BITMAP: cf_bitmap_rgba( c, i[0], i[1], f, m->blob ); break;
    case CFL_RASTER_POS: cf_raster_pos( f[0], f[1], f[2], f[3] ); break;
    case CFL_PUSH_ATTRIB: cf_glPushAttrib( i[0] ); break;
    case CFL_POP_ATTRIB: cf_glPopAttrib(); break;
    case CFL_STENCIL_FUNC: cf_glStencilFunc( i[0], i[1], i[2] ); break;
    case CFL_STENCIL_OP: cf_glStencilOp( i[0], i[1], i[2] ); break;
    case CFL_STENCIL_MASK: cf_glStencilMask( i[0] ); break;
    case CFL_VIEWPORT: cf_glViewport( i[0], i[1], i[2], i[3] ); break;
    case CFL_SCISSOR: cf_glScissor( i[0], i[1], i[2], i[3] ); break;
    case CFL_POLYGON_OFFSET: cf_glPolygonOffset( f[0], f[1] ); break;
    case CFL_COLOR_MATERIAL: cf_glColorMaterial( i[0], i[1] ); break;
    case CFL_CLIP_PLANE: cf_clip_plane( i[0], f ); break;
    case CFL_DRAW_BUFFER: cf_glDrawBuffer( i[0] ); break;
    case CFL_INIT_NAMES: case CFL_PUSH_NAME: case CFL_POP_NAME: case CFL_LOAD_NAME: cf_names( c, m->op, i[0] ); break;
    case CFL_PASS_THROUGH: cf_glPassThrough( f[0] ); break;
    case CFL_ACCUM: cf_glAccum( i[0], f[0] ); break;
    case CFL_CLEAR_ACCUM: cf_glClearAccum( f[0], f[1], f[2], f[3] ); break;
    case CFL_LINE_STIPPLE: cf_glLineStipple( i[0], i[1] ); break;
    case CFL_LOGIC_OP: cf_glLogicOp( i[0] ); break;
    case CFL_POLYGON_STIPPLE: if (m->blob) cf_stipple_rows( c, m->blob ); break;
    case CFL_MAP_GRID: cf_map_grid( i[0], i[1], f[0], f[1], i[2], f[2], f[3] ); break;
    case CFL_MAP: if (m->blob) cf_define_map( i[0], f[0], f[1], i[1], f[2], f[3], i[2], m->blob ); break;
    case CFL_DRAW_PIXELS: if (m->blob) cf_draw_pixels( c, i[0], i[1], m->blob ); break;
    case CFL_COPY_PIXELS: cf_glCopyPixels( i[0], i[1], i[2], i[3], i[4] ); break;
    }
}

static void cf_call( struct compat *c, GLuint name )
{
    struct cf_list *l = cf_find_list( name, FALSE );
    int i;
    if (!l || c->replay_depth >= 64) return;
    c->replay_depth++;
    for (i = 0; i < l->count; i++)
    {
        if (l->cmds[i].op == CFL_CALL_LIST) cf_call( c, l->cmds[i].i[0] );
        else if (l->cmds[i].op == CFL_CALL_OFFSET) cf_call( c, c->list_base + l->cmds[i].i[0] );
        else cf_replay( c, &l->cmds[i] );
    }
    c->replay_depth--;
}

static void cf_glCallList( GLuint list )
{
    CF_CHECK();
    CF_LIST_I( c, CFL_CALL_LIST, list );
    cf_call( c, list );
}

static void cf_glCallLists( GLsizei n, GLenum type, const void *lists )
{
    const unsigned char *p = lists;
    GLsizei i;
    CF_CHECK();
    for (i = 0; i < n; i++)
    {
        GLint v;
        switch (type)
        {
        case GL_BYTE: v = ((const signed char *)p)[i]; break;
        case GL_UNSIGNED_BYTE: v = p[i]; break;
        case GL_SHORT: v = ((const short *)p)[i]; break;
        case GL_UNSIGNED_SHORT: v = ((const unsigned short *)p)[i]; break;
        case GL_INT: case GL_UNSIGNED_INT: v = ((const int *)p)[i]; break;
        case GL_FLOAT: v = (GLint)((const float *)p)[i]; break;
        case 0x1407: v = p[2 * i] * 256 + p[2 * i + 1]; break;
        case 0x1408: v = p[3 * i] * 65536 + p[3 * i + 1] * 256 + p[3 * i + 2]; break;
        case 0x1409: v = (p[4 * i] << 24) + (p[4 * i + 1] << 16) + (p[4 * i + 2] << 8) + p[4 * i + 3]; break;
        default: core_error( GL_INVALID_ENUM ); return;
        }
        if (CF_RECORDING(c))
        {
            struct cf_cmd *cmd = cf_record( c, CFL_CALL_OFFSET );
            if (cmd) cmd->i[0] = v;
            if (c->list_mode == 0x1300) continue;
        }
        cf_call( c, c->list_base + v );
    }
}

static int cf_arb_error_pos( const struct compat *c );
static const char *cf_arb_error( const struct compat *c );

static int cf_get( struct compat *c, GLenum pname, double *out )
{
    const struct cf_state *s = &c->s;
    const float *f = NULL;
    BOOL *flag;
    unsigned int *mask, bit;
    int i, n = 0;

#define ONE(v) do { out[0] = (v); return 1; } while (0)
#define VEC(v, count) do { f = (v); n = (count); goto vec; } while (0)
    if (cf_cap( c, pname, &flag, &mask, &bit )) ONE( flag ? *flag : !!(*mask & bit) );
    switch (pname)
    {
    case 0x0BA6: VEC( CF_TOP( &c->modelview ), 16 );
    case 0x0BA7: VEC( CF_TOP( &c->projection ), 16 );
    case 0x0BA8: VEC( CF_TOP( &c->texture[c->active_unit < CF_UNITS ? c->active_unit : 0] ), 16 );
    case 0x84E3: case 0x84E4: case 0x84E5: case 0x84E6:
    {
        float t[16];
        cf_mat_transpose( t, pname == 0x84E3 ? CF_TOP( &c->modelview ) : pname == 0x84E4 ? CF_TOP( &c->projection ) :
                             pname == 0x84E5 ? CF_TOP( &c->texture[c->active_unit < CF_UNITS ? c->active_unit : 0] ) : CF_TOP( &c->color_matrix ) );
        for (i = 0; i < 16; i++) out[i] = t[i];
        return 16;
    }
    case 0x0BA3: ONE( c->modelview.top + 1 );
    case 0x0BA4: ONE( c->projection.top + 1 );
    case 0x0BA5: ONE( c->texture[c->active_unit < CF_UNITS ? c->active_unit : 0].top + 1 );
    case 0x0D36: case 0x0D38: case 0x0D39: ONE( CF_STACK );
    case 0x0BA0: ONE( s->matrix_mode );
    case 0x0B00: VEC( s->current[CF_COLOR], 4 );
    case 0x8459: VEC( s->current[CF_SECONDARY], 4 );
    case 0x0B02: VEC( s->current[CF_NORMAL], 3 );
    case 0x0B03: VEC( s->current[CF_TEX0 + (c->active_unit < CF_UNITS ? c->active_unit : 0)], 4 );
    case 0x8453: ONE( s->current[CF_FOG][0] );
    case 0x0B07: VEC( s->raster, 4 );
    case 0x0B08: ONE( s->raster_valid );
    case 0x0B04: VEC( s->raster_color, 4 );
    case 0x0BC1: ONE( s->alpha_func );
    case 0x0BC2: ONE( s->alpha_ref );
    case 0x0B54: ONE( s->shade_model );
    case 0x0B65: ONE( s->fog_mode );
    case 0x0B62: ONE( s->fog_density );
    case 0x0B63: ONE( s->fog_start );
    case 0x0B64: ONE( s->fog_end );
    case 0x0B66: VEC( s->fog_color, 4 );
    case 0x0B53: VEC( s->model_ambient, 4 );
    case 0x0B40: out[0] = out[1] = s->polygon_mode; return 2;
    case 0x0B11: ONE( s->point_size );
    case 0x0B30: ONE( s->line_stipple );
    case 0x0BF0: ONE( s->logic_op );
    case 0x0D31: ONE( CF_LIGHTS );
    case 0x0D32: ONE( CF_CLIPS );
    case 0x84E2: case 0x8871: ONE( CF_UNITS );
    case 0x862F: ONE( CF_SLOTS );
    case 0x0D30: ONE( CF_EVAL_ORDER );
    case 0x0D37: ONE( CF_NAMES );
    case 0x0D35: ONE( 16 );
    case 0x0D3B: ONE( 16 );
    case 0x0B31: ONE( 64 );
    case 0x0B32: ONE( c->list_base );
    case 0x0B33: ONE( c->compiling ? c->compiling->name : 0 );
    case 0x864B: ONE( cf_arb_error_pos( c ) );
    case 0x84E1: ONE( 0x84C0 + c->client_unit );
    case 0x0D58: case 0x0D59: case 0x0D5A: case 0x0D5B: ONE( 16 );
    case 0x0B80: VEC( s->clear_accum, 4 );
    case 0x0C40: ONE( c->render_mode );
    case 0x0D70: ONE( c->name_depth );
    case 0x0DF4: ONE( c->select_size );
    case 0x0DF1: ONE( c->feedback_size );
    case 0x0DF2: ONE( c->feedback_type );
    case 0x0B25: ONE( s->stipple_pattern );
    case 0x0B26: ONE( s->stipple_factor );
    case 0x0B01: ONE( s->index );
    case 0x0DD0: out[0] = s->grid[0].u1; out[1] = s->grid[0].u2; return 2;
    case 0x0DD1: ONE( s->grid[0].un );
    case 0x0DD2: out[0] = s->grid[1].u1; out[1] = s->grid[1].u2; out[2] = s->grid[1].v1; out[3] = s->grid[1].v2; return 4;
    case 0x0DD3: out[0] = s->grid[1].un; out[1] = s->grid[1].vn; return 2;
    case 0x0C00: ONE( 0 );
    case 0x0C31: ONE( 1 );
    case 0x0C30: ONE( 0 );
    case 0x0C32: ONE( 1 );
    case 0x0C33: ONE( 0 );
    default: return 0;
    }
vec:
    for (i = 0; i < n; i++) out[i] = f[i];
    return n;
#undef ONE
#undef VEC
}

static void cf_glGetFloatv( GLenum pname, GLfloat *data )
{
    double v[16];
    int i, n;
    if (ios_core->compat && (n = cf_get( ios_core->compat, pname, v ))) for (i = 0; i < n; i++) data[i] = (GLfloat)v[i];
    else core_glGetFloatv( pname, data );
}
static void cf_glGetDoublev( GLenum pname, GLdouble *data )
{
    double v[16];
    int i, n;
    if (ios_core->compat && (n = cf_get( ios_core->compat, pname, v ))) for (i = 0; i < n; i++) data[i] = v[i];
    else core_glGetDoublev( pname, data );
}
static void cf_glGetIntegerv( GLenum pname, GLint *data )
{
    struct compat *c = ios_core->compat;
    double v[16];
    int i, n;
    if (c && pname == GL_CONTEXT_PROFILE_MASK_) { *data = 2; return; }
    if (c && pname == GL_NUM_EXTENSIONS_) { *data = ios_core->extension_count; return; }
    if (c && (n = cf_get( c, pname, v )))
    {
        BOOL color = pname == 0x0B00 || pname == 0x0B66 || pname == 0x0B53;
        for (i = 0; i < n; i++) data[i] = color ? (GLint)(v[i] * 2147483647.0) : (GLint)(v[i] < 0 ? v[i] - 0.5 : v[i] + 0.5);
    }
    else core_glGetIntegerv( pname, data );
}
static void cf_glGetBooleanv( GLenum pname, GLboolean *data )
{
    double v[16];
    int i, n;
    if (ios_core->compat && (n = cf_get( ios_core->compat, pname, v ))) for (i = 0; i < n; i++) data[i] = v[i] != 0;
    else core_glGetBooleanv( pname, data );
}

static void cf_glGetTexEnvfv( GLenum target, GLenum pname, GLfloat *v )
{
    const struct cf_env *e;
    CF_CHECK();
    (void)target;
    if (c->active_unit >= CF_UNITS) return;
    e = &c->s.units[c->active_unit].env;
    switch (pname)
    {
    case 0x2200: *v = (GLfloat)e->mode; break;
    case 0x2201: memcpy( v, e->color, 16 ); break;
    case 0x8571: *v = (GLfloat)e->combine[0]; break;
    case 0x8572: *v = (GLfloat)e->combine[1]; break;
    case 0x8573: *v = e->scale[0]; break;
    case 0x0D1C: *v = e->scale[1]; break;
    default: core_error( GL_INVALID_ENUM ); break;
    }
}
static void cf_glGetTexEnviv( GLenum target, GLenum pname, GLint *v )
{
    GLfloat f[4] = { 0 };
    int i;
    cf_glGetTexEnvfv( target, pname, f );
    for (i = 0; i < (pname == 0x2201 ? 4 : 1); i++) v[i] = pname == 0x2201 ? (GLint)(f[i] * 2147483647.0) : (GLint)f[i];
}
static void cf_glGetLightfv( GLenum light, GLenum pname, GLfloat *v )
{
    const struct cf_light *l;
    CF_CHECK();
    if (light < 0x4000 || light >= 0x4000 + CF_LIGHTS) { core_error( GL_INVALID_ENUM ); return; }
    l = &c->s.lights[light - 0x4000];
    switch (pname)
    {
    case 0x1200: memcpy( v, l->ambient, 16 ); break;
    case 0x1201: memcpy( v, l->diffuse, 16 ); break;
    case 0x1202: memcpy( v, l->specular, 16 ); break;
    case 0x1203: memcpy( v, l->position, 16 ); break;
    case 0x1204: memcpy( v, l->spot_dir, 12 ); break;
    case 0x1205: *v = l->spot_exp; break;
    case 0x1206: *v = l->spot_cutoff; break;
    case 0x1207: case 0x1208: case 0x1209: *v = l->att[pname - 0x1207]; break;
    default: core_error( GL_INVALID_ENUM ); break;
    }
}
static void cf_glGetMaterialfv( GLenum face, GLenum pname, GLfloat *v )
{
    const struct cf_material *m;
    CF_CHECK();
    m = &c->s.material[face == 0x0405];
    switch (pname)
    {
    case 0x1200: memcpy( v, m->ambient, 16 ); break;
    case 0x1201: memcpy( v, m->diffuse, 16 ); break;
    case 0x1202: memcpy( v, m->specular, 16 ); break;
    case 0x1600: memcpy( v, m->emission, 16 ); break;
    case 0x1601: *v = m->shininess; break;
    default: core_error( GL_INVALID_ENUM ); break;
    }
}
static void cf_glGetPointerv( GLenum pname, void **params )
{
    struct compat *c = ios_core->compat;
    struct cf_vao *v;
    int slot = -1;
    if (c)
    {
        if (pname == 0x0DF3) { *params = c->select; return; }
        if (pname == 0x0DF0) { *params = c->feedback; return; }
        if (pname == 0x808E) slot = 0;
        else if (pname == 0x808F) slot = CF_NORMAL;
        else if (pname == 0x8090) slot = CF_COLOR;
        else if (pname == 0x8092) slot = CF_TEX0 + c->client_unit;
        if (slot >= 0 && (v = cf_vao_get( c, c->vao ))) { *params = (void *)v->a[slot].pointer; return; }
    }
    { void (*get)( GLenum, void ** ) = (void *)egl.GetProcAddress( "glGetPointervKHR" ); if (get) get( pname, params ); }
}

static const GLubyte *cf_glGetString( GLenum name )
{
    struct compat *c = ios_core->compat;
    if (!c) return core_glGetString( name );
    switch (name)
    {
    case GL_VERSION: return (const GLubyte *)"4.1.0 iGameCX compatibility (OpenGL ES 3.0 ANGLE Metal)";
    case GL_SHADING_LANGUAGE_VERSION_: return (const GLubyte *)"4.10";
    case GL_EXTENSIONS: return (const GLubyte *)c->extension_string;
    case 0x8874: return (const GLubyte *)cf_arb_error( c );
    default: return core_glGetString( name );
    }
}

static const char *const cf_extensions[] =
{
    "GL_ARB_compatibility", "GL_ARB_multitexture", "GL_ARB_vertex_buffer_object", "GL_ARB_vertex_array_object",
    "GL_ARB_shader_objects", "GL_ARB_vertex_shader", "GL_ARB_fragment_shader", "GL_ARB_shading_language_100",
    "GL_ARB_texture_non_power_of_two", "GL_ARB_texture_env_add", "GL_ARB_texture_env_combine", "GL_EXT_texture_env_combine",
    "GL_ARB_texture_env_dot3", "GL_ARB_texture_cube_map", "GL_ARB_point_sprite", "GL_ARB_point_parameters", "GL_ARB_occlusion_query",
    "GL_ARB_window_pos", "GL_ARB_draw_buffers", "GL_ARB_texture_rectangle", "GL_EXT_texture_rectangle", "GL_EXT_framebuffer_object",
    "GL_EXT_framebuffer_blit", "GL_EXT_framebuffer_multisample", "GL_EXT_packed_depth_stencil", "GL_EXT_bgra",
    "GL_EXT_blend_func_separate", "GL_EXT_blend_equation_separate", "GL_EXT_blend_minmax", "GL_EXT_blend_subtract",
    "GL_EXT_blend_color", "GL_EXT_draw_range_elements", "GL_EXT_multi_draw_arrays", "GL_EXT_fog_coord",
    "GL_EXT_secondary_color", "GL_SGIS_generate_mipmap", "GL_ARB_vertex_program", "GL_ARB_fragment_program", "GL_EXT_texture3D", "GL_EXT_abgr", "GL_EXT_texture_lod_bias",
};

static BOOL cf_load(void)
{
    static int loaded, usable = 1;
    if (loaded) return usable;
    loaded = 1;
#define X(ret, name, args) if (!(cfes_##name = (void *)egl.GetProcAddress( "gl" #name ))) { ERR( "ANGLE has no gl%s\n", #name ); usable = 0; }
    CF_ES
#undef X
    return usable;
}

static struct compat *cf_create(void)
{
    static const float white[4] = { 1, 1, 1, 1 }, black[4] = { 0, 0, 0, 1 };
    struct compat *c = calloc( 1, sizeof(*c) );
    int i, j;

    if (!c) return NULL;
    c->serial = 1;
    c->render_mode = 0x1C00;
    c->feedback_type = 0x0600;
    c->s.stipple_factor = 1;
    c->s.stipple_pattern = 0xffff;
    memset( c->s.stipple, 0xff, sizeof(c->s.stipple) );
    c->s.grid[0].un = c->s.grid[0].vn = c->s.grid[1].un = c->s.grid[1].vn = 1;
    c->s.grid[0].u2 = c->s.grid[1].u2 = c->s.grid[1].v2 = 1;
    c->s.index = 1;
    for (i = 0; i < CF_UNITS; i++) memcpy( c->texture[i].m[0], cf_identity, sizeof(cf_identity) );
    memcpy( c->modelview.m[0], cf_identity, sizeof(cf_identity) );
    memcpy( c->projection.m[0], cf_identity, sizeof(cf_identity) );
    memcpy( c->color_matrix.m[0], cf_identity, sizeof(cf_identity) );
    c->s.matrix_mode = 0x1700;
    c->s.polygon_mode = GL_FILL_;
    c->s.shade_model = 0x1D01;
    c->s.alpha_func = 0x0207;
    c->s.logic_op = 0x1503;
    c->s.cm_face = 0x0408;
    c->s.cm_mode = 0x1602;
    c->s.fog_mode = 0x0800;
    c->s.fog_density = 1;
    c->s.fog_end = 1;
    c->s.fog_coord_src = 0x8452;
    memcpy( c->s.model_ambient, (float[4]){ 0.2f, 0.2f, 0.2f, 1 }, 16 );
    c->s.point_size = 1;
    c->s.point_max = 511;
    c->s.point_att[0] = 1;
    for (i = 0; i < CF_LIGHTS; i++)
    {
        struct cf_light *l = &c->s.lights[i];
        memcpy( l->ambient, black, 16 );
        memcpy( l->diffuse, i ? black : white, 16 );
        memcpy( l->specular, i ? black : white, 16 );
        l->position[2] = 1;
        l->spot_dir[2] = -1;
        l->spot_cutoff = 180;
        l->att[0] = 1;
    }
    for (i = 0; i < 2; i++)
    {
        struct cf_material *m = &c->s.material[i];
        memcpy( m->ambient, (float[4]){ 0.2f, 0.2f, 0.2f, 1 }, 16 );
        memcpy( m->diffuse, (float[4]){ 0.8f, 0.8f, 0.8f, 1 }, 16 );
        memcpy( m->specular, black, 16 );
        memcpy( m->emission, black, 16 );
    }
    for (i = 0; i < CF_UNITS; i++)
    {
        struct cf_env *e = &c->s.units[i].env;
        struct cf_gen *g = &c->s.units[i].gen;
        e->mode = 0x2100;
        for (j = 0; j < 2; j++)
        {
            e->combine[j] = 0x2100;
            e->src[j][0] = 0x1702; e->src[j][1] = 0x8578; e->src[j][2] = 0x8576;
            e->op[j][0] = e->op[j][1] = j ? 0x0302 : 0x0300;
            e->op[j][2] = 0x0302;
            e->scale[j] = 1;
        }
        for (j = 0; j < 4; j++) g->mode[j] = 0x2400;
        g->object[0][0] = g->eye[0][0] = 1;
        g->object[1][1] = g->eye[1][1] = 1;
    }
    for (i = 0; i < CF_SLOTS; i++) c->s.current[i][3] = 1;
    c->s.current[CF_NORMAL][2] = 1;
    memcpy( c->s.current[CF_COLOR], white, 16 );
    c->s.zoom[0] = c->s.zoom[1] = 1;
    c->s.raster[3] = 1;
    memcpy( c->s.raster_color, white, 16 );
    c->s.raster_valid = TRUE;
    for (i = 0; i < 18; i++)
    {
        static const float initial[9][4] = { {1,1,1,1}, {1}, {0,0,1}, {0}, {0,0}, {0,0,0}, {0,0,0,1}, {0,0,0}, {0,0,0,1} };
        struct cf_map *map = &c->maps[i / 9][i % 9];
        map->uorder = map->vorder = 1;
        map->u2 = map->v2 = 1;
        if ((map->points = malloc( sizeof(initial[0]) ))) memcpy( map->points, initial[i % 9], sizeof(initial[0]) );
    }
    return c;
}

static void cf_arb_free( struct cf_arb *arb );
static void cf_destroy( struct compat *c )
{
    int i;
    if (!c) return;
    while (c->vaos) { struct cf_vao *v = c->vaos; c->vaos = v->next; free( v ); }
    while (c->progs) { struct cf_prog *p = c->progs; c->progs = p->next; free( p->bind ); free( p ); }
    while (c->fixed) { struct cf_fixed *f = c->fixed; c->fixed = f->next; free( f ); }
    for (i = 0; i < (int)ARRAY_SIZE(c->attribs); i++) free( c->attribs[i] );
    if (c->compiling) free( c->compiling->cmds );
    free( c->compiling );
    free( c->imm );
    free( c->matops );
    for (i = 0; i < 18; i++) free( c->maps[i / 9][i % 9].points );
    free( (void *)c->extension_string );
    cf_arb_free( c->arb );
    free( c );
}

static void cf_activated( struct compat *c )
{
    const char **list;
    size_t len = 1;
    char *s;
    int i, n = ios_core->extension_count;

    if (!c || c->extension_string) return;
    for (i = 1; i < CF_SLOTS; i++) cfes_VertexAttrib4fv( i, c->s.current[i] );
    if ((list = realloc( ios_core->extensions, (n + ARRAY_SIZE(cf_extensions) + 1) * sizeof(*list) )))
    {
        for (i = 0; i < (int)ARRAY_SIZE(cf_extensions); i++) list[n++] = cf_extensions[i];
        ios_core->extensions = list;
        ios_core->extension_count = n;
    }
    for (i = 0; i < n; i++) len += strlen( ios_core->extensions[i] ) + 1;
    if (!(s = malloc( len ))) return;
    s[0] = 0;
    for (i = 0, len = 0; i < n; i++) len += sprintf( s + len, "%s ", ios_core->extensions[i] );
    c->extension_string = s;
    ERR( "compatibility profile: the fixed-function pipeline runs on this core context\n" );
}

#include "opengl_compat_gen.h"
#include "opengl_compat_arb.h"
#include "opengl_compat_arbp.h"

static const struct { const char *name; void *func; } compat_overrides[] =
{
#define CF(name) { #name, cf_##name }
    CF_GENERATED_ENTRIES
    CF(glMatrixMode), CF(glLoadIdentity), CF(glPushMatrix), CF(glPopMatrix), CF(glOrtho), CF(glFrustum),
    CF(glEdgeFlag), CF(glEdgeFlagv), CF(glBegin), CF(glEnd),
    CF(glVertexPointer), CF(glNormalPointer), CF(glColorPointer), CF(glSecondaryColorPointer), CF(glFogCoordPointer),
    CF(glTexCoordPointer), CF(glVertexPointerEXT), CF(glNormalPointerEXT), CF(glColorPointerEXT), CF(glTexCoordPointerEXT),
    CF(glEdgeFlagPointer), CF(glIndexPointer), CF(glEnableClientState), CF(glDisableClientState), CF(glClientActiveTexture),
    CF(glInterleavedArrays), CF(glArrayElement),
    CF(glDrawArrays), CF(glDrawArraysInstanced), CF(glDrawElements), CF(glDrawRangeElements), CF(glDrawElementsInstanced),
    CF(glDrawElementsBaseVertex), CF(glDrawRangeElementsBaseVertex), CF(glDrawElementsInstancedBaseVertex),
    CF(glMultiDrawArrays), CF(glMultiDrawElements),
    CF(glEnable), CF(glDisable), CF(glIsEnabled), CF(glColorMaterial), CF(glShadeModel), CF(glAlphaFunc), CF(glClipPlane),
    CF(glPointParameterf), CF(glPointParameterfv), CF(glPointParameteri), CF(glPointParameteriv), CF(glPointSize),
    CF(glLineStipple), CF(glPolygonStipple), CF(glGetPolygonStipple), CF(glLogicOp),
    CF(glSelectBuffer), CF(glFeedbackBuffer), CF(glRenderMode), CF(glInitNames), CF(glPushName), CF(glPopName),
    CF(glLoadName), CF(glPassThrough), CF(glAccum), CF(glClearAccum),
    CF(glMap1f), CF(glMap1d), CF(glMap2f), CF(glMap2d), CF(glGetMapfv), CF(glGetMapdv), CF(glGetMapiv),
    CF(glEvalCoord1f), CF(glEvalCoord1d), CF(glEvalCoord1fv), CF(glEvalCoord1dv),
    CF(glEvalCoord2f), CF(glEvalCoord2d), CF(glEvalCoord2fv), CF(glEvalCoord2dv),
    CF(glMapGrid1f), CF(glMapGrid1d), CF(glMapGrid2f), CF(glMapGrid2d), CF(glEvalPoint1), CF(glEvalPoint2),
    CF(glEvalMesh1), CF(glEvalMesh2),
    CF(glIndexd), CF(glIndexf), CF(glIndexi), CF(glIndexs), CF(glIndexub), CF(glIndexdv), CF(glIndexfv), CF(glIndexiv),
    CF(glIndexsv), CF(glIndexubv), CF(glIndexMask), CF(glClearIndex),
    CF(glBlendFunc), CF(glBlendFuncSeparate), CF(glDepthFunc), CF(glDepthMask), CF(glCullFace), CF(glFrontFace),
    CF(glColorMask), CF(glStencilFunc), CF(glStencilOp), CF(glStencilMask), CF(glViewport), CF(glScissor),
    CF(glLineWidth), CF(glPolygonOffset), CF(glClearColor), CF(glClear), CF(glPolygonMode), CF(glDrawBuffer),
    CF(glActiveTexture), CF(glUseProgram), CF(glLinkProgram), CF(glDeleteProgram), CF(glBindVertexArray),
    CF(glDeleteVertexArrays), CF(glBindTexture), CF(glDeleteTextures), CF(glTexParameteri), CF(glTexParameterf),
    CF(glTexParameteriv), CF(glTexParameterfv), CF(glTexImage1D), CF(glTexImage2D), CF(glTexSubImage2D),
    CF(glGetTexLevelParameteriv), CF(glTexImage3D), CF(glTexSubImage3D), CF(glTexSubImage1D), CF(glCopyTexImage2D), CF(glCopyTexSubImage2D), CF(glGetTexImage),
    CF(glFramebufferTexture3D), CF(glCompressedTexImage2D), CF(glCompressedTexSubImage2D),
    CF(glAreTexturesResident), CF(glPrioritizeTextures),
    CF(glBitmap), CF(glPixelZoom), CF(glDrawPixels), CF(glCopyPixels),
    CF(glPushAttrib), CF(glPopAttrib), CF(glPushClientAttrib), CF(glPopClientAttrib),
    CF(glGenLists), CF(glIsList), CF(glDeleteLists), CF(glNewList), CF(glEndList), CF(glListBase), CF(glCallList), CF(glCallLists),
    CF(glGetFloatv), CF(glGetDoublev), CF(glGetIntegerv), CF(glGetBooleanv), CF(glGetTexEnvfv), CF(glGetTexEnviv),
    CF(glGetLightfv), CF(glGetMaterialfv), CF(glGetPointerv), CF(glGetString),
    CF_ARB_ENTRIES
    CF_ARBP_ENTRIES
#undef CF
};
