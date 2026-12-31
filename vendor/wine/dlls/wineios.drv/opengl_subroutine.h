static void core_subroutine_linked( GLuint program )
{
    GLuint shaders[8];
    GLsizei count = 0, i;
    char *lines[2] = { NULL, NULL };
    struct core_program *p;
    GLint linked = 0;

    es.GetProgramiv( program, 0x8B82 , &linked );
    if (linked) es.GetAttachedShaders( program, ARRAY_SIZE(shaders), &count, shaders );
    for (i = 0; i < count; i++)
    {
        GLint type = 0, length = 0, stage;
        char *source, *at;

        es.GetShaderiv( shaders[i], 0x8B4F , &type );
        es.GetShaderiv( shaders[i], 0x8B88 , &length );
        stage = type == GL_VERTEX_SHADER ? 0 : type == GL_FRAGMENT_SHADER ? 1 : -1;
        if (stage < 0 || !(source = malloc( length + 1 ))) continue;
        source[0] = 0;
        es.GetShaderSource( shaders[i], length + 1, NULL, source );
        if (!lines[stage] && (at = strstr( source, "//igx_sub " ))) lines[stage] = strdup( at );
        free( source );
    }
    pthread_mutex_lock( &ios_core->share->lock );
    if ((p = core_program_find( program, lines[0] || lines[1] )))
    {
        for (i = 0; i < 2; i++) { free( p->subroutines[i] ); p->subroutines[i] = lines[i]; lines[i] = NULL; }
    }
    pthread_mutex_unlock( &ios_core->share->lock );
    free( lines[0] ); free( lines[1] );
}

static char *core_subroutine_lines( GLuint program, GLenum stage )
{
    struct core_program *p;
    char *text = NULL;
    int index = stage == GL_VERTEX_SHADER ? 0 : stage == GL_FRAGMENT_SHADER ? 1 : -1;

    if (index < 0) return NULL;
    pthread_mutex_lock( &ios_core->share->lock );
    if ((p = core_program_find( program, FALSE )) && p->subroutines[index]) text = strdup( p->subroutines[index] );
    pthread_mutex_unlock( &ios_core->share->lock );
    return text;
}

struct core_subroutine
{
    char name[128];
    int index;
    int size;
    int compatible[32], compatible_count;
};

static BOOL core_subroutine_next( const char **at, BOOL uniform, struct core_subroutine *out )
{
    const char *line = *at;

    while (line && (line = strstr( line, uniform ? "//igx_sub uni " : "//igx_sub fn " )))
    {
        int used = 0, value, n;
        line += uniform ? 14 : 13;
        memset( out, 0, sizeof(*out) );
        if (uniform)
        {
            if (sscanf( line, "%d %d %127s%n", &out->index, &out->size, out->name, &used ) != 3) continue;
            line += used;
            while (*line == ' ' && sscanf( line, "%d%n", &value, &n ) == 1)
            {
                if (out->compatible_count < (int)ARRAY_SIZE(out->compatible)) out->compatible[out->compatible_count++] = value;
                line += n;
            }
        }
        else if (sscanf( line, "%d %127s", &out->index, out->name ) != 2) continue;
        *at = line;
        return TRUE;
    }
    return FALSE;
}

static BOOL core_subroutine_at( const char *lines, int location, struct core_subroutine *out )
{
    while (core_subroutine_next( &lines, TRUE, out ))
        if (location >= out->index && location < out->index + out->size) return TRUE;
    return FALSE;
}

static GLuint core_glGetSubroutineIndex( GLuint program, GLenum stage, const GLchar *name )
{
    char *lines = core_subroutine_lines( program, stage );
    const char *at = lines;
    struct core_subroutine s;
    GLuint index = 0xffffffffu;

    while (core_subroutine_next( &at, FALSE, &s )) if (!strcmp( s.name, name )) { index = s.index; break; }
    free( lines );
    return index;
}

static GLint core_glGetSubroutineUniformLocation( GLuint program, GLenum stage, const GLchar *name )
{
    char *lines = core_subroutine_lines( program, stage );
    const char *at = lines, *bracket = strchr( name, '[' );
    size_t length = bracket ? (size_t)(bracket - name) : strlen( name );
    int element = bracket ? atoi( bracket + 1 ) : 0;
    struct core_subroutine s;
    GLint location = -1;

    while (core_subroutine_next( &at, TRUE, &s ))
        if (strlen( s.name ) == length && !strncmp( s.name, name, length ))
        {
            if (element >= 0 && element < s.size) location = s.index + element;
            break;
        }
    free( lines );
    return location;
}

static int core_subroutine_locations( const char *lines )
{
    struct core_subroutine s;
    int total = 0;
    while (core_subroutine_next( &lines, TRUE, &s )) if (s.index + s.size > total) total = s.index + s.size;
    return total;
}

static GLint core_subroutine_int( GLuint program, const struct core_subroutine *s, int location )
{
    char name[160];
    sprintf( name, "igxsub_%s[%d]", s->name, location - s->index );
    return es.GetUniformLocation( program, name );
}

