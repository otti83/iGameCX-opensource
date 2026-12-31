struct core_separable
{
    struct core_separable *next;
    GLuint name;
    BOOL separable;
    char *source[2];
    char *desktop[CORE_EMU_STAGES];
    unsigned int link;
    int uses;
    BOOL deleted;
};

struct core_combined
{
    struct core_combined *next;
    GLuint program, stage[CORE_EMU_STAGES];
    unsigned int link[CORE_EMU_STAGES], copied;
    struct core_program *record;
};

struct core_pipeline
{
    struct core_pipeline *next;
    GLuint name, stage[CORE_EMU_STAGES], active;
    BOOL made;
};

static struct core_separable *core_separable_find( GLuint name, BOOL add )
{
    struct core_separable *s;
    for (s = ios_core->share->separables; s; s = s->next) if (s->name == name) return s;
    if (!add || !(s = calloc( 1, sizeof(*s) ))) return NULL;
    s->name = name;
    s->next = ios_core->share->separables;
    ios_core->share->separables = s;
    return s;
}

static void core_separable_release( struct ios_core_share *share, GLuint program )
{
    struct core_separable *s;
    for (s = share->separables; s; s = s->next)
    {
        if (s->name != program) continue;
        if (s->uses) s->uses--;
        return;
    }
}

static void core_separable_sweep(void)
{
    struct ios_core_share *share = ios_core->share;
    struct core_separable *s;
    GLuint name;

    do
    {
        name = 0;
        pthread_mutex_lock( &share->lock );
        for (s = share->separables; s; s = s->next)
            if (s->deleted && !s->uses) { name = s->name; s->deleted = FALSE; break; }
        pthread_mutex_unlock( &share->lock );
        if (name) core_delete_program( name );
    } while (name);
}

static void core_pipeline_hold( GLuint *slot, GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct core_separable *s;

    pthread_mutex_lock( &share->lock );
    if (program && (s = core_separable_find( program, FALSE ))) s->uses++;
    if (*slot) core_separable_release( share, *slot );
    pthread_mutex_unlock( &share->lock );
    *slot = program;
}

static void core_pipelines_free( struct ios_core_ctx *core )
{
    struct core_pipeline *p, *next;
    int i;

    pthread_mutex_lock( &core->share->lock );
    for (p = core->pipelines; p; p = next)
    {
        next = p->next;
        for (i = 0; i < CORE_EMU_STAGES; i++) if (p->stage[i]) core_separable_release( core->share, p->stage[i] );
        if (p->active) core_separable_release( core->share, p->active );
        free( p );
    }
    core->pipelines = NULL;
    pthread_mutex_unlock( &core->share->lock );
}

static BOOL core_separable_is( GLuint program )
{
    struct core_separable *s;
    BOOL is;

    pthread_mutex_lock( &ios_core->share->lock );
    is = (s = core_separable_find( program, FALSE )) && s->separable;
    pthread_mutex_unlock( &ios_core->share->lock );
    return is;
}

static GLuint core_es_shader( GLenum type, const char *source )
{
    GLuint shader = es.CreateShader( type );
    es.ShaderSource( shader, 1, &source, NULL );
    es.CompileShader( shader );
    return shader;
}

static char *core_by_location( const char *source )
{
    const char *line, *p, *base;
    char *text = NULL;

    for (line = strstr( source, "//igx_loc " ); line; line = strstr( line + 1, "//igx_loc " ))
    {
        char name[128], stands[32], *out, *end;
        int location, component;
        size_t length;

        if (sscanf( line, "//igx_loc %127s %d %d", name, &location, &component ) != 3) continue;
        length = strlen( name );
        sprintf( stands, "igx_loc%d_%d", location, component );
        p = base = text ? text : source;
        if (!(out = end = malloc( strlen( p ) * 16 + 1 ))) break;
        while (*p)
        {
            const char *at = strstr( p, name );
            BOOL whole;

            if (!at) { strcpy( end, p ); end += strlen( p ); break; }
            whole = !(at > base && (isalnum( (unsigned char)at[-1] ) || at[-1] == '_' || at[-1] == '.')) &&
                    !(isalnum( (unsigned char)at[length] ) || at[length] == '_');
            memcpy( end, p, at - p ); end += at - p;
            if (whole && at - base >= 10 && !strncmp( at - 10, "//igx_loc ", 10 )) whole = FALSE;
            end += sprintf( end, "%s", whole ? stands : name );
            p = at + length;
        }
        *end = 0;
        free( text );
        text = out;
    }
    return text;
}

