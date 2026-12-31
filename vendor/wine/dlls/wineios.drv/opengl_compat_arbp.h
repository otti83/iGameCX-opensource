#define CF_ARB_PARAMS 96

struct cf_arbp
{
    struct cf_arbp *next;
    GLuint name, shader;
    GLenum target;
    float local[CF_ARB_PARAMS][4];
};
struct cf_arb_link
{
    struct cf_arb_link *next;
    GLuint vs, fs, program;
    GLint env[2], local[2];
};
struct cf_arb
{
    struct cf_arbp *programs;
    struct cf_arb_link *links;
    GLuint bound[2], next_name;
    float env[2][CF_ARB_PARAMS][4];
    GLint error_pos;
    char error[256];
    GLuint ff_vs, ff_fs;
};

static struct cf_arb *cf_arb_get( struct compat *c )
{
    if (!c->arb && (c->arb = calloc( 1, sizeof(*c->arb) ))) { c->arb->next_name = 1; c->arb->error_pos = -1; }
    return c->arb;
}
static int cf_arb_error_pos( const struct compat *c ) { return c->arb ? c->arb->error_pos : -1; }
static const char *cf_arb_error( const struct compat *c ) { return c->arb ? c->arb->error : ""; }
static int cf_arb_index( GLenum target ) { return target == 0x8620 ? 0 : target == 0x8804 ? 1 : -1; }

static struct cf_arbp *cf_arb_program( struct cf_arb *arb, GLuint name, GLenum target, BOOL create )
{
    struct cf_arbp *p;
    for (p = arb->programs; p; p = p->next) if (p->name == name && (p->target == target || !target)) return p;
    if (!create || !(p = calloc( 1, sizeof(*p) ))) return NULL;
    p->name = name;
    p->target = target;
    p->next = arb->programs;
    arb->programs = p;
    if (name >= arb->next_name) arb->next_name = name + 1;
    return p;
}

static void cf_glGenProgramsARB( GLsizei n, GLuint *names )
{
    GLsizei i;
    CF_CHECK();
    if (!cf_arb_get( c )) return;
    for (i = 0; i < n; i++) names[i] = c->arb->next_name++;
}
static void cf_glBindProgramARB( GLenum target, GLuint name )
{
    int t = cf_arb_index( target );
    CF_CHECK();
    if (t < 0 || !cf_arb_get( c )) { core_error( GL_INVALID_ENUM ); return; }
    if (!cf_arb_program( c->arb, name, target, TRUE )) return;
    c->arb->bound[t] = name;
    CF_DIRTY( c );
}
static GLboolean cf_glIsProgramARB( GLuint name )
{
    CF_GET( GL_FALSE );
    return name && c->arb && cf_arb_program( c->arb, name, 0, FALSE );
}

static void cf_arb_drop_links( struct cf_arb *arb, GLuint shader )
{
    struct cf_arb_link **at = &arb->links, *l;
    while ((l = *at))
    {
        if (l->vs != shader && l->fs != shader) { at = &l->next; continue; }
        *at = l->next;
        cfes_DeleteProgram( l->program );
        free( l );
    }
}

static void cf_glDeleteProgramsARB( GLsizei n, const GLuint *names )
{
    GLsizei i;
    int t;
    CF_CHECK();
    if (!c->arb) return;
    for (i = 0; i < n; i++)
    {
        struct cf_arbp **at, *p;
        for (t = 0; t < 2; t++) if (c->arb->bound[t] == names[i]) c->arb->bound[t] = 0;
        for (at = &c->arb->programs; (p = *at); at = &p->next)
            if (p->name == names[i])
            {
                *at = p->next;
                if (p->shader) { cf_arb_drop_links( c->arb, p->shader ); es.DeleteShader( p->shader ); }
                free( p );
                break;
            }
    }
}

