#define CS_SHADER_          0x91B9
#define CS_STORAGE_BUFFER_  0x90D2
#define CS_ATOMIC_BUFFER_   0x92C0
#define CS_SSBO_BINDINGS    16
#define CS_ATOMIC_BINDINGS  8
#define CS_IMAGE_UNITS      8

struct igxglsl_uniform { char *name; int base, columns, rows, elements, offset, array_stride, matrix_stride, binding, resource; };
struct igxglsl_resource { char *name; int kind, binding, elements, msl_index, msl_sampler_index, size, writes; unsigned type, format; };
struct igxglsl_native
{
    int ok;
    char *msl, *log;
    int local[3], uses_sizes;
    struct igxglsl_uniform *uniforms;
    int uniform_count;
    struct igxglsl_resource *resources;
    int resource_count;
};

struct cs_binding
{
    uint32_t kind, index, sampler_index, name, sampler, level, layer, layered, format, writes;
    uint64_t offset, size;
    const void *bytes;
};
struct cs_dispatch
{
    void *pipeline;
    uint32_t groups[3], local[3], indirect_buffer;
    uint64_t indirect_offset;
    const struct cs_binding *bindings;
    uint32_t count;
};

struct cs_entry
{
    uint32_t stage, kind, index, sampler_index, writes, target;
    const int *binding;
    uint32_t element;
    const void *bytes;
    uint32_t size;
    int flip;
};
struct cs_image { uint32_t texture, level, layer, layered, format; };

static struct
{
    BOOL loaded;
    int (*compile)( const char *source, struct igxglsl_native *out );
    int (*check)( unsigned type, const char *source, char **log );
    int (*graphics)( const char *vs, const char *fs, const char *const *attribs, const int *locations, int count,
                     struct igxglsl_native *vertex, struct igxglsl_native *fragment, char **stub_vs, char **stub_fs );
    void (*free)( struct igxglsl_native *out );
    void *(*pipeline)( const char *source, const char *entry, char *log, size_t size );
    void (*release)( void *pipeline );
    BOOL (*dispatch)( const struct cs_dispatch *dispatch );
    void (*limits)( int *out );
    BOOL (*native_program)( uint32_t program, const char *vertex, const char *fragment, const struct cs_entry *entries,
                            uint32_t count, char *log, size_t size );
    void (*bind)( uint32_t kind, uint32_t index, uint32_t name, uint64_t offset, uint64_t size,
                  const struct cs_image *image );
} cs;

struct cs_uniform
{
    const char *name;
    int base, columns, rows, elements, binding;
    int offset[2], array_stride[2], matrix_stride[2], resource[2];
};

struct cs_block { const char *name; int kind, binding, resource[2]; };

struct core_cs
{
    struct igxglsl_native native[2];
    BOOL graphics, linked;
    void *pipeline;
    char *log;
    char *data[2];
    int data_size[2];
    struct cs_uniform *uniforms;
    int uniform_count;
    struct cs_block *blocks;
    int block_count;
    int *location_uniform;
    int *location_element;
    int locations;
    int *units;
};

struct core_cs_indexed { GLuint buffer; GLintptr offset; GLsizeiptr size; };
struct core_cs_image { GLuint texture; GLint level, layer; GLboolean layered; GLenum access, format; };
struct core_cs_ctx
{
    struct core_cs_indexed ssbo[CS_SSBO_BINDINGS], atomic[CS_ATOMIC_BINDINGS];
    struct core_cs_image images[CS_IMAGE_UNITS];
};

static void cs_load(void)
{
    Dl_info info;
    void *any, *handle;

    if (cs.loaded) return;
    cs.loaded = TRUE;
    if (igxglsl_handle)
    {
        cs.compile = dlsym( igxglsl_handle, "igxglsl_compute" );
        cs.check = dlsym( igxglsl_handle, "igxglsl_check" );
        cs.graphics = dlsym( igxglsl_handle, "igxglsl_graphics" );
        cs.free = dlsym( igxglsl_handle, "igxglsl_native_free" );
    }
    if ((any = (void *)egl.GetProcAddress( "glGetString" )) && dladdr( any, &info ) &&
        (handle = dlopen( info.dli_fname, RTLD_NOW | RTLD_NOLOAD )))
    {
        cs.pipeline = dlsym( handle, "igxComputePipeline" );
        cs.release = dlsym( handle, "igxReleasePipeline" );
        cs.dispatch = dlsym( handle, "igxDispatchCompute" );
        cs.limits = dlsym( handle, "igxComputeLimits" );
        cs.native_program = dlsym( handle, "igxProgramNative" );
        cs.bind = dlsym( handle, "igxBind" );
    }
    if (!cs.compile || !cs.free || !cs.pipeline || !cs.dispatch || !cs.limits || !cs.check || !cs.graphics ||
        !cs.native_program || !cs.bind)
        ERR( "OpenGL core: compute shaders, storage buffers and images are not provided (the translator or ANGLE lacks them)\n" );
}

static BOOL cs_available(void)
{
    cs_load();
    return cs.compile && cs.free && cs.pipeline && cs.dispatch && cs.limits && cs.check && cs.graphics &&
           cs.native_program && cs.bind;
}

static struct core_cs_ctx *cs_ctx(void)
{
    struct core_x *x = core_x();

    if (!x->cs) x->cs = calloc( 1, sizeof(*x->cs) );
    return x->cs;
}

static void cs_reset( struct core_cs *c )
{
    int i;

    if (c->pipeline && cs.release) cs.release( c->pipeline );
    for (i = 0; i < 2; i++)
    {
        if (c->native[i].msl || c->native[i].log) cs.free( &c->native[i] );
        free( c->data[i] );
    }
    free( c->uniforms ); free( c->blocks ); free( c->location_uniform ); free( c->location_element ); free( c->units );
    free( c->log );
    memset( c, 0, sizeof(*c) );
}

static const char *core_cs_log( const struct core_cs *c ) { return c->log ? c->log : ""; }

static void core_cs_free( struct core_cs *c )
{
    if (!c) return;
    cs_reset( c );
    free( c );
}

static struct core_program *core_cs_program( GLuint name )
{
    struct core_program *p;

