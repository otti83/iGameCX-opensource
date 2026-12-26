#ifndef IGAMECX_WINEIOS_ZONE_H
#define IGAMECX_WINEIOS_ZONE_H

#if defined(__APPLE__) && TARGET_OS_IPHONE
#include <malloc/malloc.h>
static inline malloc_zone_t *igamecx_wineios_zone(void)
{
    static malloc_zone_t *zone;
#ifdef __WINE_IGX_SLOT_HEAP_H
    if (!zone) zone = igx_slot_zone();
#endif
    if (!zone)
    {
        malloc_zone_t *z = malloc_create_zone(0, 0);
        if (z) {
            malloc_set_zone_name(z, "iGameCX-wineios");
            zone = z;
        }
    }
    return zone;
}
#define malloc(sz)         malloc_zone_malloc( igamecx_wineios_zone(), (sz) )
#define calloc(n, sz)      malloc_zone_calloc( igamecx_wineios_zone(), (n), (sz) )
#define realloc(p, sz)     malloc_zone_realloc( igamecx_wineios_zone(), (p), (sz) )
#endif

#endif
