#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "d3d9.h"

#include "wine/debug.h"
#include "wine/unixlib.h"
#include "fe9_unixlib.h"
#include "fe9_proxy.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d9);

struct fe9_common
{
    LONG               refcount;
    LONG               uses;
    void             (*destroy)( struct fe9_common *c );
    struct fe9_common *container;
    DWORD              priority;
    uint64_t           native;
    struct fe9_device *device;
    unsigned char     *shadow;
    uint32_t           shadow_bytes;
    uint32_t           lock_flags;
    uint32_t           lock_kind;
    uint32_t           lock_pitch;
    uint64_t           lock_obj;
    uint32_t           lock_slot;
    uint32_t           lock_offset;
    uint32_t           lock_count;
    struct fe9_range  *ranges;
    unsigned char     *before;
};

struct fe9_range
{
    struct fe9_range *next;
    unsigned char    *bits, *before;
    uint32_t          offset, bytes, slot;
    DWORD             flags;
};

static void fe9_common_init( struct fe9_common *c, struct fe9_device *device, uint64_t native,
                             void (*destroy)( struct fe9_common *c ) )
{
    c->refcount = 1;
    c->uses = 1;
    c->destroy = destroy;
    c->native = native;
    c->device = device;
    IDirect3DDevice9_AddRef( fe9_device_iface( device ) );
}

static void fe9_common_fini( struct fe9_common *c )
{
    if (c->shadow)
    {
        fe9_unimplemented( "resource released while still locked (native lock closed for you)" );
        while (c->ranges)
        {
            struct fe9_range *range = c->ranges;
            c->ranges = range->next;
            FE9_SCALAR( c->lock_obj, FE9_OP_UNLOCK, c->lock_kind, range->slot );
            free( range->before );
            free( range->bits );
            free( range );
        }
        FE9_SCALAR( c->lock_obj, FE9_OP_UNLOCK, c->lock_kind, c->lock_slot );
        free( c->before );
        free( c->shadow );
        c->before = c->shadow = NULL;
    }
    fe9_release_native( c->native );
}

static struct fe9_common *fe9_common_owner( struct fe9_common *c )
{
    return c->container ? c->container : c;
}

static void fe9_common_use( struct fe9_common *c )
{
    InterlockedIncrement( &fe9_common_owner( c )->uses );
}

static void fe9_common_unuse( struct fe9_common *c )
{
    c = fe9_common_owner( c );
    if (!InterlockedDecrement( &c->uses )) c->destroy( c );
}

static ULONG fe9_common_addref( struct fe9_common *c )
{
    ULONG refcount;

    c = fe9_common_owner( c );
    if ((refcount = InterlockedIncrement( &c->refcount )) == 1)
    {
        InterlockedIncrement( &c->uses );
        IDirect3DDevice9_AddRef( fe9_device_iface( c->device ) );
    }
    return refcount;
}

static ULONG fe9_common_release( struct fe9_common *c )
{
    struct fe9_device *device;
    LONG old;

    c = fe9_common_owner( c );
    do if (!(old = c->refcount)) return 0;
    while (InterlockedCompareExchange( &c->refcount, old - 1, old ) != old);
    if (old > 1) return old - 1;
    device = c->device;
    fe9_common_unuse( c );
    IDirect3DDevice9_Release( fe9_device_iface( device ) );
    return 0;
}

#define FE9_LOCK_CHUNK (1u << 20)

static HRESULT fe9_move_bytes( uint64_t native, uint32_t slot, unsigned char *shadow,
                               uint32_t bytes, BOOL to_guest )
{
    uint32_t off = 0;
    HRESULT hr = D3D_OK;

    while (off < bytes && SUCCEEDED(hr))
    {
        uint32_t n = bytes - off < FE9_LOCK_CHUNK ? bytes - off : FE9_LOCK_CHUNK;

        if (to_guest)
            hr = fe9_invoke( native, FE9_OP_FETCH, FE9_ARGS( off, n, slot ), 3, NULL, 0,
                             shadow + off, n, NULL );
        else
            hr = fe9_invoke( native, FE9_OP_STORE, FE9_ARGS( off, n, slot ), 3, shadow + off, n,
                             NULL, 0, NULL );
        off += n;
    }
    return hr;
}

static HRESULT fe9_store_changes( struct fe9_common *c, uint32_t slot, const unsigned char *bits, unsigned char *before, uint32_t bytes )
{
    unsigned char *now = NULL;
    uint32_t off, n, i;
    HRESULT hr = D3D_OK;

    for (off = 0; off < bytes && SUCCEEDED(hr); off += n)
    {
        n = min( bytes - off, FE9_LOCK_CHUNK );
        if (!memcmp( bits + off, before + off, n )) continue;
        if (!now && !(now = malloc( min( bytes, FE9_LOCK_CHUNK ) ))) return E_OUTOFMEMORY;
        hr = fe9_invoke( c->lock_obj, FE9_OP_FETCH, FE9_ARGS( off, n, slot ), 3, NULL, 0, now, n, NULL );
        if (FAILED(hr)) break;
        for (i = 0; i < n; i++) if (bits[off + i] != before[off + i]) now[i] = before[off + i] = bits[off + i];
        hr = fe9_invoke( c->lock_obj, FE9_OP_STORE, FE9_ARGS( off, n, slot ), 3, now, n, NULL, 0, NULL );
    }
    free( now );
    return hr;
}

static HRESULT fe9_store_ranges( struct fe9_common *c )
{
    struct fe9_range *range;
    HRESULT hr = D3D_OK;

    if (!(c->lock_flags & D3DLOCK_READONLY)) hr = fe9_store_changes( c, c->lock_slot, c->shadow, c->before, c->shadow_bytes );
    for (range = c->ranges; range && SUCCEEDED(hr); range = range->next)
        if (!(range->flags & D3DLOCK_READONLY)) hr = fe9_store_changes( c, range->slot, range->bits, range->before, range->bytes );
    return hr;
}

static HRESULT fe9_lock_again( struct fe9_common *c, UINT offset, UINT size, DWORD flags, void **bits )
{
    struct fe9_lock_info info = { 0 };
    struct fe9_range *range;
    HRESULT hr;

    flags &= ~D3DLOCK_DISCARD;
    if (offset >= c->lock_offset && offset - c->lock_offset <= c->shadow_bytes && size <= c->shadow_bytes - (offset - c->lock_offset))
    {
        if (!(flags & D3DLOCK_READONLY)) c->lock_flags &= ~D3DLOCK_READONLY;
        *bits = c->shadow + (offset - c->lock_offset);
        c->lock_count++;
        return D3D_OK;
    }
    for (range = c->ranges; range; range = range->next)
    {
        if (offset < range->offset || offset - range->offset > range->bytes || size > range->bytes - (offset - range->offset)) continue;
        if (!(flags & D3DLOCK_READONLY)) range->flags &= ~D3DLOCK_READONLY;
        *bits = range->bits + (offset - range->offset);
        c->lock_count++;
        return D3D_OK;
    }
    if (!c->before)
    {
        if (!(c->lock_flags & D3DLOCK_READONLY) &&
            FAILED(hr = fe9_move_bytes( c->lock_obj, c->lock_slot, c->shadow, c->shadow_bytes, FALSE ))) return hr;
        if (!(c->before = malloc( c->shadow_bytes ))) return E_OUTOFMEMORY;
        memcpy( c->before, c->shadow, c->shadow_bytes );
    }
    else if (FAILED(hr = fe9_store_ranges( c ))) return hr;

    if (!(range = calloc( 1, sizeof(*range) )) || !(range->bits = malloc( size )) || !(range->before = malloc( size )))
    {
        if (range) free( range->bits );
        free( range );
        return E_OUTOFMEMORY;
    }
    range->offset = offset;
    range->bytes = size;
    range->flags = flags;
    range->slot = c->ranges ? c->ranges->slot + 1 : 1;
    hr = fe9_invoke( c->lock_obj, FE9_OP_LOCK, FE9_ARGS( c->lock_kind, offset, size, flags, range->slot ), 5, NULL, 0,
                     &info, sizeof(info), NULL );
    if (SUCCEEDED(hr) && FAILED(hr = fe9_move_bytes( c->lock_obj, range->slot, range->bits, size, TRUE )))
        FE9_SCALAR( c->lock_obj, FE9_OP_UNLOCK, c->lock_kind, range->slot );
    if (FAILED(hr))
    {
        free( range->before );
        free( range->bits );
        free( range );
        return hr;
    }
    memcpy( range->before, range->bits, size );
    range->next = c->ranges;
    c->ranges = range;
    c->lock_count++;
    *bits = range->bits;
    return D3D_OK;
}

static HRESULT fe9_lock_begin( struct fe9_common *c, uint32_t kind, uint64_t obj, uint32_t slot,
                               UINT offset, UINT size, DWORD flags, const void *rect, UINT rect_size,
                               void **bits, INT *pitch, INT *slice )
{
    struct fe9_lock_info info;
    HRESULT hr;

    if (c->shadow)
    {
        if (kind == FE9_RES_VERTEX_BUFFER || kind == FE9_RES_INDEX_BUFFER)
            return fe9_lock_again( c, offset, size, flags, bits );
        return D3DERR_INVALIDCALL;
    }
    memset( &info, 0, sizeof(info) );
    hr = fe9_invoke( obj, FE9_OP_LOCK, FE9_ARGS( kind, offset, size, flags, slot ), 5,
                     rect, rect ? rect_size : 0, &info, sizeof(info), NULL );
    if (FAILED(hr)) return hr;
    if (!info.bytes)
    {
        FE9_SCALAR( obj, FE9_OP_UNLOCK, kind, slot );
        return D3DERR_INVALIDCALL;
    }
    if (!(c->shadow = calloc( 1, max( info.bytes, info.pitch * info.rows ))))
    {
        FE9_SCALAR( obj, FE9_OP_UNLOCK, kind, slot );
        return E_OUTOFMEMORY;
    }
    c->shadow_bytes = info.bytes;
    c->lock_flags   = flags;
    c->lock_kind    = kind;
    c->lock_pitch   = info.pitch;
    c->lock_obj     = obj;
    c->lock_slot    = slot;
    c->lock_offset  = offset;
    c->lock_count   = 1;

    if ((!(flags & D3DLOCK_DISCARD) || rect) && FAILED(hr = fe9_move_bytes( obj, slot, c->shadow, info.bytes, TRUE )))
    {
        free( c->shadow );
        c->shadow = NULL;
        FE9_SCALAR( obj, FE9_OP_UNLOCK, kind, slot );
        return hr;
    }

    *bits = c->shadow;
    if (pitch) *pitch = (INT)info.pitch;
    if (slice) *slice = (INT)info.slice;
    return D3D_OK;
}

static HRESULT fe9_lock_end( struct fe9_common *c )
{
    struct fe9_range *range;
    HRESULT hr = D3D_OK;

    if (!c->shadow) return D3DERR_INVALIDCALL;
    if (--c->lock_count) return D3D_OK;
    if (c->before) hr = fe9_store_ranges( c );
    else if (!(c->lock_flags & D3DLOCK_READONLY))
        hr = fe9_move_bytes( c->lock_obj, c->lock_slot, c->shadow, c->shadow_bytes, FALSE );
    while ((range = c->ranges))
    {
        c->ranges = range->next;
        FE9_SCALAR( c->lock_obj, FE9_OP_UNLOCK, c->lock_kind, range->slot );
        free( range->before );
        free( range->bits );
        free( range );
    }
    free( c->before );
    c->before = NULL;
    free( c->shadow );
    c->shadow = NULL;
    c->shadow_bytes = 0;
    {
        HRESULT hr2 = FE9_SCALAR( c->lock_obj, FE9_OP_UNLOCK, c->lock_kind, c->lock_slot );
        if (SUCCEEDED(hr)) hr = hr2;
    }
    return hr;
}

static DWORD fe9_set_priority( struct fe9_common *c, DWORD priority )
{
    return InterlockedExchange( (LONG *)&c->priority, priority );
}

struct fe9_privdata { GUID guid; void *data; DWORD size; DWORD flags; struct fe9_privdata *next; };