    if (!name) return NULL;
    pthread_mutex_lock( &ios_core->share->lock );
    p = core_program_find( name, FALSE );
    pthread_mutex_unlock( &ios_core->share->lock );
    return p && (p->cs || p->compute) ? p : NULL;
}

static void core_cs_compile( GLuint shader )
{
    struct ios_core_share *share = ios_core->share;
    struct core_shader *s;
    char *source = NULL, *log = NULL;
    GLenum type = 0;
    int ok = 0;

    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )) && s->source) { source = strdup( s->source ); type = s->type; }
    pthread_mutex_unlock( &share->lock );

    if (source && cs_available()) ok = cs.check( type, source, &log );
    pthread_mutex_lock( &share->lock );
    if ((s = core_shader_find( shader, FALSE )))
    {
        free( s->log );
        s->log = log ? strdup( log ) : NULL;
        s->failed = !ok;
        s->native = TRUE;
    }
    pthread_mutex_unlock( &share->lock );
    if (!ok) ERR( "OpenGL core: a shader does not compile: %s\n", debugstr_a( log ? log : "" ) );
    free( log );
    free( source );
}

static BOOL core_cs_wants( const char *source )
{
    return source && (strstr( source, "buffer" ) || strstr( source, "image" ) || strstr( source, "atomic_uint" ));
}

static BOOL cs_merge( struct core_cs *c )
{
    int stage, i, k, total_u = 0, total_r = 0;

    for (stage = 0; stage < 2; stage++)
    {
        total_u += c->native[stage].uniform_count;
        total_r += c->native[stage].resource_count;
    }
    c->uniforms = calloc( total_u + 1, sizeof(*c->uniforms) );
    c->blocks = calloc( total_r + 1, sizeof(*c->blocks) );
    if (!c->uniforms || !c->blocks) return FALSE;
    for (stage = 0; stage < 2; stage++)
    {
        const struct igxglsl_native *n = &c->native[stage];

        for (i = 0; i < n->resource_count; i++)
        {
            const struct igxglsl_resource *r = &n->resources[i];

            if (r->kind == 0)
            {
                c->data_size[stage] = r->size;
                if (!(c->data[stage] = calloc( 1, r->size ))) return FALSE;
                continue;
            }
            if (r->kind == 3 || r->kind == 4) continue;
            for (k = 0; k < c->block_count; k++)
                if (c->blocks[k].kind == r->kind && !strcmp( c->blocks[k].name, r->name )) break;
            if (k == c->block_count)
            {
                c->blocks[k].name = r->name;
                c->blocks[k].kind = r->kind;
                c->blocks[k].binding = r->binding;
                c->blocks[k].resource[0] = c->blocks[k].resource[1] = -1;
                c->block_count++;
            }
            c->blocks[k].resource[stage] = i;
        }
        for (i = 0; i < n->uniform_count; i++)
        {
            const struct igxglsl_uniform *u = &n->uniforms[i];
            struct cs_uniform *m;

            if (!strcmp( u->name, "igx_Flip" )) continue;
            for (k = 0; k < c->uniform_count; k++) if (!strcmp( c->uniforms[k].name, u->name )) break;
            m = &c->uniforms[k];
            if (k == c->uniform_count)
            {
                m->name = u->name;
                m->base = u->base; m->columns = u->columns; m->rows = u->rows; m->elements = u->elements;
                m->binding = u->binding;
                m->offset[0] = m->offset[1] = m->resource[0] = m->resource[1] = -1;
                c->uniform_count++;
            }
            if (u->resource >= 0) m->resource[stage] = u->resource;
            else
            {
                m->offset[stage] = u->offset;
                m->array_stride[stage] = u->array_stride;
                m->matrix_stride[stage] = u->matrix_stride;
            }
        }
    }
    for (i = 0; i < c->uniform_count; i++) c->locations += c->uniforms[i].elements;
    c->location_uniform = calloc( c->locations + 1, sizeof(int) );
    c->location_element = calloc( c->locations + 1, sizeof(int) );
    c->units = calloc( c->locations + 1, sizeof(int) );
    if (!c->location_uniform || !c->location_element || !c->units) return FALSE;
    for (i = k = 0; i < c->uniform_count; i++)
    {
        const struct cs_uniform *u = &c->uniforms[i];
        int e;

        for (e = 0; e < u->elements; e++, k++)
        {
            c->location_uniform[k] = i;
            c->location_element[k] = e;
            if (u->resource[0] >= 0 || u->resource[1] >= 0) c->units[k] = u->binding + e;
        }
    }
    return TRUE;
}

static int cs_resource_location( const struct core_cs *c, int stage, int resource )
{
    int u, location = 0;

    for (u = 0; u < c->uniform_count; location += c->uniforms[u++].elements)
        if (c->uniforms[u].resource[stage] == resource) return location;
    return -1;
}

static int cs_target( unsigned type )
{
    switch (type)
    {
    case 0x8B5E: case 0x8B62: case 0x8DCA: case 0x8DD2: return 0;
    case 0x8B60: case 0x8DC5: case 0x8DCC: case 0x8DD4: return 1;
    case 0x8B5F: case 0x8DCB: case 0x8DD3: return 2;
    case 0x8DC1: case 0x8DC4: case 0x8DCF: case 0x8DD7: return 3;
    default: return -1;
    }
}