static void core_link_by_location( GLuint program )
{
    GLuint shaders[8], renamed[8], keeper;
    GLsizei count = 0, i;
    BOOL any = FALSE;

    es.GetAttachedShaders( program, ARRAY_SIZE(shaders), &count, shaders );
    for (i = 0; i < count; i++)
    {
        GLint type = 0, length = 0;
        char *source, *text;

        renamed[i] = 0;
        es.GetShaderiv( shaders[i], 0x8B4F , &type );
        es.GetShaderiv( shaders[i], 0x8B88 , &length );
        if (!(source = malloc( length + 1 ))) continue;
        source[0] = 0;
        es.GetShaderSource( shaders[i], length + 1, NULL, source );
        if ((text = core_by_location( source ))) { renamed[i] = core_es_shader( type, text ); any = TRUE; }
        free( text );
        free( source );
    }
    if (!any) return;
    keeper = es.CreateProgram();
    for (i = 0; i < count; i++)
        if (renamed[i]) { es.AttachShader( keeper, shaders[i] ); es.DetachShader( program, shaders[i] ); es.AttachShader( program, renamed[i] ); }
    es.LinkProgram( program );
    for (i = 0; i < count; i++)
        if (renamed[i])
        {
            es.DetachShader( program, renamed[i] );
            es.DeleteShader( renamed[i] );
            es.AttachShader( program, shaders[i] );
        }
    es.DeleteProgram( keeper );
}

static char *core_stand_in_vs( const char *fs )
{
    char *out = malloc( strlen( fs ) * 2 + 256 ), *body = calloc( 1, strlen( fs ) * 2 + 1 ), *end = out;
    const char *line, *next;

    if (!out || !body) { free( out ); free( body ); return NULL; }
    end += sprintf( end, "#version 300 es\nprecision highp float;\nprecision highp int;\n" );
    for (line = fs; line && *line; line = next)
    {
        const char *p = line, *q, *semi;
        int n;
        next = strchr( line, '\n' );
        n = next ? (int)(next - line) : (int)strlen( line );
        if (next) next++;
        if (!strncmp( p, "struct ", 7 ))
        {
            const char *close = strstr( p, "};" );
            if (close) { end += sprintf( end, "%.*s\n", (int)(close + 2 - p), p ); next = close + 2; }
            continue;
        }
        if (*p == ' ' || !(semi = memchr( p, ';', n ))) continue;
        q = p;
        if (!strncmp( q, "flat ", 5 ) || !strncmp( q, "smooth ", 7 )) q = strchr( q, ' ' ) + 1;
        if (!strncmp( q, "centroid ", 9 )) q += 9;
        if (strncmp( q, "in ", 3 )) continue;
        end += sprintf( end, "%.*sout %.*s\n", (int)(q - p), p, (int)(semi + 1 - (q + 3)), q + 3 );
    }
    sprintf( end, "void main() { gl_Position = vec4(0.0); }\n" );
    free( body );
    return out;
}

static GLuint core_separable_prepare( GLuint program )
{
    static const char plain_fs[] = "#version 300 es\nprecision mediump float;\nout vec4 igx_o;\nvoid main() { igx_o = vec4(0.0); }\n";
    struct core_separable *s;
    GLuint shaders[8], stand_in = 0, fs = 0;
    GLsizei count = 0, i;
    BOOL vs = FALSE;
    char *source = NULL;

    pthread_mutex_lock( &ios_core->share->lock );
    s = core_separable_find( program, FALSE );
    pthread_mutex_unlock( &ios_core->share->lock );
    if (!s || !s->separable || core_program_held( program )) return 0;
    es.GetAttachedShaders( program, ARRAY_SIZE(shaders), &count, shaders );
    for (i = 0; i < count; i++)
    {
        GLint type = 0, length = 0;
        es.GetShaderiv( shaders[i], 0x8B4F , &type );
        es.GetShaderiv( shaders[i], 0x8B88 , &length );
        if (type == GL_VERTEX_SHADER) vs = TRUE;
        if (type != GL_FRAGMENT_SHADER || !(source = malloc( length + 1 ))) continue;
        es.GetShaderSource( shaders[i], length + 1, NULL, source );
        fs = shaders[i];
    }
    if (vs && !fs) stand_in = core_es_shader( GL_FRAGMENT_SHADER, plain_fs );
    else if (fs && !vs)
    {
        char *text = core_stand_in_vs( source );
        if (text) stand_in = core_es_shader( GL_VERTEX_SHADER, text );
        free( text );
    }
    free( source );
    if (stand_in) es.AttachShader( program, stand_in );
    return stand_in;
}

