#ifndef __IGAMECX_XCPT_REG_RECEIPT_H
#define __IGAMECX_XCPT_REG_RECEIPT_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct igx_xcpt_reg_record
{
    uint64_t signal, fault, pc, sp;
    uint64_t x0, x1, x2, x8, x9, x10, x11, x29, x30;
};

struct igx_xcpt_reg_state
{
    int enabled;
    unsigned int once;
};

typedef ssize_t (*igx_xcpt_reg_write_fn)( int, const void *, size_t );

static inline int igx_xcpt_reg_append_text( char **p, const char *end, const char *text )
{
    while (*text)
    {
        if (*p == end) return 0;
        *(*p)++ = *text++;
    }
    return 1;
}

static inline int igx_xcpt_reg_append_hex( char **p, const char *end, uint64_t value )
{
    static const char digits[] = "0123456789abcdef";
    int shift;

    if (!igx_xcpt_reg_append_text( p, end, "0x" )) return 0;
    for (shift = 60; shift >= 0; shift -= 4)
    {
        if (*p == end) return 0;
        *(*p)++ = digits[(value >> shift) & 15];
    }
    return 1;
}

static inline size_t igx_xcpt_reg_format( char *buffer, size_t capacity,
                                          const struct igx_xcpt_reg_record *r )
{
    char *p = buffer;
    const char *end = buffer + capacity;
#define IGX_FIELD(name, value) \
    do { if (!igx_xcpt_reg_append_text( &p, end, " " name "=" ) || \
              !igx_xcpt_reg_append_hex( &p, end, (value) )) return 0; } while (0)

    if (!igx_xcpt_reg_append_text( &p, end, "[iGameCX XCPT-REG]" )) return 0;
    IGX_FIELD( "sig", r->signal );
    IGX_FIELD( "fault", r->fault );
    IGX_FIELD( "pc", r->pc );
    IGX_FIELD( "sp", r->sp );
    IGX_FIELD( "x0", r->x0 );
    IGX_FIELD( "x1", r->x1 );
    IGX_FIELD( "x2", r->x2 );
    IGX_FIELD( "x8", r->x8 );
    IGX_FIELD( "x9", r->x9 );
    IGX_FIELD( "x10", r->x10 );
    IGX_FIELD( "x11", r->x11 );
    IGX_FIELD( "x29", r->x29 );
    IGX_FIELD( "x30", r->x30 );
    if (p == end) return 0;
    *p++ = '\n';
#undef IGX_FIELD
    return p - buffer;
}

static inline int igx_xcpt_reg_emit( struct igx_xcpt_reg_state *state,
                                     const struct igx_xcpt_reg_record *record,
                                     igx_xcpt_reg_write_fn write_fn, int fd )
{
    unsigned int expected = 0;
    char buffer[512];
    size_t length;
    int saved_errno;

    if (!state->enabled) return 0;
    if (!__atomic_compare_exchange_n( &state->once, &expected, 1, 0,
                                      __ATOMIC_RELAXED, __ATOMIC_RELAXED )) return 0;
    length = igx_xcpt_reg_format( buffer, sizeof(buffer), record );
    if (!length) return -1;
    saved_errno = errno;
    write_fn( fd, buffer, length );
    errno = saved_errno;
    return 1;
}

#endif
