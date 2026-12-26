#ifndef __IGXMT_WIRE_H
#define __IGXMT_WIRE_H

#include <stdint.h>

typedef uint64_t igxmt_handle;

#define IGXMT_STATIC_ASSERT(e) extern void __igxmt_static_assert(int [(e) ? 1 : -1])

#define IGXMT_FOURCC(a,b,c,d) \
    ((uint32_t)(uint8_t)(a) | ((uint32_t)(uint8_t)(b) << 8) | \
     ((uint32_t)(uint8_t)(c) << 16) | ((uint32_t)(uint8_t)(d) << 24))

#endif
