struct core_note { char name[96]; int value, elements; char kind; };

static int core_program_notes( GLuint program, const struct core_program *p, struct core_note *notes, int max )
{
    GLuint shaders[8 + CORE_HELD];
    GLsizei count = 0, i;
    int n = 0, k;

    es.GetAttachedShaders( program, 8, &count, shaders );
    for (i = 0; p && i < CORE_HELD; i++) if (p->held[i]) shaders[count++] = p->held[i];
    for (i = 0; i < count; i++)
    {
        GLint length = 0;
        char *source, *line;

        es.GetShaderiv( shaders[i], GL_SHADER_SOURCE_LENGTH_, &length );
        if (length <= 1 || !(source = malloc( length ))) continue;
        es.GetShaderSource( shaders[i], length, NULL, source );
        for (line = source; (line = strstr( line, "//igx_" )); line += 6)
        {
            struct core_note note = { "", 0, 1, 0 };
            char *bracket;

            if (!strncmp( line, "//igx_uloc ", 11 )) note.kind = 'l';
            else if (!strncmp( line, "//igx_bind ", 11 )) note.kind = 'b';
            else continue;
            if (sscanf( line + 11, "%95s %d", note.name, &note.value ) != 2) continue;
            if ((bracket = strchr( note.name, '[' ))) { note.elements = atoi( bracket + 1 ); *bracket = 0; }
            for (k = 0; k < n; k++) if (notes[k].kind == note.kind && !strcmp( notes[k].name, note.name )) break;
            if (k == n && n < max) notes[n++] = note;
        }
        free( source );
    }
    return n;
}

static void core_apply_notes( GLuint program )
{
    struct ios_core_share *share = ios_core->share;
    struct core_note *notes;
    struct core_program *p;
    GLint current = 0, linked = 0, location;
    GLuint programs[IGXGLSL_P_COUNT], first;
    int n, i, k, e, count, max = 0;
    char name[128];

    es.GetProgramiv( program, 0x8B82 , &linked );
    pthread_mutex_lock( &share->lock );
    p = core_program_find( program, FALSE );
    pthread_mutex_unlock( &share->lock );
    if (!linked || (p && p->link_log)) return;
    count = core_es_programs( p, program, programs );
    first = p && p->emu ? p->emu->prog[IGXGLSL_P_VERTEX] : program;

    if (!core_dp_any && first && (es.GetUniformLocation( first, "igx_BaseVertex" ) >= 0 ||
                                  es.GetUniformLocation( first, "igx_BaseInstance" ) >= 0 ||
                                  es.GetUniformLocation( first, "igx_DrawID" ) >= 0)) core_dp_any = TRUE;

    if (!(notes = malloc( 128 * sizeof(*notes) ))) return;
    if (!(n = core_program_notes( program, p, notes, 128 ))) { free( notes ); return; }
    es.GetIntegerv( 0x8B8D, &current );
    for (i = 0; i < n; i++)
        if (notes[i].kind == 'l') max = max( max, notes[i].value + notes[i].elements );
    for (k = 0; k < count; k++)
    {
        es.UseProgram( programs[k] );
        for (i = 0; i < n; i++)
        {
            if (notes[i].kind == 'l') continue;
            for (e = 0; e < notes[i].elements; e++)
            {
                if (notes[i].elements > 1) snprintf( name, sizeof(name), "%s[%d]", notes[i].name, e );
                else snprintf( name, sizeof(name), "%s", notes[i].name );
                if ((location = es.GetUniformLocation( programs[k], name )) >= 0) es.Uniform1i( location, notes[i].value + e );
                else
                {
                    GLuint block = es.GetUniformBlockIndex( programs[k], name );
                    if (block != 0xffffffffu) es.UniformBlockBinding( programs[k], block, notes[i].value + e );
                }
            }
        }
    }
    es.UseProgram( current );
    if (!max || max > 4096) { free( notes ); return; }

    pthread_mutex_lock( &share->lock );
    p = core_program_find( program, TRUE );
    pthread_mutex_unlock( &share->lock );
    if (p && p->emu)
    {
        struct core_emu *emu = p->emu;
        struct core_emu_uniform *table = calloc( max, sizeof(*table) );

        if (!table) { free( notes ); return; }
        for (i = 0; i < max; i++) for (k = 0; k < IGXGLSL_P_COUNT; k++) table[i].loc[k] = -1;
        for (i = 0; i < n; i++)
        {
            if (notes[i].kind != 'l') continue;
            for (e = 0; e < notes[i].elements; e++)
            {
                struct core_emu_uniform *u = &table[notes[i].value + e];

                if (notes[i].elements > 1) snprintf( name, sizeof(name), "%s[%d]", notes[i].name, e );
                else snprintf( name, sizeof(name), "%s", notes[i].name );
                for (k = 0; k < IGXGLSL_P_COUNT; k++) if (emu->prog[k]) u->loc[k] = es.GetUniformLocation( emu->prog[k], name );
                free( u->name );
                u->name = strdup( name );
            }
        }
        for (i = 0; i < emu->uniform_count; i++) free( emu->uniforms[i].name );
        free( emu->uniforms );
        emu->uniforms = table;
        emu->uniform_count = max;
        emu->remap = TRUE;
    }
    else if (p)
    {
        struct core_remap_uniform *table = calloc( max, sizeof(*table) );

        if (!table) { free( notes ); return; }
        for (i = 0; i < max; i++) table[i].location = -1;
        for (i = 0; i < n; i++)
        {
            if (notes[i].kind != 'l') continue;
            for (e = 0; e < notes[i].elements; e++)
            {
                struct core_remap_uniform *u = &table[notes[i].value + e];

                if (notes[i].elements > 1) snprintf( name, sizeof(name), "%s[%d]", notes[i].name, e );
                else snprintf( name, sizeof(name), "%s", notes[i].name );
                u->location = es.GetUniformLocation( program, name );
                free( u->name );
                u->name = strdup( name );
            }
        }
        for (i = 0; i < p->uniform_count; i++) free( p->uniforms[i].name );
        free( p->uniforms );
        p->uniforms = table;
        p->uniform_count = max;
        p->remap = TRUE;
        if ((GLuint)current == program) ios_core->gs_program = p;
    }
    free( notes );
}

