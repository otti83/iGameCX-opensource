struct core_viewport { GLint box[4], scissor[4]; GLfloat depth[2]; GLboolean test; };

static struct core_viewport *core_viewport_array(void)
{
    struct ios_core_ctx *core = ios_core;
    struct core_viewport first;
    int i;

    if (core->viewports) return core->viewports;
    memset( &first, 0, sizeof(first) );
    es.GetIntegerv( 0x0BA2 , first.box );
    es.GetIntegerv( 0x0C10 , first.scissor );
    es.GetFloatv( 0x0B70 , first.depth );
    first.test = es.IsEnabled( GL_SCISSOR_TEST );
    if (!(core->viewports = malloc( CORE_VIEWPORTS * sizeof(first) ))) return NULL;
    for (i = 0; i < CORE_VIEWPORTS; i++) core->viewports[i] = first;
    return core->viewports;
}

static void core_viewport_apply( const struct core_viewport *v )
{
    es.Viewport( v->box[0], v->box[1], v->box[2], v->box[3] );
    es.Scissor( v->scissor[0], v->scissor[1], v->scissor[2], v->scissor[3] );
    es.DepthRangef( v->depth[0], v->depth[1] );
    if (v->test) es.Enable( GL_SCISSOR_TEST ); else es.Disable( GL_SCISSOR_TEST );
}

static BOOL core_viewport_same( const struct core_viewport *a, const struct core_viewport *b )
{
    return !memcmp( a->box, b->box, sizeof(a->box) ) && a->depth[0] == b->depth[0] && a->depth[1] == b->depth[1] &&
           a->test == b->test && (!a->test || !memcmp( a->scissor, b->scissor, sizeof(a->scissor) ));
}

static unsigned core_viewport_pass( unsigned *done )
{
    const struct core_viewport *v = ios_core->viewports;
    unsigned mask = 0;
    int first, i;

    if (*done == 0xFFFF)
    {
        if (v) core_viewport_apply( &v[0] );
        return 0;
    }
    if (!v) { *done = 0xFFFF; return 0xFFFF; }
    for (first = 0; *done & 1u << first; first++) ;
    for (i = first; i < CORE_VIEWPORTS; i++) if (core_viewport_same( &v[first], &v[i] )) mask |= 1u << i;
    core_viewport_apply( &v[first] );
    *done |= mask;
    return mask;
}

static void core_glViewport( GLint x, GLint y, GLsizei width, GLsizei height )
{
    int i;
    es.Viewport( x, y, width, height );
    if (width < 0 || height < 0 || !ios_core->viewports) return;
    for (i = 0; i < CORE_VIEWPORTS; i++) es.GetIntegerv( 0x0BA2, ios_core->viewports[i].box );
}

static void core_glScissor( GLint x, GLint y, GLsizei width, GLsizei height )
{
    int i;
    es.Scissor( x, y, width, height );
    if (width < 0 || height < 0 || !ios_core->viewports) return;
    for (i = 0; i < CORE_VIEWPORTS; i++) es.GetIntegerv( 0x0C10, ios_core->viewports[i].scissor );
}

static void core_depth_range_all( GLfloat n, GLfloat f )
{
    int i;
    es.DepthRangef( n, f );
    if (ios_core->viewports)
        for (i = 0; i < CORE_VIEWPORTS; i++) es.GetFloatv( 0x0B70, ios_core->viewports[i].depth );
}
static void core_glDepthRange( GLdouble n, GLdouble f ) { core_depth_range_all( (GLfloat)n, (GLfloat)f ); }
static void core_glDepthRangef( GLfloat n, GLfloat f ) { core_depth_range_all( n, f ); }

static struct core_viewport *core_viewport_range( GLuint first, GLsizei count )
{
    if (count < 0 || first >= CORE_VIEWPORTS || (GLuint)count > CORE_VIEWPORTS - first) { core_error( GL_INVALID_VALUE ); return NULL; }
    return core_viewport_array() ? ios_core->viewports + first : NULL;
}

static void core_glViewportArrayv( GLuint first, GLsizei count, const GLfloat *values )
{
    struct core_viewport *v = core_viewport_range( first, count );
    int i, k;
    if (!v) return;
    for (i = 0; i < count; i++) if (values[i * 4 + 2] < 0 || values[i * 4 + 3] < 0) { core_error( GL_INVALID_VALUE ); return; }
    for (i = 0; i < count; i++)
        for (k = 0; k < 4; k++) v[i].box[k] = (GLint)(values[i * 4 + k] + (values[i * 4 + k] < 0 ? -0.5f : 0.5f));
    core_viewport_apply( ios_core->viewports );
}
static void core_glViewportIndexedfv( GLuint index, const GLfloat *values ) { core_glViewportArrayv( index, 1, values ); }
static void core_glViewportIndexedf( GLuint index, GLfloat x, GLfloat y, GLfloat w, GLfloat h )
{
    const GLfloat values[4] = { x, y, w, h };
    core_glViewportArrayv( index, 1, values );
}