static void core_separable_clear( struct core_separable *s )
{
    int i;
    for (i = 0; i < 2; i++) { free( s->source[i] ); s->source[i] = NULL; }
    for (i = 0; i < CORE_EMU_STAGES; i++) { free( s->desktop[i] ); s->desktop[i] = NULL; }
}

static void core_separable_linked( GLuint program, GLuint stand_in )
{
    struct core_separable *s;
    struct core_program *p;
    char *desktop[CORE_EMU_STAGES] = { NULL };
    GLuint shaders[8];
    GLsizei count = 0, i;
    GLint linked = 0;

    if (stand_in) { es.DetachShader( program, stand_in ); es.DeleteShader( stand_in ); }
    pthread_mutex_lock( &ios_core->share->lock );
    s = core_separable_find( program, FALSE );
    p = core_program_find( program, FALSE );
    pthread_mutex_unlock( &ios_core->share->lock );
    if (!s) return;
    es.GetProgramiv( program, 0x8B82 , &linked );
    if (p && p->link_log) linked = 0;
    if (linked && s->separable) core_program_sources( program, p, desktop );
    pthread_mutex_lock( &ios_core->share->lock );
    core_separable_clear( s );
    s->link++;
    if (linked && s->separable)
    {
        memcpy( s->desktop, desktop, sizeof(desktop) );
        es.GetAttachedShaders( program, ARRAY_SIZE(shaders), &count, shaders );
        for (i = 0; i < count; i++)
        {
            GLint type = 0, length = 0, stage;
            es.GetShaderiv( shaders[i], 0x8B4F, &type );
            es.GetShaderiv( shaders[i], 0x8B88, &length );
            stage = type == GL_VERTEX_SHADER ? 0 : type == GL_FRAGMENT_SHADER ? 1 : -1;
            if (stage < 0 || !(s->source[stage] = malloc( length + 1 ))) continue;
            es.GetShaderSource( shaders[i], length + 1, NULL, s->source[stage] );
        }
    }
    pthread_mutex_unlock( &ios_core->share->lock );
}

static BOOL core_separable_holder( GLuint program, struct core_program *p )
{
    static const char plain_fs[] = "#version 300 es\nprecision mediump float;\nout vec4 igx_o;\nvoid main() { igx_o = vec4(0.0); }\n";
    static const int slot[CORE_HELD] = { IGXGLSL_P_CONTROL, IGXGLSL_P_EVALUATION, IGXGLSL_P_GEOMETRY };
    char *sources[CORE_EMU_STAGES] = { NULL }, log[1024] = "";
    struct core_emu *emu;
    BOOL first = TRUE;
    int i;

    if (!core_program_sources( program, p, sources ) || sources[0] || !(emu = calloc( 1, sizeof(*emu) ))) goto failed;
    for (i = 0; i < CORE_EMU_STAGES; i++)
    {
        struct igxglsl_result result;
        GLuint target;
        int k = i == 4 ? IGXGLSL_P_PATCH : i ? slot[i - 1] : 0;
        const char *vs, *fs;
        char *text = NULL;

        if (!sources[i]) continue;
        memset( &result, 0, sizeof(result) );
        if (!p_igxglsl_translate( i == 1 ? GL_TESS_CONTROL_SHADER_ : i == 2 ? GL_TESS_EVALUATION_SHADER_ :
                                  i == 3 ? GL_GEOMETRY_SHADER_ : GL_FRAGMENT_SHADER, sources[i], &result ))
        {
            p_igxglsl_free( &result );
            continue;
        }
        if (i == 4) { fs = result.essl; vs = text = core_stand_in_vs( result.essl ); }
        else { vs = result.essl; fs = plain_fs; }
        if (first) k = IGXGLSL_P_FINAL;
        target = emu->prog[k] = first ? program : es.CreateProgram();
        first = FALSE;
        if (vs && core_emu_program( target, vs, fs, NULL, NULL, 0, 0x8C8C, FALSE, log, sizeof(log) ))
            core_apply_inits( target, result.uniform_inits, result.uniform_init_count );
        else ERR( "OpenGL core: a separable stage does not link: %s\n", debugstr_a( log ) );
        free( text );
        p_igxglsl_free( &result );
    }
    for (i = 0; i < CORE_EMU_STAGES; i++) free( sources[i] );
    if (first) { free( emu ); return FALSE; }
    core_emu_collect( emu );
    p->emu = emu;
    es.UseProgram( 0 );
    return TRUE;
failed:
    for (i = 0; i < CORE_EMU_STAGES; i++) free( sources[i] );
    return FALSE;
}