#define PI_UNIFORM        0x92E1
#define PI_UNIFORM_BLOCK  0x92E2
#define PI_INPUT          0x92E3
#define PI_OUTPUT         0x92E4
#define PI_XFB_VARYING    0x92F4

static GLint core_pi_count( GLuint program, GLenum interface )
{
    GLint count = 0;

    switch (interface)
    {
    case PI_UNIFORM: core_glGetProgramiv( program, 0x8B86, &count ); break;
    case PI_UNIFORM_BLOCK: core_glGetProgramiv( program, 0x8A36, &count ); break;
    case PI_INPUT: core_glGetProgramiv( program, 0x8B89, &count ); break;
    case PI_XFB_VARYING: core_glGetProgramiv( program, 0x8C83, &count ); break;
    default: break;
    }
    return count;
}

static void core_pi_name( GLuint program, GLenum interface, GLuint index, GLsizei size, GLsizei *length, char *name )
{
    GLint array = 0;
    GLenum type = 0;

    if (length) *length = 0;
    if (size > 0) name[0] = 0;
    switch (interface)
    {
    case PI_UNIFORM: core_glGetActiveUniform( program, index, size, length, &array, &type, name ); break;
    case PI_UNIFORM_BLOCK: GLC(glGetActiveUniformBlockName)( program, index, size, length, name ); break;
    case PI_INPUT: core_glGetActiveAttrib( program, index, size, length, &array, &type, name ); break;
    case PI_XFB_VARYING:
    {
        GLsizei var_size = 0;
        GLC(glGetTransformFeedbackVarying)( program, index, size, length, &var_size, &type, name );
        break;
    }
    default: core_error( GL_INVALID_ENUM ); break;
    }
}

static BOOL core_pi_known( GLenum interface )
{
    return interface == PI_UNIFORM || interface == PI_UNIFORM_BLOCK || interface == PI_INPUT || interface == PI_XFB_VARYING;
}

static void core_glGetProgramInterfaceiv( GLuint program, GLenum interface, GLenum pname, GLint *params )
{
    GLint count, i, best = 0;

    if (!core_pi_known( interface )) { CORE_UNPROVIDED( "a program interface other than uniforms, blocks, inputs and varyings" ); return; }
    count = core_pi_count( program, interface );
    if (pname == 0x92F5 ) { *params = count; return; }
    if (pname == 0x92F6 )
    {
        for (i = 0; i < count; i++)
        {
            char name[256];
            GLsizei length = 0;
            core_pi_name( program, interface, i, sizeof(name), &length, name );
            if (length + 1 > best) best = length + 1;
        }
        *params = best;
        return;
    }
    if (pname == 0x92F7 && interface == PI_UNIFORM_BLOCK)
    {
        for (i = 0; i < count; i++)
        {
            GLint n = 0;
            GLC(glGetActiveUniformBlockiv)( program, i, 0x8A42, &n );
            if (n > best) best = n;
        }
        *params = best;
        return;
    }
    core_error( GL_INVALID_ENUM );
}

static GLuint core_glGetProgramResourceIndex( GLuint program, GLenum interface, const GLchar *wanted )
{
    GLint count, i;
    size_t length;

    if (interface == 0x92E6 ) return core_cs_block_index( program, 2, wanted );

    if (!core_pi_known( interface )) return 0xffffffffu;
    count = core_pi_count( program, interface );
    length = strlen( wanted );
    for (i = 0; i < count; i++)
    {
        char name[256];
        core_pi_name( program, interface, i, sizeof(name), NULL, name );
        if (!strcmp( name, wanted )) return i;
        if (!strncmp( name, wanted, length ) && !strcmp( name + length, "[0]" )) return i;
    }
    return 0xffffffffu;
}