static void core_glScissorArrayv( GLuint first, GLsizei count, const GLint *values )
{
    struct core_viewport *v = core_viewport_range( first, count );
    int i;
    if (!v) return;
    for (i = 0; i < count; i++) if (values[i * 4 + 2] < 0 || values[i * 4 + 3] < 0) { core_error( GL_INVALID_VALUE ); return; }
    for (i = 0; i < count; i++) memcpy( v[i].scissor, values + i * 4, sizeof(v[i].scissor) );
    core_viewport_apply( ios_core->viewports );
}
static void core_glScissorIndexedv( GLuint index, const GLint *values ) { core_glScissorArrayv( index, 1, values ); }
static void core_glScissorIndexed( GLuint index, GLint x, GLint y, GLsizei w, GLsizei h )
{
    const GLint values[4] = { x, y, w, h };
    core_glScissorArrayv( index, 1, values );
}

static void core_glDepthRangeArrayv( GLuint first, GLsizei count, const GLdouble *values )
{
    struct core_viewport *v = core_viewport_range( first, count );
    int i;
    if (!v) return;
    for (i = 0; i < count; i++) { v[i].depth[0] = (GLfloat)values[i * 2]; v[i].depth[1] = (GLfloat)values[i * 2 + 1]; }
    core_viewport_apply( ios_core->viewports );
}
static void core_glDepthRangeIndexed( GLuint index, GLdouble n, GLdouble f )
{
    const GLdouble values[2] = { n, f };
    core_glDepthRangeArrayv( index, 1, values );
}

static void core_viewport_enable( GLenum cap, GLuint index, BOOL value )
{
    static void (*enable)( GLenum, GLuint ), (*disable)( GLenum, GLuint );
    struct core_viewport *v;

    if (cap == GL_SCISSOR_TEST)
    {
        if (!(v = core_viewport_range( index, 1 ))) return;
        v->test = value;
        core_viewport_apply( ios_core->viewports );
        return;
    }
    if (!enable)
    {
        enable = (void *)egl.GetProcAddress( "glEnableiOES" );
        disable = (void *)egl.GetProcAddress( "glDisableiOES" );
    }
    if (value) enable( cap, index ); else disable( cap, index );
}
static void core_glEnablei( GLenum cap, GLuint index ) { core_viewport_enable( cap, index, TRUE ); }
static void core_glDisablei( GLenum cap, GLuint index ) { core_viewport_enable( cap, index, FALSE ); }
static GLboolean core_glIsEnabledi( GLenum cap, GLuint index )
{
    static GLboolean (*enabled)( GLenum, GLuint );
    if (cap == GL_SCISSOR_TEST)
    {
        if (index >= CORE_VIEWPORTS) { core_error( GL_INVALID_VALUE ); return GL_FALSE; }
        return ios_core->viewports ? ios_core->viewports[index].test : es.IsEnabled( GL_SCISSOR_TEST );
    }
    if (!enabled) enabled = (void *)egl.GetProcAddress( "glIsEnablediOES" );
    return enabled( cap, index );
}

static int core_viewport_query( GLenum pname, GLuint index, GLfloat out[4] )
{
    const struct core_viewport *v;
    int k, n = pname == 0x0B70 ? 2 : 4;

    if (pname != 0x0BA2 && pname != 0x0C10 && pname != 0x0B70) return 0;
    if (index >= CORE_VIEWPORTS) { core_error( GL_INVALID_VALUE ); return -1; }
    if (!(v = core_viewport_array())) return -1;
    v += index;
    for (k = 0; k < n; k++) out[k] = pname == 0x0BA2 ? v->box[k] : pname == 0x0C10 ? v->scissor[k] : v->depth[k];
    return n;
}

static void core_glGetFloati_v( GLenum pname, GLuint index, GLfloat *data )
{
    GLfloat v[4];
    int n = core_viewport_query( pname, index, v );
    if (n > 0) memcpy( data, v, n * sizeof(*data) );
    else if (!n) core_error( GL_INVALID_ENUM );
}
static void core_glGetDoublei_v( GLenum pname, GLuint index, GLdouble *data )
{
    GLfloat v[4];
    int k, n = core_viewport_query( pname, index, v );
    for (k = 0; k < n; k++) data[k] = v[k];
    if (!n) core_error( GL_INVALID_ENUM );
}
static void core_glGetIntegeri_v( GLenum pname, GLuint index, GLint *data )
{
    static void (*get)( GLenum, GLuint, GLint * );
    GLfloat v[4];
    int k, n = core_viewport_query( pname, index, v );

    for (k = 0; k < n; k++) data[k] = (GLint)v[k];
    if (n) return;
    if (!get) get = (void *)egl.GetProcAddress( "glGetIntegeri_v" );
    get( pname, index, data );
}
