#ifndef __WINE_IGX_SLOT_ENV_H
#define __WINE_IGX_SLOT_ENV_H

#if defined(__APPLE__) && !defined(_WIN32) && !defined(__ASSEMBLER__)

#include <stdint.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <dlfcn.h>
#include <signal.h>
#include <pthread.h>
#include <assert.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef const char *(*igx_host_slot_getenv_fn)( int slot, const char *name, int *found );
typedef int (*igx_host_slot_setenv_fn)( int slot, const char *name, const char *value );
typedef int (*igx_host_slot_sigaction_fn)( int slot, int sig, const struct sigaction *act, struct sigaction *old );
typedef void *(*igx_host_slot_dlsym_fn)( int slot, const char *name );
typedef void (*igx_host_slot_thread_enter_fn)( int slot );
typedef void (*igx_host_slot_fatal_exit_fn)( int slot, int status );

static inline __attribute__((unused)) int igx_self_slot( void )
{
    static int slot = -1;
    if (slot < 0)
    {
        Dl_info info;
        int s = 0;
        if (dladdr( (const void *)&igx_self_slot, &info ) && info.dli_fname)
        {
            const char *p = info.dli_fname, *hit;
            while ((hit = strstr( p, "-igxs" )))
            {
                const char *d = hit + 5;
                int v = 0, digits = 0;
                while (*d >= '0' && *d <= '9' && digits < 3) { v = v * 10 + (*d - '0'); d++; digits++; }
                if (digits && (*d == '/' || !strncmp( d, ".framework", 10 ))) s = v;
                p = hit + 5;
            }
        }
        slot = s;
    }
    return slot;
}

static inline __attribute__((unused)) char *igx_slot_getenv( const char *name )
{
    int slot = igx_self_slot();
    if (slot > 0)
    {
        static igx_host_slot_getenv_fn host;
        int found = 0;
        const char *v;
        if (!host) host = (igx_host_slot_getenv_fn)dlsym( RTLD_DEFAULT, "igx_host_slot_getenv" );
        if (host)
        {
            v = host( slot, name, &found );
            if (found) return (char *)(uintptr_t)v;
        }
    }
    return getenv( name );
}

static inline __attribute__((unused)) int igx_slot_setenv( const char *name, const char *value, int overwrite )
{
    int slot = igx_self_slot();
    if (slot > 0)
    {
        static igx_host_slot_setenv_fn host;
        if (!host) host = (igx_host_slot_setenv_fn)dlsym( RTLD_DEFAULT, "igx_host_slot_setenv" );
        if (!overwrite && igx_slot_getenv( name )) return 0;
        return host ? host( slot, name, value ) : -1;
    }
    return setenv( name, value, overwrite );
}

static inline __attribute__((unused)) int igx_slot_unsetenv( const char *name )
{
    int slot = igx_self_slot();
    if (slot > 0)
    {
        static igx_host_slot_setenv_fn host;
        if (!host) host = (igx_host_slot_setenv_fn)dlsym( RTLD_DEFAULT, "igx_host_slot_setenv" );
        return host ? host( slot, name, NULL ) : -1;
    }
    return unsetenv( name );
}

static inline __attribute__((unused)) int igx_slot_sigaction( int sig, const struct sigaction *act, struct sigaction *old )
{
    static igx_host_slot_sigaction_fn host;
    static int looked;
    if (!looked) { host = (igx_host_slot_sigaction_fn)dlsym( RTLD_DEFAULT, "igx_host_slot_sigaction" ); looked = 1; }
    if (host) return host( igx_self_slot(), sig, act, old );
    return sigaction( sig, act, old );
}

static inline __attribute__((unused)) void *igx_slot_dlsym( void *handle, const char *name )
{
    int slot;
    if (handle == RTLD_DEFAULT && (slot = igx_self_slot()) > 0)
    {
        static igx_host_slot_dlsym_fn host;
        if (!host) host = (igx_host_slot_dlsym_fn)dlsym( RTLD_DEFAULT, "igx_host_slot_dlsym" );
        if (host) return host( slot, name );
    }
    return dlsym( handle, name );
}