static void core_glGetProgramResourceName( GLuint program, GLenum interface, GLuint index, GLsizei size, GLsizei *length, GLchar *name )
{
    if (!core_pi_known( interface ) || index >= (GLuint)core_pi_count( program, interface )) { core_error( GL_INVALID_VALUE ); return; }
    core_pi_name( program, interface, index, size, length, name );
}

static GLint core_glGetProgramResourceLocation( GLuint program, GLenum interface, const GLchar *name )
{
    if (interface == PI_UNIFORM) return core_glGetUniformLocation( program, name );
    if (interface == PI_INPUT) return core_glGetAttribLocation( program, name );
    if (interface == PI_OUTPUT) return GLC(glGetFragDataLocation)( program, name );
    core_error( GL_INVALID_ENUM );
    return -1;
}

static GLint core_glGetProgramResourceLocationIndex( GLuint program, GLenum interface, const GLchar *name )
{
    if (interface != PI_OUTPUT) { core_error( GL_INVALID_ENUM ); return -1; }
    return GLC(glGetFragDataLocation)( program, name ) < 0 ? -1 : 0;
}

static int core_pi_property( GLuint program, GLenum interface, GLuint index, GLenum prop, GLint *out, int max )
{
    static const struct { GLenum prop, uniform; } map[] =
    {
        { 0x92FA , 0x8A37 }, { 0x92FB , 0x8A38 }, { 0x92FC , 0x8A3B },
        { 0x92FD , 0x8A3A }, { 0x92FE , 0x8A3C }, { 0x92FF , 0x8A3D },
        { 0x9300 , 0x8A3E },
    };
    char name[256];
    GLsizei length = 0;
    unsigned int i;
    GLint value = 0;

    if (!max) return 0;
    if (prop == 0x92F9 )
    {
        core_pi_name( program, interface, index, sizeof(name), &length, name );
        *out = length + 1;
        return 1;
    }
    if (interface == PI_UNIFORM_BLOCK)
    {
        GLint n = 0, list[512];

        switch (prop)
        {
        case 0x9302 : GLC(glGetActiveUniformBlockiv)( program, index, 0x8A3F, out ); return 1;
        case 0x9303 : GLC(glGetActiveUniformBlockiv)( program, index, 0x8A40, out ); return 1;
        case 0x9304 : GLC(glGetActiveUniformBlockiv)( program, index, 0x8A42, out ); return 1;
        case 0x9305 :
            GLC(glGetActiveUniformBlockiv)( program, index, 0x8A42, &n );
            if (n > (GLint)ARRAY_SIZE(list)) n = ARRAY_SIZE(list);
            if (n) GLC(glGetActiveUniformBlockiv)( program, index, 0x8A43, list );
            if (n > max) n = max;
            memcpy( out, list, n * sizeof(*out) );
            return n;
        case 0x9306: GLC(glGetActiveUniformBlockiv)( program, index, 0x8A44, out ); return 1;
        case 0x930A: GLC(glGetActiveUniformBlockiv)( program, index, 0x8A46, out ); return 1;
        default: core_error( GL_INVALID_OPERATION ); return 0;
        }
    }
    if (interface == PI_UNIFORM)
    {
        for (i = 0; i < ARRAY_SIZE(map); i++)
        {
            if (map[i].prop != prop) continue;
            GLC(glGetActiveUniformsiv)( program, 1, &index, map[i].uniform, &value );
            *out = value;
            return 1;
        }
        core_pi_name( program, interface, index, sizeof(name), NULL, name );
        if (prop == 0x930E ) { *out = core_glGetUniformLocation( program, name ); return 1; }
        if (prop == 0x9306 || prop == 0x930A)
        {
            *out = es.GetUniformLocation( program, name ) >= 0;
            return 1;
        }
    }
    else
    {
        GLint array = 0;
        GLenum type = 0;

        name[0] = 0;
        if (interface == PI_INPUT) core_glGetActiveAttrib( program, index, sizeof(name), NULL, &array, &type, name );
        else
        {
            GLsizei var_size = 0;
            GLC(glGetTransformFeedbackVarying)( program, index, sizeof(name), NULL, &var_size, &type, name );
            array = var_size;
        }
        switch (prop)
        {
        case 0x92FA: *out = type; return 1;
        case 0x92FB: *out = array; return 1;
        case 0x930E: *out = interface == PI_INPUT ? core_glGetAttribLocation( program, name ) : -1; return 1;
        case 0x9306: *out = interface == PI_INPUT; return 1;
        case 0x930A: *out = 0; return 1;
        }
    }
    core_error( GL_INVALID_OPERATION );
    return 0;
}