static int cs_entries( struct core_cs *c, struct cs_entry *out, int max )
{
    int stage, i, k, e, n = 0;

    for (stage = 0; stage < 2; stage++)
    {
        const struct igxglsl_native *native = &c->native[stage];

        for (i = 0; i < native->resource_count; i++)
        {
            const struct igxglsl_resource *r = &native->resources[i];

            if (r->msl_index < 0) continue;
            for (e = 0; e < r->elements && n < max; e++)
            {
                struct cs_entry *entry = &out[n];

                memset( entry, 0, sizeof(*entry) );
                entry->stage = stage;
                entry->kind = r->kind;
                entry->index = r->msl_index + e;
                entry->sampler_index = r->msl_sampler_index + e;
                entry->writes = r->kind == 5 || r->writes;
                entry->flip = -1;
                if (r->kind == 0)
                {
                    entry->bytes = c->data[stage];
                    entry->size = c->data_size[stage];
                    for (k = 0; k < native->uniform_count; k++)
                        if (!strcmp( native->uniforms[k].name, "igx_Flip" )) entry->flip = native->uniforms[k].offset;
                }
                else if (r->kind == 3 || r->kind == 4)
                {
                    int location = cs_resource_location( c, stage, i );

                    if (location < 0) continue;
                    entry->binding = &c->units[location + e];
                    if (r->kind == 3)
                    {
                        int target = cs_target( r->type );
                        if (target < 0) return -1;
                        entry->target = target;
                    }
                }
                else
                {
                    for (k = 0; k < c->block_count; k++)
                        if (c->blocks[k].resource[stage] == i && c->blocks[k].kind == r->kind) break;
                    if (k == c->block_count) continue;
                    entry->binding = &c->blocks[k].binding;
                    entry->element = e;
                }
                n++;
            }
        }
    }
    return n;
}

static void cs_link_graphics( struct core_program *p, GLuint program, const char *vs, const char *fs,
                              GLuint vs_name, GLuint fs_name )
{
    struct core_cs *c = p->compute;
    const char **names = calloc( p->attrib_count + 1, sizeof(*names) );
    int *locations = calloc( p->attrib_count + 1, sizeof(*locations) );
    char *stub_vs = NULL, *stub_fs = NULL, log[1024] = "";
    struct cs_entry entries[128];
    GLuint stubs[2];
    GLint ok = 0;
    int i, n;

    c->graphics = TRUE;
    for (i = 0; names && locations && i < p->attrib_count; i++)
    {
        names[i] = p->attribs[i].name;
        locations[i] = p->attribs[i].index;
    }
    if (!names || !locations ||
        !cs.graphics( vs, fs, names, locations, p->attrib_count, &c->native[0], &c->native[1], &stub_vs, &stub_fs ))
    {
        c->log = strdup( c->native[0].log ? c->native[0].log : "ERROR: out of memory\n" );
        ERR( "OpenGL core: a program with storage buffers or images does not link: %s\n", debugstr_a( c->log ) );
        goto done;
    }
    stubs[0] = es.CreateShader( GL_VERTEX_SHADER );
    stubs[1] = es.CreateShader( GL_FRAGMENT_SHADER );
    for (i = 0; i < 2; i++)
    {
        const GLchar *text = i ? stub_fs ? stub_fs : "#version 300 es\nvoid main() {}\n" : stub_vs;
        es.ShaderSource( stubs[i], 1, &text, NULL );
        es.CompileShader( stubs[i] );
    }
    es.DetachShader( program, vs_name );
    if (fs_name) es.DetachShader( program, fs_name );
    es.AttachShader( program, stubs[0] );
    es.AttachShader( program, stubs[1] );
    es.LinkProgram( program );
    es.GetProgramiv( program, 0x8B82 , &ok );
    es.DetachShader( program, stubs[0] );
    es.DetachShader( program, stubs[1] );
    es.AttachShader( program, vs_name );
    if (fs_name) es.AttachShader( program, fs_name );
    es.DeleteShader( stubs[0] );
    es.DeleteShader( stubs[1] );
    if (!ok)
    {
        es.GetProgramInfoLog( program, sizeof(log), NULL, log );
        ERR( "OpenGL core: the stand-in of a native program does not link: %s\n", debugstr_a( log ) );
        c->log = strdup( log );
        goto done;
    }
    if (!cs_merge( c ) || (n = cs_entries( c, entries, ARRAY_SIZE(entries) )) < 0)
    {
        c->log = strdup( "ERROR: a sampler type that is not provided with storage buffers or images\n" );
        goto done;
    }
    if (!cs.native_program( program, c->native[0].msl, c->native[1].msl, entries, n, log, sizeof(log) ))
    {
        ERR( "OpenGL core: Metal refuses a program: %s\n", debugstr_a( log ) );
        c->log = strdup( log );
        goto done;
    }
    c->linked = TRUE;
done:
    free( stub_vs );
    free( stub_fs );
    free( names );
    free( locations );
}

static BOOL core_cs_link( GLuint program )
{
    struct core_program *p = core_cs_program( program );
    struct core_shader *s;
    struct core_cs *c;
    char *source[2] = { NULL, NULL }, log[1024] = "";
    GLuint shaders[8], names[2] = { 0, 0 }, compute = p ? p->cs : 0;
    BOOL native = FALSE, held = p && (p->held[0] || p->held[1] || p->held[2]);
    GLsizei count = 0, i;

    if (!compute)
    {
        es.GetAttachedShaders( program, ARRAY_SIZE(shaders), &count, shaders );
        pthread_mutex_lock( &ios_core->share->lock );
        for (i = 0; i < count; i++)
        {
            int stage;

            if (!(s = core_shader_find( shaders[i], FALSE )) || !s->source) continue;
            stage = s->type == GL_FRAGMENT_SHADER;
            names[stage] = shaders[i];
            if (source[stage]) free( source[stage] );
            source[stage] = strdup( s->source );
            native |= s->native && !s->failed;
        }
        pthread_mutex_unlock( &ios_core->share->lock );
        if (!native || !source[0])
        {
            free( source[0] ); free( source[1] );
            if (p && p->compute) { core_cs_free( p->compute ); p->compute = NULL; }
            return FALSE;
        }
        if (!p)
        {
            pthread_mutex_lock( &ios_core->share->lock );
            p = core_program_find( program, TRUE );
            pthread_mutex_unlock( &ios_core->share->lock );
            if (!p) { free( source[0] ); free( source[1] ); return FALSE; }
        }
    }
    if (!p->compute && !(p->compute = calloc( 1, sizeof(*p->compute) ))) goto failed;
    c = p->compute;
    cs_reset( c );
    if (!cs_available()) { c->log = strdup( "ERROR: this needs Metal shaders, which are not available\n" ); goto failed; }
    if (!compute)
    {
        if (held) c->log = strdup( "ERROR: tessellation or geometry shaders with storage buffers or images are not provided\n" );
        else cs_link_graphics( p, program, source[0], source[1], names[0], names[1] );
        goto failed;
    }

    pthread_mutex_lock( &ios_core->share->lock );
    if ((s = core_shader_find( compute, FALSE )) && s->source && s->native && !s->failed) source[0] = strdup( s->source );
    pthread_mutex_unlock( &ios_core->share->lock );
    if (!source[0]) { c->log = strdup( "ERROR: the compute shader is not compiled\n" ); goto failed; }

    cs.compile( source[0], &c->native[0] );
    if (!c->native[0].ok) { c->log = strdup( c->native[0].log ? c->native[0].log : "" ); goto failed; }
    if (!(c->pipeline = cs.pipeline( c->native[0].msl, "main0", log, sizeof(log) )))
    {
        ERR( "OpenGL core: Metal refuses a compute program: %s\n", debugstr_a( log ) );
        c->log = strdup( log );
        goto failed;
    }
    c->linked = cs_merge( c );
failed:
    free( source[0] ); free( source[1] );
    return TRUE;
}