static void core_combined_drop( struct core_combined *c )
{
    if (c->record)
    {
        if (ios_core->gs_program == c->record) ios_core->gs_program = NULL;
        core_emu_free( c->record->emu, c->program );
        core_program_free_record( c->record );
        c->record = NULL;
    }
    if (c->program) es.DeleteProgram( c->program );
    c->program = 0;
}

static BOOL core_separable_deferred( GLuint program )
{
    struct core_separable *s;
    BOOL held = FALSE;

    pthread_mutex_lock( &ios_core->share->lock );
    if ((s = core_separable_find( program, FALSE )) && s->uses) held = s->deleted = TRUE;
    pthread_mutex_unlock( &ios_core->share->lock );
    return held;
}

static BOOL core_separable_deferred_already( GLuint program )
{
    struct core_separable *s;
    BOOL deleted;

    pthread_mutex_lock( &ios_core->share->lock );
    deleted = (s = core_separable_find( program, FALSE )) && s->deleted;
    pthread_mutex_unlock( &ios_core->share->lock );
    return deleted;
}

static void core_separable_forget( GLuint program )
{
    struct core_separable **at, *s;
    struct core_combined **cat, *c;
    int i;

    pthread_mutex_lock( &ios_core->share->lock );
    for (cat = &ios_core->share->combined; (c = *cat); )
    {
        for (i = 0; i < CORE_EMU_STAGES && c->stage[i] != program; i++) ;
        if (i == CORE_EMU_STAGES) { cat = &c->next; continue; }
        *cat = c->next;
        core_combined_drop( c );
        free( c );
    }
    for (at = &ios_core->share->separables; (s = *at); at = &s->next)
    {
        if (s->name != program) continue;
        *at = s->next;
        core_separable_clear( s );
        free( s );
        break;
    }
    pthread_mutex_unlock( &ios_core->share->lock );
}

static void core_separables_free( struct ios_core_share *share )
{
    struct core_separable *s, *next;
    struct core_combined *c, *cnext;
    for (s = share->separables; s; s = next) { next = s->next; core_separable_clear( s ); free( s ); }
    for (c = share->combined; c; c = cnext)
    {
        cnext = c->next;
        if (c->record) { core_emu_release( c->record->emu ); core_program_free_record( c->record ); }
        free( c );
    }
}

static GLuint core_combine( const struct core_separable *vs, const struct core_separable *fs )
{
    GLuint program = es.CreateProgram(), shader[2];
    GLint count = 0, i, size, linked = 0;
    GLenum type;
    char name[256];

    shader[0] = core_es_shader( GL_VERTEX_SHADER, vs->source[0] );
    shader[1] = core_es_shader( GL_FRAGMENT_SHADER, fs->source[1] );
    es.AttachShader( program, shader[0] );
    es.AttachShader( program, shader[1] );
    es.GetProgramiv( vs->name, 0x8B89 , &count );
    for (i = 0; i < count; i++)
    {
        GLint at;
        es.GetActiveAttrib( vs->name, i, sizeof(name), NULL, &size, &type, name );
        if ((at = es.GetAttribLocation( vs->name, name )) >= 0) es.BindAttribLocation( program, at, name );
    }
    es.LinkProgram( program );
    es.GetProgramiv( program, 0x8B82, &linked );
    if (!linked) { core_link_by_location( program ); es.GetProgramiv( program, 0x8B82, &linked ); }
    es.DeleteShader( shader[0] );
    es.DeleteShader( shader[1] );
    if (!linked)
    {
        name[0] = 0;
        es.GetProgramInfoLog( program, sizeof(name), NULL, name );
        ERR( "OpenGL core: the two stages of a program pipeline do not link: %s\n", debugstr_a( name ) );
        es.DeleteProgram( program );
        return 0;
    }
    return program;
}