static HRESULT fe9_priv_set( struct fe9_privdata **head, REFGUID guid, const void *data,
                             DWORD size, DWORD flags )
{
    BOOL object = (flags & D3DSPD_IUNKNOWN) != 0;
    struct fe9_privdata *p;
    void *copy;

    if (object) size = sizeof(IUnknown *);
    if (!(copy = malloc( size ? size : 1 ))) return E_OUTOFMEMORY;
    if (!object) memcpy( copy, data, size );
    else if ((*(IUnknown **)copy = (IUnknown *)data)) IUnknown_AddRef( (IUnknown *)data );

    for (p = *head; p; p = p->next) if (IsEqualGUID( &p->guid, guid )) break;
    if (!p)
    {
        if (!(p = calloc( 1, sizeof(*p) )))
        {
            if (object && data) IUnknown_Release( (IUnknown *)data );
            free( copy );
            return E_OUTOFMEMORY;
        }
        p->guid = *guid;
        p->next = *head;
        *head = p;
    }
    else
    {
        if ((p->flags & D3DSPD_IUNKNOWN) && *(IUnknown **)p->data) IUnknown_Release( *(IUnknown **)p->data );
        free( p->data );
    }
    p->data = copy;
    p->size = size;
    p->flags = flags;
    return D3D_OK;
}

static HRESULT fe9_priv_get( struct fe9_privdata *head, REFGUID guid, void *data, DWORD *size )
{
    struct fe9_privdata *p;

    if (!size) return D3DERR_INVALIDCALL;
    for (p = head; p; p = p->next) if (IsEqualGUID( &p->guid, guid )) break;
    if (!p) return D3DERR_NOTFOUND;
    if (!data) { *size = p->size; return D3D_OK; }
    if (*size < p->size) { *size = p->size; return D3DERR_MOREDATA; }
    if (p->flags & D3DSPD_IUNKNOWN)
    {
        IUnknown *unk = *(IUnknown **)p->data;
        if (unk) IUnknown_AddRef( unk );
        *(IUnknown **)data = unk;
    }
    else memcpy( data, p->data, p->size );
    *size = p->size;
    return D3D_OK;
}

static HRESULT fe9_priv_free( struct fe9_privdata **head, REFGUID guid )
{
    struct fe9_privdata **pp;

    for (pp = head; *pp; pp = &(*pp)->next)
    {
        if (!IsEqualGUID( &(*pp)->guid, guid )) continue;
        {
            struct fe9_privdata *dead = *pp;
            *pp = dead->next;
            if ((dead->flags & D3DSPD_IUNKNOWN) && *(IUnknown **)dead->data)
                IUnknown_Release( *(IUnknown **)dead->data );
            free( dead->data );
            free( dead );
        }
        return D3D_OK;
    }
    return D3DERR_NOTFOUND;
}

static void fe9_priv_clear( struct fe9_privdata **head )
{
    while (*head)
    {
        struct fe9_privdata *dead = *head;
        *head = dead->next;
        if ((dead->flags & D3DSPD_IUNKNOWN) && *(IUnknown **)dead->data)
            IUnknown_Release( *(IUnknown **)dead->data );
        free( dead->data );
        free( dead );
    }
}

struct fe9_vertexbuffer
{
    IDirect3DVertexBuffer9 iface;
    struct fe9_common      c;
    struct fe9_privdata   *priv;
    UINT                   size;
    DWORD                  fvf, usage;
    D3DPOOL                pool;
};

struct fe9_indexbuffer
{
    IDirect3DIndexBuffer9 iface;
    struct fe9_common     c;
    struct fe9_privdata  *priv;
    UINT                  size;
    D3DFORMAT             format;
    DWORD                 usage;
    D3DPOOL               pool;
};

struct fe9_texture
{
    IDirect3DTexture9    iface;
    struct fe9_common    c;
    struct fe9_privdata *priv;
    DWORD                lod;
    DWORD                create_usage;
    D3DPOOL              create_pool;
    IDirect3DSurface9   *levels[16];
    int                  locked_level;
    uint32_t             res_written;
    uint32_t             res_bad_draws;
    unsigned char        res_named;
    unsigned char        res_partial_named;
    unsigned char        res_empty_named;
    unsigned char        res_hist_done;
    UINT                 res_w, res_h, res_levels;
    DWORD                res_usage;
    D3DFORMAT            res_fmt;
    D3DPOOL              res_pool;
};

struct fe9_cubetexture
{
    IDirect3DCubeTexture9 iface;
    struct fe9_common     c;
    struct fe9_privdata  *priv;
    DWORD                 lod;
    IDirect3DSurface9    *levels[6][16];
    uint32_t              res_written[6];
    uint32_t              res_bad_draws;
    DWORD                 create_usage;
    D3DPOOL               create_pool;
    unsigned char         res_named;
    UINT                  res_edge, res_levels;
    DWORD                 res_usage;
    D3DFORMAT             res_fmt;
    D3DPOOL               res_pool;
};

struct fe9_surface
{
    IDirect3DSurface9    iface;
    struct fe9_common    c;
    struct fe9_privdata *priv;
    IUnknown            *container;
    uint64_t             tex_native;
    uint32_t             tex_slot;
    uint32_t             tex_kind;
    HDC                  dc;
    HBITMAP              bitmap;
    void                *dib;
};

struct fe9_volume
{
    IDirect3DVolume9     iface;
    struct fe9_common    c;
    struct fe9_privdata *priv;
    IDirect3DVolumeTexture9 *texture;
    UINT                 level;
};

struct fe9_volumetexture
{
    IDirect3DVolumeTexture9 iface;
    struct fe9_common    c;
    struct fe9_privdata *priv;
    DWORD                lod;
    struct fe9_volume   *levels[16];
    DWORD                create_usage;
    D3DPOOL              create_pool;
};

struct fe9_vertexdecl { IDirect3DVertexDeclaration9 iface; struct fe9_common c; void *data; UINT size; DWORD fvf; };
struct fe9_vshader    { IDirect3DVertexShader9      iface; struct fe9_common c; void *data; UINT size; };
struct fe9_pshader    { IDirect3DPixelShader9       iface; struct fe9_common c; void *data; UINT size; };
struct fe9_query      { IDirect3DQuery9             iface; struct fe9_common c; void *data; D3DQUERYTYPE type; };
struct fe9_stateblock { IDirect3DStateBlock9        iface; struct fe9_common c; void *data; };

#define FE9_COMMON_OFFSET offsetof( struct fe9_texture, c )
C_ASSERT( offsetof( struct fe9_vertexbuffer, c ) == FE9_COMMON_OFFSET );
C_ASSERT( offsetof( struct fe9_indexbuffer, c ) == FE9_COMMON_OFFSET );
C_ASSERT( offsetof( struct fe9_cubetexture, c ) == FE9_COMMON_OFFSET );
C_ASSERT( offsetof( struct fe9_volumetexture, c ) == FE9_COMMON_OFFSET );
C_ASSERT( offsetof( struct fe9_surface, c ) == FE9_COMMON_OFFSET );
C_ASSERT( offsetof( struct fe9_vertexdecl, c ) == FE9_COMMON_OFFSET );
C_ASSERT( offsetof( struct fe9_vshader, c ) == FE9_COMMON_OFFSET );
C_ASSERT( offsetof( struct fe9_pshader, c ) == FE9_COMMON_OFFSET );

void fe9_rebind( void **slot, void *iface )
{
    void *old = *slot;

    if (old == iface) return;
    if (iface) fe9_common_use( (struct fe9_common *)((char *)iface + FE9_COMMON_OFFSET) );
    *slot = iface;
    if (old) fe9_common_unuse( (struct fe9_common *)((char *)old + FE9_COMMON_OFFSET) );
}

static struct fe9_vertexbuffer *vb_from( IDirect3DVertexBuffer9 *iface )
{
    return CONTAINING_RECORD( iface, struct fe9_vertexbuffer, iface );
}

