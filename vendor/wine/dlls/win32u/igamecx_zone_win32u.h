#ifndef IGAMECX_ZONE_WIN32U_H
#define IGAMECX_ZONE_WIN32U_H

#if defined(__APPLE__) && TARGET_OS_IPHONE
#include <malloc/malloc.h>
static inline malloc_zone_t *igamecx_zone_win32u(void)
{
    static malloc_zone_t *zone;
#ifdef __WINE_IGX_SLOT_HEAP_H
    if (!zone) zone = igx_slot_zone();
#endif
    if (!zone)
    {
        malloc_zone_t *z = malloc_create_zone(0, 0);
        if (z) {
            malloc_set_zone_name(z, "iGameCX-win32u");
            zone = z;
        }
    }
    return zone;
}
#define malloc(sz)         malloc_zone_malloc( igamecx_zone_win32u(), (sz) )
#define calloc(n, sz)      malloc_zone_calloc( igamecx_zone_win32u(), (n), (sz) )
#define realloc(p, sz)     malloc_zone_realloc( igamecx_zone_win32u(), (p), (sz) )
#endif

#endif