static BOOL core_cs_use( GLuint program )
{
    struct core_program *p = core_cs_program( program );

    ios_core->cs_program = 0;
    if (!p || !p->compute) return FALSE;
    if (!p->compute->linked) { core_error( GL_INVALID_OPERATION ); return TRUE; }
    ios_core->cs_program = program;
    ios_core->user_program = program;
    ios_core->rect_program = NULL;
    ios_core->gs_program = NULL;
    es.UseProgram( p->compute->graphics ? program : 0 );
    return TRUE;
}

static BOOL core_cs_programiv( GLuint program, GLenum pname, GLint *params )
{
    struct core_program *p = core_cs_program( program );
    struct core_cs *c;
    int i, n, kind;

    if (!p) return FALSE;
    c = p->compute;
    if (!c) return FALSE;
    switch (pname)
    {
    case 0x8B82 : case 0x8B83 : *params = c->linked; return TRUE;
    case 0x8B84 : *params = c->log ? (GLint)strlen( c->log ) + 1 : 0; return TRUE;
    case 0x8B85 :
        if (c->graphics) return FALSE;
        *params = p->cs ? 1 : 0;
        return TRUE;
    case 0x8267 :
        if (c->graphics || !c->linked) { core_error( GL_INVALID_OPERATION ); return TRUE; }
        for (i = 0; i < 3; i++) params[i] = c->native[0].local[i];
        return TRUE;
    case 0x8B86 : *params = c->linked ? c->uniform_count : 0; return TRUE;
    case 0x8B87 :
        for (i = n = 0; c->linked && i < c->uniform_count; i++) n = max( n, (int)strlen( c->uniforms[i].name ) + 1 );
        *params = n;
        return TRUE;
    case 0x8B89 : case 0x8B8A: case 0x8C83 :
        if (c->graphics) return FALSE;
        *params = 0;
        return TRUE;
    case 0x8A36 :
    case 0x92D9 :
        kind = pname == 0x8A36 ? 1 : 5;
        for (i = n = 0; c->linked && i < c->block_count; i++) n += c->blocks[i].kind == kind;
        *params = n;
        return TRUE;
    default: return FALSE;
    }
}

static int cs_block( const struct core_cs *c, int kind, int index )
{
    int i;

    for (i = 0; i < c->block_count; i++)
        if (c->blocks[i].kind == kind && !index--) return i;
    return -1;
}

static GLuint core_cs_block_index( GLuint program, int kind, const GLchar *name )
{
    struct core_program *p = core_cs_program( program );
    struct core_cs *c;
    int i, n;

    if (!p || !(c = p->compute) || !c->linked || !name) return 0xFFFFFFFFu;
    for (i = n = 0; i < c->block_count; i++)
    {
        size_t length = strlen( c->blocks[i].name );

        if (c->blocks[i].kind != kind) continue;
        if (!strcmp( c->blocks[i].name, name ) ||
            (!strncmp( c->blocks[i].name, name, length ) && !strcmp( name + length, "[0]" ))) return n;
        n++;
    }
    return 0xFFFFFFFFu;
}

static void core_cs_block_binding( GLuint program, int kind, GLuint index, GLuint binding )
{
    struct core_program *p = core_cs_program( program );
    struct core_cs *c = p ? p->compute : NULL;
    int b;

    if (!c || !c->linked || (b = cs_block( c, kind, index )) < 0 ||
        binding >= (kind == 2 ? CS_SSBO_BINDINGS : 36)) { core_error( GL_INVALID_VALUE ); return; }
    c->blocks[b].binding = binding;
}

static GLint core_cs_uniform_location( GLuint program, const GLchar *name )
{
    struct core_program *p = core_cs_program( program );
    struct core_cs *c = p ? p->compute : NULL;
    int i, location = 0, element = 0;
    char base[256];
    const char *bracket;
    size_t length;

    if (!c || !c->linked || !name) return -1;
    length = strlen( name );
    if (length && name[length - 1] == ']' && (bracket = strrchr( name, '[' )))
    {
        element = atoi( bracket + 1 );
        length = bracket - name;
    }
    snprintf( base, sizeof(base), "%.*s", (int)length, name );
    for (i = 0; i < c->uniform_count; location += c->uniforms[i++].elements)
    {
        const struct cs_uniform *u = &c->uniforms[i];
        size_t n = strlen( u->name );

        if (n > 3 && !strcmp( u->name + n - 3, "[0]" )) n -= 3;
        if (n != length || strncmp( u->name, base, n )) continue;
        return element >= 0 && element < u->elements ? location + element : -1;
    }
    return -1;
}

