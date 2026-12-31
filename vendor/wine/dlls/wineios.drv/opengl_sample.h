static char *core_sample_qualify( const char *source, const char *direction, BOOL fragment )
{
    static const char extensions[] = "#extension GL_OES_sample_variables : require\n"
                                     "#extension GL_OES_shader_multisample_interpolation : require\n";
    static const char force[] = "\n    if (gl_SampleID < 0) discard;";
    size_t length = strlen( source ), room = length * 2 + 512, n = 0, dir = strlen( direction );
    const char *line = source, *entry;
    char *out = malloc( room );
    BOOL forced = !fragment, main_seen = FALSE;

    if (!out) return NULL;
    while (*line)
    {
        const char *end = strchr( line, '\n' ), *rest = line;
        size_t size = end ? (size_t)(end - line) + 1 : strlen( line );

        if (!strncmp( rest, "centroid ", 9 )) rest += 9;
        if (!strncmp( rest, direction, dir ))
        {
            n += snprintf( out + n, room - n, "sample " );
            size -= rest - line;
            line = rest;
        }
        memcpy( out + n, line, size );
        n += size;
        if (!strncmp( line, "#version", 8 )) n += snprintf( out + n, room - n, "%s", extensions );
        line += size;
        if (!forced && !strncmp( line - size, "void main()", 11 )) main_seen = TRUE;
        if (!forced && main_seen && (entry = memchr( line - size, '{', size )))
        {
            n += snprintf( out + n, room - n, "%s\n", force + 1 );
            forced = TRUE;
        }
    }
    out[n] = 0;
    return out;
}

static GLuint core_sample_begin(void)
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    struct core_separable vs, fs;
    GLint samples = 0, current = 0;

    es.GetIntegerv( 0x80A9 , &samples );
    if (samples * ios_core->min_sample_shading <= 1) return 0;
    {
        const char *extensions = (const char *)es.GetString( GL_EXTENSIONS );
        if (!extensions || !strstr( extensions, "GL_OES_shader_multisample_interpolation" ))
        {
            CORE_UNPROVIDED( "sample shading on this GPU (it has no per-sample interpolation)" );
            return 0;
        }
    }
    es.GetIntegerv( 0x8B8D , &current );
    pthread_mutex_lock( &share->lock );
    p = current ? core_program_find( current, FALSE ) : NULL;
    pthread_mutex_unlock( &share->lock );
    if (!p || !p->essl[0] || !p->essl[1]) return 0;
    if (!p->sample_program)
    {
        memset( &vs, 0, sizeof(vs) );
        memset( &fs, 0, sizeof(fs) );
        vs.name = current;
        vs.source[0] = core_sample_qualify( p->essl[0], "out ", FALSE );
        fs.source[1] = core_sample_qualify( p->essl[1], "in ", TRUE );
        if (vs.source[0] && fs.source[1]) p->sample_program = core_combine( &vs, &fs );
        free( vs.source[0] );
        free( fs.source[1] );
        if (!p->sample_program) { p->essl[1][0] = 0; free( p->essl[1] ); p->essl[1] = NULL; return 0; }
    }
    es.UseProgram( p->sample_program );
    core_copy_uniforms( current, p->sample_program );
    return current;
}

static void core_sample_linked( GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct core_program *p;
    GLuint shaders[8];
    GLsizei count = 0, i;
    GLint linked = 0;
    char *essl[2] = { NULL, NULL };

    es.GetProgramiv( program, 0x8B82 , &linked );
    if (linked) es.GetAttachedShaders( program, ARRAY_SIZE(shaders), &count, shaders );
    for (i = 0; i < count; i++)
    {
        GLint type = 0, length = 0, stage;
        es.GetShaderiv( shaders[i], 0x8B4F, &type );
        es.GetShaderiv( shaders[i], 0x8B88, &length );
        stage = type == GL_VERTEX_SHADER ? 0 : type == GL_FRAGMENT_SHADER ? 1 : -1;
        if (stage < 0 || essl[stage] || !(essl[stage] = malloc( length + 1 ))) continue;
        es.GetShaderSource( shaders[i], length + 1, NULL, essl[stage] );
    }
    pthread_mutex_lock( &share->lock );
    p = core_program_find( program, essl[0] && essl[1] );
    if (p)
    {
        if (p->sample_program) es.DeleteProgram( p->sample_program );
        p->sample_program = 0;
        for (i = 0; i < 2; i++) { free( p->essl[i] ); p->essl[i] = essl[i]; essl[i] = NULL; }
    }
    pthread_mutex_unlock( &share->lock );
    free( essl[0] );
    free( essl[1] );
}

static void core_glMinSampleShading( GLfloat value )
{
    ios_core->min_sample_shading_value = value < 0 ? 0 : value > 1 ? 1 : value;
    ios_core->min_sample_shading = ios_core->sample_shading ? ios_core->min_sample_shading_value : 0;
}
