#ifndef __WINE_IGX_SLOT_HEAP_H
#define __WINE_IGX_SLOT_HEAP_H

#if defined(__APPLE__) && !defined(_WIN32) && !defined(__ASSEMBLER__)

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "igx_slot_env.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _malloc_zone_t malloc_zone_t;
extern void *malloc_zone_malloc( malloc_zone_t *zone, size_t size );
extern void *malloc_zone_calloc( malloc_zone_t *zone, size_t count, size_t size );
extern void *malloc_zone_memalign( malloc_zone_t *zone, size_t align, size_t size );

static inline __attribute__((unused)) malloc_zone_t *igx_slot_zone( void )
{
    static malloc_zone_t *zone;
    static int known;
    if (!__atomic_load_n( &known, __ATOMIC_ACQUIRE ))
    {
        int slot = igx_self_slot();
        void *(*host)( int ) = slot > 0 ? (void *(*)( int ))(dlsym)( RTLD_DEFAULT, "igx_host_slot_zone" ) : NULL;
        __atomic_store_n( &zone, host ? (malloc_zone_t *)host( slot ) : NULL, __ATOMIC_RELAXED );
        __atomic_store_n( &known, 1, __ATOMIC_RELEASE );
    }
    return __atomic_load_n( &zone, __ATOMIC_RELAXED );
}

static inline __attribute__((unused)) void *igx_slot_malloc( size_t size )
{
    malloc_zone_t *zone = igx_slot_zone();
    return zone ? malloc_zone_malloc( zone, size ) : malloc( size );
}

static inline __attribute__((unused)) void *igx_slot_calloc( size_t count, size_t size )
{
    malloc_zone_t *zone = igx_slot_zone();
    return zone ? malloc_zone_calloc( zone, count, size ) : calloc( count, size );
}

static inline __attribute__((unused)) void *igx_slot_realloc( void *ptr, size_t size )
{
    malloc_zone_t *zone;
    if (!ptr && (zone = igx_slot_zone())) return malloc_zone_malloc( zone, size );
    return realloc( ptr, size );
}

static inline __attribute__((unused)) int igx_slot_posix_memalign( void **ret, size_t align, size_t size )
{
    malloc_zone_t *zone = igx_slot_zone();
    void *ptr;
    if (!zone) return posix_memalign( ret, align, size );
    if (align < sizeof(void *) || (align & (align - 1))) return EINVAL;
    if (!(ptr = malloc_zone_memalign( zone, align, size ))) return ENOMEM;
    *ret = ptr;
    return 0;
}

static inline __attribute__((unused)) char *igx_slot_strdup( const char *str )
{
    size_t len = strlen( str ) + 1;
    char *ret = (char *)igx_slot_malloc( len );
    if (ret) memcpy( ret, str, len );
    return ret;
}

typedef void *(*igx_host_slot_mmap_fn)( int slot, void *addr, size_t size, int prot, int flags, int fd, off_t offset );
typedef int (*igx_host_slot_munmap_fn)( int slot, void *addr, size_t size );

static inline __attribute__((unused)) void *igx_slot_mmap( void *addr, size_t size, int prot, int flags, int fd, off_t offset )
{
    static igx_host_slot_mmap_fn host;
    int slot = igx_self_slot();
    if (slot > 0 && !host) host = (igx_host_slot_mmap_fn)(dlsym)( RTLD_DEFAULT, "igx_host_slot_mmap" );
    return host ? host( slot, addr, size, prot, flags, fd, offset ) : mmap( addr, size, prot, flags, fd, offset );
}

static inline __attribute__((unused)) int igx_slot_munmap( void *addr, size_t size )
{
    static igx_host_slot_munmap_fn host;
    int slot = igx_self_slot();
    if (slot > 0 && !host) host = (igx_host_slot_munmap_fn)(dlsym)( RTLD_DEFAULT, "igx_host_slot_munmap" );
    return host ? host( slot, addr, size ) : munmap( addr, size );
}

enum igx_slot_object_kind
{
    IGX_SLOT_AUDIO,
    IGX_SLOT_SWAPCHAIN,
    IGX_SLOT_OBJECT,
    IGX_SLOT_FENCE,
    IGX_SLOT_GL_CONTEXT,
    IGX_SLOT_CONTEXT,
    IGX_SLOT_QUEUE,
    IGX_SLOT_D3D9_DEVICE,
    IGX_SLOT_DEVICE,
    IGX_SLOT_PARENT
};

static inline __attribute__((unused)) uint64_t igx_slot_own( void *object, int kind, void (*release)( void * ) )
{
    int slot = igx_self_slot();
    if (slot > 0 && object)
    {
        static void (*host)( int, void *, int, void (*)( void * ) );
        if (!host) host = (void (*)( int, void *, int, void (*)( void * ) ))(dlsym)( RTLD_DEFAULT, "igx_host_slot_own" );
        if (host) host( slot, object, kind, release );
    }
    return (uint64_t)(uintptr_t)object;
}

static inline __attribute__((unused)) void igx_slot_disown( uint64_t object )
{
    int slot = igx_self_slot();
    if (slot > 0 && object)
    {
        static void (*host)( int, void * );
        if (!host) host = (void (*)( int, void * ))(dlsym)( RTLD_DEFAULT, "igx_host_slot_disown" );
        if (host) host( slot, (void *)(uintptr_t)object );
    }
}

static inline __attribute__((unused)) unsigned int igx_slot_owned( int kind, void **objects, unsigned int max )
{
    int slot = igx_self_slot();
    unsigned int (*host)( int, int, void **, unsigned int ) = slot > 0 ?
        (unsigned int (*)( int, int, void **, unsigned int ))(dlsym)( RTLD_DEFAULT, "igx_host_slot_owned" ) : NULL;
    return host ? host( slot, kind, objects, max ) : 0;
}

#ifdef __cplusplus
}
#endif

#endif
#endif