static void cs_uniform( GLint location, GLsizei count, int columns, int rows, int base, GLboolean transpose,
                        const void *values )
{
    struct core_program *p = core_cs_program( ios_core->cs_program );
    struct core_cs *c = p ? p->compute : NULL;
    const struct cs_uniform *u;
    const uint32_t *in = values;
    int element, i, col, row, stage;
    BOOL opaque;

    if (location == -1) return;
    if (!c || !c->linked || location < 0 || location >= c->locations || count < 0) { core_error( GL_INVALID_OPERATION ); return; }
    u = &c->uniforms[c->location_uniform[location]];
    element = c->location_element[location];
    opaque = u->resource[0] >= 0 || u->resource[1] >= 0;
    if (u->columns != columns || u->rows != rows || (opaque && base != 1) ||
        (u->base != base && u->base != 3)) { core_error( GL_INVALID_OPERATION ); return; }
    for (i = 0; i < count && element + i < u->elements; i++, in += columns * rows)
    {
        if (opaque) { c->units[location + i] = in[0]; continue; }
        for (stage = 0; stage < 2; stage++)
        {
            if (u->offset[stage] < 0) continue;
            for (col = 0; col < columns; col++)
            {
                char *out = c->data[stage] + u->offset[stage] + (element + i) * u->array_stride[stage] +
                            col * u->matrix_stride[stage];

                for (row = 0; row < rows; row++)
                {
                    uint32_t v = in[transpose ? row * columns + col : col * rows + row];
                    if (u->base == 3) v = base == 0 ? *(const float *)&v != 0.0f : v != 0;
                    memcpy( out + row * 4, &v, 4 );
                }
            }
        }
    }
}

#define CS_SCALARS(suffix, params, type, base, n, ...) \
static void core_cs_uniform##suffix params { type v[] = { __VA_ARGS__ }; cs_uniform( location, 1, 1, n, base, FALSE, v ); }
CS_SCALARS(1f, (GLint location, GLfloat a), GLfloat, 0, 1, a)
CS_SCALARS(2f, (GLint location, GLfloat a, GLfloat b), GLfloat, 0, 2, a, b)
CS_SCALARS(3f, (GLint location, GLfloat a, GLfloat b, GLfloat c_), GLfloat, 0, 3, a, b, c_)
CS_SCALARS(4f, (GLint location, GLfloat a, GLfloat b, GLfloat c_, GLfloat d), GLfloat, 0, 4, a, b, c_, d)
CS_SCALARS(1i, (GLint location, GLint a), GLint, 1, 1, a)
CS_SCALARS(2i, (GLint location, GLint a, GLint b), GLint, 1, 2, a, b)
CS_SCALARS(3i, (GLint location, GLint a, GLint b, GLint c_), GLint, 1, 3, a, b, c_)
CS_SCALARS(4i, (GLint location, GLint a, GLint b, GLint c_, GLint d), GLint, 1, 4, a, b, c_, d)
CS_SCALARS(1ui, (GLint location, GLuint a), GLuint, 2, 1, a)
CS_SCALARS(2ui, (GLint location, GLuint a, GLuint b), GLuint, 2, 2, a, b)
CS_SCALARS(3ui, (GLint location, GLuint a, GLuint b, GLuint c_), GLuint, 2, 3, a, b, c_)
CS_SCALARS(4ui, (GLint location, GLuint a, GLuint b, GLuint c_, GLuint d), GLuint, 2, 4, a, b, c_, d)

#define CS_VECTORS(suffix, type, base, n) \
static void core_cs_uniform##suffix( GLint location, GLsizei count, const type *v ) \
{ cs_uniform( location, count, 1, n, base, FALSE, v ); }
CS_VECTORS(1fv, GLfloat, 0, 1) CS_VECTORS(2fv, GLfloat, 0, 2) CS_VECTORS(3fv, GLfloat, 0, 3) CS_VECTORS(4fv, GLfloat, 0, 4)
CS_VECTORS(1iv, GLint, 1, 1) CS_VECTORS(2iv, GLint, 1, 2) CS_VECTORS(3iv, GLint, 1, 3) CS_VECTORS(4iv, GLint, 1, 4)
CS_VECTORS(1uiv, GLuint, 2, 1) CS_VECTORS(2uiv, GLuint, 2, 2) CS_VECTORS(3uiv, GLuint, 2, 3) CS_VECTORS(4uiv, GLuint, 2, 4)

#define CS_MATRIX(suffix, columns, rows) \
static void core_cs_uniform##suffix( GLint location, GLsizei count, GLboolean t, const GLfloat *v ) \
{ cs_uniform( location, count, columns, rows, 0, t, v ); }
CS_MATRIX(Matrix2fv, 2, 2) CS_MATRIX(Matrix3fv, 3, 3) CS_MATRIX(Matrix4fv, 4, 4)
CS_MATRIX(Matrix2x3fv, 2, 3) CS_MATRIX(Matrix3x2fv, 3, 2) CS_MATRIX(Matrix2x4fv, 2, 4)
CS_MATRIX(Matrix4x2fv, 4, 2) CS_MATRIX(Matrix3x4fv, 3, 4) CS_MATRIX(Matrix4x3fv, 4, 3)

static BOOL core_cs_get_uniform( GLuint program, GLint location, void *params, BOOL as_float )
{
    struct core_program *p = core_cs_program( program );
    struct core_cs *c = p ? p->compute : NULL;
    const struct cs_uniform *u;
    int col, row, element, stage;

    if (!p || !c) return FALSE;
    if (!c->linked || location < 0 || location >= c->locations) { core_error( GL_INVALID_OPERATION ); return TRUE; }
    u = &c->uniforms[c->location_uniform[location]];
    element = c->location_element[location];
    if (u->resource[0] >= 0 || u->resource[1] >= 0)
    {
        if (as_float) *(GLfloat *)params = c->units[location];
        else *(GLint *)params = c->units[location];
        return TRUE;
    }
    stage = u->offset[0] < 0;
    for (col = 0; col < u->columns; col++)
        for (row = 0; row < u->rows; row++)
        {
            const char *in = c->data[stage] + u->offset[stage] + element * u->array_stride[stage] +
                             col * u->matrix_stride[stage] + row * 4;
            int at = col * u->rows + row;
            GLfloat f;
            GLint i;

            memcpy( &f, in, 4 );
            memcpy( &i, in, 4 );
            if (as_float) ((GLfloat *)params)[at] = u->base ? (GLfloat)i : f;
            else ((GLint *)params)[at] = u->base ? i : (GLint)f;
        }
    return TRUE;
}