static void core_glUniformSubroutinesuiv( GLenum stage, GLsizei count, const GLuint *indices )
{
    GLuint program = ios_core->user_program;
    char *lines;
    struct core_subroutine s;
    int i;

    if (!program) { core_error( GL_INVALID_OPERATION ); return; }
    if (!(lines = core_subroutine_lines( program, stage ))) { if (count) core_error( GL_INVALID_VALUE ); return; }
    if (count != core_subroutine_locations( lines )) core_error( GL_INVALID_VALUE );
    else for (i = 0; i < count; i++)
        if (core_subroutine_at( lines, i, &s )) es.Uniform1i( core_subroutine_int( program, &s, i ), indices[i] );
    free( lines );
}

static void core_glGetUniformSubroutineuiv( GLenum stage, GLint location, GLuint *params )
{
    GLuint program = ios_core->user_program;
    char *lines = program ? core_subroutine_lines( program, stage ) : NULL;
    struct core_subroutine s;
    GLint value = 0, at;

    if (!lines || !core_subroutine_at( lines, location, &s )) core_error( program ? GL_INVALID_VALUE : GL_INVALID_OPERATION );
    else if ((at = core_subroutine_int( program, &s, location )) >= 0)
    {
        es.GetUniformiv( program, at, &value );
        *params = value;
    }
    free( lines );
}

static void core_subroutine_name( const char *name, GLsizei size, GLsizei *length, GLchar *out )
{
    int n = strlen( name );
    if (size <= 0) n = 0;
    else { if (n >= size) n = size - 1; memcpy( out, name, n ); out[n] = 0; }
    if (length) *length = n;
}

static void core_glGetActiveSubroutineName( GLuint program, GLenum stage, GLuint index, GLsizei size, GLsizei *length,
                                            GLchar *name )
{
    char *lines = core_subroutine_lines( program, stage );
    const char *at = lines;
    struct core_subroutine s;

    while (core_subroutine_next( &at, FALSE, &s ))
        if (s.index == (int)index) { core_subroutine_name( s.name, size, length, name ); free( lines ); return; }
    free( lines );
    core_error( GL_INVALID_VALUE );
}

static BOOL core_subroutine_uniform( GLuint program, GLenum stage, GLuint index, struct core_subroutine *s )
{
    char *lines = core_subroutine_lines( program, stage );
    const char *at = lines;
    BOOL found = FALSE;
    GLuint i = 0;

    while (!found && core_subroutine_next( &at, TRUE, s )) found = i++ == index;
    free( lines );
    if (!found) core_error( GL_INVALID_VALUE );
    return found;
}

static void core_glGetActiveSubroutineUniformName( GLuint program, GLenum stage, GLuint index, GLsizei size,
                                                   GLsizei *length, GLchar *name )
{
    struct core_subroutine s;
    if (core_subroutine_uniform( program, stage, index, &s )) core_subroutine_name( s.name, size, length, name );
}

static void core_glGetActiveSubroutineUniformiv( GLuint program, GLenum stage, GLuint index, GLenum pname, GLint *values )
{
    struct core_subroutine s;
    int i;

    if (!core_subroutine_uniform( program, stage, index, &s )) return;
    switch (pname)
    {
    case 0x8E4A : *values = s.compatible_count; break;
    case 0x8E4B : for (i = 0; i < s.compatible_count; i++) values[i] = s.compatible[i]; break;
    case 0x8A38 : *values = s.size; break;
    case 0x8A39 : *values = strlen( s.name ) + 1; break;
    default: core_error( GL_INVALID_ENUM );
    }
}

static void core_glGetProgramStageiv( GLuint program, GLenum stage, GLenum pname, GLint *values )
{
    char *lines = core_subroutine_lines( program, stage );
    const char *at = lines;
    struct core_subroutine s;
    int functions = 0, uniforms = 0, longest_function = 0, longest_uniform = 0;

    while (core_subroutine_next( &at, FALSE, &s ))
    {
        functions++;
        if ((int)strlen( s.name ) + 1 > longest_function) longest_function = strlen( s.name ) + 1;
    }
    for (at = lines; core_subroutine_next( &at, TRUE, &s ); uniforms++)
        if ((int)strlen( s.name ) + 1 > longest_uniform) longest_uniform = strlen( s.name ) + 1;
    switch (pname)
    {
    case 0x8DE5 : *values = functions; break;
    case 0x8DE6 : *values = uniforms; break;
    case 0x8E47 : *values = core_subroutine_locations( lines ); break;
    case 0x8E48 : *values = longest_function; break;
    case 0x8E49 : *values = longest_uniform; break;
    default: core_error( GL_INVALID_ENUM );
    }
    free( lines );
}

#define CORE_SUBROUTINE_OVERRIDES \
    CORE(glGetSubroutineIndex), CORE(glGetSubroutineUniformLocation), CORE(glUniformSubroutinesuiv), \
    CORE(glGetUniformSubroutineuiv), CORE(glGetActiveSubroutineName), CORE(glGetActiveSubroutineUniformName), \
    CORE(glGetActiveSubroutineUniformiv), CORE(glGetProgramStageiv),