static void core_combine_emulated( struct core_combined *c, struct core_separable *const stage[CORE_EMU_STAGES] )
{
    const char *sources[CORE_EMU_STAGES] = { NULL };
    struct core_program *record, *vertex, *last;
    char log[1024] = "", name[256];
    struct core_emu *vemu;
    GLint count = 0, i, size;
    GLuint from;
    GLenum type;
    int n;

    for (n = 0; n < CORE_EMU_STAGES; n++) if (stage[n]) sources[n] = stage[n]->desktop[n];
    if (!(record = calloc( 1, sizeof(*record) ))) return;
    vertex = core_program_find( stage[0]->name, FALSE );
    vemu = vertex ? vertex->emu : NULL;
    from = vemu && vemu->prog[IGXGLSL_P_VERTEX] ? vemu->prog[IGXGLSL_P_VERTEX] : stage[0]->name;
    es.GetProgramiv( from, 0x8B89, &count );
    if (count && (record->attribs = calloc( count, sizeof(*record->attribs) )))
        for (i = 0; i < count; i++)
        {
            GLint at;
            es.GetActiveAttrib( from, i, sizeof(name), NULL, &size, &type, name );
            if ((at = es.GetAttribLocation( from, name )) < 0) continue;
            record->attribs[record->attrib_count].name = strdup( name );
            record->attribs[record->attrib_count++].index = at;
        }
    for (n = 3; n >= 0 && !stage[n]; n--) ;
    if ((last = core_program_find( stage[n]->name, FALSE )) && last->tf_count &&
        (record->tf_names = calloc( last->tf_count, sizeof(char *) )))
    {
        for (i = 0; i < last->tf_count; i++) record->tf_names[i] = strdup( last->tf_names[i] );
        record->tf_count = last->tf_count;
        record->tf_mode = last->tf_mode;
    }
    c->program = es.CreateProgram();
    record->name = c->program;
    if (!(record->emu = core_emu_build( c->program, sources, record, log, sizeof(log) )))
    {
        ERR( "OpenGL core: the stages of a program pipeline do not link: %s\n", debugstr_a( log ) );
        core_program_free_record( record );
        es.DeleteProgram( c->program );
        c->program = 0;
        return;
    }
    c->record = record;
}

static void core_copy_uniforms( GLuint from, GLuint to )
{
    GLint count = 0, i, size, e;
    GLenum type;
    char name[256], element[280];

    es.GetProgramiv( from, 0x8B86 , &count );
    for (i = 0; i < count; i++)
    {
        char *bracket;
        es.GetActiveUniform( from, i, sizeof(name), NULL, &size, &type, name );
        if ((bracket = strrchr( name, '[' )) && !strcmp( bracket, "[0]" )) *bracket = 0;
        else bracket = NULL;
        for (e = 0; e < size; e++)
        {
            GLint at, into;
            GLfloat f[16] = {0};
            GLint v[4] = {0};
            GLuint u[4] = {0};

            if (bracket) snprintf( element, sizeof(element), "%s[%d]", name, e );
            else snprintf( element, sizeof(element), "%s", name );
            at = es.GetUniformLocation( from, element );
            into = es.GetUniformLocation( to, element );
            if (at < 0 || into < 0) continue;
            switch (type)
            {
            case GL_FLOAT: es.GetUniformfv( from, at, f ); es.Uniform1fv( into, 1, f ); break;
            case 0x8B50: es.GetUniformfv( from, at, f ); es.Uniform2fv( into, 1, f ); break;
            case 0x8B51: es.GetUniformfv( from, at, f ); es.Uniform3fv( into, 1, f ); break;
            case 0x8B52: es.GetUniformfv( from, at, f ); es.Uniform4fv( into, 1, f ); break;
            case 0x8B5A: es.GetUniformfv( from, at, f ); es.UniformMatrix2fv( into, 1, 0, f ); break;
            case 0x8B5B: es.GetUniformfv( from, at, f ); es.UniformMatrix3fv( into, 1, 0, f ); break;
            case 0x8B5C: es.GetUniformfv( from, at, f ); es.UniformMatrix4fv( into, 1, 0, f ); break;
            case 0x8B65: es.GetUniformfv( from, at, f ); es.UniformMatrix2x3fv( into, 1, 0, f ); break;
            case 0x8B66: es.GetUniformfv( from, at, f ); es.UniformMatrix2x4fv( into, 1, 0, f ); break;
            case 0x8B67: es.GetUniformfv( from, at, f ); es.UniformMatrix3x2fv( into, 1, 0, f ); break;
            case 0x8B68: es.GetUniformfv( from, at, f ); es.UniformMatrix3x4fv( into, 1, 0, f ); break;
            case 0x8B69: es.GetUniformfv( from, at, f ); es.UniformMatrix4x2fv( into, 1, 0, f ); break;
            case 0x8B6A: es.GetUniformfv( from, at, f ); es.UniformMatrix4x3fv( into, 1, 0, f ); break;
            case GL_UNSIGNED_INT: es.GetUniformuiv( from, at, u ); es.Uniform1uiv( into, 1, u ); break;
            case 0x8DC6: es.GetUniformuiv( from, at, u ); es.Uniform2uiv( into, 1, u ); break;
            case 0x8DC7: es.GetUniformuiv( from, at, u ); es.Uniform3uiv( into, 1, u ); break;
            case 0x8DC8: es.GetUniformuiv( from, at, u ); es.Uniform4uiv( into, 1, u ); break;
            case 0x8B53: case 0x8B57: es.GetUniformiv( from, at, v ); es.Uniform2iv( into, 1, v ); break;
            case 0x8B54: case 0x8B58: es.GetUniformiv( from, at, v ); es.Uniform3iv( into, 1, v ); break;
            case 0x8B55: case 0x8B59: es.GetUniformiv( from, at, v ); es.Uniform4iv( into, 1, v ); break;
            default: es.GetUniformiv( from, at, v ); es.Uniform1iv( into, 1, v ); break;
            }
        }
    }
    count = 0;
    es.GetProgramiv( from, 0x8A36 , &count );
    for (i = 0; i < count; i++)
    {
        GLint binding = 0;
        GLuint into;
        es.GetActiveUniformBlockName( from, i, sizeof(name), NULL, name );
        es.GetActiveUniformBlockiv( from, i, 0x8A3F , &binding );
        if ((into = es.GetUniformBlockIndex( to, name )) != 0xFFFFFFFFu) es.UniformBlockBinding( to, into, binding );
    }
}