static char *cf_arb_glsl( const char *glsl, int stage )
{
    static const struct { const char *from, *to; } names[] =
    {
        { "gl_ProgramEnv", "igx_ProgramEnv" }, { "gl_ProgramLocal", "igx_ProgramLocal" },
        { "gl_Sampler", "igx_ArbSampler" }, { "gl_VertexAttrib_", "igx_VertexAttrib_" },
    };
    struct cf_string body = {0}, out = {0};
    const char *p = strchr( glsl, '\n' ), *at;
    int i;

    if (!p) return NULL;
    for (p++; *p; )
    {
        for (i = 0; i < 4 && strncmp( p, names[i].from, strlen( names[i].from ) ); i++) ;
        if (i < 4)
        {
            cf_printf( &body, "%s%s", names[i].to, i < 2 ? stage ? "F" : "V" : "" );
            p += strlen( names[i].from );
        }
        else cf_printf( &body, "%c", *p++ );
    }
    if (!body.p) return NULL;
    cf_printf( &out, "#version 120\n" );
    if (strstr( body.p, "igx_ProgramEnv" )) cf_printf( &out, "uniform vec4 igx_ProgramEnv%c[%d];\n", stage ? 'F' : 'V', CF_ARB_PARAMS );
    if (strstr( body.p, "igx_ProgramLocal" )) cf_printf( &out, "uniform vec4 igx_ProgramLocal%c[%d];\n", stage ? 'F' : 'V', CF_ARB_PARAMS );
    for (i = 0; i < CF_UNITS; i++)
    {
        static const char *const types[] = { "1D", "2D", "3D", "Cube" };
        static const char *const glsl_types[] = { "sampler2D", "sampler2D", "sampler3D", "samplerCube" };
        char name[32];
        int t;
        for (t = 0; t < 4; t++)
        {
            snprintf( name, sizeof(name), "igx_ArbSampler%s_%d", types[t], i );
            if (strstr( body.p, name )) cf_printf( &out, "uniform %s %s;\n", glsl_types[t], name );
        }
    }
    for (i = 0; i < CF_SLOTS; i++)
    {
        char name[32];
        snprintf( name, sizeof(name), "igx_VertexAttrib_%d", i );
        for (at = strstr( body.p, name ); at; at = strstr( at + 1, name ))
            if (!(at[strlen( name )] >= '0' && at[strlen( name )] <= '9'))
            {
                cf_printf( &out, "layout(location = %d) attribute vec4 %s;\n", i, name );
                break;
            }
    }
    cf_printf( &out, "%s", body.p );
    free( body.p );
    return out.p;
}

static void cf_glProgramStringARB( GLenum target, GLenum format, GLsizei len, const void *string )
{
    static char *(*convert)( const char *, int, char **, int * );
    struct cf_arbp *p;
    char *source, *glsl, *es_source = NULL, *message = NULL;
    int t = cf_arb_index( target ), pos = -1;
    GLuint shader;
    GLint ok = 0;
    CF_CHECK();

    if (t < 0 || format != 0x8875 ) { core_error( GL_INVALID_ENUM ); return; }
    if (!cf_arb_get( c ) || !(p = cf_arb_program( c->arb, c->arb->bound[t], target, TRUE ))) return;
    if (!convert && gl4es_handle) convert = dlsym( gl4es_handle, "gl4es_convertARB" );
    if (!convert) { CORE_UNPROVIDED( "glProgramStringARB (no converter)" ); return; }
    if (!(source = malloc( len + 1 ))) return;
    memcpy( source, string, len );
    source[len] = 0;
    glsl = convert( source, !t, &message, &pos );
    free( source );
    if (p->shader) { cf_arb_drop_links( c->arb, p->shader ); es.DeleteShader( p->shader ); p->shader = 0; }
    CF_DIRTY( c );
    if (glsl && pos == -1 && (es_source = cf_arb_glsl( glsl, t )))
    {
        const GLchar *text = es_source;
        shader = core_glCreateShader( t ? 0x8B30 : 0x8B31 );
        core_glShaderSource( shader, 1, &text, NULL );
        core_glCompileShader( shader );
        es.GetShaderiv( shader, GL_COMPILE_STATUS_, &ok );
        if (ok) p->shader = shader;
        else
        {
            es.DeleteShader( shader );
            ERR( "ARB program: the converted shader does not compile: %s\n", debugstr_a( es_source ) );
        }
        core_shader_forget( shader );
    }
    c->arb->error_pos = p->shader ? -1 : pos >= 0 ? pos : 0;
    snprintf( c->arb->error, sizeof(c->arb->error), "%s", p->shader ? "" : message ? message : "the program is not understood" );
    if (!p->shader) core_error( GL_INVALID_OPERATION );
    free( es_source );
    free( glsl );
    free( message );
}

