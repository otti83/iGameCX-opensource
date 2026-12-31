#ifndef __WINE_D3D9_FE9_PROXY_H
#define __WINE_D3D9_FE9_PROXY_H

#include <stdint.h>

#include "windef.h"
#include "d3d9.h"

HRESULT fe9_invoke( uint64_t obj, unsigned int op,
                    const uint64_t *args, unsigned int nargs,
                    const void *in, unsigned int in_size,
                    void *out, unsigned int out_size,
                    uint64_t *ret );

void fe9_unimplemented( const char *name );

void fe9_qi_refused( const char *what, const GUID *riid );

BOOL fe9_enter( void );
void fe9_leave( BOOL entered );

static inline void fe9_guard_end( BOOL *entered ) { fe9_leave( *entered ); }
#define FE9_GUARD BOOL fe9_guard __attribute__((cleanup(fe9_guard_end), unused)) = fe9_enter()

void fe9_release_native( uint64_t handle );

#define FE9_ARGS(...)   ((const uint64_t[]){ __VA_ARGS__ })
#define FE9_NARGS(...)  (sizeof((const uint64_t[]){ __VA_ARGS__ }) / sizeof(uint64_t))

#define FE9_SCALAR( obj, op, ... ) \
    fe9_invoke( (obj), (op), FE9_ARGS(__VA_ARGS__), FE9_NARGS(__VA_ARGS__), NULL, 0, NULL, 0, NULL )
#define FE9_SCALAR_RET( obj, op, ret, ... ) \
    fe9_invoke( (obj), (op), FE9_ARGS(__VA_ARGS__), FE9_NARGS(__VA_ARGS__), NULL, 0, NULL, 0, (ret) )
#define FE9_PUT( obj, op, in, ... ) \
    fe9_invoke( (obj), (op), FE9_ARGS(__VA_ARGS__), FE9_NARGS(__VA_ARGS__), (in), sizeof(*(in)), NULL, 0, NULL )
#define FE9_GET( obj, op, out, ... ) \
    fe9_invoke( (obj), (op), FE9_ARGS(__VA_ARGS__), FE9_NARGS(__VA_ARGS__), NULL, 0, (out), sizeof(*(out)), NULL )

#define FE9_SCALAR_RET0( obj, op, ret ) fe9_invoke( (obj), (op), NULL, 0, NULL, 0, NULL, 0, (ret) )
#define FE9_PUT0( obj, op, in )  fe9_invoke( (obj), (op), NULL, 0, (in), sizeof(*(in)), NULL, 0, NULL )
#define FE9_GET0( obj, op, out ) fe9_invoke( (obj), (op), NULL, 0, NULL, 0, (out), sizeof(*(out)), NULL )

struct fe9_device;

IDirect3DVertexBuffer9      *fe9_vertexbuffer_create( struct fe9_device *, uint64_t native, UINT size, DWORD fvf, DWORD usage, D3DPOOL pool );
IDirect3DIndexBuffer9       *fe9_indexbuffer_create( struct fe9_device *, uint64_t native, UINT size, D3DFORMAT format, DWORD usage, D3DPOOL pool );
IDirect3DTexture9           *fe9_texture_create( struct fe9_device *, uint64_t native,
                                                DWORD usage, D3DPOOL pool );
IDirect3DCubeTexture9       *fe9_cubetexture_create( struct fe9_device *, uint64_t native,
                                                    DWORD usage, D3DPOOL pool );
IDirect3DVolumeTexture9     *fe9_volumetexture_create( struct fe9_device *, uint64_t native,
                                                      DWORD usage, D3DPOOL pool );