static GLenum cs_uniform_type( const struct core_cs *c, const struct cs_uniform *u )
{
    static const GLenum vectors[4][4] =
    {
        { GL_FLOAT, 0x8B50, 0x8B51, 0x8B52 }, { 0x1404 , 0x8B53, 0x8B54, 0x8B55 },
        { 0x1405 , 0x8DC6, 0x8DC7, 0x8DC8 }, { 0x8B56 , 0x8B57, 0x8B58, 0x8B59 },
    };
    static const GLenum matrices[3][3] =
    {
        { 0x8B5A, 0x8B65, 0x8B66 }, { 0x8B67, 0x8B5B, 0x8B68 }, { 0x8B69, 0x8B6A, 0x8B5C },
    };
    int stage;

    for (stage = 0; stage < 2; stage++)
        if (u->resource[stage] >= 0) return c->native[stage].resources[u->resource[stage]].type;
    if (u->columns > 1) return matrices[u->columns - 2][u->rows - 2];
    return vectors[u->base][u->rows - 1];
}

static BOOL core_cs_active_uniform( GLuint program, GLuint index, GLsizei size, GLsizei *length, GLint *count,
                                    GLenum *type, GLchar *name )
{
    struct core_program *p = core_cs_program( program );
    struct core_cs *c = p ? p->compute : NULL;
    const struct cs_uniform *u;

    if (!p || !c) return FALSE;
    if (!c->linked || index >= (GLuint)c->uniform_count) { core_error( GL_INVALID_VALUE ); return TRUE; }
    u = &c->uniforms[index];
    if (count) *count = u->elements;
    if (type) *type = cs_uniform_type( c, u );
    core_copy_string( u->name, size, length, name );
    return TRUE;
}

static void core_cs_glGetIntegeri_v( GLenum pname, GLuint index, GLint *data );
static void core_cs_glGetInteger64i_v( GLenum pname, GLuint index, GLint64 *data );

static struct core_cs_indexed *cs_indexed( GLenum target, GLuint index )
{
    if (target == CS_STORAGE_BUFFER_) return index < CS_SSBO_BINDINGS ? &cs_ctx()->ssbo[index] : NULL;
    return index < CS_ATOMIC_BINDINGS ? &cs_ctx()->atomic[index] : NULL;
}

static void cs_mirror( GLenum target, GLuint index, const struct core_cs_indexed *b )
{
    if (cs_available())
        cs.bind( target == CS_STORAGE_BUFFER_ ? 2 : 5, index, b->buffer, b->offset, b->size, NULL );
}

static void core_cs_glBindBufferRange( GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size )
{
    static void (*es_range)( GLenum, GLuint, GLuint, GLintptr, GLsizeiptr );
    struct core_cs_indexed *b;

    if (target != CS_STORAGE_BUFFER_ && target != CS_ATOMIC_BUFFER_)
    {
        if (!es_range) es_range = (void *)egl.GetProcAddress( "glBindBufferRange" );
        es_range( target, index, buffer, offset, size );
        return;
    }
    if (!(b = cs_indexed( target, index )) || (buffer && (offset < 0 || size <= 0))) { core_error( GL_INVALID_VALUE ); return; }
    b->buffer = buffer;
    b->offset = buffer ? offset : 0;
    b->size = buffer ? size : 0;
    cs_mirror( target, index, b );
    *core_x_binding( target ) = buffer;
    if (buffer)
    {
        GLint saved = 0;
        es.GetIntegerv( 0x8F36 , &saved );
        es.BindBuffer( 0x8F36 , buffer );
        es.BindBuffer( 0x8F36, saved );
    }
}

static void core_cs_glBindBufferBase( GLenum target, GLuint index, GLuint buffer )
{
    static void (*es_base)( GLenum, GLuint, GLuint );
    struct core_cs_indexed *b;

    if (target != CS_STORAGE_BUFFER_ && target != CS_ATOMIC_BUFFER_)
    {
        if (!es_base) es_base = (void *)egl.GetProcAddress( "glBindBufferBase" );
        es_base( target, index, buffer );
        return;
    }
    core_cs_glBindBufferRange( target, index, buffer, 0, 1 );
    if ((b = cs_indexed( target, index )))
    {
        b->size = 0;
        cs_mirror( target, index, b );
    }
}

static void core_cs_buffer_deleted( GLuint name )
{
    struct core_cs_ctx *x = core_x()->cs;
    int i;

    if (!x) return;
    for (i = 0; i < CS_SSBO_BINDINGS; i++)
        if (x->ssbo[i].buffer == name)
        {
            memset( &x->ssbo[i], 0, sizeof(x->ssbo[i]) );
            cs_mirror( CS_STORAGE_BUFFER_, i, &x->ssbo[i] );
        }
    for (i = 0; i < CS_ATOMIC_BINDINGS; i++)
        if (x->atomic[i].buffer == name)
        {
            memset( &x->atomic[i], 0, sizeof(x->atomic[i]) );
            cs_mirror( CS_ATOMIC_BUFFER_, i, &x->atomic[i] );
        }
}

static BOOL cs_image_format( GLenum format )
{
    switch (format)
    {
    case 0x8814: case 0x881A: case 0x8230: case 0x822F: case 0x8C3A: case 0x822E: case 0x822D:
    case 0x8D70: case 0x8D76: case 0x906F: case 0x8D7C: case 0x823C: case 0x823A: case 0x8238: case 0x8236: case 0x8234: case 0x8232:
    case 0x8D82: case 0x8D88: case 0x8D8E: case 0x823B: case 0x8239: case 0x8237: case 0x8235: case 0x8233: case 0x8231:
    case 0x805B: case 0x8059: case 0x8058: case 0x822C: case 0x822B: case 0x822A: case 0x8229:
    case 0x8F9B: case 0x8F97: case 0x8F99: case 0x8F95: case 0x8F98: case 0x8F94:
        return TRUE;
    }
    return FALSE;
}

static void core_glBindImageTexture( GLuint unit, GLuint texture, GLint level, GLboolean layered, GLint layer,
                                     GLenum access, GLenum format )
{
    struct core_cs_image *image;

    if (unit >= CS_IMAGE_UNITS || level < 0 || layer < 0 || !cs_image_format( format ) ||
        access < 0x88B8 || access > 0x88BA ) { core_error( GL_INVALID_VALUE ); return; }
    image = &cs_ctx()->images[unit];
    image->texture = texture;
    image->level = level;
    image->layered = layered;
    image->layer = layer;
    image->access = access;
    image->format = format;
    if (cs_available())
    {
        struct cs_image mirror = { texture, level, layer, layered, format };
        cs.bind( 4, unit, texture, 0, 0, &mirror );
    }
}

