#ifndef __WINE_IGAMECX_GUEST_PTR_H
#define __WINE_IGAMECX_GUEST_PTR_H

#include <stdlib.h>

static inline unsigned long long igamecx_guest_base32(void)
{
    static unsigned long long base;
    static int resolved;

    if (!resolved)
    {
        const char *env = getenv( "IGAMECX_GUEST_BASE" );
        base = (env && *env) ? strtoull( env, NULL, 16 ) : 0;
        resolved = 1;
    }
    return base;
}

static inline void *igamecx_guest_to_host32( unsigned int addr )
{
    return addr ? (void *)(unsigned long)(igamecx_guest_base32() + addr) : NULL;
}

static inline void *igamecx_winevulkan_client_handle_to_host( unsigned long long handle )
{
    unsigned long long base = igamecx_guest_base32();

    if (!handle) return NULL;
    if (!base || handle > 0xffffffffull) return (void *)(unsigned long)handle;
    if (base > ~0ull - handle) return NULL;
    return (void *)(unsigned long)(base + handle);
}

#endif