static void core_glGetProgramResourceiv( GLuint program, GLenum interface, GLuint index, GLsizei prop_count,
                                         const GLenum *props, GLsizei bufsize, GLsizei *length, GLint *params )
{
    GLsizei i, n = 0;

    if (!core_pi_known( interface ) || index >= (GLuint)core_pi_count( program, interface )) { core_error( GL_INVALID_VALUE ); return; }
    for (i = 0; i < prop_count && n < bufsize; i++)
        n += core_pi_property( program, interface, index, props[i], params + n, bufsize - n );
    if (length) *length = n;
}

static BOOL core_gl4x_available( const char *needs );

struct core_format_facts
{
    GLenum internal;
    BOOL supported, compressed, renderable, integer, blend, filter;
    GLint bits[7];
    GLint types[6];
};

static BOOL core_format_guess( GLenum internal, GLenum *format, GLenum *type )
{
    const struct core_tex_format *f = core_tex_format_find( internal );

    if (f) { *format = f->format; *type = f->type; return TRUE; }
    *type = GL_UNSIGNED_BYTE;
    if (internal >= GL_R8_SNORM && internal <= GL_RGBA8_SNORM)
    {
        static const GLenum formats[4] = { GL_RED, GL_RG, GL_RGB, GL_RGBA };
        *format = formats[internal - GL_R8_SNORM];
        *type = GL_BYTE;
        return TRUE;
    }
    switch (internal)
    {
    case GL_RED: case GL_RG: case GL_RGB: case GL_RGBA: *format = internal; return TRUE;
    case GL_R3_G3_B2: case GL_RGB4: case GL_RGB5: case GL_RGB10: case GL_RGB12: case GL_RGB16: *format = GL_RGB; return TRUE;
    case GL_RGBA2: case GL_RGBA12: *format = GL_RGBA; return TRUE;
    case GL_RGB8I: *format = GL_RGB_INTEGER; *type = GL_BYTE; return TRUE;
    case GL_RGB8UI: *format = GL_RGB_INTEGER; return TRUE;
    case GL_RGB16I: *format = GL_RGB_INTEGER; *type = GL_SHORT; return TRUE;
    case GL_RGB16UI: *format = GL_RGB_INTEGER; *type = GL_UNSIGNED_SHORT; return TRUE;
    case GL_RGB32I: *format = GL_RGB_INTEGER; *type = GL_INT; return TRUE;
    case GL_RGB32UI: *format = GL_RGB_INTEGER; *type = GL_UNSIGNED_INT; return TRUE;
    case GL_RGB10_A2UI: *format = GL_RGBA_INTEGER; *type = GL_UNSIGNED_INT_2_10_10_10_REV; return TRUE;
    case GL_DEPTH_COMPONENT: *format = internal; *type = GL_UNSIGNED_INT; return TRUE;
    case GL_DEPTH_COMPONENT32: *format = GL_DEPTH_COMPONENT; *type = GL_FLOAT; return TRUE;
    case GL_DEPTH_STENCIL: *format = internal; *type = GL_UNSIGNED_INT_24_8; return TRUE;
    }
    return FALSE;
}