static void cf_arb_env( GLenum target, GLuint index, const float *v, BOOL local )
{
    int t = cf_arb_index( target );
    struct cf_arbp *p;
    CF_CHECK();
    if (t < 0 || !cf_arb_get( c )) { core_error( GL_INVALID_ENUM ); return; }
    if (index >= CF_ARB_PARAMS) { core_error( GL_INVALID_VALUE ); return; }
    if (!local) memcpy( c->arb->env[t][index], v, 16 );
    else if ((p = cf_arb_program( c->arb, c->arb->bound[t], target, TRUE ))) memcpy( p->local[index], v, 16 );
}
#define CF_ARB_SETTERS(kind, local) \
    static void cf_glProgram##kind##Parameter4fvARB( GLenum t, GLuint i, const GLfloat *v ) { cf_arb_env( t, i, v, local ); } \
    static void cf_glProgram##kind##Parameter4fARB( GLenum t, GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w ) \
    { float v[4] = { x, y, z, w }; cf_arb_env( t, i, v, local ); } \
    static void cf_glProgram##kind##Parameter4dARB( GLenum t, GLuint i, GLdouble x, GLdouble y, GLdouble z, GLdouble w ) \
    { float v[4] = { (float)x, (float)y, (float)z, (float)w }; cf_arb_env( t, i, v, local ); } \
    static void cf_glProgram##kind##Parameter4dvARB( GLenum t, GLuint i, const GLdouble *d ) \
    { cf_glProgram##kind##Parameter4dARB( t, i, d[0], d[1], d[2], d[3] ); } \
    static void cf_glProgram##kind##Parameters4fvEXT( GLenum t, GLuint i, GLsizei n, const GLfloat *v ) \
    { GLsizei k; for (k = 0; k < n; k++) cf_arb_env( t, i + k, v + 4 * k, local ); }
CF_ARB_SETTERS( Env, FALSE )
CF_ARB_SETTERS( Local, TRUE )

static void cf_glGetProgramivARB( GLenum target, GLenum pname, GLint *v )
{
    CF_CHECK();
    switch (pname)
    {
    case 0x8677: *v = c->arb && cf_arb_index( target ) >= 0 ? c->arb->bound[cf_arb_index( target )] : 0; break;
    case 0x88B6: *v = 1; break;
    case 0x88B4: case 0x88B5: *v = CF_ARB_PARAMS; break;
    case 0x88A1: case 0x88A3: *v = 16384; break;
    case 0x88A5: case 0x88A7: *v = 256; break;
    case 0x88A9: case 0x88AB: *v = CF_ARB_PARAMS; break;
    case 0x88AD: case 0x88AF: *v = CF_SLOTS; break;
    case 0x88B1: case 0x88B3: *v = 1; break;
    case 0x8806: case 0x8807: case 0x8808: case 0x8809: case 0x880A:
    case 0x880B: case 0x880C: case 0x880D: case 0x880E: case 0x880F: case 0x8810: *v = 16384; break;
    default: *v = 0; break;
    }
}

static GLuint cf_arb_stage( struct cf_arb *arb, struct compat *c, int t )
{
    struct cf_arbp *p = cf_arb_program( arb, arb->bound[t], t ? 0x8804 : 0x8620, FALSE );
    return p ? p->shader : 0;
}

static GLuint cf_arb_use( struct compat *c, BOOL vp, BOOL fp )
{
    struct cf_arb *arb = cf_arb_get( c );
    struct cf_arb_link *l;
    struct cf_arbp *p;
    GLuint vs = 0, fs = 0;
    GLint ok = 0;
    int t, i;

    if (!arb) return 0;
    if (vp) vs = cf_arb_stage( arb, c, 0 );
    if (fp) fs = cf_arb_stage( arb, c, 1 );
    if ((vp && !vs) || (fp && !fs)) { core_error( GL_INVALID_OPERATION ); return 0; }
    if (!vs || !fs)
    {
        struct cf_string s = {0};
        struct cf_key key;
        cf_make_key( c, &key );
        key.flat = key.two_side = key.clips = 0;
        if (!vs)
        {
            if (!arb->ff_vs)
            {
                cf_vertex_source( &s, &key );
                if (s.p) arb->ff_vs = cf_compile( 0x8B31, s.p );
            }
            vs = arb->ff_vs;
        }
        else
        {
            if (!arb->ff_fs) arb->ff_fs = cf_compile( 0x8B30, cf_default_fs );
            fs = arb->ff_fs;
        }
        free( s.p );
    }
    for (l = arb->links; l; l = l->next) if (l->vs == vs && l->fs == fs) break;
    if (!l)
    {
        if (!(l = calloc( 1, sizeof(*l) ))) return 0;
        l->vs = vs; l->fs = fs;
        l->program = cfes_CreateProgram();
        cfes_AttachShader( l->program, vs );
        cfes_AttachShader( l->program, fs );
        es.LinkProgram( l->program );
        es.GetProgramiv( l->program, 0x8B82, &ok );
        if (!ok)
        {
            char log[1024] = "";
            cfes_GetProgramInfoLog( l->program, sizeof(log), NULL, log );
            ERR( "ARB program: the programs do not link: %s\n", debugstr_a( log ) );
        }
        l->env[0] = es.GetUniformLocation( l->program, "igx_ProgramEnvV" );
        l->env[1] = es.GetUniformLocation( l->program, "igx_ProgramEnvF" );
        l->local[0] = es.GetUniformLocation( l->program, "igx_ProgramLocalV" );
        l->local[1] = es.GetUniformLocation( l->program, "igx_ProgramLocalF" );
        es.UseProgram( l->program );
        for (i = 0; i < CF_UNITS; i++)
        {
            static const char *const types[] = { "1D", "2D", "3D", "Cube" };
            char name[32];
            for (t = 0; t < 4; t++)
            {
                GLint at;
                snprintf( name, sizeof(name), "igx_ArbSampler%s_%d", types[t], i );
                if ((at = es.GetUniformLocation( l->program, name )) >= 0) cfes_Uniform1i( at, i );
            }
        }
        l->next = arb->links;
        arb->links = l;
    }
    es.UseProgram( l->program );
    for (t = 0; t < 2; t++)
    {
        if (l->env[t] >= 0) es.Uniform4fv( l->env[t], CF_ARB_PARAMS, &arb->env[t][0][0] );
        if (l->local[t] >= 0 && (p = cf_arb_program( arb, arb->bound[t], t ? 0x8804 : 0x8620, FALSE )))
            es.Uniform4fv( l->local[t], CF_ARB_PARAMS, &p->local[0][0] );
    }
    return l->program;
}

static void cf_arb_free( struct cf_arb *arb )
{
    if (!arb) return;
    while (arb->programs) { struct cf_arbp *p = arb->programs; arb->programs = p->next; free( p ); }
    while (arb->links) { struct cf_arb_link *l = arb->links; arb->links = l->next; free( l ); }
    free( arb );
}

#define CF_ARBP_ENTRIES \
    CF(glGenProgramsARB), CF(glBindProgramARB), CF(glIsProgramARB), CF(glDeleteProgramsARB), CF(glProgramStringARB), \
    CF(glProgramEnvParameter4fvARB), CF(glProgramEnvParameter4fARB), CF(glProgramEnvParameter4dARB), \
    CF(glProgramEnvParameter4dvARB), CF(glProgramEnvParameters4fvEXT), CF(glProgramLocalParameter4fvARB), \
    CF(glProgramLocalParameter4fARB), CF(glProgramLocalParameter4dARB), CF(glProgramLocalParameter4dvARB), \
    CF(glProgramLocalParameters4fvEXT), CF(glGetProgramivARB),