static HRESULT WINAPI vb_QueryInterface( IDirect3DVertexBuffer9 *iface, REFIID riid, void **out )
{
    if (IsEqualGUID( riid, &IID_IDirect3DVertexBuffer9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DResource9 ) || IsEqualGUID( riid, &IID_IUnknown ))
    {
        IDirect3DVertexBuffer9_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3DVertexBuffer9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI vb_AddRef( IDirect3DVertexBuffer9 *iface )
{
    return fe9_common_addref( &vb_from( iface )->c );
}

static ULONG WINAPI vb_Release( IDirect3DVertexBuffer9 *iface )
{
    return fe9_common_release( &vb_from( iface )->c );
}

static void vb_destroy( struct fe9_common *c )
{
    struct fe9_vertexbuffer *b = CONTAINING_RECORD( c, struct fe9_vertexbuffer, c );

    fe9_common_fini( c );
    fe9_priv_clear( &b->priv );
    free( b );
}

static HRESULT WINAPI vb_GetDevice( IDirect3DVertexBuffer9 *iface, IDirect3DDevice9 **device )
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = fe9_device_iface( vb_from( iface )->c.device );
    IDirect3DDevice9_AddRef( *device );
    return D3D_OK;
}

static HRESULT WINAPI vb_SetPrivateData( IDirect3DVertexBuffer9 *iface, REFGUID g, const void *d,
                                         DWORD s, DWORD f )
{ FE9_GUARD; return fe9_priv_set( &vb_from( iface )->priv, g, d, s, f ); }
static HRESULT WINAPI vb_GetPrivateData( IDirect3DVertexBuffer9 *iface, REFGUID g, void *d, DWORD *s )
{ FE9_GUARD; return fe9_priv_get( vb_from( iface )->priv, g, d, s ); }
static HRESULT WINAPI vb_FreePrivateData( IDirect3DVertexBuffer9 *iface, REFGUID g )
{ FE9_GUARD; return fe9_priv_free( &vb_from( iface )->priv, g ); }
static DWORD WINAPI vb_SetPriority( IDirect3DVertexBuffer9 *iface, DWORD p )
{ return fe9_set_priority( &vb_from( iface )->c, p ); }
static DWORD WINAPI vb_GetPriority( IDirect3DVertexBuffer9 *iface ) { return vb_from( iface )->c.priority; }
static void WINAPI vb_PreLoad( IDirect3DVertexBuffer9 *iface ) { (void)iface; }
static D3DRESOURCETYPE WINAPI vb_GetType( IDirect3DVertexBuffer9 *iface ) { (void)iface; return D3DRTYPE_VERTEXBUFFER; }

static HRESULT WINAPI vb_Lock( IDirect3DVertexBuffer9 *iface, UINT offset, UINT size,
                               void **data, DWORD flags )
{
    FE9_GUARD;
    struct fe9_vertexbuffer *b = vb_from( iface );

    if (!data) return D3DERR_INVALIDCALL;
    *data = NULL;
    if (!size) { offset = 0; size = b->size; }
    if (offset > b->size || size > b->size - offset) return D3DERR_INVALIDCALL;
    return fe9_lock_begin( &b->c, FE9_RES_VERTEX_BUFFER, b->c.native, 0, offset, size, flags,
                           NULL, 0, data, NULL, NULL );
}

static HRESULT WINAPI vb_Unlock( IDirect3DVertexBuffer9 *iface )
{
    FE9_GUARD;
    struct fe9_common *c = &vb_from( iface )->c;
    return c->shadow ? fe9_lock_end( c ) : D3D_OK;
}

static HRESULT WINAPI vb_GetDesc( IDirect3DVertexBuffer9 *iface, D3DVERTEXBUFFER_DESC *desc )
{
    FE9_GUARD;
    struct fe9_vertexbuffer *b = vb_from( iface );

    if (!desc) return D3DERR_INVALIDCALL;
    desc->Format = D3DFMT_VERTEXDATA;
    desc->Type   = D3DRTYPE_VERTEXBUFFER;
    desc->Usage  = b->usage;
    desc->Pool   = b->pool;
    desc->Size   = b->size;
    desc->FVF    = b->fvf;
    return D3D_OK;
}

static const IDirect3DVertexBuffer9Vtbl fe9_vb_vtbl =
{
    vb_QueryInterface, vb_AddRef, vb_Release,
    vb_GetDevice, vb_SetPrivateData, vb_GetPrivateData, vb_FreePrivateData,
    vb_SetPriority, vb_GetPriority, vb_PreLoad, vb_GetType,
    vb_Lock, vb_Unlock, vb_GetDesc,
};

IDirect3DVertexBuffer9 *fe9_vertexbuffer_create( struct fe9_device *device, uint64_t native,
                                                 UINT size, DWORD fvf, DWORD usage, D3DPOOL pool )
{
    struct fe9_vertexbuffer *b = calloc( 1, sizeof(*b) );

    if (!b) return NULL;
    b->iface.lpVtbl = &fe9_vb_vtbl;
    b->size = size; b->fvf = fvf; b->usage = usage; b->pool = pool;
    fe9_common_init( &b->c, device, native, vb_destroy );
    return &b->iface;
}

uint64_t fe9_native_of_vertexbuffer( IDirect3DVertexBuffer9 *iface )
{
    if (!iface) return 0;
    if (iface->lpVtbl != &fe9_vb_vtbl)
    {
        fe9_unimplemented( "a foreign IDirect3DVertexBuffer9 was passed to this device" );
        return 0;
    }
    return vb_from( iface )->c.native;
}

static struct fe9_indexbuffer *ib_from( IDirect3DIndexBuffer9 *iface )
{
    return CONTAINING_RECORD( iface, struct fe9_indexbuffer, iface );
}

static HRESULT WINAPI ib_QueryInterface( IDirect3DIndexBuffer9 *iface, REFIID riid, void **out )
{
    if (IsEqualGUID( riid, &IID_IDirect3DIndexBuffer9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DResource9 ) || IsEqualGUID( riid, &IID_IUnknown ))
    {
        IDirect3DIndexBuffer9_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3DIndexBuffer9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI ib_AddRef( IDirect3DIndexBuffer9 *iface )
{
    return fe9_common_addref( &ib_from( iface )->c );
}

static ULONG WINAPI ib_Release( IDirect3DIndexBuffer9 *iface )
{
    return fe9_common_release( &ib_from( iface )->c );
}

static void ib_destroy( struct fe9_common *c )
{
    struct fe9_indexbuffer *b = CONTAINING_RECORD( c, struct fe9_indexbuffer, c );

    fe9_common_fini( c );
    fe9_priv_clear( &b->priv );
    free( b );
}

static HRESULT WINAPI ib_GetDevice( IDirect3DIndexBuffer9 *iface, IDirect3DDevice9 **device )
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = fe9_device_iface( ib_from( iface )->c.device );
    IDirect3DDevice9_AddRef( *device );
    return D3D_OK;
}

static HRESULT WINAPI ib_SetPrivateData( IDirect3DIndexBuffer9 *iface, REFGUID g, const void *d,
                                         DWORD s, DWORD f )
{ FE9_GUARD; return fe9_priv_set( &ib_from( iface )->priv, g, d, s, f ); }
static HRESULT WINAPI ib_GetPrivateData( IDirect3DIndexBuffer9 *iface, REFGUID g, void *d, DWORD *s )
{ FE9_GUARD; return fe9_priv_get( ib_from( iface )->priv, g, d, s ); }
static HRESULT WINAPI ib_FreePrivateData( IDirect3DIndexBuffer9 *iface, REFGUID g )
{ FE9_GUARD; return fe9_priv_free( &ib_from( iface )->priv, g ); }
static DWORD WINAPI ib_SetPriority( IDirect3DIndexBuffer9 *iface, DWORD p )
{ return fe9_set_priority( &ib_from( iface )->c, p ); }
static DWORD WINAPI ib_GetPriority( IDirect3DIndexBuffer9 *iface ) { return ib_from( iface )->c.priority; }
static void WINAPI ib_PreLoad( IDirect3DIndexBuffer9 *iface ) { (void)iface; }
static D3DRESOURCETYPE WINAPI ib_GetType( IDirect3DIndexBuffer9 *iface ) { (void)iface; return D3DRTYPE_INDEXBUFFER; }

static HRESULT WINAPI ib_Lock( IDirect3DIndexBuffer9 *iface, UINT offset, UINT size,
                               void **data, DWORD flags )
{
    FE9_GUARD;
    struct fe9_indexbuffer *b = ib_from( iface );

    if (!data) return D3DERR_INVALIDCALL;
    *data = NULL;
    if (!size) { offset = 0; size = b->size; }
    if (offset > b->size || size > b->size - offset) return D3DERR_INVALIDCALL;
    return fe9_lock_begin( &b->c, FE9_RES_INDEX_BUFFER, b->c.native, 0, offset, size, flags,
                           NULL, 0, data, NULL, NULL );
}

static HRESULT WINAPI ib_Unlock( IDirect3DIndexBuffer9 *iface )
{
    FE9_GUARD;
    struct fe9_common *c = &ib_from( iface )->c;
    return c->shadow ? fe9_lock_end( c ) : D3D_OK;
}

static HRESULT WINAPI ib_GetDesc( IDirect3DIndexBuffer9 *iface, D3DINDEXBUFFER_DESC *desc )
{
    FE9_GUARD;
    struct fe9_indexbuffer *b = ib_from( iface );

    if (!desc) return D3DERR_INVALIDCALL;
    desc->Format = b->format;
    desc->Type   = D3DRTYPE_INDEXBUFFER;
    desc->Usage  = b->usage;
    desc->Pool   = b->pool;
    desc->Size   = b->size;
    return D3D_OK;
}

static const IDirect3DIndexBuffer9Vtbl fe9_ib_vtbl =
{
    ib_QueryInterface, ib_AddRef, ib_Release,
    ib_GetDevice, ib_SetPrivateData, ib_GetPrivateData, ib_FreePrivateData,
    ib_SetPriority, ib_GetPriority, ib_PreLoad, ib_GetType,
    ib_Lock, ib_Unlock, ib_GetDesc,
};

IDirect3DIndexBuffer9 *fe9_indexbuffer_create( struct fe9_device *device, uint64_t native,
                                               UINT size, D3DFORMAT format, DWORD usage, D3DPOOL pool )
{
    struct fe9_indexbuffer *b = calloc( 1, sizeof(*b) );

    if (!b) return NULL;
    b->iface.lpVtbl = &fe9_ib_vtbl;
    b->size = size; b->format = format; b->usage = usage; b->pool = pool;
    fe9_common_init( &b->c, device, native, ib_destroy );
    return &b->iface;
}

uint64_t fe9_native_of_indexbuffer( IDirect3DIndexBuffer9 *iface )
{
    if (!iface) return 0;
    if (iface->lpVtbl != &fe9_ib_vtbl)
    {
        fe9_unimplemented( "a foreign IDirect3DIndexBuffer9 was passed to this device" );
        return 0;
    }
    return ib_from( iface )->c.native;
}

static struct fe9_surface *surf_from( IDirect3DSurface9 *iface )
{
    return CONTAINING_RECORD( iface, struct fe9_surface, iface );
}

static const IDirect3DSurface9Vtbl fe9_surf_vtbl;

static HRESULT WINAPI surf_QueryInterface( IDirect3DSurface9 *iface, REFIID riid, void **out )
{
    if (IsEqualGUID( riid, &IID_IDirect3DSurface9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DResource9 ) || IsEqualGUID( riid, &IID_IUnknown ))
    {
        IDirect3DSurface9_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3DSurface9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI surf_AddRef( IDirect3DSurface9 *iface )
{
    return fe9_common_addref( &surf_from( iface )->c );
}

static ULONG WINAPI surf_Release( IDirect3DSurface9 *iface )
{
    return fe9_common_release( &surf_from( iface )->c );
}

static void surf_destroy( struct fe9_common *c )
{
    struct fe9_surface *s = CONTAINING_RECORD( c, struct fe9_surface, c );

    if (s->dc)
    {
        fe9_unimplemented( "surface released while its DC was still in use (the DC is deleted)" );
        DeleteDC( s->dc );
        DeleteObject( s->bitmap );
    }
    fe9_common_fini( c );
    fe9_priv_clear( &s->priv );
    free( s );
}

static HRESULT WINAPI surf_GetDevice( IDirect3DSurface9 *iface, IDirect3DDevice9 **device )
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = fe9_device_iface( surf_from( iface )->c.device );
    IDirect3DDevice9_AddRef( *device );
    return D3D_OK;
}

static HRESULT WINAPI surf_SetPrivateData( IDirect3DSurface9 *iface, REFGUID g, const void *d,
                                           DWORD s, DWORD f )
{ FE9_GUARD; return fe9_priv_set( &surf_from( iface )->priv, g, d, s, f ); }
static HRESULT WINAPI surf_GetPrivateData( IDirect3DSurface9 *iface, REFGUID g, void *d, DWORD *s )
{ FE9_GUARD; return fe9_priv_get( surf_from( iface )->priv, g, d, s ); }
static HRESULT WINAPI surf_FreePrivateData( IDirect3DSurface9 *iface, REFGUID g )
{ FE9_GUARD; return fe9_priv_free( &surf_from( iface )->priv, g ); }
static DWORD WINAPI surf_SetPriority( IDirect3DSurface9 *iface, DWORD p )
{ return fe9_set_priority( &surf_from( iface )->c, p ); }
static DWORD WINAPI surf_GetPriority( IDirect3DSurface9 *iface ) { return surf_from( iface )->c.priority; }
static void WINAPI surf_PreLoad( IDirect3DSurface9 *iface ) { (void)iface; }
static D3DRESOURCETYPE WINAPI surf_GetType( IDirect3DSurface9 *iface ) { (void)iface; return D3DRTYPE_SURFACE; }

static HRESULT WINAPI surf_GetContainer( IDirect3DSurface9 *iface, REFIID riid, void **out )
{
    FE9_GUARD;
    struct fe9_surface *s = surf_from( iface );

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    return IUnknown_QueryInterface( s->container ? s->container : (IUnknown *)fe9_device_iface( s->c.device ), riid, out );
}

static HRESULT WINAPI surf_GetDesc( IDirect3DSurface9 *iface, D3DSURFACE_DESC *desc )
{
    FE9_GUARD;
    struct fe9_surface_desc w;
    HRESULT hr;

    if (!desc) return D3DERR_INVALIDCALL;
    hr = FE9_GET0( surf_from( iface )->c.native, FE9_OP_SURF_GET_DESC, &w );
    if (FAILED(hr)) return hr;
    desc->Format              = (D3DFORMAT)w.format;
    desc->Type                = (D3DRESOURCETYPE)w.type;
    desc->Usage               = w.usage;
    desc->Pool                = (D3DPOOL)w.pool;
    desc->MultiSampleType     = (D3DMULTISAMPLE_TYPE)w.multisample_type;
    desc->MultiSampleQuality  = w.multisample_quality;
    desc->Width               = w.width;
    desc->Height              = w.height;
    return D3D_OK;
}

static HRESULT WINAPI surf_LockRect( IDirect3DSurface9 *iface, D3DLOCKED_RECT *locked,
                                     const RECT *rect, DWORD flags )
{
    FE9_GUARD;
    struct fe9_surface *s = surf_from( iface );
    void *bits = NULL;
    INT pitch = 0;
    HRESULT hr;

    if (!locked) return D3DERR_INVALIDCALL;
    locked->pBits = NULL;
    locked->Pitch = 0;
    hr = s->tex_native
       ? fe9_lock_begin( &s->c, s->tex_kind, s->tex_native, s->tex_slot, 0, 0, flags,
                         rect, sizeof(*rect), &bits, &pitch, NULL )
       : fe9_lock_begin( &s->c, FE9_RES_SURFACE, s->c.native, 0, 0, 0, flags,
                         rect, sizeof(*rect), &bits, &pitch, NULL );
    if (FAILED(hr)) return hr;
    locked->pBits = bits;
    locked->Pitch = pitch;
    return D3D_OK;
}

static HRESULT WINAPI surf_UnlockRect( IDirect3DSurface9 *iface )
{
    FE9_GUARD;
    const DWORD flags = surf_from( iface )->c.lock_flags;
    HRESULT hr = fe9_lock_end( &surf_from( iface )->c );

    if (SUCCEEDED(hr) && !(flags & D3DLOCK_READONLY) && fe9_texres_on())
        fe9_texres_wrote_surface_level( iface );
    return hr;
}

static HRESULT WINAPI surf_GetDC( IDirect3DSurface9 *iface, HDC *dc )
{
    FE9_GUARD;
    struct { BITMAPINFOHEADER h; DWORD mask[3]; } info = { { sizeof(info.h) } };
    struct fe9_surface *s = surf_from( iface );
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT lock;
    UINT row, bytes, y;
    HRESULT hr;

    if (!dc) return D3DERR_INVALIDCALL;
    if (s->dc) return D3DERR_INVALIDCALL;
    if (FAILED(hr = surf_GetDesc( iface, &desc ))) return hr;
    info.h.biWidth = desc.Width;
    info.h.biHeight = -(LONG)desc.Height;
    info.h.biPlanes = 1;
    info.h.biCompression = BI_BITFIELDS;
    switch (desc.Format)
    {
    case D3DFMT_R8G8B8:
        info.h.biBitCount = 24;
        info.h.biCompression = BI_RGB;
        break;
    case D3DFMT_X8R8G8B8:
    case D3DFMT_A8R8G8B8:
        info.h.biBitCount = 32;
        info.h.biCompression = BI_RGB;
        break;
    case D3DFMT_R5G6B5:
        info.h.biBitCount = 16;
        info.mask[0] = 0xf800; info.mask[1] = 0x07e0; info.mask[2] = 0x001f;
        break;
    case D3DFMT_X1R5G5B5:
    case D3DFMT_A1R5G5B5:
        info.h.biBitCount = 16;
        info.mask[0] = 0x7c00; info.mask[1] = 0x03e0; info.mask[2] = 0x001f;
        break;
    default:
        return D3DERR_INVALIDCALL;
    }
    if (FAILED(hr = surf_LockRect( iface, &lock, NULL, 0 ))) return hr;
    bytes = desc.Width * info.h.biBitCount / 8;
    row = (bytes + 3) & ~3u;
    if ((s->dc = CreateCompatibleDC( NULL )) &&
        !(s->bitmap = CreateDIBSection( s->dc, (BITMAPINFO *)&info, DIB_RGB_COLORS, &s->dib, NULL, 0 )))
    {
        DeleteDC( s->dc );
        s->dc = NULL;
    }
    if (!s->dc)
    {
        surf_UnlockRect( iface );
        return E_OUTOFMEMORY;
    }
    for (y = 0; y < desc.Height; y++)
        memcpy( (char *)s->dib + y * row, (char *)lock.pBits + y * lock.Pitch, bytes );
    SelectObject( s->dc, s->bitmap );
    *dc = s->dc;
    return D3D_OK;
}

static HRESULT WINAPI surf_ReleaseDC( IDirect3DSurface9 *iface, HDC dc )
{
    FE9_GUARD;
    struct fe9_surface *s = surf_from( iface );
    BITMAP bitmap;
    LONG y;

    if (!s->dc || s->dc != dc) return D3DERR_INVALIDCALL;
    GdiFlush();
    if (GetObjectW( s->bitmap, sizeof(bitmap), &bitmap ))
    {
        for (y = 0; y < bitmap.bmHeight; y++)
            memcpy( s->c.shadow + y * s->c.lock_pitch, (char *)s->dib + y * bitmap.bmWidthBytes,
                    bitmap.bmWidth * bitmap.bmBitsPixel / 8 );
    }
    DeleteDC( s->dc );
    DeleteObject( s->bitmap );
    s->dc = NULL;
    s->bitmap = NULL;
    s->dib = NULL;
    return surf_UnlockRect( iface );
}

static const IDirect3DSurface9Vtbl fe9_surf_vtbl =
{
    surf_QueryInterface, surf_AddRef, surf_Release,
    surf_GetDevice, surf_SetPrivateData, surf_GetPrivateData, surf_FreePrivateData,
    surf_SetPriority, surf_GetPriority, surf_PreLoad, surf_GetType,
    surf_GetContainer, surf_GetDesc, surf_LockRect, surf_UnlockRect, surf_GetDC, surf_ReleaseDC,
};

IDirect3DSurface9 *fe9_surface_create( struct fe9_device *device, uint64_t native )
{
    struct fe9_surface *s = calloc( 1, sizeof(*s) );

    if (!s) return NULL;
    s->iface.lpVtbl = &fe9_surf_vtbl;
    fe9_common_init( &s->c, device, native, surf_destroy );
    return &s->iface;
}

static IDirect3DSurface9 *fe9_surface_create_level( struct fe9_common *texture, IUnknown *container, uint64_t native,
                                                    uint32_t kind, uint32_t slot )
{
    struct fe9_surface *s = calloc( 1, sizeof(*s) );

    if (!s) return NULL;
    s->iface.lpVtbl = &fe9_surf_vtbl;
    s->c.native = native;
    s->c.device = texture->device;
    s->c.container = texture;
    s->container = container;
    s->tex_native = texture->native;
    s->tex_kind = kind;
    s->tex_slot = slot;
    return &s->iface;
}

struct fe9_chain
{
    IDirect3DSwapChain9Ex iface;
    struct fe9_common     c;
    struct fe9_chain_info info;
    IDirect3DSurface9    *back[30];
};

static struct fe9_chain *chain_from( IDirect3DSwapChain9 *iface )
{
    return CONTAINING_RECORD( (IDirect3DSwapChain9Ex *)iface, struct fe9_chain, iface );
}

static void chain_destroy( struct fe9_common *c )
{
    struct fe9_chain *chain = CONTAINING_RECORD( c, struct fe9_chain, c );
    struct fe9_device *device = c->device;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(chain->back); i++)
        if (chain->back[i]) surf_destroy( &surf_from( chain->back[i] )->c );
    fe9_common_fini( c );
    fe9_chain_ended( device );
    free( chain );
}

IDirect3DSwapChain9Ex *fe9_chain_create( struct fe9_device *device, uint64_t native, const void *vtbl )
{
    struct fe9_chain *chain = calloc( 1, sizeof(*chain) );

    if (!chain) return NULL;
    chain->iface.lpVtbl = vtbl;
    fe9_common_init( &chain->c, device, native, chain_destroy );
    chain->info.native = native;
    chain->info.device = device;
    return &chain->iface;
}

struct fe9_chain_info *fe9_chain_info( IDirect3DSwapChain9 *iface )
{
    return &chain_from( iface )->info;
}

ULONG fe9_chain_addref( IDirect3DSwapChain9 *iface )
{
    return fe9_common_addref( &chain_from( iface )->c );
}

ULONG fe9_chain_release( IDirect3DSwapChain9 *iface )
{
    return fe9_common_release( &chain_from( iface )->c );
}

HRESULT fe9_chain_back_buffer( IDirect3DSwapChain9 *iface, UINT index, IDirect3DSurface9 **out )
{
    struct fe9_chain *chain = chain_from( iface );
    uint64_t native = 0;
    HRESULT hr;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (index >= ARRAY_SIZE(chain->back)) return D3DERR_INVALIDCALL;
    if (!chain->back[index])
    {
        hr = FE9_SCALAR_RET( chain->c.native, FE9_OP_SC_GET_BACK_BUFFER, &native, index );
        if (FAILED(hr) || !native) return FAILED(hr) ? hr : D3DERR_INVALIDCALL;
        if (!(chain->back[index] = fe9_surface_create_level( &chain->c, (IUnknown *)iface, native, 0, 0 )))
        {
            fe9_release_native( native );
            return E_OUTOFMEMORY;
        }
        surf_from( chain->back[index] )->tex_native = 0;
    }
    IDirect3DSurface9_AddRef( chain->back[index] );
    *out = chain->back[index];
    return D3D_OK;
}

void fe9_surface_set_container( IDirect3DSurface9 *iface, IUnknown *container )
{
    surf_from( iface )->container = container;
}

uint64_t fe9_native_of_surface( IDirect3DSurface9 *iface )
{
    if (!iface) return 0;
    if (iface->lpVtbl != &fe9_surf_vtbl)
    {
        fe9_unimplemented( "a foreign IDirect3DSurface9 was passed to this device" );
        return 0;
    }
    return surf_from( iface )->c.native;
}

static HRESULT fe9_set_autogen_filter( struct fe9_common *c, D3DTEXTUREFILTERTYPE filter )
{
    return FE9_SCALAR( c->native, FE9_OP_TEX_SET_AUTOGEN_FILTER, filter );
}

static D3DTEXTUREFILTERTYPE fe9_get_autogen_filter( struct fe9_common *c )
{
    uint64_t ret = D3DTEXF_LINEAR;

    FE9_SCALAR_RET0( c->native, FE9_OP_TEX_GET_AUTOGEN_FILTER, &ret );
    return (D3DTEXTUREFILTERTYPE)ret;
}

static void fe9_generate_mips( struct fe9_common *c )
{
    HRESULT hr = FE9_SCALAR( c->native, FE9_OP_TEX_GENERATE_MIPS, 0 );

    if (FAILED(hr)) ERR( "GenerateMipSubLevels native call failed %#lx\n", hr );
}

static struct fe9_texture *tex_from( IDirect3DTexture9 *iface )
{
    return CONTAINING_RECORD( iface, struct fe9_texture, iface );
}

static const IDirect3DTexture9Vtbl fe9_tex_vtbl;

static HRESULT WINAPI tex_QueryInterface( IDirect3DTexture9 *iface, REFIID riid, void **out )
{
    if (IsEqualGUID( riid, &IID_IDirect3DTexture9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DBaseTexture9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DResource9 ) || IsEqualGUID( riid, &IID_IUnknown ))
    {
        IDirect3DTexture9_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3DTexture9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI tex_AddRef( IDirect3DTexture9 *iface )
{
    return fe9_common_addref( &tex_from( iface )->c );
}

static ULONG WINAPI tex_Release( IDirect3DTexture9 *iface )
{
    return fe9_common_release( &tex_from( iface )->c );
}

static void tex_destroy( struct fe9_common *c )
{
    struct fe9_texture *t = CONTAINING_RECORD( c, struct fe9_texture, c );
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(t->levels); i++)
        if (t->levels[i]) surf_destroy( &surf_from( t->levels[i] )->c );
    fe9_common_fini( c );
    fe9_priv_clear( &t->priv );
    free( t );
}

static HRESULT WINAPI tex_GetDevice( IDirect3DTexture9 *iface, IDirect3DDevice9 **device )
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = fe9_device_iface( tex_from( iface )->c.device );
    IDirect3DDevice9_AddRef( *device );
    return D3D_OK;
}

static HRESULT WINAPI tex_SetPrivateData( IDirect3DTexture9 *iface, REFGUID g, const void *d,
                                          DWORD s, DWORD f )
{ FE9_GUARD; return fe9_priv_set( &tex_from( iface )->priv, g, d, s, f ); }
static HRESULT WINAPI tex_GetPrivateData( IDirect3DTexture9 *iface, REFGUID g, void *d, DWORD *s )
{ FE9_GUARD; return fe9_priv_get( tex_from( iface )->priv, g, d, s ); }
static HRESULT WINAPI tex_FreePrivateData( IDirect3DTexture9 *iface, REFGUID g )
{ FE9_GUARD; return fe9_priv_free( &tex_from( iface )->priv, g ); }
static DWORD WINAPI tex_SetPriority( IDirect3DTexture9 *iface, DWORD p )
{ return fe9_set_priority( &tex_from( iface )->c, p ); }
static DWORD WINAPI tex_GetPriority( IDirect3DTexture9 *iface ) { return tex_from( iface )->c.priority; }
static void WINAPI tex_PreLoad( IDirect3DTexture9 *iface ) { (void)iface; }
static D3DRESOURCETYPE WINAPI tex_GetType( IDirect3DTexture9 *iface ) { (void)iface; return D3DRTYPE_TEXTURE; }

static DWORD WINAPI tex_SetLOD( IDirect3DTexture9 *iface, DWORD lod )
{
    FE9_GUARD;
    struct fe9_texture *t = tex_from( iface );
    DWORD old = t->lod;
    uint64_t ret = 0;
    t->lod = lod;
    if (SUCCEEDED( FE9_SCALAR_RET( t->c.native, FE9_OP_TEX_SET_LOD, &ret, lod ) ))
        old = (DWORD)ret;
    if (fe9_texres_on()) fe9_texres_setlod( 0, lod, old );
    return old;
}
static DWORD WINAPI tex_GetLOD( IDirect3DTexture9 *iface ) { return tex_from( iface )->lod; }

static DWORD WINAPI tex_GetLevelCount( IDirect3DTexture9 *iface )
{
    uint64_t ret = 0;
    FE9_SCALAR_RET0( tex_from( iface )->c.native, FE9_OP_TEX_GET_LEVEL_COUNT, &ret );
    return (DWORD)ret;
}

static HRESULT WINAPI tex_SetAutoGenFilterType( IDirect3DTexture9 *iface, D3DTEXTUREFILTERTYPE f )
{ FE9_GUARD; return fe9_set_autogen_filter( &tex_from( iface )->c, f ); }
static D3DTEXTUREFILTERTYPE WINAPI tex_GetAutoGenFilterType( IDirect3DTexture9 *iface )
{ return fe9_get_autogen_filter( &tex_from( iface )->c ); }
static void WINAPI tex_GenerateMipSubLevels( IDirect3DTexture9 *iface )
{ FE9_GUARD; fe9_generate_mips( &tex_from( iface )->c ); }

static IDirect3DSurface9 *tex_level( struct fe9_texture *t, UINT level )
{
    uint64_t native = 0;

    if (level >= ARRAY_SIZE(t->levels)) return NULL;
    if (t->levels[level]) return t->levels[level];
    if (FAILED(FE9_SCALAR_RET( t->c.native, FE9_OP_TEX_GET_SURFACE_LEVEL, &native, level )) || !native)
        return NULL;
    if (!(t->levels[level] = fe9_surface_create_level( &t->c, (IUnknown *)&t->iface, native, FE9_RES_TEXTURE,
                                                       FE9_SLOT( 0, level ) )))
        fe9_release_native( native );
    return t->levels[level];
}

static HRESULT WINAPI tex_GetLevelDesc( IDirect3DTexture9 *iface, UINT level, D3DSURFACE_DESC *desc )
{
    FE9_GUARD;
    struct fe9_texture *t = tex_from( iface );
    IDirect3DSurface9 *s = tex_level( t, level );
    HRESULT hr;

    if (!s || !desc) return D3DERR_INVALIDCALL;
    if (FAILED(hr = IDirect3DSurface9_GetDesc( s, desc ))) return hr;
    desc->Usage = t->create_usage;
    desc->Pool  = t->create_pool;
    return hr;
}

static HRESULT WINAPI tex_GetSurfaceLevel( IDirect3DTexture9 *iface, UINT level,
                                           IDirect3DSurface9 **out )
{
    FE9_GUARD;
    IDirect3DSurface9 *s;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (!(s = tex_level( tex_from( iface ), level ))) return D3DERR_INVALIDCALL;
    IDirect3DSurface9_AddRef( s );
    *out = s;
    return D3D_OK;
}

static HRESULT WINAPI tex_LockRect( IDirect3DTexture9 *iface, UINT level, D3DLOCKED_RECT *locked,
                                    const RECT *rect, DWORD flags )
{
    FE9_GUARD;
    struct fe9_texture *t = tex_from( iface );
    IDirect3DSurface9 *s = tex_level( t, level );
    HRESULT hr;

    if (!s) return D3DERR_INVALIDCALL;
    hr = IDirect3DSurface9_LockRect( s, locked, rect, flags );
    if (SUCCEEDED(hr)) t->locked_level = (int)level;
    return hr;
}

static HRESULT WINAPI tex_UnlockRect( IDirect3DTexture9 *iface, UINT level )
{
    FE9_GUARD;
    IDirect3DSurface9 *s = tex_level( tex_from( iface ), level );

    if (!s) return D3DERR_INVALIDCALL;
    return IDirect3DSurface9_UnlockRect( s );
}

static HRESULT WINAPI tex_AddDirtyRect( IDirect3DTexture9 *iface, const RECT *rect )
{
    FE9_GUARD;
    (void)iface; (void)rect;
    return D3D_OK;
}

static const IDirect3DTexture9Vtbl fe9_tex_vtbl =
{
    tex_QueryInterface, tex_AddRef, tex_Release,
    tex_GetDevice, tex_SetPrivateData, tex_GetPrivateData, tex_FreePrivateData,
    tex_SetPriority, tex_GetPriority, tex_PreLoad, tex_GetType,
    tex_SetLOD, tex_GetLOD, tex_GetLevelCount,
    tex_SetAutoGenFilterType, tex_GetAutoGenFilterType, tex_GenerateMipSubLevels,
    tex_GetLevelDesc, tex_GetSurfaceLevel, tex_LockRect, tex_UnlockRect, tex_AddDirtyRect,
};

IDirect3DTexture9 *fe9_texture_create( struct fe9_device *device, uint64_t native,
                                       DWORD usage, D3DPOOL pool )
{
    struct fe9_texture *t = calloc( 1, sizeof(*t) );

    if (!t) return NULL;
    t->iface.lpVtbl = &fe9_tex_vtbl;
    t->locked_level = -1;
    t->create_usage = usage;
    t->create_pool  = pool;
    fe9_common_init( &t->c, device, native, tex_destroy );
    return &t->iface;
}

static struct fe9_cubetexture *cube_from( IDirect3DCubeTexture9 *iface )
{
    return CONTAINING_RECORD( iface, struct fe9_cubetexture, iface );
}

static const IDirect3DCubeTexture9Vtbl fe9_cube_vtbl;

static HRESULT WINAPI cube_QueryInterface( IDirect3DCubeTexture9 *iface, REFIID riid, void **out )
{
    if (IsEqualGUID( riid, &IID_IDirect3DCubeTexture9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DBaseTexture9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DResource9 ) || IsEqualGUID( riid, &IID_IUnknown ))
    {
        IDirect3DCubeTexture9_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3DCubeTexture9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI cube_AddRef( IDirect3DCubeTexture9 *iface )
{
    return fe9_common_addref( &cube_from( iface )->c );
}

static ULONG WINAPI cube_Release( IDirect3DCubeTexture9 *iface )
{
    return fe9_common_release( &cube_from( iface )->c );
}

static void cube_destroy( struct fe9_common *c )
{
    struct fe9_cubetexture *t = CONTAINING_RECORD( c, struct fe9_cubetexture, c );
    unsigned int f, i;

    for (f = 0; f < ARRAY_SIZE(t->levels); f++)
        for (i = 0; i < ARRAY_SIZE(t->levels[0]); i++)
            if (t->levels[f][i]) surf_destroy( &surf_from( t->levels[f][i] )->c );
    fe9_common_fini( c );
    fe9_priv_clear( &t->priv );
    free( t );
}

static HRESULT WINAPI cube_GetDevice( IDirect3DCubeTexture9 *iface, IDirect3DDevice9 **device )
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = fe9_device_iface( cube_from( iface )->c.device );
    IDirect3DDevice9_AddRef( *device );
    return D3D_OK;
}

static HRESULT WINAPI cube_SetPrivateData( IDirect3DCubeTexture9 *iface, REFGUID g, const void *d,
                                           DWORD s, DWORD f )
{ FE9_GUARD; return fe9_priv_set( &cube_from( iface )->priv, g, d, s, f ); }
static HRESULT WINAPI cube_GetPrivateData( IDirect3DCubeTexture9 *iface, REFGUID g, void *d, DWORD *s )
{ FE9_GUARD; return fe9_priv_get( cube_from( iface )->priv, g, d, s ); }
static HRESULT WINAPI cube_FreePrivateData( IDirect3DCubeTexture9 *iface, REFGUID g )
{ FE9_GUARD; return fe9_priv_free( &cube_from( iface )->priv, g ); }
static DWORD WINAPI cube_SetPriority( IDirect3DCubeTexture9 *iface, DWORD p )
{ return fe9_set_priority( &cube_from( iface )->c, p ); }
static DWORD WINAPI cube_GetPriority( IDirect3DCubeTexture9 *iface ) { return cube_from( iface )->c.priority; }
static void WINAPI cube_PreLoad( IDirect3DCubeTexture9 *iface ) { (void)iface; }
static D3DRESOURCETYPE WINAPI cube_GetType( IDirect3DCubeTexture9 *iface )
{ (void)iface; return D3DRTYPE_CUBETEXTURE; }

static DWORD WINAPI cube_SetLOD( IDirect3DCubeTexture9 *iface, DWORD lod )
{
    FE9_GUARD;
    struct fe9_cubetexture *t = cube_from( iface );
    DWORD old = t->lod;
    uint64_t ret = 0;
    t->lod = lod;
    if (SUCCEEDED( FE9_SCALAR_RET( t->c.native, FE9_OP_TEX_SET_LOD, &ret, lod ) ))
        old = (DWORD)ret;
    if (fe9_texres_on()) fe9_texres_setlod( 1, lod, old );
    return old;
}
static DWORD WINAPI cube_GetLOD( IDirect3DCubeTexture9 *iface ) { return cube_from( iface )->lod; }

static DWORD WINAPI cube_GetLevelCount( IDirect3DCubeTexture9 *iface )
{
    uint64_t ret = 0;
    FE9_SCALAR_RET0( cube_from( iface )->c.native, FE9_OP_TEX_GET_LEVEL_COUNT, &ret );
    return (DWORD)ret;
}

static HRESULT WINAPI cube_SetAutoGenFilterType( IDirect3DCubeTexture9 *iface, D3DTEXTUREFILTERTYPE f )
{ FE9_GUARD; return fe9_set_autogen_filter( &cube_from( iface )->c, f ); }
static D3DTEXTUREFILTERTYPE WINAPI cube_GetAutoGenFilterType( IDirect3DCubeTexture9 *iface )
{ return fe9_get_autogen_filter( &cube_from( iface )->c ); }
static void WINAPI cube_GenerateMipSubLevels( IDirect3DCubeTexture9 *iface )
{ FE9_GUARD; fe9_generate_mips( &cube_from( iface )->c ); }

static IDirect3DSurface9 *cube_face_level( struct fe9_cubetexture *t, D3DCUBEMAP_FACES face,
                                           UINT level )
{
    uint64_t native = 0;

    if ((unsigned)face >= ARRAY_SIZE(t->levels) || level >= ARRAY_SIZE(t->levels[0])) return NULL;
    if (t->levels[face][level]) return t->levels[face][level];
    if (FAILED(FE9_SCALAR_RET( t->c.native, FE9_OP_CUBE_GET_SURFACE, &native, face, level )) || !native)
        return NULL;
    if (!(t->levels[face][level] = fe9_surface_create_level( &t->c, (IUnknown *)&t->iface, native, FE9_RES_CUBE,
                                                             FE9_SLOT( face, level ) )))
        fe9_release_native( native );
    return t->levels[face][level];
}

static HRESULT WINAPI cube_GetLevelDesc( IDirect3DCubeTexture9 *iface, UINT level,
                                         D3DSURFACE_DESC *desc )
{
    FE9_GUARD;
    struct fe9_cubetexture *t = cube_from( iface );
    IDirect3DSurface9 *s = cube_face_level( t, D3DCUBEMAP_FACE_POSITIVE_X, level );
    HRESULT hr;

    if (!s || !desc) return D3DERR_INVALIDCALL;
    if (FAILED(hr = IDirect3DSurface9_GetDesc( s, desc ))) return hr;
    desc->Usage = t->create_usage;
    desc->Pool  = t->create_pool;
    return hr;
}

static HRESULT WINAPI cube_GetCubeMapSurface( IDirect3DCubeTexture9 *iface, D3DCUBEMAP_FACES face,
                                              UINT level, IDirect3DSurface9 **out )
{
    FE9_GUARD;
    IDirect3DSurface9 *s;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (!(s = cube_face_level( cube_from( iface ), face, level ))) return D3DERR_INVALIDCALL;
    IDirect3DSurface9_AddRef( s );
    *out = s;
    return D3D_OK;
}

static HRESULT WINAPI cube_LockRect( IDirect3DCubeTexture9 *iface, D3DCUBEMAP_FACES face,
                                     UINT level, D3DLOCKED_RECT *locked, const RECT *rect,
                                     DWORD flags )
{
    FE9_GUARD;
    IDirect3DSurface9 *s = cube_face_level( cube_from( iface ), face, level );

    if (!s) return D3DERR_INVALIDCALL;
    return IDirect3DSurface9_LockRect( s, locked, rect, flags );
}

static HRESULT WINAPI cube_UnlockRect( IDirect3DCubeTexture9 *iface, D3DCUBEMAP_FACES face,
                                       UINT level )
{
    FE9_GUARD;
    IDirect3DSurface9 *s = cube_face_level( cube_from( iface ), face, level );

    if (!s) return D3DERR_INVALIDCALL;
    return IDirect3DSurface9_UnlockRect( s );
}

static HRESULT WINAPI cube_AddDirtyRect( IDirect3DCubeTexture9 *iface, D3DCUBEMAP_FACES face,
                                         const RECT *rect )
{
    FE9_GUARD;
    (void)iface; (void)face; (void)rect;
    return D3D_OK;
}

static const IDirect3DCubeTexture9Vtbl fe9_cube_vtbl =
{
    cube_QueryInterface, cube_AddRef, cube_Release,
    cube_GetDevice, cube_SetPrivateData, cube_GetPrivateData, cube_FreePrivateData,
    cube_SetPriority, cube_GetPriority, cube_PreLoad, cube_GetType,
    cube_SetLOD, cube_GetLOD, cube_GetLevelCount,
    cube_SetAutoGenFilterType, cube_GetAutoGenFilterType, cube_GenerateMipSubLevels,
    cube_GetLevelDesc, cube_GetCubeMapSurface, cube_LockRect, cube_UnlockRect, cube_AddDirtyRect,
};

IDirect3DCubeTexture9 *fe9_cubetexture_create( struct fe9_device *device, uint64_t native,
                                               DWORD usage, D3DPOOL pool )
{
    struct fe9_cubetexture *t = calloc( 1, sizeof(*t) );

    if (!t) return NULL;
    t->iface.lpVtbl = &fe9_cube_vtbl;
    t->create_usage = usage;
    t->create_pool  = pool;
    fe9_common_init( &t->c, device, native, cube_destroy );
    return &t->iface;
}

static struct fe9_volumetexture *vol_from( IDirect3DVolumeTexture9 *iface )
{
    return CONTAINING_RECORD( iface, struct fe9_volumetexture, iface );
}

static struct fe9_volume *volume_from( IDirect3DVolume9 *iface )
{
    return CONTAINING_RECORD( iface, struct fe9_volume, iface );
}

static HRESULT WINAPI volume_QueryInterface( IDirect3DVolume9 *iface, REFIID riid, void **out )
{
    if (IsEqualGUID( riid, &IID_IDirect3DVolume9 ) || IsEqualGUID( riid, &IID_IUnknown ))
    {
        IDirect3DVolume9_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3DVolume9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI volume_AddRef( IDirect3DVolume9 *iface ) { return fe9_common_addref( &volume_from( iface )->c ); }
static ULONG WINAPI volume_Release( IDirect3DVolume9 *iface ) { return fe9_common_release( &volume_from( iface )->c ); }

static HRESULT WINAPI volume_GetDevice( IDirect3DVolume9 *iface, IDirect3DDevice9 **device )
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = fe9_device_iface( volume_from( iface )->c.device );
    IDirect3DDevice9_AddRef( *device );
    return D3D_OK;
}

static HRESULT WINAPI volume_SetPrivateData( IDirect3DVolume9 *iface, REFGUID g, const void *d, DWORD s, DWORD f )
{ FE9_GUARD; return fe9_priv_set( &volume_from( iface )->priv, g, d, s, f ); }
static HRESULT WINAPI volume_GetPrivateData( IDirect3DVolume9 *iface, REFGUID g, void *d, DWORD *s )
{ FE9_GUARD; return fe9_priv_get( volume_from( iface )->priv, g, d, s ); }
static HRESULT WINAPI volume_FreePrivateData( IDirect3DVolume9 *iface, REFGUID g )
{ FE9_GUARD; return fe9_priv_free( &volume_from( iface )->priv, g ); }

static HRESULT WINAPI volume_GetContainer( IDirect3DVolume9 *iface, REFIID riid, void **out )
{
    FE9_GUARD;
    if (!out) return D3DERR_INVALIDCALL;
    return IDirect3DVolumeTexture9_QueryInterface( volume_from( iface )->texture, riid, out );
}

static HRESULT WINAPI volume_GetDesc( IDirect3DVolume9 *iface, D3DVOLUME_DESC *desc )
{
    FE9_GUARD;
    struct fe9_volume *v = volume_from( iface );
    return IDirect3DVolumeTexture9_GetLevelDesc( v->texture, v->level, desc );
}

static HRESULT WINAPI volume_LockBox( IDirect3DVolume9 *iface, D3DLOCKED_BOX *locked, const D3DBOX *box, DWORD flags )
{
    FE9_GUARD;
    struct fe9_volume *v = volume_from( iface );
    void *bits = NULL;
    INT pitch = 0, slice = 0;
    HRESULT hr;

    if (!locked) return D3DERR_INVALIDCALL;
    memset( locked, 0, sizeof(*locked) );
    hr = fe9_lock_begin( &v->c, FE9_RES_VOLUME, v->c.container->native, v->level, 0, 0, flags,
                         box, sizeof(*box), &bits, &pitch, &slice );
    if (FAILED(hr)) return hr;
    locked->pBits = bits;
    locked->RowPitch = pitch;
    locked->SlicePitch = slice;
    return D3D_OK;
}

static HRESULT WINAPI volume_UnlockBox( IDirect3DVolume9 *iface )
{
    FE9_GUARD;
    return fe9_lock_end( &volume_from( iface )->c );
}

static const IDirect3DVolume9Vtbl fe9_volume_vtbl =
{
    volume_QueryInterface, volume_AddRef, volume_Release,
    volume_GetDevice, volume_SetPrivateData, volume_GetPrivateData, volume_FreePrivateData,
    volume_GetContainer, volume_GetDesc, volume_LockBox, volume_UnlockBox,
};

static void volume_destroy( struct fe9_volume *v )
{
    if (v->c.shadow)
    {
        FE9_SCALAR( v->c.lock_obj, FE9_OP_UNLOCK, v->c.lock_kind, v->c.lock_slot );
        free( v->c.shadow );
    }
    fe9_priv_clear( &v->priv );
    free( v );
}

static HRESULT WINAPI vol_QueryInterface( IDirect3DVolumeTexture9 *iface, REFIID riid, void **out )
{
    if (IsEqualGUID( riid, &IID_IDirect3DVolumeTexture9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DBaseTexture9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DResource9 ) || IsEqualGUID( riid, &IID_IUnknown ))
    {
        IDirect3DVolumeTexture9_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    fe9_qi_refused( "IDirect3DVolumeTexture9", riid );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI vol_AddRef( IDirect3DVolumeTexture9 *iface ) { return fe9_common_addref( &vol_from( iface )->c ); }
static ULONG WINAPI vol_Release( IDirect3DVolumeTexture9 *iface ) { return fe9_common_release( &vol_from( iface )->c ); }

static void vol_destroy( struct fe9_common *c )
{
    struct fe9_volumetexture *t = CONTAINING_RECORD( c, struct fe9_volumetexture, c );
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(t->levels); i++) if (t->levels[i]) volume_destroy( t->levels[i] );
    fe9_common_fini( c );
    fe9_priv_clear( &t->priv );
    free( t );
}

static HRESULT WINAPI vol_GetDevice( IDirect3DVolumeTexture9 *iface, IDirect3DDevice9 **device )
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = fe9_device_iface( vol_from( iface )->c.device );
    IDirect3DDevice9_AddRef( *device );
    return D3D_OK;
}

static HRESULT WINAPI vol_SetPrivateData( IDirect3DVolumeTexture9 *iface, REFGUID g, const void *d, DWORD s, DWORD f )
{ FE9_GUARD; return fe9_priv_set( &vol_from( iface )->priv, g, d, s, f ); }
static HRESULT WINAPI vol_GetPrivateData( IDirect3DVolumeTexture9 *iface, REFGUID g, void *d, DWORD *s )
{ FE9_GUARD; return fe9_priv_get( vol_from( iface )->priv, g, d, s ); }
static HRESULT WINAPI vol_FreePrivateData( IDirect3DVolumeTexture9 *iface, REFGUID g )
{ FE9_GUARD; return fe9_priv_free( &vol_from( iface )->priv, g ); }
static DWORD WINAPI vol_SetPriority( IDirect3DVolumeTexture9 *iface, DWORD p )
{ return fe9_set_priority( &vol_from( iface )->c, p ); }
static DWORD WINAPI vol_GetPriority( IDirect3DVolumeTexture9 *iface ) { return vol_from( iface )->c.priority; }
static void WINAPI vol_PreLoad( IDirect3DVolumeTexture9 *iface ) { (void)iface; }
static D3DRESOURCETYPE WINAPI vol_GetType( IDirect3DVolumeTexture9 *iface ) { (void)iface; return D3DRTYPE_VOLUMETEXTURE; }

static DWORD WINAPI vol_SetLOD( IDirect3DVolumeTexture9 *iface, DWORD lod )
{
    FE9_GUARD;
    struct fe9_volumetexture *t = vol_from( iface );
    uint64_t old = t->lod;

    FE9_SCALAR_RET( t->c.native, FE9_OP_TEX_SET_LOD, &old, lod );
    t->lod = lod;
    return (DWORD)old;
}
static DWORD WINAPI vol_GetLOD( IDirect3DVolumeTexture9 *iface ) { return vol_from( iface )->lod; }

static DWORD WINAPI vol_GetLevelCount( IDirect3DVolumeTexture9 *iface )
{
    uint64_t ret = 0;
    FE9_SCALAR_RET0( vol_from( iface )->c.native, FE9_OP_TEX_GET_LEVEL_COUNT, &ret );
    return (DWORD)ret;
}

static HRESULT WINAPI vol_SetAutoGenFilterType( IDirect3DVolumeTexture9 *iface, D3DTEXTUREFILTERTYPE f )
{ FE9_GUARD; return fe9_set_autogen_filter( &vol_from( iface )->c, f ); }
static D3DTEXTUREFILTERTYPE WINAPI vol_GetAutoGenFilterType( IDirect3DVolumeTexture9 *iface )
{ return fe9_get_autogen_filter( &vol_from( iface )->c ); }
static void WINAPI vol_GenerateMipSubLevels( IDirect3DVolumeTexture9 *iface )
{ FE9_GUARD; fe9_generate_mips( &vol_from( iface )->c ); }

static HRESULT WINAPI vol_GetLevelDesc( IDirect3DVolumeTexture9 *iface, UINT level, D3DVOLUME_DESC *desc )
{
    FE9_GUARD;
    struct fe9_volumetexture *t = vol_from( iface );
    HRESULT hr;

    if (!desc) return D3DERR_INVALIDCALL;
    if (FAILED(hr = FE9_GET( t->c.native, FE9_OP_VOL_GET_LEVEL_DESC, desc, level ))) return hr;
    desc->Usage = t->create_usage;
    desc->Pool  = t->create_pool;
    return hr;
}

static struct fe9_volume *vol_level( struct fe9_volumetexture *t, UINT level )
{
    struct fe9_volume *v;

    if (level >= ARRAY_SIZE(t->levels) || level >= vol_GetLevelCount( &t->iface )) return NULL;
    if (t->levels[level]) return t->levels[level];
    if (!(v = calloc( 1, sizeof(*v) ))) return NULL;
    v->iface.lpVtbl = &fe9_volume_vtbl;
    v->c.device = t->c.device;
    v->c.container = &t->c;
    v->texture = &t->iface;
    v->level = level;
    return t->levels[level] = v;
}

static HRESULT WINAPI vol_GetVolumeLevel( IDirect3DVolumeTexture9 *iface, UINT level, IDirect3DVolume9 **out )
{
    FE9_GUARD;
    struct fe9_volume *v;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (!(v = vol_level( vol_from( iface ), level ))) return D3DERR_INVALIDCALL;
    IDirect3DVolume9_AddRef( &v->iface );
    *out = &v->iface;
    return D3D_OK;
}

static HRESULT WINAPI vol_LockBox( IDirect3DVolumeTexture9 *iface, UINT level, D3DLOCKED_BOX *locked,
                                   const D3DBOX *box, DWORD flags )
{
    FE9_GUARD;
    struct fe9_volume *v = vol_level( vol_from( iface ), level );
    return v ? volume_LockBox( &v->iface, locked, box, flags ) : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI vol_UnlockBox( IDirect3DVolumeTexture9 *iface, UINT level )
{
    FE9_GUARD;
    struct fe9_volume *v = vol_level( vol_from( iface ), level );
    return v ? volume_UnlockBox( &v->iface ) : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI vol_AddDirtyBox( IDirect3DVolumeTexture9 *iface, const D3DBOX *box )
{
    FE9_GUARD;
    (void)iface; (void)box;
    return D3D_OK;
}

static const IDirect3DVolumeTexture9Vtbl fe9_vol_vtbl =
{
    vol_QueryInterface, vol_AddRef, vol_Release,
    vol_GetDevice, vol_SetPrivateData, vol_GetPrivateData, vol_FreePrivateData,
    vol_SetPriority, vol_GetPriority, vol_PreLoad, vol_GetType,
    vol_SetLOD, vol_GetLOD, vol_GetLevelCount,
    vol_SetAutoGenFilterType, vol_GetAutoGenFilterType, vol_GenerateMipSubLevels,
    vol_GetLevelDesc, vol_GetVolumeLevel, vol_LockBox, vol_UnlockBox, vol_AddDirtyBox,
};

IDirect3DVolumeTexture9 *fe9_volumetexture_create( struct fe9_device *device, uint64_t native,
                                                   DWORD usage, D3DPOOL pool )
{
    struct fe9_volumetexture *t = calloc( 1, sizeof(*t) );

    if (!t) return NULL;
    t->iface.lpVtbl = &fe9_vol_vtbl;
    t->create_usage = usage;
    t->create_pool  = pool;
    fe9_common_init( &t->c, device, native, vol_destroy );
    return &t->iface;
}

uint64_t fe9_native_of_basetexture( IDirect3DBaseTexture9 *iface )
{
    if (!iface) return 0;
    if ((const void *)iface->lpVtbl == (const void *)&fe9_tex_vtbl)
        return tex_from( (IDirect3DTexture9 *)iface )->c.native;
    if ((const void *)iface->lpVtbl == (const void *)&fe9_cube_vtbl)
        return cube_from( (IDirect3DCubeTexture9 *)iface )->c.native;
    if ((const void *)iface->lpVtbl == (const void *)&fe9_vol_vtbl)
        return vol_from( (IDirect3DVolumeTexture9 *)iface )->c.native;
    fe9_unimplemented( "a foreign IDirect3DBaseTexture9 was passed to this device" );
    return 0;
}

int fe9_texres_on( void )
{
    static int c = -1;
    if (c < 0)
    {
        const char *e = getenv( "IGAMECX_D9THIN_TEXRES" );
        c = (e && *e && *e != '0') ? 1 : 0;
    }
    return c;
}

static struct
{
    unsigned int created_2d, created_cube;
    unsigned int setlod_calls, setlod_nonzero, setlod_max;
    unsigned int draws_checked, draws_ok, draws_empty, draws_bad;
    unsigned int draws_partial, tex_partial_distinct;
    unsigned int draws_empty_rt, draws_empty_plain, tex_empty_distinct;
    unsigned int hist_levels[17], hist_written[17], hist_n;
    unsigned int draws_bad_lod_explains;
    unsigned int tex_bad_distinct;
    unsigned int presents;
    unsigned int p_created_2d, p_setlod_calls, p_draws_checked, p_draws_ok;
    unsigned int p_draws_empty, p_draws_bad, p_draws_bad_lod_explains, p_draws_partial;
    unsigned int p_draws_empty_rt, p_draws_empty_plain;
} fe9_texres;

static uint32_t fe9_texres_missing_levels( UINT levels, uint32_t written )
{
    uint32_t declared;

    if (levels < 2 || levels > 32) return 0;
    declared = (levels == 32) ? 0xffffffffu : ((1u << levels) - 1u);
    return declared & ~written;
}

static unsigned int fe9_popcount32( uint32_t v )
{
    unsigned int n = 0;
    while (v) { v &= v - 1u; n++; }
    return n;
}

void fe9_texres_note_create( IDirect3DTexture9 *iface, UINT w, UINT h, UINT levels,
                             DWORD usage, D3DFORMAT fmt, D3DPOOL pool )
{
    struct fe9_texture *t;

    if (!iface || (const void *)iface->lpVtbl != (const void *)&fe9_tex_vtbl) return;
    t = tex_from( iface );
    if (!levels) levels = (UINT)IDirect3DTexture9_GetLevelCount( iface );
    t->res_w = w; t->res_h = h; t->res_levels = levels;
    t->res_usage = usage; t->res_fmt = fmt; t->res_pool = pool;
    fe9_texres.created_2d++;
}

void fe9_texres_note_create_cube( IDirect3DCubeTexture9 *iface, UINT edge, UINT levels,
                                  DWORD usage, D3DFORMAT fmt, D3DPOOL pool )
{
    struct fe9_cubetexture *t;

    if (!iface || (const void *)iface->lpVtbl != (const void *)&fe9_cube_vtbl) return;
    t = cube_from( iface );
    t->res_edge = edge; t->res_levels = levels;
    t->res_usage = usage; t->res_fmt = fmt; t->res_pool = pool;
    fe9_texres.created_cube++;
}

void fe9_texres_wrote_tex_level( IDirect3DTexture9 *iface, UINT level )
{
    if (!iface || level >= 32) return;
    if ((const void *)iface->lpVtbl != (const void *)&fe9_tex_vtbl) return;
    tex_from( iface )->res_written |= 1u << level;
}

void fe9_texres_wrote_whole_texture( IDirect3DBaseTexture9 *b )
{
    uint32_t all;

    if (!b) return;
    if ((const void *)b->lpVtbl == (const void *)&fe9_tex_vtbl)
    {
        struct fe9_texture *t = tex_from( (IDirect3DTexture9 *)b );
        if (!t->res_levels || t->res_levels > 32) return;
        all = (t->res_levels == 32) ? 0xffffffffu : ((1u << t->res_levels) - 1u);
        t->res_written |= all;
    }
    else if ((const void *)b->lpVtbl == (const void *)&fe9_cube_vtbl)
    {
        struct fe9_cubetexture *t = cube_from( (IDirect3DCubeTexture9 *)b );
        unsigned int f;
        if (!t->res_levels || t->res_levels > 32) return;
        all = (t->res_levels == 32) ? 0xffffffffu : ((1u << t->res_levels) - 1u);
        for (f = 0; f < 6; f++) t->res_written[f] |= all;
    }
}

void fe9_texres_wrote_cube_level( IDirect3DCubeTexture9 *iface, UINT face, UINT level )
{
    if (!iface || face >= 6 || level >= 32) return;
    if ((const void *)iface->lpVtbl != (const void *)&fe9_cube_vtbl) return;
    cube_from( iface )->res_written[face] |= 1u << level;
}

void fe9_texres_wrote_surface_level( IDirect3DSurface9 *iface )
{
    struct fe9_surface *s;

    if (!iface || (const void *)iface->lpVtbl != (const void *)&fe9_surf_vtbl) return;
    s = surf_from( iface );
    if (!s->tex_native || !s->container) return;
    if (s->tex_kind == FE9_RES_TEXTURE)
        fe9_texres_wrote_tex_level( (IDirect3DTexture9 *)s->container,
                                    FE9_SLOT_LEVEL( s->tex_slot ) );
    else if (s->tex_kind == FE9_RES_CUBE)
        fe9_texres_wrote_cube_level( (IDirect3DCubeTexture9 *)s->container,
                                     FE9_SLOT_FACE( s->tex_slot ),
                                     FE9_SLOT_LEVEL( s->tex_slot ) );
}

void fe9_texres_setlod( int cube, DWORD lod, DWORD old )
{
    (void)cube; (void)old;
    fe9_texres.setlod_calls++;
    if (lod)
    {
        fe9_texres.setlod_nonzero++;
        if (lod > fe9_texres.setlod_max) fe9_texres.setlod_max = lod;
    }
}

static int fe9_texres_lod_explains( uint32_t written, DWORD lod )
{
    if (!lod || !written) return 0;
    return (written & ((1u << (lod > 31 ? 31 : lod)) - 1u)) == 0;
}

static void fe9_texres_name_2d( struct fe9_texture *t )
{
    if (t->res_named) return;
    t->res_named = 1;
    fe9_texres.tex_bad_distinct++;
    fprintf( stderr, "[fe9 texres] 🔴 a draw sampled a texture whose level 0 was NEVER "
             "written: %ux%u levels=%u usage=%#x fmt=%u pool=%u lod=%u written=%#x%s\n",
             t->res_w, t->res_h, t->res_levels, (unsigned)t->res_usage,
             (unsigned)t->res_fmt, (unsigned)t->res_pool, (unsigned)t->lod,
             t->res_written,
             fe9_texres_lod_explains( t->res_written, t->lod )
                 ? "  <= exactly the levels SetLOD excluded" : "" );
    fflush( stderr );
}

void fe9_texres_check_draw( IDirect3DBaseTexture9 *const *bound, unsigned int n )
{
    unsigned int i;

    for (i = 0; i < n; i++)
    {
        IDirect3DBaseTexture9 *b = bound[i];
        uint32_t written;
        DWORD lod;

        if (!b) continue;
        fe9_texres.draws_checked++;
        if ((const void *)b->lpVtbl == (const void *)&fe9_tex_vtbl)
        {
            struct fe9_texture *t = tex_from( (IDirect3DTexture9 *)b );
            written = t->res_written;
            lod = t->lod;
            if (!t->res_hist_done)
            {
                unsigned int a = t->res_levels > 16 ? 16 : t->res_levels;
                unsigned int c = fe9_popcount32( written );
                t->res_hist_done = 1;
                fe9_texres.hist_levels[a]++;
                fe9_texres.hist_written[c > 16 ? 16 : c]++;
                fe9_texres.hist_n++;
            }
            if (written & 1u)
            {
                uint32_t missing = fe9_texres_missing_levels( t->res_levels, written );
                if (missing)
                {
                    fe9_texres.draws_partial++;
                    if (!t->res_partial_named)
                    {
                        t->res_partial_named = 1;
                        fe9_texres.tex_partial_distinct++;
                        fprintf( stderr, "[fe9 texres] 🔴 a draw sampled a texture with %u of "
                                 "%u declared levels NEVER written: %ux%u fmt=%u usage=%#x "
                                 "pool=%u written=%#x missing=%#x lod=%u\n",
                                 fe9_popcount32( missing ), (unsigned)t->res_levels,
                                 t->res_w, t->res_h, (unsigned)t->res_fmt,
                                 (unsigned)t->res_usage, (unsigned)t->res_pool,
                                 written, missing, (unsigned)t->lod );
                        fflush( stderr );
                    }
                }
                fe9_texres.draws_ok++;
                continue;
            }
            if (!written)
            {
                fe9_texres.draws_empty++;
                if (t->res_usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL))
                    fe9_texres.draws_empty_rt++;
                else
                {
                    fe9_texres.draws_empty_plain++;
                    if (!t->res_empty_named)
                    {
                        t->res_empty_named = 1;
                        fe9_texres.tex_empty_distinct++;
                        fprintf( stderr, "[fe9 texres] 🔴 a draw sampled a NON-RENDER-TARGET "
                                 "texture with no contents at all: %ux%u levels=%u fmt=%u "
                                 "usage=%#x pool=%u\n",
                                 t->res_w, t->res_h, (unsigned)t->res_levels,
                                 (unsigned)t->res_fmt, (unsigned)t->res_usage,
                                 (unsigned)t->res_pool );
                        fflush( stderr );
                    }
                }
                continue;
            }
            fe9_texres.draws_bad++;
            t->res_bad_draws++;
            if (fe9_texres_lod_explains( written, lod ))
                fe9_texres.draws_bad_lod_explains++;
            fe9_texres_name_2d( t );
        }
        else if ((const void *)b->lpVtbl == (const void *)&fe9_cube_vtbl)
        {
            struct fe9_cubetexture *t = cube_from( (IDirect3DCubeTexture9 *)b );
            unsigned int f;
            int any = 0, missing = 0;
            for (f = 0; f < 6; f++)
            {
                if (t->res_written[f]) any = 1;
                if (!(t->res_written[f] & 1u)) missing = 1;
            }
            if (!any)     { fe9_texres.draws_empty++; continue; }
            if (!missing) { fe9_texres.draws_ok++; continue; }
            fe9_texres.draws_bad++;
            t->res_bad_draws++;
            if (!t->res_named)
            {
                t->res_named = 1;
                fe9_texres.tex_bad_distinct++;
                fprintf( stderr, "[fe9 texres] 🔴 a draw sampled a CUBE texture with an "
                         "unwritten level 0 on some face: edge=%u levels=%u pool=%u lod=%u\n",
                         t->res_edge, t->res_levels, (unsigned)t->res_pool, (unsigned)t->lod );
                fflush( stderr );
            }
        }
    }
}

void fe9_texres_present( void )
{
    static unsigned int every;
    unsigned int d_checked, d_ok, d_empty, d_bad, d_lod, d_partial, d_ert, d_epl;

    fe9_texres.presents++;
    if (!every)
    {
        const char *e = getenv( "IGAMECX_D9THIN_TEXRES_EVERY" );
        every = (e && atoi( e ) > 0) ? (unsigned int)atoi( e ) : 300;
    }
    if (fe9_texres.presents % every) return;

    d_checked = fe9_texres.draws_checked - fe9_texres.p_draws_checked;
    d_ok      = fe9_texres.draws_ok      - fe9_texres.p_draws_ok;
    d_empty   = fe9_texres.draws_empty   - fe9_texres.p_draws_empty;
    d_bad     = fe9_texres.draws_bad     - fe9_texres.p_draws_bad;
    d_lod     = fe9_texres.draws_bad_lod_explains - fe9_texres.p_draws_bad_lod_explains;
    d_partial = fe9_texres.draws_partial - fe9_texres.p_draws_partial;
    d_ert     = fe9_texres.draws_empty_rt    - fe9_texres.p_draws_empty_rt;
    d_epl     = fe9_texres.draws_empty_plain - fe9_texres.p_draws_empty_plain;

    fprintf( stderr, "[fe9 texres] presents %u (+%u)  created 2d=%u cube=%u (+%u)  "
             "SetLOD calls=%u (+%u) nonzero=%u max=%u\n",
             fe9_texres.presents, every,
             fe9_texres.created_2d, fe9_texres.created_cube,
             fe9_texres.created_2d - fe9_texres.p_created_2d,
             fe9_texres.setlod_calls, fe9_texres.setlod_calls - fe9_texres.p_setlod_calls,
             fe9_texres.setlod_nonzero, fe9_texres.setlod_max );
    fprintf( stderr, "[fe9 texres]   bound-texture checks %u: ok=%u never-written=%u "
             "**L0-UNWRITTEN=%u** (of which SetLOD explains %u)  distinct textures=%u\n",
             d_checked, d_ok, d_empty, d_bad, d_lod, fe9_texres.tex_bad_distinct );
    fprintf( stderr, "[fe9 texres]   **PARTIAL-CHAIN draws=%u** (level 0 present, a declared "
             "level never written)  distinct textures=%u\n",
             d_partial, fe9_texres.tex_partial_distinct );
    fprintf( stderr, "[fe9 texres]   never-written split: render-target=%u  "
             "**PLAIN=%u** (a draw sampled a non-RT texture with no contents)  "
             "distinct plain textures=%u\n", d_ert, d_epl, fe9_texres.tex_empty_distinct );
    {
        char a[256], b[256]; size_t ia = 0, ib = 0; unsigned int i;
        for (i = 1; i < 17; i++)
        {
            if (fe9_texres.hist_levels[i] && ia + 16 < sizeof(a))
                ia += (size_t)snprintf( a + ia, sizeof(a) - ia, "%u:%u ", i,
                                        fe9_texres.hist_levels[i] );
            if (fe9_texres.hist_written[i] && ib + 16 < sizeof(b))
                ib += (size_t)snprintf( b + ib, sizeof(b) - ib, "%u:%u ", i,
                                        fe9_texres.hist_written[i] );
        }
        fprintf( stderr, "[fe9 texres]   teeth: %u sampled textures  declared-levels{ %s}  "
                 "written-levels{ %s}\n", fe9_texres.hist_n, ia ? a : "", ib ? b : "" );
    }
    fflush( stderr );

    fe9_texres.p_created_2d = fe9_texres.created_2d;
    fe9_texres.p_setlod_calls = fe9_texres.setlod_calls;
    fe9_texres.p_draws_checked = fe9_texres.draws_checked;
    fe9_texres.p_draws_ok = fe9_texres.draws_ok;
    fe9_texres.p_draws_empty = fe9_texres.draws_empty;
    fe9_texres.p_draws_bad = fe9_texres.draws_bad;
    fe9_texres.p_draws_bad_lod_explains = fe9_texres.draws_bad_lod_explains;
    fe9_texres.p_draws_partial = fe9_texres.draws_partial;
    fe9_texres.p_draws_empty_rt = fe9_texres.draws_empty_rt;
    fe9_texres.p_draws_empty_plain = fe9_texres.draws_empty_plain;
}

#define FE9_SIMPLE_OBJECT( pfx, IFACE, STRUCT, IID )                                        \
    static struct STRUCT *pfx##_from( IFACE *iface )                                        \
    { return CONTAINING_RECORD( iface, struct STRUCT, iface ); }                            \
    static const IFACE##Vtbl fe9_##pfx##_vtbl;                                              \
    static HRESULT WINAPI pfx##_QueryInterface( IFACE *iface, REFIID riid, void **out )      \
    {                                                                                       \
        if (IsEqualGUID( riid, &IID ) || IsEqualGUID( riid, &IID_IUnknown ))                 \
        { IFACE##_AddRef( iface ); *out = iface; return S_OK; }                              \
        fe9_qi_refused( #IFACE, riid );                                                      \
        *out = NULL; return E_NOINTERFACE;                                                  \
    }                                                                                       \
    static ULONG WINAPI pfx##_AddRef( IFACE *iface )                                        \
    { return fe9_common_addref( &pfx##_from( iface )->c ); }                                 \
    static ULONG WINAPI pfx##_Release( IFACE *iface )                                       \
    { return fe9_common_release( &pfx##_from( iface )->c ); }                                \
    static void pfx##_destroy( struct fe9_common *c )                                       \
    {                                                                                       \
        struct STRUCT *o = CONTAINING_RECORD( c, struct STRUCT, c );                        \
        fe9_common_fini( c );                                                               \
        free( o->data );                                                                    \
        free( o );                                                                          \
    }                                                                                       \
    static HRESULT WINAPI pfx##_GetDevice( IFACE *iface, IDirect3DDevice9 **device )         \
    {                                                                                       \
        if (!device) return D3DERR_INVALIDCALL;                                             \
        *device = fe9_device_iface( pfx##_from( iface )->c.device );                         \
        IDirect3DDevice9_AddRef( *device );                                                 \
        return D3D_OK;                                                                      \
    }

FE9_SIMPLE_OBJECT( decl, IDirect3DVertexDeclaration9, fe9_vertexdecl, IID_IDirect3DVertexDeclaration9 )
FE9_SIMPLE_OBJECT( vs,   IDirect3DVertexShader9,      fe9_vshader,    IID_IDirect3DVertexShader9 )
FE9_SIMPLE_OBJECT( ps,   IDirect3DPixelShader9,       fe9_pshader,    IID_IDirect3DPixelShader9 )
FE9_SIMPLE_OBJECT( qry,  IDirect3DQuery9,             fe9_query,      IID_IDirect3DQuery9 )
FE9_SIMPLE_OBJECT( sb,   IDirect3DStateBlock9,        fe9_stateblock, IID_IDirect3DStateBlock9 )

static void sb_destroy_block( struct fe9_common *c )
{
    fe9_block_free( CONTAINING_RECORD( c, struct fe9_stateblock, c )->data );
    CONTAINING_RECORD( c, struct fe9_stateblock, c )->data = NULL;
    sb_destroy( c );
}

static HRESULT WINAPI sb_Capture( IDirect3DStateBlock9 *iface )
{
    FE9_GUARD;
    struct fe9_stateblock *sb = sb_from( iface );
    HRESULT hr = FE9_SCALAR( sb->c.native, FE9_OP_SB_CAPTURE, 0 );

    if (SUCCEEDED(hr)) fe9_block_capture( sb->c.device, sb->data );
    return hr;
}

static HRESULT WINAPI sb_Apply( IDirect3DStateBlock9 *iface )
{
    FE9_GUARD;
    struct fe9_stateblock *sb = sb_from( iface );
    HRESULT hr = FE9_SCALAR( sb->c.native, FE9_OP_SB_APPLY, 0 );

    if (SUCCEEDED(hr)) fe9_block_apply( sb->c.device, sb->data );
    return hr;
}

static const IDirect3DStateBlock9Vtbl fe9_sb_vtbl =
{ sb_QueryInterface, sb_AddRef, sb_Release, sb_GetDevice, sb_Capture, sb_Apply };

static HRESULT WINAPI decl_GetDeclaration( IDirect3DVertexDeclaration9 *iface,
                                           D3DVERTEXELEMENT9 *elements, UINT *count )
{
    FE9_GUARD;
    struct fe9_vertexdecl *d = decl_from( iface );

    if (!count) return D3DERR_INVALIDCALL;
    *count = d->size / sizeof(*elements);
    if (elements) memcpy( elements, d->data, d->size );
    return D3D_OK;
}

static HRESULT fe9_get_function( const void *code, UINT code_size, void *data, UINT *size )
{
    if (!size) return D3DERR_INVALIDCALL;
    if (data)
    {
        if (*size < code_size) return D3DERR_INVALIDCALL;
        memcpy( data, code, code_size );
    }
    *size = code_size;
    return D3D_OK;
}

static const IDirect3DVertexDeclaration9Vtbl fe9_decl_vtbl =
{ decl_QueryInterface, decl_AddRef, decl_Release, decl_GetDevice, decl_GetDeclaration };

static HRESULT WINAPI vs_GetFunction( IDirect3DVertexShader9 *iface, void *data, UINT *size )
{
    FE9_GUARD;
    return fe9_get_function( vs_from( iface )->data, vs_from( iface )->size, data, size );
}
static const IDirect3DVertexShader9Vtbl fe9_vs_vtbl =
{ vs_QueryInterface, vs_AddRef, vs_Release, vs_GetDevice, vs_GetFunction };

static HRESULT WINAPI ps_GetFunction( IDirect3DPixelShader9 *iface, void *data, UINT *size )
{
    FE9_GUARD;
    return fe9_get_function( ps_from( iface )->data, ps_from( iface )->size, data, size );
}
static const IDirect3DPixelShader9Vtbl fe9_ps_vtbl =
{ ps_QueryInterface, ps_AddRef, ps_Release, ps_GetDevice, ps_GetFunction };

static D3DQUERYTYPE WINAPI qry_GetType( IDirect3DQuery9 *iface ) { return qry_from( iface )->type; }

static DWORD WINAPI qry_GetDataSize( IDirect3DQuery9 *iface )
{
    uint64_t ret = 0;
    FE9_SCALAR_RET0( qry_from( iface )->c.native, FE9_OP_QUERY_GET_DATA_SIZE, &ret );
    return (DWORD)ret;
}

static HRESULT WINAPI qry_Issue( IDirect3DQuery9 *iface, DWORD flags )
{
    FE9_GUARD;
    return FE9_SCALAR( qry_from( iface )->c.native, FE9_OP_QUERY_ISSUE, flags );
}

static HRESULT WINAPI qry_GetData( IDirect3DQuery9 *iface, void *data, DWORD size, DWORD flags )
{
    FE9_GUARD;
    unsigned char bounce[128];
    HRESULT hr;

    if (!data || !size)
        return fe9_invoke( qry_from( iface )->c.native, FE9_OP_QUERY_GET_DATA,
                           FE9_ARGS( flags, size ), 2, NULL, 0, NULL, 0, NULL );
    if (size > sizeof(bounce))
        return fe9_invoke( qry_from( iface )->c.native, FE9_OP_QUERY_GET_DATA,
                           FE9_ARGS( flags, size ), 2, NULL, 0, data, size, NULL );

    hr = fe9_invoke( qry_from( iface )->c.native, FE9_OP_QUERY_GET_DATA,
                     FE9_ARGS( flags, size ), 2, NULL, 0, bounce, size, NULL );
    if (hr == S_OK) memcpy( data, bounce, size );
    return hr;
}

static const IDirect3DQuery9Vtbl fe9_qry_vtbl =
{ qry_QueryInterface, qry_AddRef, qry_Release, qry_GetDevice,
  qry_GetType, qry_GetDataSize, qry_Issue, qry_GetData };

#define FE9_SIMPLE_CREATE( pfx, IFACE, STRUCT, name )                              \
    IFACE *fe9_##name##_create( struct fe9_device *device, uint64_t native,         \
                                const void *data, UINT size )                      \
    {                                                                              \
        struct STRUCT *o = calloc( 1, sizeof(*o) );                                \
        if (!o || !(o->data = malloc( size ))) { free( o ); return NULL; }         \
        memcpy( o->data, data, size );                                             \
        o->size = size;                                                            \
        o->iface.lpVtbl = &fe9_##pfx##_vtbl;                                       \
        fe9_common_init( &o->c, device, native, pfx##_destroy );                   \
        return &o->iface;                                                          \
    }

FE9_SIMPLE_CREATE( decl, IDirect3DVertexDeclaration9, fe9_vertexdecl, vertexdecl )
FE9_SIMPLE_CREATE( vs,   IDirect3DVertexShader9,      fe9_vshader,    vertexshader )
FE9_SIMPLE_CREATE( ps,   IDirect3DPixelShader9,       fe9_pshader,    pixelshader )

DWORD *fe9_vertexdecl_fvf( IDirect3DVertexDeclaration9 *iface )
{
    return &decl_from( iface )->fvf;
}

IDirect3DStateBlock9 *fe9_stateblock_create( struct fe9_device *device, uint64_t native, struct fe9_block *block )
{
    struct fe9_stateblock *sb = calloc( 1, sizeof(*sb) );

    if (!sb) return NULL;
    sb->iface.lpVtbl = &fe9_sb_vtbl;
    sb->data = block;
    fe9_common_init( &sb->c, device, native, sb_destroy_block );
    return &sb->iface;
}

IDirect3DQuery9 *fe9_query_create( struct fe9_device *device, uint64_t native, D3DQUERYTYPE type )
{
    struct fe9_query *q = calloc( 1, sizeof(*q) );

    if (!q) return NULL;
    q->iface.lpVtbl = &fe9_qry_vtbl;
    q->type = type;
    fe9_common_init( &q->c, device, native, qry_destroy );
    return &q->iface;
}

uint64_t fe9_native_of_vertexdecl( IDirect3DVertexDeclaration9 *iface )
{
    if (!iface) return 0;
    if (iface->lpVtbl != &fe9_decl_vtbl)
    { fe9_unimplemented( "a foreign IDirect3DVertexDeclaration9 reached this device" ); return 0; }
    return decl_from( iface )->c.native;
}

uint64_t fe9_native_of_vertexshader( IDirect3DVertexShader9 *iface )
{
    if (!iface) return 0;
    if (iface->lpVtbl != &fe9_vs_vtbl)
    { fe9_unimplemented( "a foreign IDirect3DVertexShader9 reached this device" ); return 0; }
    return vs_from( iface )->c.native;
}

uint64_t fe9_native_of_pixelshader( IDirect3DPixelShader9 *iface )
{
    if (!iface) return 0;
    if (iface->lpVtbl != &fe9_ps_vtbl)
    { fe9_unimplemented( "a foreign IDirect3DPixelShader9 reached this device" ); return 0; }
    return ps_from( iface )->c.native;
}