static void core_format_measure( struct core_format_facts *facts )
{
    static const GLenum bits[7] = { GL_TEXTURE_RED_SIZE, GL_TEXTURE_GREEN_SIZE, GL_TEXTURE_BLUE_SIZE, GL_TEXTURE_ALPHA_SIZE,
                                    GL_TEXTURE_DEPTH_SIZE, GL_TEXTURE_STENCIL_SIZE, GL_TEXTURE_SHARED_SIZE };
    static const GLenum types[5] = { GL_TEXTURE_RED_TYPE, GL_TEXTURE_GREEN_TYPE, GL_TEXTURE_BLUE_TYPE, GL_TEXTURE_ALPHA_TYPE, GL_TEXTURE_DEPTH_TYPE };
    GLenum internal = facts->internal, format = 0, type = 0, attachment = GL_COLOR_ATTACHMENT0, error;
    GLint texture_before = 0, unpack = 0, draw_before = 0, count = 0, i;
    GLuint texture = 0, fbo = 0;
    BOOL texture_made = FALSE;

    while ((error = es.GetError())) core_error( error );
    es.GetIntegerv( GL_NUM_COMPRESSED_TEXTURE_FORMATS, &count );
    if (count > 0)
    {
        GLint *list = calloc( count, sizeof(*list) );
        if (list)
        {
            es.GetIntegerv( GL_COMPRESSED_TEXTURE_FORMATS, list );
            for (i = 0; i < count; i++) if (list[i] == (GLint)internal) facts->compressed = TRUE;
            free( list );
        }
    }
    if (facts->compressed) { facts->supported = facts->filter = TRUE; return; }

    ios_core->probing = TRUE;
    if (internal == GL_STENCIL_INDEX || internal == GL_STENCIL_INDEX8)
    {
        facts->supported = facts->renderable = TRUE;
        facts->bits[5] = 8;
        facts->types[5] = GL_UNSIGNED_INT;
    }
    else if (core_format_guess( internal, &format, &type ))
    {
        es.GetIntegerv( GL_TEXTURE_BINDING_2D, &texture_before );
        es.GetIntegerv( GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack );
        es.GetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &draw_before );
        if (unpack) es.BindBuffer( GL_PIXEL_UNPACK_BUFFER, 0 );
        es.GenTextures( 1, &texture );
        es.BindTexture( GL_TEXTURE_2D, texture );
        core_glTexImage2D( GL_TEXTURE_2D, 0, internal, 4, 4, 0, format, type, NULL );
        texture_made = !es.GetError();
        if (texture_made)
        {
            facts->supported = TRUE;
            facts->integer = format == GL_RED_INTEGER || format == GL_RG_INTEGER || format == GL_RGB_INTEGER || format == GL_RGBA_INTEGER;
            if (es.GetTexLevelParameterivANGLE)
            {
                for (i = 0; i < 7; i++) es.GetTexLevelParameterivANGLE( GL_TEXTURE_2D, 0, bits[i], &facts->bits[i] );
                for (i = 0; i < 5; i++) es.GetTexLevelParameterivANGLE( GL_TEXTURE_2D, 0, types[i], &facts->types[i] );
            }
            if (facts->bits[5]) facts->types[5] = GL_UNSIGNED_INT;
            if (format == GL_DEPTH_COMPONENT) attachment = GL_DEPTH_ATTACHMENT;
            else if (format == GL_DEPTH_STENCIL) attachment = GL_DEPTH_STENCIL_ATTACHMENT;
            es.GenFramebuffers( 1, &fbo );
            es.BindFramebuffer( GL_DRAW_FRAMEBUFFER, fbo );
            es.FramebufferTexture2D( GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D, texture, 0 );
            facts->renderable = es.CheckFramebufferStatus( GL_DRAW_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
            es.BindFramebuffer( GL_DRAW_FRAMEBUFFER, draw_before );
            es.DeleteFramebuffers( 1, &fbo );
            if (attachment != GL_COLOR_ATTACHMENT0) facts->filter = facts->bits[4] == 16 || core_gl4x_available( "GL_OES_texture_float_linear" );
            else if (!facts->integer)
            {
                BOOL wide = facts->types[0] == GL_FLOAT && facts->bits[0] == 32;
                facts->filter = !wide || core_gl4x_available( "GL_OES_texture_float_linear" );
                facts->blend = facts->renderable && (!wide || core_gl4x_available( "GL_EXT_float_blend" ));
            }
        }
        es.BindTexture( GL_TEXTURE_2D, texture_before );
        es.DeleteTextures( 1, &texture );
        if (unpack) es.BindBuffer( GL_PIXEL_UNPACK_BUFFER, unpack );
    }
    while (es.GetError()) {}
    ios_core->probing = FALSE;
}

static struct core_format_facts core_format_facts( GLenum internal )
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static struct core_format_facts known[160];
    static unsigned int count;
    struct core_format_facts facts = { internal };
    unsigned int i;

    pthread_mutex_lock( &lock );
    for (i = 0; i < count; i++) if (known[i].internal == internal) { facts = known[i]; break; }
    if (i == count)
    {
        core_format_measure( &facts );
        if (count < ARRAY_SIZE(known)) known[count++] = facts;
    }
    pthread_mutex_unlock( &lock );
    return facts;
}

static unsigned int core_format_block( GLenum internal, GLenum *view_class )
{
    switch (internal)
    {
    case GL_COMPRESSED_RGB_S3TC_DXT1_EXT: case GL_COMPRESSED_SRGB_S3TC_DXT1_EXT: *view_class = GL_VIEW_CLASS_S3TC_DXT1_RGB; return 8;
    case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT: case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT: *view_class = GL_VIEW_CLASS_S3TC_DXT1_RGBA; return 8;
    case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT: case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT: *view_class = GL_VIEW_CLASS_S3TC_DXT3_RGBA; return 16;
    case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT: case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT: *view_class = GL_VIEW_CLASS_S3TC_DXT5_RGBA; return 16;
    case GL_COMPRESSED_RED_RGTC1: case GL_COMPRESSED_SIGNED_RED_RGTC1: *view_class = GL_VIEW_CLASS_RGTC1_RED; return 8;
    case GL_COMPRESSED_RG_RGTC2: case GL_COMPRESSED_SIGNED_RG_RGTC2: *view_class = GL_VIEW_CLASS_RGTC2_RG; return 16;
    case GL_COMPRESSED_RGBA_BPTC_UNORM: case GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM: *view_class = GL_VIEW_CLASS_BPTC_UNORM; return 16;
    case GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT: case GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT: *view_class = GL_VIEW_CLASS_BPTC_FLOAT; return 16;
    case GL_COMPRESSED_RGB8_ETC2: case GL_COMPRESSED_SRGB8_ETC2: *view_class = GL_VIEW_CLASS_ETC2_RGB; return 8;
    case GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2: case GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2: *view_class = GL_VIEW_CLASS_ETC2_RGBA; return 8;
    case GL_COMPRESSED_RGBA8_ETC2_EAC: case GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC: *view_class = GL_VIEW_CLASS_ETC2_EAC_RGBA; return 16;
    case GL_COMPRESSED_R11_EAC: case GL_COMPRESSED_SIGNED_R11_EAC: *view_class = GL_VIEW_CLASS_EAC_R11; return 8;
    case GL_COMPRESSED_RG11_EAC: case GL_COMPRESSED_SIGNED_RG11_EAC: *view_class = GL_VIEW_CLASS_EAC_RG11; return 16;
    }
    *view_class = 0;
    return 0;
}