static inline __attribute__((unused)) int igx_slot_per_slot_name( const char *leaf )
{
    static const char *const names[] = { "igamecx-fex", "igamecx-box64", "igamecx-box64-32", "FEXCore",
                                         "libigamecx-fex.dylib", "libigamecx-box64.dylib", "libigamecx-box64-32.dylib",
                                         "libFEXCore.dylib" };
    unsigned int i;
    if (!strncmp( leaf, "wineunix-", 9 )) return strcmp( leaf, "wineunix-libwineserver" ) != 0;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) if (!strcmp( leaf, names[i] )) return 1;
    return 0;
}

static inline __attribute__((unused)) void *igx_slot_dlopen( const char *path, int flags )
{
    int slot = path ? igx_self_slot() : 0;
    char buf[1024];
    if (slot > 0)
    {
        const char *fw = strstr( path, ".framework/" ), *leaf = strrchr( path, '/' );
        flags = (flags & ~RTLD_GLOBAL) | RTLD_LOCAL;
        leaf = leaf ? leaf + 1 : path;
        if (fw && !strstr( path, "-igxs" ))
        {
            const char *dirstart = fw;
            char name[256];
            size_t n;
            while (dirstart > path && dirstart[-1] != '/') dirstart--;
            n = (size_t)(fw - dirstart);
            if (n < sizeof(name))
            {
                memcpy( name, dirstart, n ); name[n] = 0;
                if (igx_slot_per_slot_name( name ) &&
                    (size_t)snprintf( buf, sizeof(buf), "%.*s%s-igxs%d.framework/%s-igxs%d", (int)(dirstart - path),
                                      path, name, slot, name, slot ) < sizeof(buf))
                    path = buf;
            }
        }
        else if (!fw && igx_slot_per_slot_name( leaf ))
        {
            const char *dir = igx_slot_getenv( "IGAMECX_SLOT_FRAMEWORKS" );
            if (dir && *dir && (size_t)snprintf( buf, sizeof(buf), "%s/%s", dir, leaf ) < sizeof(buf)) path = buf;
        }
        else if (!fw && (!strchr( path, '/' ) || !strncmp( path, "@rpath/", 7 )))
        {
            Dl_info info;
            const char *slash;
            if (dladdr( (const void *)igx_slot_dlopen, &info ) && info.dli_fname &&
                (slash = strrchr( info.dli_fname, '/' )) &&
                (size_t)snprintf( buf, sizeof(buf), "%.*s/%s", (int)(slash - info.dli_fname), info.dli_fname,
                                  leaf ) < sizeof(buf) &&
                !access( buf, F_OK ))
                path = buf;
        }
    }
    return dlopen( path, flags );
}

static inline __attribute__((unused, noreturn)) void igx_slot_exit_common( int status, int immediate )
{
    int slot = igx_self_slot();
    if (slot > 0)
    {
        igx_host_slot_fatal_exit_fn host = (igx_host_slot_fatal_exit_fn)dlsym( RTLD_DEFAULT, "igx_host_slot_fatal_exit" );
        if (host) host( slot, status );
        for (;;) pause();
    }
    if (immediate) _exit( status );
    exit( status );
}
static inline __attribute__((unused, noreturn)) void igx_slot_exit( int status ) { igx_slot_exit_common( status, 0 ); }
static inline __attribute__((unused, noreturn)) void igx_slot__exit( int status ) { igx_slot_exit_common( status, 1 ); }

static inline __attribute__((unused, noreturn)) void igx_slot_abort( void )
{
    if (igx_self_slot() > 0) igx_slot_exit_common( (int)0x80000101 , 1 );
    abort();
}
#ifndef NDEBUG
static inline __attribute__((unused, noreturn)) void igx_slot_assert_rtn( const char *func, const char *file, int line, const char *expr )
{
    if (igx_self_slot() > 0)
    {
        fprintf( stderr, "Assertion failed: (%s), function %s, file %s, line %d.\n", expr, func ? func : "?", file, line );
        igx_slot_abort();
    }
    __assert_rtn( func, file, line, expr );
}
#endif

