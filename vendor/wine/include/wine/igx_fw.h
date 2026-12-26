#ifndef __WINE_IGX_FW_H
#define __WINE_IGX_FW_H

#include <dlfcn.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 1024
#endif

static inline int igx_fw_map( const char *path, const char *fwdir, char *out, size_t outlen )
{
    const char *leaf;
    char stem[256], name[300];
    size_t n;
    int in_unix_dir;

    if (!path || !fwdir || !*fwdir) return 0;
    leaf = strrchr( path, '/' );
    in_unix_dir = strstr( path, "/aarch64-unix/" ) != NULL;
    leaf = leaf ? leaf + 1 : path;
    n = strlen( leaf );
    if (!n || n >= sizeof(stem)) return 0;
    memcpy( stem, leaf, n + 1 );
    if (n > 15 && !strcmp( stem + n - 15, ".dll.text.dylib" ))
    {
        stem[n - 15] = 0;
        snprintf( name, sizeof(name), "winetext-%s", stem );
    }
    else
    {
        if (n > 6 && !strcmp( stem + n - 6, ".dylib" )) stem[n - 6] = 0;
        else if (n > 3 && !strcmp( stem + n - 3, ".so" )) stem[n - 3] = 0;
        else return 0;
        if (!strncmp( stem, "igxpack-", 8 )) snprintf( name, sizeof(name), "%s", stem );
        else if (!strncmp( stem, "lib", 3 ) && !in_unix_dir)
        {
            char *s, *d;
            for (s = d = stem + 3; *s; s++) if (*s != '.') *d++ = *s;
            *d = 0;
            snprintf( name, sizeof(name), "%s", stem + 3 );
        }
        else snprintf( name, sizeof(name), "wineunix-%s", stem );
    }
    return (size_t)snprintf( out, outlen, "%s/%s.framework/%s", fwdir, name, name ) < outlen;
}

static inline const char *igx_fw_resolve( const char *path, char *buf, size_t buflen )
{
    const char *fwdir = getenv( "IGAMECX_FW_DIR" );
    if (!fwdir || !*fwdir || !path) return NULL;
    if (igx_fw_map( path, fwdir, buf, buflen ) && access( buf, R_OK ) == 0) return buf;
    return NULL;
}

static inline const char *igx_cpu_backend_path( const char *path, char *buf, size_t buflen )
{
    static const char fex[] = "libigamecx-fex.dylib", b64_64[] = "libigamecx-box64.dylib", b64_32[] = "libigamecx-box64-32.dylib";
    const char *sel = getenv( "IGAMECX_CPU_BACKEND" ), *leaf, *b64, *gb;
    size_t b64_len;
    size_t dir;
    if (!path || !sel || !*sel || !strcmp( sel, "fex" )) return path;
    leaf = strrchr( path, '/' );
    leaf = leaf ? leaf + 1 : path;
    if (strcmp( leaf, fex )) return path;
    if (strcmp( sel, "box64" ))
    {
        fprintf( stderr, "[iGameCX] IGAMECX_CPU_BACKEND=%s is not a CPU backend (fex|box64); no CPU bridge loaded\n", sel );
        return NULL;
    }
    gb = getenv( "IGAMECX_GUEST_BASE" );
    if (gb && *gb) { b64 = b64_32; b64_len = sizeof(b64_32); }
    else { b64 = b64_64; b64_len = sizeof(b64_64); }
    dir = (size_t)(leaf - path);
    if (dir + b64_len > buflen) return NULL;
    memcpy( buf, path, dir );
    memcpy( buf + dir, b64, b64_len );
    return buf;
}

static inline void *igx_dlopen( const char *path, int flags )
{
    char buf[PATH_MAX], sel[PATH_MAX];
    const char *fw, *req = igx_cpu_backend_path( path, sel, sizeof(sel) );
    if (!req) return NULL;
    fw = igx_fw_resolve( req, buf, sizeof(buf) );
    return dlopen( fw ? fw : req, flags );
}

#endif
