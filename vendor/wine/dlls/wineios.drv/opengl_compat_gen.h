static void cf_glColor3b( GLbyte red, GLbyte green, GLbyte blue )
{
    cf_attrib( CF_COLOR, ((red) / 127.0f), ((green) / 127.0f), ((blue) / 127.0f), 1.0f );
}
static void cf_glColor3bv( const GLbyte * v )
{
    cf_attrib( CF_COLOR, ((v[0]) / 127.0f), ((v[1]) / 127.0f), ((v[2]) / 127.0f), 1.0f );
}
static void cf_glColor3d( GLdouble red, GLdouble green, GLdouble blue )
{
    cf_attrib( CF_COLOR, ((float)(red)), ((float)(green)), ((float)(blue)), 1.0f );
}
static void cf_glColor3dv( const GLdouble * v )
{
    cf_attrib( CF_COLOR, ((float)(v[0])), ((float)(v[1])), ((float)(v[2])), 1.0f );
}
static void cf_glColor3f( GLfloat red, GLfloat green, GLfloat blue )
{
    cf_attrib( CF_COLOR, (red), (green), (blue), 1.0f );
}
static void cf_glColor3fv( const GLfloat * v )
{
    cf_attrib( CF_COLOR, (v[0]), (v[1]), (v[2]), 1.0f );
}
static void cf_glColor3hNV( GLhalfNV red, GLhalfNV green, GLhalfNV blue )
{
    cf_attrib( CF_COLOR, core_half_to_float( red ), core_half_to_float( green ), core_half_to_float( blue ), 1.0f );
}
static void cf_glColor3hvNV( const GLhalfNV * v )
{
    cf_attrib( CF_COLOR, core_half_to_float( v[0] ), core_half_to_float( v[1] ), core_half_to_float( v[2] ), 1.0f );
}
static void cf_glColor3i( GLint red, GLint green, GLint blue )
{
    cf_attrib( CF_COLOR, ((float)((red) / 2147483647.0)), ((float)((green) / 2147483647.0)), ((float)((blue) / 2147483647.0)), 1.0f );
}
static void cf_glColor3iv( const GLint * v )
{
    cf_attrib( CF_COLOR, ((float)((v[0]) / 2147483647.0)), ((float)((v[1]) / 2147483647.0)), ((float)((v[2]) / 2147483647.0)), 1.0f );
}
static void cf_glColor3s( GLshort red, GLshort green, GLshort blue )
{
    cf_attrib( CF_COLOR, ((red) / 32767.0f), ((green) / 32767.0f), ((blue) / 32767.0f), 1.0f );
}
static void cf_glColor3sv( const GLshort * v )
{
    cf_attrib( CF_COLOR, ((v[0]) / 32767.0f), ((v[1]) / 32767.0f), ((v[2]) / 32767.0f), 1.0f );
}
static void cf_glColor3ub( GLubyte red, GLubyte green, GLubyte blue )
{
    cf_attrib( CF_COLOR, ((red) / 255.0f), ((green) / 255.0f), ((blue) / 255.0f), 1.0f );
}
static void cf_glColor3ubv( const GLubyte * v )
{
    cf_attrib( CF_COLOR, ((v[0]) / 255.0f), ((v[1]) / 255.0f), ((v[2]) / 255.0f), 1.0f );
}
static void cf_glColor3ui( GLuint red, GLuint green, GLuint blue )
{
    cf_attrib( CF_COLOR, ((float)((red) / 4294967295.0)), ((float)((green) / 4294967295.0)), ((float)((blue) / 4294967295.0)), 1.0f );
}
static void cf_glColor3uiv( const GLuint * v )
{
    cf_attrib( CF_COLOR, ((float)((v[0]) / 4294967295.0)), ((float)((v[1]) / 4294967295.0)), ((float)((v[2]) / 4294967295.0)), 1.0f );
}
static void cf_glColor3us( GLushort red, GLushort green, GLushort blue )
{
    cf_attrib( CF_COLOR, ((red) / 65535.0f), ((green) / 65535.0f), ((blue) / 65535.0f), 1.0f );
}
static void cf_glColor3usv( const GLushort * v )
{
    cf_attrib( CF_COLOR, ((v[0]) / 65535.0f), ((v[1]) / 65535.0f), ((v[2]) / 65535.0f), 1.0f );
}
static void cf_glColor4b( GLbyte red, GLbyte green, GLbyte blue, GLbyte alpha )
{
    cf_attrib( CF_COLOR, ((red) / 127.0f), ((green) / 127.0f), ((blue) / 127.0f), ((alpha) / 127.0f) );
}
static void cf_glColor4bv( const GLbyte * v )
{
    cf_attrib( CF_COLOR, ((v[0]) / 127.0f), ((v[1]) / 127.0f), ((v[2]) / 127.0f), ((v[3]) / 127.0f) );
}
static void cf_glColor4d( GLdouble red, GLdouble green, GLdouble blue, GLdouble alpha )
{
    cf_attrib( CF_COLOR, ((float)(red)), ((float)(green)), ((float)(blue)), ((float)(alpha)) );
}
static void cf_glColor4dv( const GLdouble * v )
{
    cf_attrib( CF_COLOR, ((float)(v[0])), ((float)(v[1])), ((float)(v[2])), ((float)(v[3])) );
}
static void cf_glColor4f( GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha )
{
    cf_attrib( CF_COLOR, (red), (green), (blue), (alpha) );
}
static void cf_glColor4fv( const GLfloat * v )
{
    cf_attrib( CF_COLOR, (v[0]), (v[1]), (v[2]), (v[3]) );
}
static void cf_glColor4hNV( GLhalfNV red, GLhalfNV green, GLhalfNV blue, GLhalfNV alpha )
{
    cf_attrib( CF_COLOR, core_half_to_float( red ), core_half_to_float( green ), core_half_to_float( blue ), core_half_to_float( alpha ) );
}
static void cf_glColor4hvNV( const GLhalfNV * v )
{
    cf_attrib( CF_COLOR, core_half_to_float( v[0] ), core_half_to_float( v[1] ), core_half_to_float( v[2] ), core_half_to_float( v[3] ) );
}
static void cf_glColor4i( GLint red, GLint green, GLint blue, GLint alpha )
{
    cf_attrib( CF_COLOR, ((float)((red) / 2147483647.0)), ((float)((green) / 2147483647.0)), ((float)((blue) / 2147483647.0)), ((float)((alpha) / 2147483647.0)) );
}
static void cf_glColor4iv( const GLint * v )
{
    cf_attrib( CF_COLOR, ((float)((v[0]) / 2147483647.0)), ((float)((v[1]) / 2147483647.0)), ((float)((v[2]) / 2147483647.0)), ((float)((v[3]) / 2147483647.0)) );
}
static void cf_glColor4s( GLshort red, GLshort green, GLshort blue, GLshort alpha )
{
    cf_attrib( CF_COLOR, ((red) / 32767.0f), ((green) / 32767.0f), ((blue) / 32767.0f), ((alpha) / 32767.0f) );
}
static void cf_glColor4sv( const GLshort * v )
{
    cf_attrib( CF_COLOR, ((v[0]) / 32767.0f), ((v[1]) / 32767.0f), ((v[2]) / 32767.0f), ((v[3]) / 32767.0f) );
}
static void cf_glColor4ub( GLubyte red, GLubyte green, GLubyte blue, GLubyte alpha )
{
    cf_attrib( CF_COLOR, ((red) / 255.0f), ((green) / 255.0f), ((blue) / 255.0f), ((alpha) / 255.0f) );
}
static void cf_glColor4ubv( const GLubyte * v )
{
    cf_attrib( CF_COLOR, ((v[0]) / 255.0f), ((v[1]) / 255.0f), ((v[2]) / 255.0f), ((v[3]) / 255.0f) );
}
static void cf_glColor4ui( GLuint red, GLuint green, GLuint blue, GLuint alpha )
{
    cf_attrib( CF_COLOR, ((float)((red) / 4294967295.0)), ((float)((green) / 4294967295.0)), ((float)((blue) / 4294967295.0)), ((float)((alpha) / 4294967295.0)) );
}
static void cf_glColor4uiv( const GLuint * v )
{
    cf_attrib( CF_COLOR, ((float)((v[0]) / 4294967295.0)), ((float)((v[1]) / 4294967295.0)), ((float)((v[2]) / 4294967295.0)), ((float)((v[3]) / 4294967295.0)) );
}
static void cf_glColor4us( GLushort red, GLushort green, GLushort blue, GLushort alpha )
{
    cf_attrib( CF_COLOR, ((red) / 65535.0f), ((green) / 65535.0f), ((blue) / 65535.0f), ((alpha) / 65535.0f) );
}
static void cf_glColor4usv( const GLushort * v )
{
    cf_attrib( CF_COLOR, ((v[0]) / 65535.0f), ((v[1]) / 65535.0f), ((v[2]) / 65535.0f), ((v[3]) / 65535.0f) );
}
static void cf_glColor4x( GLfixed red, GLfixed green, GLfixed blue, GLfixed alpha )
{
    cf_attrib( CF_COLOR, ((red) / 65536.0f), ((green) / 65536.0f), ((blue) / 65536.0f), ((alpha) / 65536.0f) );
}
static void cf_glFogCoordd( GLdouble coord )
{
    cf_attrib( CF_FOG, (float)(coord), 0.0f, 0.0f, 1.0f );
}
static void cf_glFogCoorddEXT( GLdouble coord )
{
    cf_attrib( CF_FOG, (float)(coord), 0.0f, 0.0f, 1.0f );
}
static void cf_glFogCoorddv( const GLdouble * coord )
{
    cf_attrib( CF_FOG, (float)(coord[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glFogCoorddvEXT( const GLdouble * coord )
{
    cf_attrib( CF_FOG, (float)(coord[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glFogCoordf( GLfloat coord )
{
    cf_attrib( CF_FOG, (float)(coord), 0.0f, 0.0f, 1.0f );
}
static void cf_glFogCoordfEXT( GLfloat coord )
{
    cf_attrib( CF_FOG, (float)(coord), 0.0f, 0.0f, 1.0f );
}
static void cf_glFogCoordfv( const GLfloat * coord )
{
    cf_attrib( CF_FOG, (float)(coord[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glFogCoordfvEXT( const GLfloat * coord )
{
    cf_attrib( CF_FOG, (float)(coord[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glFogCoordhNV( GLhalfNV fog )
{
    cf_attrib( CF_FOG, core_half_to_float( fog ), 0.0f, 0.0f, 1.0f );
}
static void cf_glFogCoordhvNV( const GLhalfNV * fog )
{
    cf_attrib( CF_FOG, core_half_to_float( fog[0] ), 0.0f, 0.0f, 1.0f );
}
static void cf_glLoadMatrixd( const GLdouble * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[i]);
    cf_load_matrix( f );
}
static void cf_glLoadMatrixf( const GLfloat * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[i]);
    cf_load_matrix( f );
}
static void cf_glLoadMatrixx( const GLfixed * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = ((m[i]) / 65536.0f);
    cf_load_matrix( f );
}
static void cf_glLoadTransposeMatrixd( const GLdouble * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[(i % 4) * 4 + i / 4]);
    cf_load_matrix( f );
}
static void cf_glLoadTransposeMatrixdARB( const GLdouble * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[(i % 4) * 4 + i / 4]);
    cf_load_matrix( f );
}
static void cf_glLoadTransposeMatrixf( const GLfloat * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[(i % 4) * 4 + i / 4]);
    cf_load_matrix( f );
}
static void cf_glLoadTransposeMatrixfARB( const GLfloat * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[(i % 4) * 4 + i / 4]);
    cf_load_matrix( f );
}
static void cf_glMultMatrixd( const GLdouble * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[i]);
    cf_mult_matrix( f );
}
static void cf_glMultMatrixf( const GLfloat * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[i]);
    cf_mult_matrix( f );
}
static void cf_glMultMatrixx( const GLfixed * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = ((m[i]) / 65536.0f);
    cf_mult_matrix( f );
}
static void cf_glMultTransposeMatrixd( const GLdouble * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[(i % 4) * 4 + i / 4]);
    cf_mult_matrix( f );
}
static void cf_glMultTransposeMatrixdARB( const GLdouble * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[(i % 4) * 4 + i / 4]);
    cf_mult_matrix( f );
}
static void cf_glMultTransposeMatrixf( const GLfloat * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[(i % 4) * 4 + i / 4]);
    cf_mult_matrix( f );
}
static void cf_glMultTransposeMatrixfARB( const GLfloat * m )
{
    float f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (float)(m[(i % 4) * 4 + i / 4]);
    cf_mult_matrix( f );
}
static void cf_glMultiTexCoord1d( GLenum target, GLdouble s )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1dARB( GLenum target, GLdouble s )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1dv( GLenum target, const GLdouble * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1dvARB( GLenum target, const GLdouble * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1f( GLenum target, GLfloat s )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1fARB( GLenum target, GLfloat s )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1fv( GLenum target, const GLfloat * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1fvARB( GLenum target, const GLfloat * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1hNV( GLenum target, GLhalfNV s )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), core_half_to_float( s ), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1hvNV( GLenum target, const GLhalfNV * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), core_half_to_float( v[0] ), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1i( GLenum target, GLint s )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1iARB( GLenum target, GLint s )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1iv( GLenum target, const GLint * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1ivARB( GLenum target, const GLint * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1s( GLenum target, GLshort s )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1sARB( GLenum target, GLshort s )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1sv( GLenum target, const GLshort * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord1svARB( GLenum target, const GLshort * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2d( GLenum target, GLdouble s, GLdouble t )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2dARB( GLenum target, GLdouble s, GLdouble t )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2dv( GLenum target, const GLdouble * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2dvARB( GLenum target, const GLdouble * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2f( GLenum target, GLfloat s, GLfloat t )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2fARB( GLenum target, GLfloat s, GLfloat t )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2fv( GLenum target, const GLfloat * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2fvARB( GLenum target, const GLfloat * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2hNV( GLenum target, GLhalfNV s, GLhalfNV t )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), core_half_to_float( s ), core_half_to_float( t ), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2hvNV( GLenum target, const GLhalfNV * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), core_half_to_float( v[0] ), core_half_to_float( v[1] ), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2i( GLenum target, GLint s, GLint t )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2iARB( GLenum target, GLint s, GLint t )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2iv( GLenum target, const GLint * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2ivARB( GLenum target, const GLint * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2s( GLenum target, GLshort s, GLshort t )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2sARB( GLenum target, GLshort s, GLshort t )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2sv( GLenum target, const GLshort * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord2svARB( GLenum target, const GLshort * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glMultiTexCoord3d( GLenum target, GLdouble s, GLdouble t, GLdouble r )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glMultiTexCoord3dARB( GLenum target, GLdouble s, GLdouble t, GLdouble r )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glMultiTexCoord3dv( GLenum target, const GLdouble * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glMultiTexCoord3dvARB( GLenum target, const GLdouble * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glMultiTexCoord3f( GLenum target, GLfloat s, GLfloat t, GLfloat r )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glMultiTexCoord3fARB( GLenum target, GLfloat s, GLfloat t, GLfloat r )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glMultiTexCoord3fv( GLenum target, const GLfloat * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glMultiTexCoord3fvARB( GLenum target, const GLfloat * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glMultiTexCoord3hNV( GLenum target, GLhalfNV s, GLhalfNV t, GLhalfNV r )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), core_half_to_float( s ), core_half_to_float( t ), core_half_to_float( r ), 1.0f );
}
static void cf_glMultiTexCoord3hvNV( GLenum target, const GLhalfNV * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), core_half_to_float( v[0] ), core_half_to_float( v[1] ), core_half_to_float( v[2] ), 1.0f );
}
static void cf_glMultiTexCoord3i( GLenum target, GLint s, GLint t, GLint r )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glMultiTexCoord3iARB( GLenum target, GLint s, GLint t, GLint r )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glMultiTexCoord3iv( GLenum target, const GLint * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glMultiTexCoord3ivARB( GLenum target, const GLint * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glMultiTexCoord3s( GLenum target, GLshort s, GLshort t, GLshort r )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glMultiTexCoord3sARB( GLenum target, GLshort s, GLshort t, GLshort r )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glMultiTexCoord3sv( GLenum target, const GLshort * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glMultiTexCoord3svARB( GLenum target, const GLshort * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glMultiTexCoord4d( GLenum target, GLdouble s, GLdouble t, GLdouble r, GLdouble q )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glMultiTexCoord4dARB( GLenum target, GLdouble s, GLdouble t, GLdouble r, GLdouble q )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glMultiTexCoord4dv( GLenum target, const GLdouble * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glMultiTexCoord4dvARB( GLenum target, const GLdouble * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glMultiTexCoord4f( GLenum target, GLfloat s, GLfloat t, GLfloat r, GLfloat q )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glMultiTexCoord4fARB( GLenum target, GLfloat s, GLfloat t, GLfloat r, GLfloat q )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glMultiTexCoord4fv( GLenum target, const GLfloat * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glMultiTexCoord4fvARB( GLenum target, const GLfloat * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glMultiTexCoord4hNV( GLenum target, GLhalfNV s, GLhalfNV t, GLhalfNV r, GLhalfNV q )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), core_half_to_float( s ), core_half_to_float( t ), core_half_to_float( r ), core_half_to_float( q ) );
}
static void cf_glMultiTexCoord4hvNV( GLenum target, const GLhalfNV * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), core_half_to_float( v[0] ), core_half_to_float( v[1] ), core_half_to_float( v[2] ), core_half_to_float( v[3] ) );
}
static void cf_glMultiTexCoord4i( GLenum target, GLint s, GLint t, GLint r, GLint q )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glMultiTexCoord4iARB( GLenum target, GLint s, GLint t, GLint r, GLint q )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glMultiTexCoord4iv( GLenum target, const GLint * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glMultiTexCoord4ivARB( GLenum target, const GLint * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glMultiTexCoord4s( GLenum target, GLshort s, GLshort t, GLshort r, GLshort q )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glMultiTexCoord4sARB( GLenum target, GLshort s, GLshort t, GLshort r, GLshort q )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glMultiTexCoord4sv( GLenum target, const GLshort * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glMultiTexCoord4svARB( GLenum target, const GLshort * v )
{
    cf_attrib( CF_TEX0 + ((target - 0x84C0) & 7), (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glMultiTexCoord4x( GLenum texture, GLfixed s, GLfixed t, GLfixed r, GLfixed q )
{
    cf_attrib( CF_TEX0 + ((texture - 0x84C0) & 7), ((s) / 65536.0f), ((t) / 65536.0f), ((r) / 65536.0f), ((q) / 65536.0f) );
}
static void cf_glNormal3b( GLbyte nx, GLbyte ny, GLbyte nz )
{
    cf_attrib( CF_NORMAL, ((nx) / 127.0f), ((ny) / 127.0f), ((nz) / 127.0f), 1.0f );
}
static void cf_glNormal3bv( const GLbyte * v )
{
    cf_attrib( CF_NORMAL, ((v[0]) / 127.0f), ((v[1]) / 127.0f), ((v[2]) / 127.0f), 1.0f );
}
static void cf_glNormal3d( GLdouble nx, GLdouble ny, GLdouble nz )
{
    cf_attrib( CF_NORMAL, ((float)(nx)), ((float)(ny)), ((float)(nz)), 1.0f );
}
static void cf_glNormal3dv( const GLdouble * v )
{
    cf_attrib( CF_NORMAL, ((float)(v[0])), ((float)(v[1])), ((float)(v[2])), 1.0f );
}
static void cf_glNormal3f( GLfloat nx, GLfloat ny, GLfloat nz )
{
    cf_attrib( CF_NORMAL, (nx), (ny), (nz), 1.0f );
}
static void cf_glNormal3fv( const GLfloat * v )
{
    cf_attrib( CF_NORMAL, (v[0]), (v[1]), (v[2]), 1.0f );
}
static void cf_glNormal3hNV( GLhalfNV nx, GLhalfNV ny, GLhalfNV nz )
{
    cf_attrib( CF_NORMAL, core_half_to_float( nx ), core_half_to_float( ny ), core_half_to_float( nz ), 1.0f );
}
static void cf_glNormal3hvNV( const GLhalfNV * v )
{
    cf_attrib( CF_NORMAL, core_half_to_float( v[0] ), core_half_to_float( v[1] ), core_half_to_float( v[2] ), 1.0f );
}
static void cf_glNormal3i( GLint nx, GLint ny, GLint nz )
{
    cf_attrib( CF_NORMAL, ((float)((nx) / 2147483647.0)), ((float)((ny) / 2147483647.0)), ((float)((nz) / 2147483647.0)), 1.0f );
}
static void cf_glNormal3iv( const GLint * v )
{
    cf_attrib( CF_NORMAL, ((float)((v[0]) / 2147483647.0)), ((float)((v[1]) / 2147483647.0)), ((float)((v[2]) / 2147483647.0)), 1.0f );
}
static void cf_glNormal3s( GLshort nx, GLshort ny, GLshort nz )
{
    cf_attrib( CF_NORMAL, ((nx) / 32767.0f), ((ny) / 32767.0f), ((nz) / 32767.0f), 1.0f );
}
static void cf_glNormal3sv( const GLshort * v )
{
    cf_attrib( CF_NORMAL, ((v[0]) / 32767.0f), ((v[1]) / 32767.0f), ((v[2]) / 32767.0f), 1.0f );
}
static void cf_glNormal3x( GLfixed nx, GLfixed ny, GLfixed nz )
{
    cf_attrib( CF_NORMAL, ((nx) / 65536.0f), ((ny) / 65536.0f), ((nz) / 65536.0f), 1.0f );
}
static void cf_glRasterPos2d( GLdouble x, GLdouble y )
{
    cf_raster_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glRasterPos2dv( const GLdouble * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glRasterPos2f( GLfloat x, GLfloat y )
{
    cf_raster_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glRasterPos2fv( const GLfloat * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glRasterPos2i( GLint x, GLint y )
{
    cf_raster_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glRasterPos2iv( const GLint * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glRasterPos2s( GLshort x, GLshort y )
{
    cf_raster_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glRasterPos2sv( const GLshort * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glRasterPos3d( GLdouble x, GLdouble y, GLdouble z )
{
    cf_raster_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glRasterPos3dv( const GLdouble * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glRasterPos3f( GLfloat x, GLfloat y, GLfloat z )
{
    cf_raster_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glRasterPos3fv( const GLfloat * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glRasterPos3i( GLint x, GLint y, GLint z )
{
    cf_raster_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glRasterPos3iv( const GLint * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glRasterPos3s( GLshort x, GLshort y, GLshort z )
{
    cf_raster_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glRasterPos3sv( const GLshort * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glRasterPos4d( GLdouble x, GLdouble y, GLdouble z, GLdouble w )
{
    cf_raster_pos( (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glRasterPos4dv( const GLdouble * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glRasterPos4f( GLfloat x, GLfloat y, GLfloat z, GLfloat w )
{
    cf_raster_pos( (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glRasterPos4fv( const GLfloat * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glRasterPos4i( GLint x, GLint y, GLint z, GLint w )
{
    cf_raster_pos( (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glRasterPos4iv( const GLint * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glRasterPos4s( GLshort x, GLshort y, GLshort z, GLshort w )
{
    cf_raster_pos( (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glRasterPos4sv( const GLshort * v )
{
    cf_raster_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glRectd( GLdouble x1, GLdouble y1, GLdouble x2, GLdouble y2 )
{
    cf_rect( (float)(x1), (float)(y1), (float)(x2), (float)(y2) );
}
static void cf_glRectdv( const GLdouble * v1, const GLdouble * v2 )
{
    cf_rect( (float)(v1[0]), (float)(v1[1]), (float)(v2[0]), (float)(v2[1]) );
}
static void cf_glRectf( GLfloat x1, GLfloat y1, GLfloat x2, GLfloat y2 )
{
    cf_rect( (float)(x1), (float)(y1), (float)(x2), (float)(y2) );
}
static void cf_glRectfv( const GLfloat * v1, const GLfloat * v2 )
{
    cf_rect( (float)(v1[0]), (float)(v1[1]), (float)(v2[0]), (float)(v2[1]) );
}
static void cf_glRecti( GLint x1, GLint y1, GLint x2, GLint y2 )
{
    cf_rect( (float)(x1), (float)(y1), (float)(x2), (float)(y2) );
}
static void cf_glRectiv( const GLint * v1, const GLint * v2 )
{
    cf_rect( (float)(v1[0]), (float)(v1[1]), (float)(v2[0]), (float)(v2[1]) );
}
static void cf_glRects( GLshort x1, GLshort y1, GLshort x2, GLshort y2 )
{
    cf_rect( (float)(x1), (float)(y1), (float)(x2), (float)(y2) );
}
static void cf_glRectsv( const GLshort * v1, const GLshort * v2 )
{
    cf_rect( (float)(v1[0]), (float)(v1[1]), (float)(v2[0]), (float)(v2[1]) );
}
static void cf_glRotated( GLdouble angle, GLdouble x, GLdouble y, GLdouble z )
{
    cf_rotate( (float)(angle), (float)(x), (float)(y), (float)(z) );
}
static void cf_glRotatef( GLfloat angle, GLfloat x, GLfloat y, GLfloat z )
{
    cf_rotate( (float)(angle), (float)(x), (float)(y), (float)(z) );
}
static void cf_glRotatex( GLfixed angle, GLfixed x, GLfixed y, GLfixed z )
{
    cf_rotate( ((angle) / 65536.0f), ((x) / 65536.0f), ((y) / 65536.0f), ((z) / 65536.0f) );
}
static void cf_glScaled( GLdouble x, GLdouble y, GLdouble z )
{
    cf_scale( (float)(x), (float)(y), (float)(z) );
}
static void cf_glScalef( GLfloat x, GLfloat y, GLfloat z )
{
    cf_scale( (float)(x), (float)(y), (float)(z) );
}
static void cf_glScalex( GLfixed x, GLfixed y, GLfixed z )
{
    cf_scale( ((x) / 65536.0f), ((y) / 65536.0f), ((z) / 65536.0f) );
}
static void cf_glSecondaryColor3b( GLbyte red, GLbyte green, GLbyte blue )
{
    cf_attrib( CF_SECONDARY, ((red) / 127.0f), ((green) / 127.0f), ((blue) / 127.0f), 1.0f );
}
static void cf_glSecondaryColor3bEXT( GLbyte red, GLbyte green, GLbyte blue )
{
    cf_attrib( CF_SECONDARY, ((red) / 127.0f), ((green) / 127.0f), ((blue) / 127.0f), 1.0f );
}
static void cf_glSecondaryColor3bv( const GLbyte * v )
{
    cf_attrib( CF_SECONDARY, ((v[0]) / 127.0f), ((v[1]) / 127.0f), ((v[2]) / 127.0f), 1.0f );
}
static void cf_glSecondaryColor3bvEXT( const GLbyte * v )
{
    cf_attrib( CF_SECONDARY, ((v[0]) / 127.0f), ((v[1]) / 127.0f), ((v[2]) / 127.0f), 1.0f );
}
static void cf_glSecondaryColor3d( GLdouble red, GLdouble green, GLdouble blue )
{
    cf_attrib( CF_SECONDARY, ((float)(red)), ((float)(green)), ((float)(blue)), 1.0f );
}
static void cf_glSecondaryColor3dEXT( GLdouble red, GLdouble green, GLdouble blue )
{
    cf_attrib( CF_SECONDARY, ((float)(red)), ((float)(green)), ((float)(blue)), 1.0f );
}
static void cf_glSecondaryColor3dv( const GLdouble * v )
{
    cf_attrib( CF_SECONDARY, ((float)(v[0])), ((float)(v[1])), ((float)(v[2])), 1.0f );
}
static void cf_glSecondaryColor3dvEXT( const GLdouble * v )
{
    cf_attrib( CF_SECONDARY, ((float)(v[0])), ((float)(v[1])), ((float)(v[2])), 1.0f );
}
static void cf_glSecondaryColor3f( GLfloat red, GLfloat green, GLfloat blue )
{
    cf_attrib( CF_SECONDARY, (red), (green), (blue), 1.0f );
}
static void cf_glSecondaryColor3fEXT( GLfloat red, GLfloat green, GLfloat blue )
{
    cf_attrib( CF_SECONDARY, (red), (green), (blue), 1.0f );
}
static void cf_glSecondaryColor3fv( const GLfloat * v )
{
    cf_attrib( CF_SECONDARY, (v[0]), (v[1]), (v[2]), 1.0f );
}
static void cf_glSecondaryColor3fvEXT( const GLfloat * v )
{
    cf_attrib( CF_SECONDARY, (v[0]), (v[1]), (v[2]), 1.0f );
}
static void cf_glSecondaryColor3hNV( GLhalfNV red, GLhalfNV green, GLhalfNV blue )
{
    cf_attrib( CF_SECONDARY, core_half_to_float( red ), core_half_to_float( green ), core_half_to_float( blue ), 1.0f );
}
static void cf_glSecondaryColor3hvNV( const GLhalfNV * v )
{
    cf_attrib( CF_SECONDARY, core_half_to_float( v[0] ), core_half_to_float( v[1] ), core_half_to_float( v[2] ), 1.0f );
}
static void cf_glSecondaryColor3i( GLint red, GLint green, GLint blue )
{
    cf_attrib( CF_SECONDARY, ((float)((red) / 2147483647.0)), ((float)((green) / 2147483647.0)), ((float)((blue) / 2147483647.0)), 1.0f );
}
static void cf_glSecondaryColor3iEXT( GLint red, GLint green, GLint blue )
{
    cf_attrib( CF_SECONDARY, ((float)((red) / 2147483647.0)), ((float)((green) / 2147483647.0)), ((float)((blue) / 2147483647.0)), 1.0f );
}
static void cf_glSecondaryColor3iv( const GLint * v )
{
    cf_attrib( CF_SECONDARY, ((float)((v[0]) / 2147483647.0)), ((float)((v[1]) / 2147483647.0)), ((float)((v[2]) / 2147483647.0)), 1.0f );
}
static void cf_glSecondaryColor3ivEXT( const GLint * v )
{
    cf_attrib( CF_SECONDARY, ((float)((v[0]) / 2147483647.0)), ((float)((v[1]) / 2147483647.0)), ((float)((v[2]) / 2147483647.0)), 1.0f );
}
static void cf_glSecondaryColor3s( GLshort red, GLshort green, GLshort blue )
{
    cf_attrib( CF_SECONDARY, ((red) / 32767.0f), ((green) / 32767.0f), ((blue) / 32767.0f), 1.0f );
}
static void cf_glSecondaryColor3sEXT( GLshort red, GLshort green, GLshort blue )
{
    cf_attrib( CF_SECONDARY, ((red) / 32767.0f), ((green) / 32767.0f), ((blue) / 32767.0f), 1.0f );
}
static void cf_glSecondaryColor3sv( const GLshort * v )
{
    cf_attrib( CF_SECONDARY, ((v[0]) / 32767.0f), ((v[1]) / 32767.0f), ((v[2]) / 32767.0f), 1.0f );
}
static void cf_glSecondaryColor3svEXT( const GLshort * v )
{
    cf_attrib( CF_SECONDARY, ((v[0]) / 32767.0f), ((v[1]) / 32767.0f), ((v[2]) / 32767.0f), 1.0f );
}
static void cf_glSecondaryColor3ub( GLubyte red, GLubyte green, GLubyte blue )
{
    cf_attrib( CF_SECONDARY, ((red) / 255.0f), ((green) / 255.0f), ((blue) / 255.0f), 1.0f );
}
static void cf_glSecondaryColor3ubEXT( GLubyte red, GLubyte green, GLubyte blue )
{
    cf_attrib( CF_SECONDARY, ((red) / 255.0f), ((green) / 255.0f), ((blue) / 255.0f), 1.0f );
}
static void cf_glSecondaryColor3ubv( const GLubyte * v )
{
    cf_attrib( CF_SECONDARY, ((v[0]) / 255.0f), ((v[1]) / 255.0f), ((v[2]) / 255.0f), 1.0f );
}
static void cf_glSecondaryColor3ubvEXT( const GLubyte * v )
{
    cf_attrib( CF_SECONDARY, ((v[0]) / 255.0f), ((v[1]) / 255.0f), ((v[2]) / 255.0f), 1.0f );
}
static void cf_glSecondaryColor3ui( GLuint red, GLuint green, GLuint blue )
{
    cf_attrib( CF_SECONDARY, ((float)((red) / 4294967295.0)), ((float)((green) / 4294967295.0)), ((float)((blue) / 4294967295.0)), 1.0f );
}
static void cf_glSecondaryColor3uiEXT( GLuint red, GLuint green, GLuint blue )
{
    cf_attrib( CF_SECONDARY, ((float)((red) / 4294967295.0)), ((float)((green) / 4294967295.0)), ((float)((blue) / 4294967295.0)), 1.0f );
}
static void cf_glSecondaryColor3uiv( const GLuint * v )
{
    cf_attrib( CF_SECONDARY, ((float)((v[0]) / 4294967295.0)), ((float)((v[1]) / 4294967295.0)), ((float)((v[2]) / 4294967295.0)), 1.0f );
}
static void cf_glSecondaryColor3uivEXT( const GLuint * v )
{
    cf_attrib( CF_SECONDARY, ((float)((v[0]) / 4294967295.0)), ((float)((v[1]) / 4294967295.0)), ((float)((v[2]) / 4294967295.0)), 1.0f );
}
static void cf_glSecondaryColor3us( GLushort red, GLushort green, GLushort blue )
{
    cf_attrib( CF_SECONDARY, ((red) / 65535.0f), ((green) / 65535.0f), ((blue) / 65535.0f), 1.0f );
}
static void cf_glSecondaryColor3usEXT( GLushort red, GLushort green, GLushort blue )
{
    cf_attrib( CF_SECONDARY, ((red) / 65535.0f), ((green) / 65535.0f), ((blue) / 65535.0f), 1.0f );
}
static void cf_glSecondaryColor3usv( const GLushort * v )
{
    cf_attrib( CF_SECONDARY, ((v[0]) / 65535.0f), ((v[1]) / 65535.0f), ((v[2]) / 65535.0f), 1.0f );
}
static void cf_glSecondaryColor3usvEXT( const GLushort * v )
{
    cf_attrib( CF_SECONDARY, ((v[0]) / 65535.0f), ((v[1]) / 65535.0f), ((v[2]) / 65535.0f), 1.0f );
}
static void cf_glTexCoord1d( GLdouble s )
{
    cf_attrib( CF_TEX0, (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glTexCoord1dv( const GLdouble * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glTexCoord1f( GLfloat s )
{
    cf_attrib( CF_TEX0, (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glTexCoord1fv( const GLfloat * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glTexCoord1hNV( GLhalfNV s )
{
    cf_attrib( CF_TEX0, core_half_to_float( s ), 0.0f, 0.0f, 1.0f );
}
static void cf_glTexCoord1hvNV( const GLhalfNV * v )
{
    cf_attrib( CF_TEX0, core_half_to_float( v[0] ), 0.0f, 0.0f, 1.0f );
}
static void cf_glTexCoord1i( GLint s )
{
    cf_attrib( CF_TEX0, (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glTexCoord1iv( const GLint * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glTexCoord1s( GLshort s )
{
    cf_attrib( CF_TEX0, (float)(s), 0.0f, 0.0f, 1.0f );
}
static void cf_glTexCoord1sv( const GLshort * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glTexCoord2d( GLdouble s, GLdouble t )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glTexCoord2dv( const GLdouble * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glTexCoord2f( GLfloat s, GLfloat t )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glTexCoord2fv( const GLfloat * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glTexCoord2hNV( GLhalfNV s, GLhalfNV t )
{
    cf_attrib( CF_TEX0, core_half_to_float( s ), core_half_to_float( t ), 0.0f, 1.0f );
}
static void cf_glTexCoord2hvNV( const GLhalfNV * v )
{
    cf_attrib( CF_TEX0, core_half_to_float( v[0] ), core_half_to_float( v[1] ), 0.0f, 1.0f );
}
static void cf_glTexCoord2i( GLint s, GLint t )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glTexCoord2iv( const GLint * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glTexCoord2s( GLshort s, GLshort t )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), 0.0f, 1.0f );
}
static void cf_glTexCoord2sv( const GLshort * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glTexCoord3d( GLdouble s, GLdouble t, GLdouble r )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glTexCoord3dv( const GLdouble * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glTexCoord3f( GLfloat s, GLfloat t, GLfloat r )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glTexCoord3fv( const GLfloat * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glTexCoord3hNV( GLhalfNV s, GLhalfNV t, GLhalfNV r )
{
    cf_attrib( CF_TEX0, core_half_to_float( s ), core_half_to_float( t ), core_half_to_float( r ), 1.0f );
}
static void cf_glTexCoord3hvNV( const GLhalfNV * v )
{
    cf_attrib( CF_TEX0, core_half_to_float( v[0] ), core_half_to_float( v[1] ), core_half_to_float( v[2] ), 1.0f );
}
static void cf_glTexCoord3i( GLint s, GLint t, GLint r )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glTexCoord3iv( const GLint * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glTexCoord3s( GLshort s, GLshort t, GLshort r )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), (float)(r), 1.0f );
}
static void cf_glTexCoord3sv( const GLshort * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glTexCoord4d( GLdouble s, GLdouble t, GLdouble r, GLdouble q )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glTexCoord4dv( const GLdouble * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glTexCoord4f( GLfloat s, GLfloat t, GLfloat r, GLfloat q )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glTexCoord4fv( const GLfloat * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glTexCoord4hNV( GLhalfNV s, GLhalfNV t, GLhalfNV r, GLhalfNV q )
{
    cf_attrib( CF_TEX0, core_half_to_float( s ), core_half_to_float( t ), core_half_to_float( r ), core_half_to_float( q ) );
}
static void cf_glTexCoord4hvNV( const GLhalfNV * v )
{
    cf_attrib( CF_TEX0, core_half_to_float( v[0] ), core_half_to_float( v[1] ), core_half_to_float( v[2] ), core_half_to_float( v[3] ) );
}
static void cf_glTexCoord4i( GLint s, GLint t, GLint r, GLint q )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glTexCoord4iv( const GLint * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glTexCoord4s( GLshort s, GLshort t, GLshort r, GLshort q )
{
    cf_attrib( CF_TEX0, (float)(s), (float)(t), (float)(r), (float)(q) );
}
static void cf_glTexCoord4sv( const GLshort * v )
{
    cf_attrib( CF_TEX0, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glTranslated( GLdouble x, GLdouble y, GLdouble z )
{
    cf_translate( (float)(x), (float)(y), (float)(z) );
}
static void cf_glTranslatef( GLfloat x, GLfloat y, GLfloat z )
{
    cf_translate( (float)(x), (float)(y), (float)(z) );
}
static void cf_glTranslatex( GLfixed x, GLfixed y, GLfixed z )
{
    cf_translate( ((x) / 65536.0f), ((y) / 65536.0f), ((z) / 65536.0f) );
}
static void cf_glVertex2d( GLdouble x, GLdouble y )
{
    cf_vertex( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glVertex2dv( const GLdouble * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glVertex2f( GLfloat x, GLfloat y )
{
    cf_vertex( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glVertex2fv( const GLfloat * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glVertex2hNV( GLhalfNV x, GLhalfNV y )
{
    cf_vertex( core_half_to_float( x ), core_half_to_float( y ), 0.0f, 1.0f );
}
static void cf_glVertex2hvNV( const GLhalfNV * v )
{
    cf_vertex( core_half_to_float( v[0] ), core_half_to_float( v[1] ), 0.0f, 1.0f );
}
static void cf_glVertex2i( GLint x, GLint y )
{
    cf_vertex( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glVertex2iv( const GLint * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glVertex2s( GLshort x, GLshort y )
{
    cf_vertex( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glVertex2sv( const GLshort * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glVertex3d( GLdouble x, GLdouble y, GLdouble z )
{
    cf_vertex( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glVertex3dv( const GLdouble * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glVertex3f( GLfloat x, GLfloat y, GLfloat z )
{
    cf_vertex( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glVertex3fv( const GLfloat * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glVertex3hNV( GLhalfNV x, GLhalfNV y, GLhalfNV z )
{
    cf_vertex( core_half_to_float( x ), core_half_to_float( y ), core_half_to_float( z ), 1.0f );
}
static void cf_glVertex3hvNV( const GLhalfNV * v )
{
    cf_vertex( core_half_to_float( v[0] ), core_half_to_float( v[1] ), core_half_to_float( v[2] ), 1.0f );
}
static void cf_glVertex3i( GLint x, GLint y, GLint z )
{
    cf_vertex( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glVertex3iv( const GLint * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glVertex3s( GLshort x, GLshort y, GLshort z )
{
    cf_vertex( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glVertex3sv( const GLshort * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glVertex4d( GLdouble x, GLdouble y, GLdouble z, GLdouble w )
{
    cf_vertex( (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glVertex4dv( const GLdouble * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertex4f( GLfloat x, GLfloat y, GLfloat z, GLfloat w )
{
    cf_vertex( (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glVertex4fv( const GLfloat * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertex4hNV( GLhalfNV x, GLhalfNV y, GLhalfNV z, GLhalfNV w )
{
    cf_vertex( core_half_to_float( x ), core_half_to_float( y ), core_half_to_float( z ), core_half_to_float( w ) );
}
static void cf_glVertex4hvNV( const GLhalfNV * v )
{
    cf_vertex( core_half_to_float( v[0] ), core_half_to_float( v[1] ), core_half_to_float( v[2] ), core_half_to_float( v[3] ) );
}
static void cf_glVertex4i( GLint x, GLint y, GLint z, GLint w )
{
    cf_vertex( (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glVertex4iv( const GLint * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertex4s( GLshort x, GLshort y, GLshort z, GLshort w )
{
    cf_vertex( (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glVertex4sv( const GLshort * v )
{
    cf_vertex( (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib1d( GLuint index, GLdouble x )
{
    cf_generic( index, (float)(x), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1dARB( GLuint index, GLdouble x )
{
    cf_generic( index, (float)(x), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1dv( GLuint index, const GLdouble * v )
{
    cf_generic( index, (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1dvARB( GLuint index, const GLdouble * v )
{
    cf_generic( index, (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1f( GLuint index, GLfloat x )
{
    cf_generic( index, (float)(x), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1fARB( GLuint index, GLfloat x )
{
    cf_generic( index, (float)(x), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1fv( GLuint index, const GLfloat * v )
{
    cf_generic( index, (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1fvARB( GLuint index, const GLfloat * v )
{
    cf_generic( index, (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1s( GLuint index, GLshort x )
{
    cf_generic( index, (float)(x), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1sARB( GLuint index, GLshort x )
{
    cf_generic( index, (float)(x), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1sv( GLuint index, const GLshort * v )
{
    cf_generic( index, (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib1svARB( GLuint index, const GLshort * v )
{
    cf_generic( index, (float)(v[0]), 0.0f, 0.0f, 1.0f );
}
static void cf_glVertexAttrib2d( GLuint index, GLdouble x, GLdouble y )
{
    cf_generic( index, (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2dARB( GLuint index, GLdouble x, GLdouble y )
{
    cf_generic( index, (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2dv( GLuint index, const GLdouble * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2dvARB( GLuint index, const GLdouble * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2f( GLuint index, GLfloat x, GLfloat y )
{
    cf_generic( index, (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2fARB( GLuint index, GLfloat x, GLfloat y )
{
    cf_generic( index, (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2fv( GLuint index, const GLfloat * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2fvARB( GLuint index, const GLfloat * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2s( GLuint index, GLshort x, GLshort y )
{
    cf_generic( index, (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2sARB( GLuint index, GLshort x, GLshort y )
{
    cf_generic( index, (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2sv( GLuint index, const GLshort * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glVertexAttrib2svARB( GLuint index, const GLshort * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glVertexAttrib3d( GLuint index, GLdouble x, GLdouble y, GLdouble z )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glVertexAttrib3dARB( GLuint index, GLdouble x, GLdouble y, GLdouble z )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glVertexAttrib3dv( GLuint index, const GLdouble * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glVertexAttrib3dvARB( GLuint index, const GLdouble * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glVertexAttrib3f( GLuint index, GLfloat x, GLfloat y, GLfloat z )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glVertexAttrib3fARB( GLuint index, GLfloat x, GLfloat y, GLfloat z )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glVertexAttrib3fv( GLuint index, const GLfloat * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glVertexAttrib3fvARB( GLuint index, const GLfloat * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glVertexAttrib3s( GLuint index, GLshort x, GLshort y, GLshort z )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glVertexAttrib3sARB( GLuint index, GLshort x, GLshort y, GLshort z )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glVertexAttrib3sv( GLuint index, const GLshort * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glVertexAttrib3svARB( GLuint index, const GLshort * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glVertexAttrib4Nbv( GLuint index, const GLbyte * v )
{
    cf_generic( index, ((v[0]) / 127.0f), ((v[1]) / 127.0f), ((v[2]) / 127.0f), ((v[3]) / 127.0f) );
}
static void cf_glVertexAttrib4NbvARB( GLuint index, const GLbyte * v )
{
    cf_generic( index, ((v[0]) / 127.0f), ((v[1]) / 127.0f), ((v[2]) / 127.0f), ((v[3]) / 127.0f) );
}
static void cf_glVertexAttrib4Niv( GLuint index, const GLint * v )
{
    cf_generic( index, ((float)((v[0]) / 2147483647.0)), ((float)((v[1]) / 2147483647.0)), ((float)((v[2]) / 2147483647.0)), ((float)((v[3]) / 2147483647.0)) );
}
static void cf_glVertexAttrib4NivARB( GLuint index, const GLint * v )
{
    cf_generic( index, ((float)((v[0]) / 2147483647.0)), ((float)((v[1]) / 2147483647.0)), ((float)((v[2]) / 2147483647.0)), ((float)((v[3]) / 2147483647.0)) );
}
static void cf_glVertexAttrib4Nsv( GLuint index, const GLshort * v )
{
    cf_generic( index, ((v[0]) / 32767.0f), ((v[1]) / 32767.0f), ((v[2]) / 32767.0f), ((v[3]) / 32767.0f) );
}
static void cf_glVertexAttrib4NsvARB( GLuint index, const GLshort * v )
{
    cf_generic( index, ((v[0]) / 32767.0f), ((v[1]) / 32767.0f), ((v[2]) / 32767.0f), ((v[3]) / 32767.0f) );
}
static void cf_glVertexAttrib4Nub( GLuint index, GLubyte x, GLubyte y, GLubyte z, GLubyte w )
{
    cf_generic( index, ((x) / 255.0f), ((y) / 255.0f), ((z) / 255.0f), ((w) / 255.0f) );
}
static void cf_glVertexAttrib4NubARB( GLuint index, GLubyte x, GLubyte y, GLubyte z, GLubyte w )
{
    cf_generic( index, ((x) / 255.0f), ((y) / 255.0f), ((z) / 255.0f), ((w) / 255.0f) );
}
static void cf_glVertexAttrib4Nubv( GLuint index, const GLubyte * v )
{
    cf_generic( index, ((v[0]) / 255.0f), ((v[1]) / 255.0f), ((v[2]) / 255.0f), ((v[3]) / 255.0f) );
}
static void cf_glVertexAttrib4NubvARB( GLuint index, const GLubyte * v )
{
    cf_generic( index, ((v[0]) / 255.0f), ((v[1]) / 255.0f), ((v[2]) / 255.0f), ((v[3]) / 255.0f) );
}
static void cf_glVertexAttrib4Nuiv( GLuint index, const GLuint * v )
{
    cf_generic( index, ((float)((v[0]) / 4294967295.0)), ((float)((v[1]) / 4294967295.0)), ((float)((v[2]) / 4294967295.0)), ((float)((v[3]) / 4294967295.0)) );
}
static void cf_glVertexAttrib4NuivARB( GLuint index, const GLuint * v )
{
    cf_generic( index, ((float)((v[0]) / 4294967295.0)), ((float)((v[1]) / 4294967295.0)), ((float)((v[2]) / 4294967295.0)), ((float)((v[3]) / 4294967295.0)) );
}
static void cf_glVertexAttrib4Nusv( GLuint index, const GLushort * v )
{
    cf_generic( index, ((v[0]) / 65535.0f), ((v[1]) / 65535.0f), ((v[2]) / 65535.0f), ((v[3]) / 65535.0f) );
}
static void cf_glVertexAttrib4NusvARB( GLuint index, const GLushort * v )
{
    cf_generic( index, ((v[0]) / 65535.0f), ((v[1]) / 65535.0f), ((v[2]) / 65535.0f), ((v[3]) / 65535.0f) );
}
static void cf_glVertexAttrib4bv( GLuint index, const GLbyte * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4bvARB( GLuint index, const GLbyte * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4d( GLuint index, GLdouble x, GLdouble y, GLdouble z, GLdouble w )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glVertexAttrib4dARB( GLuint index, GLdouble x, GLdouble y, GLdouble z, GLdouble w )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glVertexAttrib4dv( GLuint index, const GLdouble * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4dvARB( GLuint index, const GLdouble * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4f( GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glVertexAttrib4fARB( GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glVertexAttrib4fv( GLuint index, const GLfloat * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4fvARB( GLuint index, const GLfloat * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4iv( GLuint index, const GLint * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4ivARB( GLuint index, const GLint * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4s( GLuint index, GLshort x, GLshort y, GLshort z, GLshort w )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glVertexAttrib4sARB( GLuint index, GLshort x, GLshort y, GLshort z, GLshort w )
{
    cf_generic( index, (float)(x), (float)(y), (float)(z), (float)(w) );
}
static void cf_glVertexAttrib4sv( GLuint index, const GLshort * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4svARB( GLuint index, const GLshort * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4ubv( GLuint index, const GLubyte * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4ubvARB( GLuint index, const GLubyte * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4uiv( GLuint index, const GLuint * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4uivARB( GLuint index, const GLuint * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4usv( GLuint index, const GLushort * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glVertexAttrib4usvARB( GLuint index, const GLushort * v )
{
    cf_generic( index, (float)(v[0]), (float)(v[1]), (float)(v[2]), (float)(v[3]) );
}
static void cf_glWindowPos2d( GLdouble x, GLdouble y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2dARB( GLdouble x, GLdouble y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2dMESA( GLdouble x, GLdouble y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2dv( const GLdouble * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2dvARB( const GLdouble * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2dvMESA( const GLdouble * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2f( GLfloat x, GLfloat y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2fARB( GLfloat x, GLfloat y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2fMESA( GLfloat x, GLfloat y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2fv( const GLfloat * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2fvARB( const GLfloat * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2fvMESA( const GLfloat * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2i( GLint x, GLint y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2iARB( GLint x, GLint y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2iMESA( GLint x, GLint y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2iv( const GLint * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2ivARB( const GLint * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2ivMESA( const GLint * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2s( GLshort x, GLshort y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2sARB( GLshort x, GLshort y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2sMESA( GLshort x, GLshort y )
{
    cf_window_pos( (float)(x), (float)(y), 0.0f, 1.0f );
}
static void cf_glWindowPos2sv( const GLshort * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2svARB( const GLshort * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos2svMESA( const GLshort * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), 0.0f, 1.0f );
}
static void cf_glWindowPos3d( GLdouble x, GLdouble y, GLdouble z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3dARB( GLdouble x, GLdouble y, GLdouble z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3dMESA( GLdouble x, GLdouble y, GLdouble z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3dv( const GLdouble * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3dvARB( const GLdouble * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3dvMESA( const GLdouble * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3f( GLfloat x, GLfloat y, GLfloat z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3fARB( GLfloat x, GLfloat y, GLfloat z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3fMESA( GLfloat x, GLfloat y, GLfloat z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3fv( const GLfloat * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3fvARB( const GLfloat * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3fvMESA( const GLfloat * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3i( GLint x, GLint y, GLint z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3iARB( GLint x, GLint y, GLint z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3iMESA( GLint x, GLint y, GLint z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3iv( const GLint * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3ivARB( const GLint * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3ivMESA( const GLint * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3s( GLshort x, GLshort y, GLshort z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3sARB( GLshort x, GLshort y, GLshort z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3sMESA( GLshort x, GLshort y, GLshort z )
{
    cf_window_pos( (float)(x), (float)(y), (float)(z), 1.0f );
}
static void cf_glWindowPos3sv( const GLshort * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3svARB( const GLshort * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glWindowPos3svMESA( const GLshort * v )
{
    cf_window_pos( (float)(v[0]), (float)(v[1]), (float)(v[2]), 1.0f );
}
static void cf_glLightf( GLenum light, GLenum pname, GLfloat param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_light( light, pname, v );
}
static void cf_glLighti( GLenum light, GLenum pname, GLint param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_light( light, pname, v );
}
static void cf_glLightfv( GLenum light, GLenum pname, const GLfloat * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = cf_param_count( pname );
    for (i = 0; i < n; i++) v[i] = params[i];
    cf_light( light, pname, v );
}
static void cf_glLightiv( GLenum light, GLenum pname, const GLint * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = cf_param_count( pname );
    for (i = 0; i < n; i++) v[i] = cf_param_is_color( pname ) ? (float)(params[i] / 2147483647.0) : (float)params[i];
    cf_light( light, pname, v );
}
static void cf_glMaterialf( GLenum face, GLenum pname, GLfloat param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_material( face, pname, v );
}
static void cf_glMateriali( GLenum face, GLenum pname, GLint param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_material( face, pname, v );
}
static void cf_glMaterialfv( GLenum face, GLenum pname, const GLfloat * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = cf_param_count( pname );
    for (i = 0; i < n; i++) v[i] = params[i];
    cf_material( face, pname, v );
}
static void cf_glMaterialiv( GLenum face, GLenum pname, const GLint * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = cf_param_count( pname );
    for (i = 0; i < n; i++) v[i] = cf_param_is_color( pname ) ? (float)(params[i] / 2147483647.0) : (float)params[i];
    cf_material( face, pname, v );
}
static void cf_glLightModelf( GLenum pname, GLfloat param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_light_model( pname, v );
}
static void cf_glLightModeli( GLenum pname, GLint param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_light_model( pname, v );
}
static void cf_glLightModelfv( GLenum pname, const GLfloat * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = cf_param_count( pname );
    for (i = 0; i < n; i++) v[i] = params[i];
    cf_light_model( pname, v );
}
static void cf_glLightModeliv( GLenum pname, const GLint * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = cf_param_count( pname );
    for (i = 0; i < n; i++) v[i] = cf_param_is_color( pname ) ? (float)(params[i] / 2147483647.0) : (float)params[i];
    cf_light_model( pname, v );
}
static void cf_glFogf( GLenum pname, GLfloat param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_fog( pname, v );
}
static void cf_glFogi( GLenum pname, GLint param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_fog( pname, v );
}
static void cf_glFogfv( GLenum pname, const GLfloat * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = cf_param_count( pname );
    for (i = 0; i < n; i++) v[i] = params[i];
    cf_fog( pname, v );
}
static void cf_glFogiv( GLenum pname, const GLint * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = cf_param_count( pname );
    for (i = 0; i < n; i++) v[i] = cf_param_is_color( pname ) ? (float)(params[i] / 2147483647.0) : (float)params[i];
    cf_fog( pname, v );
}
static void cf_glTexEnvf( GLenum target, GLenum pname, GLfloat param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_tex_env( target, pname, v );
}
static void cf_glTexEnvi( GLenum target, GLenum pname, GLint param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_tex_env( target, pname, v );
}
static void cf_glTexEnvfv( GLenum target, GLenum pname, const GLfloat * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = cf_param_count( pname );
    for (i = 0; i < n; i++) v[i] = params[i];
    cf_tex_env( target, pname, v );
}
static void cf_glTexEnviv( GLenum target, GLenum pname, const GLint * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = cf_param_count( pname );
    for (i = 0; i < n; i++) v[i] = cf_param_is_color( pname ) ? (float)(params[i] / 2147483647.0) : (float)params[i];
    cf_tex_env( target, pname, v );
}
static void cf_glTexGenf( GLenum coord, GLenum pname, GLfloat param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_tex_gen( coord, pname, v );
}
static void cf_glTexGeni( GLenum coord, GLenum pname, GLint param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_tex_gen( coord, pname, v );
}
static void cf_glTexGend( GLenum coord, GLenum pname, GLdouble param )
{
    float v[4] = { 0, 0, 0, 0 };
    v[0] = (float)param;
    cf_tex_gen( coord, pname, v );
}
static void cf_glTexGenfv( GLenum coord, GLenum pname, const GLfloat * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = pname == 0x2500 ? 1 : 4;
    for (i = 0; i < n; i++) v[i] = (float)params[i];
    cf_tex_gen( coord, pname, v );
}
static void cf_glTexGeniv( GLenum coord, GLenum pname, const GLint * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = pname == 0x2500 ? 1 : 4;
    for (i = 0; i < n; i++) v[i] = (float)params[i];
    cf_tex_gen( coord, pname, v );
}
static void cf_glTexGendv( GLenum coord, GLenum pname, const GLdouble * params )
{
    float v[4] = { 0, 0, 0, 0 };
    int i, n = pname == 0x2500 ? 1 : 4;
    for (i = 0; i < n; i++) v[i] = (float)params[i];
    cf_tex_gen( coord, pname, v );
}

#define CF_GENERATED_ENTRIES \
    CF(glColor3b), \
    CF(glColor3bv), \
    CF(glColor3d), \
    CF(glColor3dv), \
    CF(glColor3f), \
    CF(glColor3fv), \
    CF(glColor3hNV), \
    CF(glColor3hvNV), \
    CF(glColor3i), \
    CF(glColor3iv), \
    CF(glColor3s), \
    CF(glColor3sv), \
    CF(glColor3ub), \
    CF(glColor3ubv), \
    CF(glColor3ui), \
    CF(glColor3uiv), \
    CF(glColor3us), \
    CF(glColor3usv), \
    CF(glColor4b), \
    CF(glColor4bv), \
    CF(glColor4d), \
    CF(glColor4dv), \
    CF(glColor4f), \
    CF(glColor4fv), \
    CF(glColor4hNV), \
    CF(glColor4hvNV), \
    CF(glColor4i), \
    CF(glColor4iv), \
    CF(glColor4s), \
    CF(glColor4sv), \
    CF(glColor4ub), \
    CF(glColor4ubv), \
    CF(glColor4ui), \
    CF(glColor4uiv), \
    CF(glColor4us), \
    CF(glColor4usv), \
    CF(glColor4x), \
    CF(glFogCoordd), \
    CF(glFogCoorddEXT), \
    CF(glFogCoorddv), \
    CF(glFogCoorddvEXT), \
    CF(glFogCoordf), \
    CF(glFogCoordfEXT), \
    CF(glFogCoordfv), \
    CF(glFogCoordfvEXT), \
    CF(glFogCoordhNV), \
    CF(glFogCoordhvNV), \
    CF(glLoadMatrixd), \
    CF(glLoadMatrixf), \
    CF(glLoadMatrixx), \
    CF(glLoadTransposeMatrixd), \
    CF(glLoadTransposeMatrixdARB), \
    CF(glLoadTransposeMatrixf), \
    CF(glLoadTransposeMatrixfARB), \
    CF(glMultMatrixd), \
    CF(glMultMatrixf), \
    CF(glMultMatrixx), \
    CF(glMultTransposeMatrixd), \
    CF(glMultTransposeMatrixdARB), \
    CF(glMultTransposeMatrixf), \
    CF(glMultTransposeMatrixfARB), \
    CF(glMultiTexCoord1d), \
    CF(glMultiTexCoord1dARB), \
    CF(glMultiTexCoord1dv), \
    CF(glMultiTexCoord1dvARB), \
    CF(glMultiTexCoord1f), \
    CF(glMultiTexCoord1fARB), \
    CF(glMultiTexCoord1fv), \
    CF(glMultiTexCoord1fvARB), \
    CF(glMultiTexCoord1hNV), \
    CF(glMultiTexCoord1hvNV), \
    CF(glMultiTexCoord1i), \
    CF(glMultiTexCoord1iARB), \
    CF(glMultiTexCoord1iv), \
    CF(glMultiTexCoord1ivARB), \
    CF(glMultiTexCoord1s), \
    CF(glMultiTexCoord1sARB), \
    CF(glMultiTexCoord1sv), \
    CF(glMultiTexCoord1svARB), \
    CF(glMultiTexCoord2d), \
    CF(glMultiTexCoord2dARB), \
    CF(glMultiTexCoord2dv), \
    CF(glMultiTexCoord2dvARB), \
    CF(glMultiTexCoord2f), \
    CF(glMultiTexCoord2fARB), \
    CF(glMultiTexCoord2fv), \
    CF(glMultiTexCoord2fvARB), \
    CF(glMultiTexCoord2hNV), \
    CF(glMultiTexCoord2hvNV), \
    CF(glMultiTexCoord2i), \
    CF(glMultiTexCoord2iARB), \
    CF(glMultiTexCoord2iv), \
    CF(glMultiTexCoord2ivARB), \
    CF(glMultiTexCoord2s), \
    CF(glMultiTexCoord2sARB), \
    CF(glMultiTexCoord2sv), \
    CF(glMultiTexCoord2svARB), \
    CF(glMultiTexCoord3d), \
    CF(glMultiTexCoord3dARB), \
    CF(glMultiTexCoord3dv), \
    CF(glMultiTexCoord3dvARB), \
    CF(glMultiTexCoord3f), \
    CF(glMultiTexCoord3fARB), \
    CF(glMultiTexCoord3fv), \
    CF(glMultiTexCoord3fvARB), \
    CF(glMultiTexCoord3hNV), \
    CF(glMultiTexCoord3hvNV), \
    CF(glMultiTexCoord3i), \
    CF(glMultiTexCoord3iARB), \
    CF(glMultiTexCoord3iv), \
    CF(glMultiTexCoord3ivARB), \
    CF(glMultiTexCoord3s), \
    CF(glMultiTexCoord3sARB), \
    CF(glMultiTexCoord3sv), \
    CF(glMultiTexCoord3svARB), \
    CF(glMultiTexCoord4d), \
    CF(glMultiTexCoord4dARB), \
    CF(glMultiTexCoord4dv), \
    CF(glMultiTexCoord4dvARB), \
    CF(glMultiTexCoord4f), \
    CF(glMultiTexCoord4fARB), \
    CF(glMultiTexCoord4fv), \
    CF(glMultiTexCoord4fvARB), \
    CF(glMultiTexCoord4hNV), \
    CF(glMultiTexCoord4hvNV), \
    CF(glMultiTexCoord4i), \
    CF(glMultiTexCoord4iARB), \
    CF(glMultiTexCoord4iv), \
    CF(glMultiTexCoord4ivARB), \
    CF(glMultiTexCoord4s), \
    CF(glMultiTexCoord4sARB), \
    CF(glMultiTexCoord4sv), \
    CF(glMultiTexCoord4svARB), \
    CF(glMultiTexCoord4x), \
    CF(glNormal3b), \
    CF(glNormal3bv), \
    CF(glNormal3d), \
    CF(glNormal3dv), \
    CF(glNormal3f), \
    CF(glNormal3fv), \
    CF(glNormal3hNV), \
    CF(glNormal3hvNV), \
    CF(glNormal3i), \
    CF(glNormal3iv), \
    CF(glNormal3s), \
    CF(glNormal3sv), \
    CF(glNormal3x), \
    CF(glRasterPos2d), \
    CF(glRasterPos2dv), \
    CF(glRasterPos2f), \
    CF(glRasterPos2fv), \
    CF(glRasterPos2i), \
    CF(glRasterPos2iv), \
    CF(glRasterPos2s), \
    CF(glRasterPos2sv), \
    CF(glRasterPos3d), \
    CF(glRasterPos3dv), \
    CF(glRasterPos3f), \
    CF(glRasterPos3fv), \
    CF(glRasterPos3i), \
    CF(glRasterPos3iv), \
    CF(glRasterPos3s), \
    CF(glRasterPos3sv), \
    CF(glRasterPos4d), \
    CF(glRasterPos4dv), \
    CF(glRasterPos4f), \
    CF(glRasterPos4fv), \
    CF(glRasterPos4i), \
    CF(glRasterPos4iv), \
    CF(glRasterPos4s), \
    CF(glRasterPos4sv), \
    CF(glRectd), \
    CF(glRectdv), \
    CF(glRectf), \
    CF(glRectfv), \
    CF(glRecti), \
    CF(glRectiv), \
    CF(glRects), \
    CF(glRectsv), \
    CF(glRotated), \
    CF(glRotatef), \
    CF(glRotatex), \
    CF(glScaled), \
    CF(glScalef), \
    CF(glScalex), \
    CF(glSecondaryColor3b), \
    CF(glSecondaryColor3bEXT), \
    CF(glSecondaryColor3bv), \
    CF(glSecondaryColor3bvEXT), \
    CF(glSecondaryColor3d), \
    CF(glSecondaryColor3dEXT), \
    CF(glSecondaryColor3dv), \
    CF(glSecondaryColor3dvEXT), \
    CF(glSecondaryColor3f), \
    CF(glSecondaryColor3fEXT), \
    CF(glSecondaryColor3fv), \
    CF(glSecondaryColor3fvEXT), \
    CF(glSecondaryColor3hNV), \
    CF(glSecondaryColor3hvNV), \
    CF(glSecondaryColor3i), \
    CF(glSecondaryColor3iEXT), \
    CF(glSecondaryColor3iv), \
    CF(glSecondaryColor3ivEXT), \
    CF(glSecondaryColor3s), \
    CF(glSecondaryColor3sEXT), \
    CF(glSecondaryColor3sv), \
    CF(glSecondaryColor3svEXT), \
    CF(glSecondaryColor3ub), \
    CF(glSecondaryColor3ubEXT), \
    CF(glSecondaryColor3ubv), \
    CF(glSecondaryColor3ubvEXT), \
    CF(glSecondaryColor3ui), \
    CF(glSecondaryColor3uiEXT), \
    CF(glSecondaryColor3uiv), \
    CF(glSecondaryColor3uivEXT), \
    CF(glSecondaryColor3us), \
    CF(glSecondaryColor3usEXT), \
    CF(glSecondaryColor3usv), \
    CF(glSecondaryColor3usvEXT), \
    CF(glTexCoord1d), \
    CF(glTexCoord1dv), \
    CF(glTexCoord1f), \
    CF(glTexCoord1fv), \
    CF(glTexCoord1hNV), \
    CF(glTexCoord1hvNV), \
    CF(glTexCoord1i), \
    CF(glTexCoord1iv), \
    CF(glTexCoord1s), \
    CF(glTexCoord1sv), \
    CF(glTexCoord2d), \
    CF(glTexCoord2dv), \
    CF(glTexCoord2f), \
    CF(glTexCoord2fv), \
    CF(glTexCoord2hNV), \
    CF(glTexCoord2hvNV), \
    CF(glTexCoord2i), \
    CF(glTexCoord2iv), \
    CF(glTexCoord2s), \
    CF(glTexCoord2sv), \
    CF(glTexCoord3d), \
    CF(glTexCoord3dv), \
    CF(glTexCoord3f), \
    CF(glTexCoord3fv), \
    CF(glTexCoord3hNV), \
    CF(glTexCoord3hvNV), \
    CF(glTexCoord3i), \
    CF(glTexCoord3iv), \
    CF(glTexCoord3s), \
    CF(glTexCoord3sv), \
    CF(glTexCoord4d), \
    CF(glTexCoord4dv), \
    CF(glTexCoord4f), \
    CF(glTexCoord4fv), \
    CF(glTexCoord4hNV), \
    CF(glTexCoord4hvNV), \
    CF(glTexCoord4i), \
    CF(glTexCoord4iv), \
    CF(glTexCoord4s), \
    CF(glTexCoord4sv), \
    CF(glTranslated), \
    CF(glTranslatef), \
    CF(glTranslatex), \
    CF(glVertex2d), \
    CF(glVertex2dv), \
    CF(glVertex2f), \
    CF(glVertex2fv), \
    CF(glVertex2hNV), \
    CF(glVertex2hvNV), \
    CF(glVertex2i), \
    CF(glVertex2iv), \
    CF(glVertex2s), \
    CF(glVertex2sv), \
    CF(glVertex3d), \
    CF(glVertex3dv), \
    CF(glVertex3f), \
    CF(glVertex3fv), \
    CF(glVertex3hNV), \
    CF(glVertex3hvNV), \
    CF(glVertex3i), \
    CF(glVertex3iv), \
    CF(glVertex3s), \
    CF(glVertex3sv), \
    CF(glVertex4d), \
    CF(glVertex4dv), \
    CF(glVertex4f), \
    CF(glVertex4fv), \
    CF(glVertex4hNV), \
    CF(glVertex4hvNV), \
    CF(glVertex4i), \
    CF(glVertex4iv), \
    CF(glVertex4s), \
    CF(glVertex4sv), \
    CF(glVertexAttrib1d), \
    CF(glVertexAttrib1dARB), \
    CF(glVertexAttrib1dv), \
    CF(glVertexAttrib1dvARB), \
    CF(glVertexAttrib1f), \
    CF(glVertexAttrib1fARB), \
    CF(glVertexAttrib1fv), \
    CF(glVertexAttrib1fvARB), \
    CF(glVertexAttrib1s), \
    CF(glVertexAttrib1sARB), \
    CF(glVertexAttrib1sv), \
    CF(glVertexAttrib1svARB), \
    CF(glVertexAttrib2d), \
    CF(glVertexAttrib2dARB), \
    CF(glVertexAttrib2dv), \
    CF(glVertexAttrib2dvARB), \
    CF(glVertexAttrib2f), \
    CF(glVertexAttrib2fARB), \
    CF(glVertexAttrib2fv), \
    CF(glVertexAttrib2fvARB), \
    CF(glVertexAttrib2s), \
    CF(glVertexAttrib2sARB), \
    CF(glVertexAttrib2sv), \
    CF(glVertexAttrib2svARB), \
    CF(glVertexAttrib3d), \
    CF(glVertexAttrib3dARB), \
    CF(glVertexAttrib3dv), \
    CF(glVertexAttrib3dvARB), \
    CF(glVertexAttrib3f), \
    CF(glVertexAttrib3fARB), \
    CF(glVertexAttrib3fv), \
    CF(glVertexAttrib3fvARB), \
    CF(glVertexAttrib3s), \
    CF(glVertexAttrib3sARB), \
    CF(glVertexAttrib3sv), \
    CF(glVertexAttrib3svARB), \
    CF(glVertexAttrib4Nbv), \
    CF(glVertexAttrib4NbvARB), \
    CF(glVertexAttrib4Niv), \
    CF(glVertexAttrib4NivARB), \
    CF(glVertexAttrib4Nsv), \
    CF(glVertexAttrib4NsvARB), \
    CF(glVertexAttrib4Nub), \
    CF(glVertexAttrib4NubARB), \
    CF(glVertexAttrib4Nubv), \
    CF(glVertexAttrib4NubvARB), \
    CF(glVertexAttrib4Nuiv), \
    CF(glVertexAttrib4NuivARB), \
    CF(glVertexAttrib4Nusv), \
    CF(glVertexAttrib4NusvARB), \
    CF(glVertexAttrib4bv), \
    CF(glVertexAttrib4bvARB), \
    CF(glVertexAttrib4d), \
    CF(glVertexAttrib4dARB), \
    CF(glVertexAttrib4dv), \
    CF(glVertexAttrib4dvARB), \
    CF(glVertexAttrib4f), \
    CF(glVertexAttrib4fARB), \
    CF(glVertexAttrib4fv), \
    CF(glVertexAttrib4fvARB), \
    CF(glVertexAttrib4iv), \
    CF(glVertexAttrib4ivARB), \
    CF(glVertexAttrib4s), \
    CF(glVertexAttrib4sARB), \
    CF(glVertexAttrib4sv), \
    CF(glVertexAttrib4svARB), \
    CF(glVertexAttrib4ubv), \
    CF(glVertexAttrib4ubvARB), \
    CF(glVertexAttrib4uiv), \
    CF(glVertexAttrib4uivARB), \
    CF(glVertexAttrib4usv), \
    CF(glVertexAttrib4usvARB), \
    CF(glWindowPos2d), \
    CF(glWindowPos2dARB), \
    CF(glWindowPos2dMESA), \
    CF(glWindowPos2dv), \
    CF(glWindowPos2dvARB), \
    CF(glWindowPos2dvMESA), \
    CF(glWindowPos2f), \
    CF(glWindowPos2fARB), \
    CF(glWindowPos2fMESA), \
    CF(glWindowPos2fv), \
    CF(glWindowPos2fvARB), \
    CF(glWindowPos2fvMESA), \
    CF(glWindowPos2i), \
    CF(glWindowPos2iARB), \
    CF(glWindowPos2iMESA), \
    CF(glWindowPos2iv), \
    CF(glWindowPos2ivARB), \
    CF(glWindowPos2ivMESA), \
    CF(glWindowPos2s), \
    CF(glWindowPos2sARB), \
    CF(glWindowPos2sMESA), \
    CF(glWindowPos2sv), \
    CF(glWindowPos2svARB), \
    CF(glWindowPos2svMESA), \
    CF(glWindowPos3d), \
    CF(glWindowPos3dARB), \
    CF(glWindowPos3dMESA), \
    CF(glWindowPos3dv), \
    CF(glWindowPos3dvARB), \
    CF(glWindowPos3dvMESA), \
    CF(glWindowPos3f), \
    CF(glWindowPos3fARB), \
    CF(glWindowPos3fMESA), \
    CF(glWindowPos3fv), \
    CF(glWindowPos3fvARB), \
    CF(glWindowPos3fvMESA), \
    CF(glWindowPos3i), \
    CF(glWindowPos3iARB), \
    CF(glWindowPos3iMESA), \
    CF(glWindowPos3iv), \
    CF(glWindowPos3ivARB), \
    CF(glWindowPos3ivMESA), \
    CF(glWindowPos3s), \
    CF(glWindowPos3sARB), \
    CF(glWindowPos3sMESA), \
    CF(glWindowPos3sv), \
    CF(glWindowPos3svARB), \
    CF(glWindowPos3svMESA), \
    CF(glLightf), \
    CF(glLighti), \
    CF(glLightfv), \
    CF(glLightiv), \
    CF(glMaterialf), \
    CF(glMateriali), \
    CF(glMaterialfv), \
    CF(glMaterialiv), \
    CF(glLightModelf), \
    CF(glLightModeli), \
    CF(glLightModelfv), \
    CF(glLightModeliv), \
    CF(glFogf), \
    CF(glFogi), \
    CF(glFogfv), \
    CF(glFogiv), \
    CF(glTexEnvf), \
    CF(glTexEnvi), \
    CF(glTexEnvfv), \
    CF(glTexEnviv), \
    CF(glTexGenf), \
    CF(glTexGeni), \
    CF(glTexGend), \
    CF(glTexGenfv), \
    CF(glTexGeniv), \
    CF(glTexGendv),