static int core_es_programs( const struct core_program *p, GLuint name, GLuint *out )
{
    int k, n = 0;
    if (!p || !p->emu) { out[0] = name; return 1; }
    for (k = 0; k < IGXGLSL_P_COUNT; k++) if (p->emu->prog[k]) out[n++] = p->emu->prog[k];
    return n;
}

static struct core_pipeline *core_pipeline_find( GLuint name )
{
    struct core_pipeline *p;
    for (p = ios_core->pipelines; p; p = p->next) if (p->name == name) return p;
    return NULL;
}

static GLuint core_pipeline_use(void)
{
    struct ios_core_share *share = ios_core->share;
    struct core_pipeline *pipe = core_pipeline_find( ios_core->pipeline );
    struct core_separable *stage[CORE_EMU_STAGES] = { NULL };
    struct core_combined *c;
    unsigned int serial;
    BOOL emulated;
    int i, k, n, from_count, to_count;
    GLuint from[IGXGLSL_P_COUNT], to[IGXGLSL_P_COUNT];

    ios_core->gs_program = NULL;
    if (!pipe) return 0;
    pthread_mutex_lock( &share->lock );
    for (i = 0; i < CORE_EMU_STAGES; i++)
    {
        if (pipe->stage[i]) stage[i] = core_separable_find( pipe->stage[i], FALSE );
        if (stage[i] && !stage[i]->desktop[i]) stage[i] = NULL;
    }
    emulated = stage[1] || stage[2] || stage[3];
    if (!stage[0] || (!emulated && (!stage[4] || !stage[0]->source[0] || !stage[4]->source[1])))
    {
        pthread_mutex_unlock( &share->lock );
        CORE_DIFFERS( "OpenGL core: a draw with a program pipeline that lacks a vertex or a fragment stage draws nothing\n" );
        es.UseProgram( 0 );
        return 0;
    }
    for (c = share->combined; c; c = c->next)
    {
        for (i = 0; i < CORE_EMU_STAGES && c->stage[i] == (stage[i] ? stage[i]->name : 0); i++) ;
        if (i == CORE_EMU_STAGES) break;
    }
    if (!c && (c = calloc( 1, sizeof(*c) )))
    {
        for (i = 0; i < CORE_EMU_STAGES; i++) c->stage[i] = stage[i] ? stage[i]->name : 0;
        c->next = share->combined;
        share->combined = c;
    }
    pthread_mutex_unlock( &share->lock );
    if (c)
    {
        for (i = 0; i < CORE_EMU_STAGES && c->link[i] == (stage[i] ? stage[i]->link : 0); i++) ;
        if (i < CORE_EMU_STAGES)
        {
            core_combined_drop( c );
            if (emulated) core_combine_emulated( c, stage );
            else c->program = core_combine( stage[0], stage[4] );
            for (i = 0; i < CORE_EMU_STAGES; i++) c->link[i] = stage[i] ? stage[i]->link : 0;
            c->copied = __atomic_load_n( &share->uniform_serial, __ATOMIC_SEQ_CST ) - 1;
        }
    }
    if (!c || !c->program) { es.UseProgram( 0 ); return 0; }
    serial = __atomic_load_n( &share->uniform_serial, __ATOMIC_SEQ_CST );
    if (c->copied != serial)
    {
        to_count = core_es_programs( c->record, c->program, to );
        for (i = 0; i < CORE_EMU_STAGES; i++)
        {
            struct core_program *p;
            if (!c->stage[i]) continue;
            pthread_mutex_lock( &share->lock );
            p = core_program_find( c->stage[i], FALSE );
            pthread_mutex_unlock( &share->lock );
            from_count = core_es_programs( p, c->stage[i], from );
            for (n = 0; n < to_count; n++)
            {
                static const unsigned runs[CORE_EMU_STAGES] = { 1 << IGXGLSL_P_VERTEX, 1 << IGXGLSL_P_CONTROL | 1 << IGXGLSL_P_PATCH,
                    1 << IGXGLSL_P_EVALUATION,
                    1 << IGXGLSL_P_GEOMETRY | 1 << IGXGLSL_P_FINAL, 1 << IGXGLSL_P_FINAL };
                if (c->record)
                {
                    for (k = 0; k < IGXGLSL_P_COUNT && c->record->emu->prog[k] != to[n]; k++) ;
                    if (k == IGXGLSL_P_COUNT || !(runs[i] & 1u << k)) continue;
                }
                es.UseProgram( to[n] );
                for (k = 0; k < from_count; k++) core_copy_uniforms( from[k], to[n] );
            }
        }
        c->copied = serial;
    }
    es.UseProgram( c->program );
    ios_core->gs_program = c->record;
    return c->program;
}

