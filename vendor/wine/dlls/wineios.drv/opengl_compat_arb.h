static GLuint cf_glCreateShaderObjectARB( GLenum type ) { return core_glCreateShader( type ); }
static GLuint cf_glCreateProgramObjectARB(void) { return cfes_CreateProgram(); }
static void cf_glShaderSourceARB( GLuint shader, GLsizei count, const GLcharARB **string, const GLint *length )
{
    core_glShaderSource( shader, count, (const GLchar *const *)string, length );
}
static void cf_glCompileShaderARB( GLuint shader ) { core_glCompileShader( shader ); }
static void cf_glAttachObjectARB( GLuint program, GLuint shader ) { core_glAttachShader( program, shader ); }
static void cf_glDetachObjectARB( GLuint program, GLuint shader ) { core_glDetachShader( program, shader ); }
static void cf_glLinkProgramARB( GLuint program ) { cf_glLinkProgram( program ); }
static void cf_glUseProgramObjectARB( GLuint program ) { cf_glUseProgram( program ); }
static BOOL cf_is_program( GLuint object ) { return es.IsProgram( object ); }
static void cf_glDeleteObjectARB( GLuint object )
{
    if (cf_is_program( object )) cf_glDeleteProgram( object );
    else core_glDeleteShader( object );
}
static GLuint cf_glGetHandleARB( GLenum pname )
{
    struct compat *c = ios_core->compat;
    return pname == 0x8B40 && c ? c->program : 0;
}
static void cf_glGetObjectParameterivARB( GLuint object, GLenum pname, GLint *params )
{
    BOOL program = cf_is_program( object );
    if (pname == 0x8B4E ) *params = program ? 0x8B40 : 0x8B48;
    else if (program) core_glGetProgramiv( object, pname, params );
    else core_glGetShaderiv( object, pname, params );
}
static void cf_glGetObjectParameterfvARB( GLuint object, GLenum pname, GLfloat *params )
{
    GLint v = 0;
    cf_glGetObjectParameterivARB( object, pname, &v );
    *params = (GLfloat)v;
}
static void cf_glGetInfoLogARB( GLuint object, GLsizei size, GLsizei *length, GLcharARB *log )
{
    if (cf_is_program( object )) core_glGetProgramInfoLog( object, size, length, log );
    else core_glGetShaderInfoLog( object, size, length, log );
}
static void cf_glGetAttachedObjectsARB( GLuint program, GLsizei max, GLsizei *count, GLuint *objects )
{
    es.GetAttachedShaders( program, max, count, objects );
}

#define CF_ARB_ENTRIES \
    CF(glCreateShaderObjectARB), CF(glCreateProgramObjectARB), CF(glShaderSourceARB), CF(glCompileShaderARB), \
    CF(glAttachObjectARB), CF(glDetachObjectARB), CF(glLinkProgramARB), CF(glUseProgramObjectARB), CF(glDeleteObjectARB), \
    CF(glGetHandleARB), CF(glGetObjectParameterivARB), CF(glGetObjectParameterfvARB), CF(glGetInfoLogARB), \
    CF(glGetAttachedObjectsARB),