static void core_glBindImageTextures( GLuint first, GLsizei count, const GLuint *textures )
{
    GLsizei i;

    if (count < 0 || first + count > CS_IMAGE_UNITS) { core_error( GL_INVALID_OPERATION ); return; }
    for (i = 0; i < count; i++)
    {
        GLint format = 0;

        if (!textures || !textures[i])
        {
            struct cs_image none = {0};

            memset( &cs_ctx()->images[first + i], 0, sizeof(struct core_cs_image) );
            if (cs_available()) cs.bind( 4, first + i, 0, 0, 0, &none );
            continue;
        }
        GLC(glGetTextureLevelParameteriv)( textures[i], 0, 0x1003 , &format );
        core_glBindImageTexture( first + i, textures[i], 0, GL_TRUE, 0, 0x88BA, format );
    }
}

static void core_glMemoryBarrier( GLbitfield barriers )
{
    core_igx_load();
    if (igx.texture_barrier) igx.texture_barrier();
}

static void core_glMemoryBarrierByRegion( GLbitfield barriers ) { }

static void cs_run( GLuint groups_x, GLuint groups_y, GLuint groups_z, GLuint indirect, GLintptr offset )
{
    struct core_program *p = core_cs_program( ios_core->cs_program );
    struct core_cs *c = p ? p->compute : NULL;
    struct core_cs_ctx *x = cs_ctx();
    struct cs_entry entries[96];
    struct cs_binding bindings[97];
    struct cs_dispatch d = {0};
    uint32_t sizes[31] = {0};
    GLint active = 0;
    int i, count, n = 0;

    if (!c || !c->linked || c->graphics) { core_error( GL_INVALID_OPERATION ); return; }
    if ((count = cs_entries( c, entries, ARRAY_SIZE(entries) )) < 0)
    {
        ERR( "OpenGL core: a compute shader samples a texture of a type that is not provided there\n" );
        core_error( GL_INVALID_OPERATION );
        return;
    }
    es.GetIntegerv( 0x84E0 , &active );
    for (i = 0; i < count; i++)
    {
        const struct cs_entry *entry = &entries[i];
        struct cs_binding *b = &bindings[n];
        GLuint binding = entry->binding ? *entry->binding + entry->element : 0;

        memset( b, 0, sizeof(*b) );
        b->index = entry->index;
        b->sampler_index = entry->sampler_index;
        b->writes = entry->writes;
        if (entry->kind == 0)
        {
            b->bytes = entry->bytes;
            b->size = entry->size;
        }
        else if (entry->kind == 1)
        {
            GLint name = 0;
            GLint64 start = 0;

            if (binding < 72) core_cs_glGetIntegeri_v( 0x8A28 , binding, &name );
            if (name) core_cs_glGetInteger64i_v( 0x8A29 , binding, &start );
            b->kind = 1;
            b->name = name;
            b->offset = start;
        }
        else if (entry->kind == 2 || entry->kind == 5)
        {
            struct core_cs_indexed *bound = cs_indexed( entry->kind == 2 ? CS_STORAGE_BUFFER_ : CS_ATOMIC_BUFFER_, binding );
            GLint size = 0, saved = 0;

            if (!bound || !bound->buffer) continue;
            es.GetIntegerv( 0x8F36, &saved );
            es.BindBuffer( 0x8F36, bound->buffer );
            es.GetBufferParameteriv( 0x8F36, 0x8764 , &size );
            es.BindBuffer( 0x8F36, saved );
            if (bound->offset >= size) continue;
            b->kind = 1;
            b->name = bound->buffer;
            b->offset = bound->offset;
            b->size = bound->size ? min( bound->size, size - bound->offset ) : size - bound->offset;
            if (b->index < 30) sizes[b->index] = b->size;
        }
        else if (entry->kind == 3)
        {
            static const GLenum queries[4] = { 0x8069, 0x8514, 0x806A, 0x8C1D };
            GLint name = 0, sampler = 0;

            es.ActiveTexture( GL_TEXTURE0 + binding );
            es.GetIntegerv( queries[entry->target], &name );
            es.GetIntegerv( 0x8919 , &sampler );
            if (!name) continue;
            b->kind = 2;
            b->name = name;
            b->sampler = sampler;
        }
        else
        {
            const struct core_cs_image *image = binding < CS_IMAGE_UNITS ? &x->images[binding] : NULL;

            if (!image || !image->texture) continue;
            b->kind = 3;
            b->name = image->texture;
            b->level = image->level;
            b->layer = image->layer;
            b->layered = image->layered;
            b->format = image->format;
        }
        n++;
    }
    es.ActiveTexture( active );
    if (c->native[0].uses_sizes)
    {
        struct cs_binding *b = &bindings[n++];
        memset( b, 0, sizeof(*b) );
        b->index = 30;
        b->bytes = sizes;
        b->size = sizeof(sizes);
    }

    d.pipeline = c->pipeline;
    d.groups[0] = groups_x; d.groups[1] = groups_y; d.groups[2] = groups_z;
    for (i = 0; i < 3; i++) d.local[i] = c->native[0].local[i];
    d.indirect_buffer = indirect;
    d.indirect_offset = offset;
    d.bindings = bindings;
    d.count = n;
    if (!cs.dispatch( &d ))
    {
        ERR( "OpenGL core: ANGLE refused a compute dispatch (an image format or binding it cannot take)\n" );
        core_error( GL_INVALID_OPERATION );
    }
    else ios_core->share->buffer_gen++;
}

static void core_glDispatchCompute( GLuint x, GLuint y, GLuint z )
{
    if (x > 65535 || y > 65535 || z > 65535) { core_error( GL_INVALID_VALUE ); return; }
    if (!x || !y || !z) return;
    cs_run( x, y, z, 0, 0 );
}