static GLenum core_format_view_class( unsigned int bits )
{
    switch (bits)
    {
    case 128: return GL_VIEW_CLASS_128_BITS; case 96: return GL_VIEW_CLASS_96_BITS; case 64: return GL_VIEW_CLASS_64_BITS;
    case 48: return GL_VIEW_CLASS_48_BITS; case 32: return GL_VIEW_CLASS_32_BITS; case 24: return GL_VIEW_CLASS_24_BITS;
    case 16: return GL_VIEW_CLASS_16_BITS; case 8: return GL_VIEW_CLASS_8_BITS;
    }
    return 0;
}

static GLenum core_format_image_class( GLenum internal, const struct core_format_facts *f )
{
    int channels = !!f->bits[0] + !!f->bits[1] + !!f->bits[2] + !!f->bits[3];

    if (internal == GL_R11F_G11F_B10F) return GL_IMAGE_CLASS_11_11_10;
    if (internal == GL_RGB10_A2 || internal == GL_RGB10_A2UI) return GL_IMAGE_CLASS_10_10_10_2;
    if (channels == 4) return f->bits[0] == 32 ? GL_IMAGE_CLASS_4_X_32 : f->bits[0] == 16 ? GL_IMAGE_CLASS_4_X_16 : GL_IMAGE_CLASS_4_X_8;
    if (channels == 2) return f->bits[0] == 32 ? GL_IMAGE_CLASS_2_X_32 : f->bits[0] == 16 ? GL_IMAGE_CLASS_2_X_16 : GL_IMAGE_CLASS_2_X_8;
    return f->bits[0] == 32 ? GL_IMAGE_CLASS_1_X_32 : f->bits[0] == 16 ? GL_IMAGE_CLASS_1_X_16 : GL_IMAGE_CLASS_1_X_8;
}

static GLint64 core_format_limit( GLenum target, GLenum pname )
{
    GLint size = 0, layers = 1, height, depth = 1;

    es.GetIntegerv( target == GL_TEXTURE_3D ? GL_MAX_3D_TEXTURE_SIZE : target == GL_RENDERBUFFER ? GL_MAX_RENDERBUFFER_SIZE :
                    target == GL_TEXTURE_CUBE_MAP || target == GL_TEXTURE_CUBE_MAP_ARRAY ? GL_MAX_CUBE_MAP_TEXTURE_SIZE : GL_MAX_TEXTURE_SIZE, &size );
    if (target == GL_TEXTURE_1D_ARRAY || target == GL_TEXTURE_2D_ARRAY || target == GL_TEXTURE_CUBE_MAP_ARRAY || target == GL_TEXTURE_2D_MULTISAMPLE_ARRAY)
        es.GetIntegerv( GL_MAX_ARRAY_TEXTURE_LAYERS, &layers );
    height = target == GL_TEXTURE_1D || target == GL_TEXTURE_1D_ARRAY || target == GL_TEXTURE_BUFFER ? 1 : size;
    if (target == GL_TEXTURE_3D) depth = size;
    switch (pname)
    {
    case GL_MAX_WIDTH: return size;
    case GL_MAX_HEIGHT: return height == 1 ? 0 : height;
    case GL_MAX_DEPTH: return depth == 1 ? 0 : depth;
    case GL_MAX_LAYERS: return layers == 1 ? 0 : layers;
    default: return (GLint64)size * height * depth * layers * (target == GL_TEXTURE_CUBE_MAP ? 6 : 1);
    }
}

