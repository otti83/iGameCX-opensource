#ifndef IGX_GUEST_ACCESSOR_SHIM_H
#define IGX_GUEST_ACCESSOR_SHIM_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/types.h>

#define IGX_PIN_READ  (1u << 0)
#define IGX_PIN_WRITE (1u << 1)

struct igx_guest_pin {
    uint64_t guest_va;
    size_t   n;
    int      rw;
    void    *bounce;
};

extern int   (*g_igx_softmmu_enabled_fn)(void);
extern void *(*g_igx_guest_pin_fn)(uint64_t, size_t, int, struct igx_guest_pin *);
extern int   (*g_igx_guest_unpin_fn)(struct igx_guest_pin *);
extern int   (*g_igx_softmmu_is_scattered_fn)(uint64_t);
extern int   (*g_igx_guest_memmove_fn)(uint64_t, uint64_t, size_t);

static inline int igx_guest_copy_between(void *dst, const void *src, size_t n)
{
    if (!g_igx_guest_memmove_fn) return -1;
    return g_igx_guest_memmove_fn((uint64_t)(uintptr_t)dst, (uint64_t)(uintptr_t)src, n);
}

static inline int igx_guest_range_scattered(const void *ptr, size_t size)
{
    if (!size || !g_igx_softmmu_enabled_fn || !g_igx_softmmu_enabled_fn() ||
        !g_igx_softmmu_is_scattered_fn)
        return 0;
    return g_igx_softmmu_is_scattered_fn((uint64_t)(uintptr_t)ptr);
}

static inline void *igx_guest_io_begin(void *guest_buf, size_t len, int rw,
                                       struct igx_guest_pin *pin)
{
    if (!g_igx_softmmu_enabled_fn || !g_igx_softmmu_enabled_fn() || !g_igx_guest_pin_fn) {
        pin->bounce = NULL;
        return guest_buf;
    }
    return g_igx_guest_pin_fn((uint64_t)(uintptr_t)guest_buf, len, rw, pin);
}

static inline void igx_guest_io_end_read(struct igx_guest_pin *pin, ssize_t valid)
{
    if (!pin->bounce) return;
    pin->n = (valid > 0) ? (size_t)valid : 0;
    if (g_igx_guest_unpin_fn) g_igx_guest_unpin_fn(pin);
}

static inline void igx_guest_io_end_write(struct igx_guest_pin *pin)
{
    if (!pin->bounce) return;
    if (g_igx_guest_unpin_fn) g_igx_guest_unpin_fn(pin);
}

#define IGX_HYBRID_WIN_LO 0x400000000000ULL
#define IGX_HYBRID_WIN_HI 0x600000000000ULL

static inline int igx_hybrid_enabled(void)
{
    static int en = -1;
    if (en < 0)
    {
        const char *e = getenv( "IGAMECX_SOFTMMU_HYBRID" );
        en = (e && e[0] == '1') ? 1 : 0;
    }
    return en;
}

static inline int igx_hybrid_in_window(uint64_t base)
{
    return base >= IGX_HYBRID_WIN_LO && base < IGX_HYBRID_WIN_HI;
}

#endif