static BOOL core_is_combined( GLuint program )
{
    struct core_combined *c;
    for (c = ios_core->share->combined; c; c = c->next) if (c->program == program) return TRUE;
    return FALSE;
}

static void core_glProgramParameteri( GLuint program, GLenum pname, GLint value )
{
    void (*set)( GLuint, GLenum, GLint ) = (void *)egl.GetProcAddress( "glProgramParameteri" );
    struct core_separable *s;

    if (pname != 0x8258 ) { if (set) set( program, pname, value ); return; }
    if (value != GL_FALSE && value != GL_TRUE) { core_error( GL_INVALID_VALUE ); return; }
    if (!es.IsProgram( program )) { core_error( GL_INVALID_VALUE ); return; }
    pthread_mutex_lock( &ios_core->share->lock );
    if ((s = core_separable_find( program, TRUE ))) s->separable = value;
    pthread_mutex_unlock( &ios_core->share->lock );
}

static GLuint core_glCreateShaderProgramv( GLenum type, GLsizei count, const GLchar *const *strings )
{
    GLuint shader, program;
    GLint compiled = 0;

    if (type != GL_VERTEX_SHADER && type != GL_FRAGMENT_SHADER && core_held_stage( type ) < 0)
    {
        core_error( GL_INVALID_ENUM );
        return 0;
    }
    if (count < 0) { core_error( GL_INVALID_VALUE ); return 0; }
    if (!(shader = core_glCreateShader( type ))) return 0;
    core_glShaderSource( shader, count, strings, NULL );
    core_glCompileShader( shader );
    if (!(program = es.CreateProgram())) { core_glDeleteShader( shader ); return 0; }
    core_glProgramParameteri( program, 0x8258, GL_TRUE );
    core_glGetShaderiv( shader, 0x8B81 , &compiled );
    if (compiled)
    {
        core_glAttachShader( program, shader );
        core_glLinkProgram( program );
        core_glDetachShader( program, shader );
    }
    else
    {
        char log[512] = "";
        core_glGetShaderInfoLog( shader, sizeof(log), NULL, log );
        ERR( "OpenGL core: glCreateShaderProgramv: %s\n", debugstr_a( log ) );
    }
    core_glDeleteShader( shader );
    return program;
}

static void core_glGenProgramPipelines( GLsizei n, GLuint *names )
{
    GLsizei i;
    if (n < 0) { core_error( GL_INVALID_VALUE ); return; }
    for (i = 0; i < n; i++)
    {
        struct core_pipeline *p = calloc( 1, sizeof(*p) );
        if (!p) { names[i] = 0; continue; }
        p->name = names[i] = ++ios_core->pipeline_names;
        p->next = ios_core->pipelines;
        ios_core->pipelines = p;
    }
}

static void core_glBindProgramPipeline( GLuint name )
{
    struct core_pipeline *p = NULL;
    if (name && !(p = core_pipeline_find( name ))) { core_error( GL_INVALID_OPERATION ); return; }
    if (p) p->made = TRUE;
    ios_core->pipeline = name;
    if (!ios_core->user_program) { es.UseProgram( 0 ); ios_core->gs_program = NULL; }
}