static void core_glGetInternalformati64v( GLenum target, GLenum internal, GLenum pname, GLsizei count, GLint64 *params )
{
    void (*es_query)( GLenum, GLenum, GLenum, GLsizei, GLint * ) = (void *)egl.GetProcAddress( "glGetInternalformativ" );
    const struct core_tex_format *layout = core_tex_format_find( internal );
    struct core_format_facts f = core_format_facts( internal );
    BOOL depth = f.bits[4] > 0, stencil = f.bits[5] > 0, colour = f.supported && !depth && !stencil;
    BOOL samples = target == GL_TEXTURE_2D_MULTISAMPLE || target == GL_TEXTURE_2D_MULTISAMPLE_ARRAY;
    BOOL buffer = target == GL_TEXTURE_BUFFER, storage = target == GL_RENDERBUFFER, sampled, image, srgb;
    unsigned int texel = f.bits[0] + f.bits[1] + f.bits[2] + f.bits[3], block;
    GLint list[32] = { 0 }, n = 0, i;
    GLenum view_class;
    GLint64 value = 0;

    if (count <= 0) return;
    if (target == GL_TEXTURE_RECTANGLE) target = GL_TEXTURE_2D;
    if (storage || samples) f.supported = f.renderable;
    else if (buffer) f.supported = layout && core_format_texel_bytes( layout );
    else if (target == GL_TEXTURE_3D && (depth || stencil || f.compressed)) f.supported = FALSE;
    else if (f.compressed && (target == GL_TEXTURE_1D || target == GL_TEXTURE_1D_ARRAY)) f.supported = FALSE;
    else if (internal == GL_STENCIL_INDEX || internal == GL_STENCIL_INDEX8) f.supported = FALSE;
    f.renderable = f.renderable && f.supported && !buffer;
    sampled = f.supported && !storage;
    block = core_format_block( internal, &view_class );
    srgb = internal == GL_SRGB8 || internal == GL_SRGB8_ALPHA8 || (internal >= GL_COMPRESSED_SRGB_S3TC_DXT1_EXT && internal <= GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT) ||
           internal == GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM || internal == GL_COMPRESSED_SRGB8_ETC2 ||
           internal == GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2 || internal == GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC;
    image = sampled && !samples && cs_available() && cs_image_format( internal );

    if (pname == GL_NUM_SAMPLE_COUNTS || pname == GL_SAMPLES)
    {
        if (f.renderable && (storage || samples))
        {
            GLenum es_format = internal, format = 0, type = 0;

            core_tex_alloc_format( (GLint *)&es_format, &format, &type, NULL );
            es_format = core_renderbuffer_format( es_format );
            es_query( samples ? GL_TEXTURE_2D_MULTISAMPLE : GL_RENDERBUFFER, es_format, GL_NUM_SAMPLE_COUNTS, 1, &n );
            if (n > 32) n = 32;
            if (n && pname == GL_SAMPLES) es_query( samples ? GL_TEXTURE_2D_MULTISAMPLE : GL_RENDERBUFFER, es_format, GL_SAMPLES, n, list );
        }
        if (pname == GL_NUM_SAMPLE_COUNTS) { params[0] = n; return; }
        for (i = 0; i < n && i < count; i++) params[i] = list[i];
        return;
    }
#define FULL( cond ) value = (cond) ? GL_FULL_SUPPORT : GL_NONE; break
    if (f.supported || pname == GL_INTERNALFORMAT_SUPPORTED) switch (pname)
    {
    case GL_INTERNALFORMAT_SUPPORTED: value = f.supported; break;
    case GL_INTERNALFORMAT_PREFERRED: value = internal; break;
    case GL_INTERNALFORMAT_RED_SIZE: case GL_INTERNALFORMAT_GREEN_SIZE: case GL_INTERNALFORMAT_BLUE_SIZE: case GL_INTERNALFORMAT_ALPHA_SIZE:
    case GL_INTERNALFORMAT_DEPTH_SIZE: case GL_INTERNALFORMAT_STENCIL_SIZE: case GL_INTERNALFORMAT_SHARED_SIZE:
        value = f.bits[pname - GL_INTERNALFORMAT_RED_SIZE]; break;
    case GL_INTERNALFORMAT_RED_TYPE: case GL_INTERNALFORMAT_GREEN_TYPE: case GL_INTERNALFORMAT_BLUE_TYPE: case GL_INTERNALFORMAT_ALPHA_TYPE:
    case GL_INTERNALFORMAT_DEPTH_TYPE: case GL_INTERNALFORMAT_STENCIL_TYPE:
        value = f.types[pname - GL_INTERNALFORMAT_RED_TYPE]; break;
    case GL_MAX_WIDTH: case GL_MAX_HEIGHT: case GL_MAX_DEPTH: case GL_MAX_LAYERS: case GL_MAX_COMBINED_DIMENSIONS:
        value = core_format_limit( target, pname ); break;
    case GL_COLOR_COMPONENTS: value = colour; break;
    case GL_DEPTH_COMPONENTS: value = depth; break;
    case GL_STENCIL_COMPONENTS: value = stencil; break;
    case GL_COLOR_RENDERABLE: value = f.renderable && colour; break;
    case GL_DEPTH_RENDERABLE: value = f.renderable && depth; break;
    case GL_STENCIL_RENDERABLE: value = f.renderable && stencil; break;
    case GL_FRAMEBUFFER_RENDERABLE: FULL( f.renderable );
    case GL_FRAMEBUFFER_RENDERABLE_LAYERED:
        FULL( f.renderable && (target == GL_TEXTURE_2D_ARRAY || target == GL_TEXTURE_CUBE_MAP || target == GL_TEXTURE_CUBE_MAP_ARRAY || target == GL_TEXTURE_3D) );
    case GL_FRAMEBUFFER_BLEND: FULL( f.renderable && f.blend );
    case GL_READ_PIXELS: FULL( f.renderable && colour );
    case GL_READ_PIXELS_FORMAT: case GL_TEXTURE_IMAGE_FORMAT: case GL_GET_TEXTURE_IMAGE_FORMAT: value = layout ? layout->format : 0; break;
    case GL_READ_PIXELS_TYPE: case GL_TEXTURE_IMAGE_TYPE: case GL_GET_TEXTURE_IMAGE_TYPE: value = layout ? layout->type : 0; break;
    case GL_MIPMAP: value = sampled && !buffer && !samples; break;
    case GL_MANUAL_GENERATE_MIPMAP: FULL( sampled && !buffer && !samples && f.renderable && colour && f.filter );
    case GL_COLOR_ENCODING: value = !colour ? 0 : srgb ? GL_SRGB : GL_LINEAR; break;
    case GL_SRGB_READ: FULL( sampled && srgb );
    case GL_SRGB_WRITE: FULL( f.renderable && srgb );
    case GL_FILTER: FULL( sampled && !buffer && !samples && f.filter );
    case GL_VERTEX_TEXTURE: case GL_TESS_CONTROL_TEXTURE: case GL_TESS_EVALUATION_TEXTURE: case GL_GEOMETRY_TEXTURE: case GL_FRAGMENT_TEXTURE:
        FULL( sampled );
    case GL_COMPUTE_TEXTURE: FULL( sampled && cs_available() );
    case GL_TEXTURE_SHADOW: FULL( sampled && depth && !samples && !buffer );
    case GL_TEXTURE_GATHER: FULL( sampled && !samples && !buffer && target != GL_TEXTURE_3D && target != GL_TEXTURE_1D && target != GL_TEXTURE_1D_ARRAY );
    case GL_TEXTURE_GATHER_SHADOW: FULL( sampled && depth && !samples && !buffer && target != GL_TEXTURE_1D && target != GL_TEXTURE_1D_ARRAY );
    case GL_SHADER_IMAGE_LOAD: case GL_SHADER_IMAGE_STORE: FULL( image );
    case GL_SHADER_IMAGE_ATOMIC: FULL( image && (internal == GL_R32I || internal == GL_R32UI) );
    case GL_IMAGE_TEXEL_SIZE: value = image ? texel : 0; break;
    case GL_IMAGE_COMPATIBILITY_CLASS: value = image ? core_format_image_class( internal, &f ) : 0; break;
    case GL_IMAGE_PIXEL_FORMAT: value = image && layout ? layout->format : 0; break;
    case GL_IMAGE_PIXEL_TYPE: value = image && layout ? layout->type : 0; break;
    case GL_IMAGE_FORMAT_COMPATIBILITY_TYPE: value = image ? GL_IMAGE_FORMAT_COMPATIBILITY_BY_SIZE : 0; break;
    case GL_TEXTURE_COMPRESSED: value = f.compressed; break;
    case GL_TEXTURE_COMPRESSED_BLOCK_WIDTH: case GL_TEXTURE_COMPRESSED_BLOCK_HEIGHT: value = block ? 4 : 0; break;
    case GL_TEXTURE_COMPRESSED_BLOCK_SIZE: value = block * 8; break;
    case GL_CLEAR_BUFFER: FULL( buffer );
    case GL_CLEAR_TEXTURE: FULL( sampled && !buffer && !f.compressed );
    case GL_TEXTURE_VIEW: core_igx_load(); FULL( sampled && !buffer && !depth && igx.texture_view );
    case GL_VIEW_COMPATIBILITY_CLASS: value = !sampled || depth || stencil ? 0 : block ? view_class : core_format_view_class( texel ); break;
    default: break;
    }
#undef FULL
    params[0] = value;
}

static void core_glGetInternalformativ( GLenum target, GLenum internal, GLenum pname, GLsizei count, GLint *params )
{
    GLint64 values[32];
    GLsizei i;

    if (count > 32) count = 32;
    for (i = 0; i < count; i++) values[i] = params[i];
    core_glGetInternalformati64v( target, internal, pname, count, values );
    for (i = 0; i < count; i++) params[i] = values[i] > 0x7fffffff ? 0x7fffffff : values[i];
}

#define CORE_QUERY4_OVERRIDES \
    CORE(glGetProgramInterfaceiv), CORE(glGetProgramResourceIndex), CORE(glGetProgramResourceName), \
    CORE(glGetProgramResourceLocation), CORE(glGetProgramResourceLocationIndex), CORE(glGetProgramResourceiv), \
    CORE(glGetInternalformativ), CORE(glGetInternalformati64v),