static void core_glDispatchComputeIndirect( GLintptr indirect )
{
    GLuint buffer = core_x()->dispatch_indirect;

    if (indirect < 0 || (indirect & 3)) { core_error( GL_INVALID_VALUE ); return; }
    if (!buffer) { core_error( GL_INVALID_OPERATION ); return; }
    cs_run( 0, 0, 0, buffer, indirect );
}

static int cs_limit( int which )
{
    static int limits[5];

    if (!limits[0] && cs_available()) cs.limits( limits );
    return limits[which];
}

static BOOL core_cs_get( GLenum pname, GLint *data )
{
    struct core_cs_ctx *x;

    switch (pname)
    {
    case 0x8B8D :
        if (!ios_core->cs_program) return FALSE;
        *data = ios_core->cs_program;
        break;
    case 0x90BC : *data = 64; break;
    case 0x90EB : *data = cs_limit( 0 ); break;
    case 0x8262 : *data = cs_limit( 1 ); break;
    case 0x91BB : *data = 12; break;
    case 0x91BC : *data = 16; break;
    case 0x91BD : *data = CS_IMAGE_UNITS; break;
    case 0x8263 : *data = 1024; break;
    case 0x8264 : *data = CS_ATOMIC_BINDINGS; break;
    case 0x8265 : *data = 1024; break;
    case 0x8266 : *data = 1024 + 12 * 16384 / 4; break;
    case 0x90DB :
    case 0x90DC :
    case 0x90DD : *data = CS_SSBO_BINDINGS; break;
    case 0x90DE : *data = 1 << 27; break;
    case 0x90DF : *data = 16; break;
    case 0x8F38 : case 0x90CF : *data = CS_IMAGE_UNITS; break;
    case 0x92DC : case 0x92D1 :
        *data = CS_ATOMIC_BINDINGS;
        break;
    case 0x92D7 : *data = 1024; break;
    case 0x8F39 : *data = CS_SSBO_BINDINGS + CS_IMAGE_UNITS; break;
    case 0x90D6 : case 0x90DA :
        *data = 8;
        break;
    case 0x90CA : case 0x90CE :
    case 0x92D2 : case 0x92D6 :
    case 0x92CC : case 0x92D0 :
        *data = CS_IMAGE_UNITS;
        break;
    case 0x90CD: case 0x90D7: case 0x90D8: case 0x90D9: case 0x92D5: case 0x92D3: case 0x92D4:
        *data = 0;
        break;
    case 0x90D3 : *data = *core_x_binding( CS_STORAGE_BUFFER_ ); break;
    case 0x92C1 : *data = *core_x_binding( CS_ATOMIC_BUFFER_ ); break;
    case 0x90EF : *data = core_x()->dispatch_indirect; break;
    case 0x8F3A : x = cs_ctx(); *data = x->images[0].texture; break;
    default: return FALSE;
    }
    return TRUE;
}

static BOOL core_cs_get_indexed( GLenum pname, GLuint index, GLint64 *data )
{
    struct core_cs_indexed *b;
    const struct core_cs_image *image;
    int part;

    switch (pname)
    {
    case 0x91BE :
        if (index > 2) { core_error( GL_INVALID_VALUE ); return TRUE; }
        *data = 65535;
        return TRUE;
    case 0x91BF :
        if (index > 2) { core_error( GL_INVALID_VALUE ); return TRUE; }
        *data = cs_limit( 2 + index );
        return TRUE;
    case 0x90D3: case 0x90D4: case 0x90D5: part = pname - 0x90D3; b = cs_indexed( CS_STORAGE_BUFFER_, index ); break;
    case 0x92C1: case 0x92C2: case 0x92C3: part = pname - 0x92C1; b = cs_indexed( CS_ATOMIC_BUFFER_, index ); break;
    case 0x8F3A : case 0x8F3B : case 0x8F3C : case 0x8F3D :
    case 0x8F3E : case 0x906E :
        if (index >= CS_IMAGE_UNITS) { core_error( GL_INVALID_VALUE ); return TRUE; }
        image = &cs_ctx()->images[index];
        *data = pname == 0x8F3A ? image->texture : pname == 0x8F3B ? image->level : pname == 0x8F3C ? image->layered :
                pname == 0x8F3D ? image->layer : pname == 0x8F3E ? (image->texture ? image->access : 0x88B8) :
                image->texture ? image->format : 0x8229;
        return TRUE;
    default: return FALSE;
    }
    if (!b) { core_error( GL_INVALID_VALUE ); return TRUE; }
    *data = part == 0 ? b->buffer : part == 1 ? b->offset : b->size;
    return TRUE;
}

static void core_cs_glGetIntegeri_v( GLenum pname, GLuint index, GLint *data )
{
    static void (*es_get)( GLenum, GLuint, GLint * );
    GLint64 value = 0;

    if (core_cs_get_indexed( pname, index, &value )) { *data = value; return; }
    if (!es_get) es_get = (void *)egl.GetProcAddress( "glGetIntegeri_v" );
    es_get( pname, index, data );
}

static void core_cs_glGetInteger64i_v( GLenum pname, GLuint index, GLint64 *data )
{
    static void (*es_get)( GLenum, GLuint, GLint64 * );

    if (core_cs_get_indexed( pname, index, data )) return;
    if (!es_get) es_get = (void *)egl.GetProcAddress( "glGetInteger64i_v" );
    es_get( pname, index, data );
}

static void core_cs_glGetUniformuiv( GLuint program, GLint location, GLuint *params )
{
    if (core_cs_get_uniform( program, location, params, FALSE )) return;
    es.GetUniformuiv( program, location, params );
}

static void core_glShaderStorageBlockBinding( GLuint program, GLuint index, GLuint binding )
{
    core_cs_block_binding( program, 2, index, binding );
}

#define CORE_CS_OVERRIDES \
    CORE(glDispatchCompute), CORE(glDispatchComputeIndirect), CORE(glBindImageTexture), CORE(glBindImageTextures), \
    CORE(glMemoryBarrier), CORE(glMemoryBarrierByRegion), CORE(glShaderStorageBlockBinding), \
    { "glGetUniformuiv", (void *)core_cs_glGetUniformuiv }, \
    { "glBindBufferBase", (void *)core_cs_glBindBufferBase }, { "glBindBufferRange", (void *)core_cs_glBindBufferRange },