static inline __attribute__((unused)) void igx_slot_thread_enter( void )
{
    static igx_host_slot_thread_enter_fn host;
    static int looked;
    if (!looked) { host = (igx_host_slot_thread_enter_fn)dlsym( RTLD_DEFAULT, "igx_host_slot_thread_enter" ); looked = 1; }
    if (host) host( igx_self_slot() );
}

static inline __attribute__((unused)) int igx_slot_pthread_create( pthread_t *thread, const pthread_attr_t *attr,
                                                                 void *(*start)(void *), void *arg )
{
    int slot = igx_self_slot();
    if (slot > 0)
    {
        int (*host)( int, pthread_t *, const pthread_attr_t *, void *(*)(void *), void * ) =
            (int (*)( int, pthread_t *, const pthread_attr_t *, void *(*)(void *), void * ))
                dlsym( RTLD_DEFAULT, "igx_host_slot_pthread_create" );
        if (host) return host( slot, thread, attr, start, arg );
    }
    return pthread_create( thread, attr, start, arg );
}

static inline __attribute__((unused)) int igx_slot_pthread_key_create( pthread_key_t *key, void (*destructor)( void * ) )
{
    int slot = igx_self_slot(), ret = pthread_key_create( key, destructor );
    if (!ret && slot > 0)
    {
        void (*host)( int, pthread_key_t ) = (void (*)( int, pthread_key_t ))dlsym( RTLD_DEFAULT, "igx_host_slot_note_key" );
        if (host) host( slot, *key );
    }
    return ret;
}

#ifdef __cplusplus
}
namespace std { using ::igx_slot_getenv; using ::igx_slot_exit; using ::igx_slot_abort; }
#endif

#define getenv(n) igx_slot_getenv(n)
#define setenv(n, v, o) igx_slot_setenv(n, v, o)
#define unsetenv(n) igx_slot_unsetenv(n)
#define sigaction(s, a, o) igx_slot_sigaction(s, a, o)
#define dlsym(h, n) igx_slot_dlsym(h, n)
#define dlopen(p, f) igx_slot_dlopen(p, f)
#define exit(s) igx_slot_exit(s)
#define _exit(s) igx_slot__exit(s)
#define abort() igx_slot_abort()
#ifndef NDEBUG
#define __assert_rtn(f, n, l, e) igx_slot_assert_rtn(f, n, l, e)
#endif
#define pthread_key_create(k, d) igx_slot_pthread_key_create(k, d)

#if defined(WINE_UNIX_LIB) || defined(IGX_SLOT_HEAP_ALL)
#include "igx_slot_heap.h"
#include <malloc/_malloc.h>
#define malloc(n) igx_slot_malloc(n)
#define calloc(c, n) igx_slot_calloc(c, n)
#define realloc(p, n) igx_slot_realloc(p, n)
#define posix_memalign(r, a, n) igx_slot_posix_memalign(r, a, n)
#undef strdup
#define strdup(s) igx_slot_strdup(s)
#define mmap(a, n, p, f, d, o) igx_slot_mmap(a, n, p, f, d, o)
#define munmap(a, n) igx_slot_munmap(a, n)
#endif

#if defined(WINE_UNIX_LIB) && !defined(_NTSYSTEM_)
#ifdef __cplusplus
extern "C" {
#endif
extern int igx_unix_mutex_lock( pthread_mutex_t * );
extern int igx_unix_mutex_trylock( pthread_mutex_t * );
extern int igx_unix_mutex_unlock( pthread_mutex_t * );
#ifdef __cplusplus
}
#endif
#define pthread_mutex_lock(m) igx_unix_mutex_lock(m)
#define pthread_mutex_trylock(m) igx_unix_mutex_trylock(m)
#define pthread_mutex_unlock(m) igx_unix_mutex_unlock(m)
#endif

#endif
#endif