IDirect3DSurface9           *fe9_surface_create( struct fe9_device *, uint64_t native );
struct fe9_chain_info
{
    D3DPRESENT_PARAMETERS pp;
    HWND                  window;
    UINT                  present_count;
    uint64_t              native;
    struct fe9_device    *device;
};
IDirect3DSwapChain9Ex       *fe9_chain_create( struct fe9_device *, uint64_t native, const void *vtbl );
struct fe9_chain_info       *fe9_chain_info( IDirect3DSwapChain9 * );
ULONG                        fe9_chain_addref( IDirect3DSwapChain9 * );
ULONG                        fe9_chain_release( IDirect3DSwapChain9 * );
HRESULT                      fe9_chain_back_buffer( IDirect3DSwapChain9 *, UINT index, IDirect3DSurface9 **out );
void                         fe9_chain_ended( struct fe9_device * );
void                         fe9_surface_set_container( IDirect3DSurface9 *, IUnknown * );
IDirect3DVertexDeclaration9 *fe9_vertexdecl_create( struct fe9_device *, uint64_t native, const void *data, UINT size );
DWORD                       *fe9_vertexdecl_fvf( IDirect3DVertexDeclaration9 * );
IDirect3DVertexShader9      *fe9_vertexshader_create( struct fe9_device *, uint64_t native, const void *data, UINT size );
IDirect3DPixelShader9       *fe9_pixelshader_create( struct fe9_device *, uint64_t native, const void *data, UINT size );
IDirect3DQuery9             *fe9_query_create( struct fe9_device *, uint64_t native, D3DQUERYTYPE type );

struct fe9_bindings
{
    IDirect3DVertexBuffer9      *stream[16];
    UINT                         stream_offset[16], stream_stride[16];
    IDirect3DIndexBuffer9       *indices;
    IDirect3DBaseTexture9       *texture[20];
    IDirect3DVertexDeclaration9 *decl;
    DWORD                        fvf;
    IDirect3DVertexShader9      *vs;
    IDirect3DPixelShader9       *ps;
};

struct fe9_block
{
    struct fe9_bindings b;
    uint32_t            streams, textures;
    BOOL                indices, decl, vs, ps;
};

IDirect3DStateBlock9        *fe9_stateblock_create( struct fe9_device *, uint64_t native, struct fe9_block * );
void fe9_block_capture( struct fe9_device *, struct fe9_block * );
void fe9_block_apply( struct fe9_device *, const struct fe9_block * );
void fe9_block_free( struct fe9_block * );

void fe9_rebind( void **slot, void *iface );
#define FE9_REBIND( slot, value ) fe9_rebind( (void **)&(slot), (value) )

uint64_t fe9_native_of_vertexbuffer( IDirect3DVertexBuffer9 * );
uint64_t fe9_native_of_indexbuffer( IDirect3DIndexBuffer9 * );
uint64_t fe9_native_of_basetexture( IDirect3DBaseTexture9 * );
uint64_t fe9_native_of_surface( IDirect3DSurface9 * );
uint64_t fe9_native_of_vertexdecl( IDirect3DVertexDeclaration9 * );
uint64_t fe9_native_of_vertexshader( IDirect3DVertexShader9 * );
uint64_t fe9_native_of_pixelshader( IDirect3DPixelShader9 * );

HRESULT vdecl_convert_fvf( DWORD fvf, D3DVERTEXELEMENT9 **elements );

IDirect3DDevice9 *fe9_device_iface( struct fe9_device * );

void fe9_texres_note_create( IDirect3DTexture9 *, UINT w, UINT h, UINT levels,
                             DWORD usage, D3DFORMAT fmt, D3DPOOL pool );
void fe9_texres_note_create_cube( IDirect3DCubeTexture9 *, UINT edge, UINT levels,
                                  DWORD usage, D3DFORMAT fmt, D3DPOOL pool );
void fe9_texres_wrote_surface_level( IDirect3DSurface9 * );
void fe9_texres_wrote_tex_level( IDirect3DTexture9 *, UINT level );
void fe9_texres_wrote_cube_level( IDirect3DCubeTexture9 *, UINT face, UINT level );
void fe9_texres_wrote_whole_texture( IDirect3DBaseTexture9 * );
void fe9_texres_setlod( int cube, DWORD lod, DWORD old );
void fe9_texres_check_draw( IDirect3DBaseTexture9 *const *bound, unsigned int n );
void fe9_texres_present( void );
int  fe9_texres_on( void );

BOOL igamecx_d9thin_try_create( UINT sdk_version, BOOL extended, IDirect3D9Ex **out );

BOOL igamecx_d9thin_backend_selected( void );

#endif