static void core_glDeleteProgramPipelines( GLsizei n, const GLuint *names )
{
    GLsizei i;
    for (i = 0; i < n; i++)
    {
        struct core_pipeline **at, *p;
        if (names[i] && names[i] == ios_core->pipeline) core_glBindProgramPipeline( 0 );
        for (at = &ios_core->pipelines; (p = *at); at = &p->next)
        {
            int stage;
            if (p->name != names[i]) continue;
            for (stage = 0; stage < CORE_EMU_STAGES; stage++) core_pipeline_hold( &p->stage[stage], 0 );
            core_pipeline_hold( &p->active, 0 );
            *at = p->next;
            free( p );
            break;
        }
    }
    core_separable_sweep();
}

static GLboolean core_glIsProgramPipeline( GLuint name )
{
    struct core_pipeline *p = core_pipeline_find( name );
    return p && p->made;
}

static void core_glUseProgramStages( GLuint name, GLbitfield stages, GLuint program )
{
    struct core_pipeline *p = core_pipeline_find( name );
    struct core_separable *s = NULL;

    if (!p) { core_error( GL_INVALID_OPERATION ); return; }
    if (stages != 0xFFFFFFFFu && (stages & ~0x3fu)) { core_error( GL_INVALID_VALUE ); return; }
    if (program)
    {
        pthread_mutex_lock( &ios_core->share->lock );
        s = core_separable_find( program, FALSE );
        pthread_mutex_unlock( &ios_core->share->lock );
        if (s) { int i; for (i = 0; i < CORE_EMU_STAGES && !s->desktop[i]; i++) ; if (i == CORE_EMU_STAGES) s = NULL; }
        if (!s) { core_error( GL_INVALID_OPERATION ); return; }
    }
    p->made = TRUE;
    {
        static const GLbitfield bit[CORE_EMU_STAGES] = { 1, 8, 16, 4, 2 };
        int i;
        for (i = 0; i < CORE_EMU_STAGES; i++)
            if (stages & bit[i]) core_pipeline_hold( &p->stage[i], s && s->desktop[i] ? program : 0 );
    }
    core_separable_sweep();
}

static void core_glActiveShaderProgram( GLuint name, GLuint program )
{
    struct core_pipeline *p = core_pipeline_find( name );
    if (!p) { core_error( GL_INVALID_OPERATION ); return; }
    p->made = TRUE;
    core_pipeline_hold( &p->active, program );
    core_separable_sweep();
}

static void core_glValidateProgramPipeline( GLuint name )
{
    if (!core_pipeline_find( name )) core_error( GL_INVALID_OPERATION );
}

static void core_glGetProgramPipelineiv( GLuint name, GLenum pname, GLint *params )
{
    struct core_pipeline *p = core_pipeline_find( name );
    if (!p) { core_error( GL_INVALID_OPERATION ); return; }
    switch (pname)
    {
    case 0x8259 : *params = p->active; break;
    case GL_VERTEX_SHADER: *params = p->stage[0]; break;
    case GL_TESS_CONTROL_SHADER_: *params = p->stage[1]; break;
    case GL_TESS_EVALUATION_SHADER_: *params = p->stage[2]; break;
    case GL_GEOMETRY_SHADER_: *params = p->stage[3]; break;
    case GL_FRAGMENT_SHADER: *params = p->stage[4]; break;
    case 0x8B83 : *params = p->stage[0] != 0; break;
    case 0x8B84 : *params = 0; break;
    default: core_error( GL_INVALID_ENUM ); break;
    }
}

static void core_glGetProgramPipelineInfoLog( GLuint name, GLsizei size, GLsizei *length, GLchar *log )
{
    if (!core_pipeline_find( name )) { core_error( GL_INVALID_OPERATION ); return; }
    if (size > 0 && log) log[0] = 0;
    if (length) *length = 0;
}

#define CORE_PIPELINE_OVERRIDES \
    CORE(glProgramParameteri), CORE(glCreateShaderProgramv), CORE(glGenProgramPipelines), CORE(glBindProgramPipeline), \
    CORE(glDeleteProgramPipelines), CORE(glIsProgramPipeline), CORE(glUseProgramStages), CORE(glActiveShaderProgram), \
    CORE(glValidateProgramPipeline), CORE(glGetProgramPipelineiv), CORE(glGetProgramPipelineInfoLog),
