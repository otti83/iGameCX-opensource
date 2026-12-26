#ifndef __WINE_SERVER_IGX_EXITDBG_H
#define __WINE_SERVER_IGX_EXITDBG_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#ifdef __APPLE__
static int igx_srv_dbg_state = -1;
static inline void igx_srv_dbg_slow( const char *fmt, long a, long b )
{
    char buf[300], msg[200]; int n; unsigned long long us;
    if (igx_srv_dbg_state < 0) { const char *e = getenv( "IGAMECX_EXITDBG" ); igx_srv_dbg_state = e && e[0] == '1'; }
    if (!igx_srv_dbg_state) return;
    us = clock_gettime_nsec_np( CLOCK_UPTIME_RAW ) / 1000;
    snprintf( msg, sizeof(msg), fmt, a, b );
    n = snprintf( buf, sizeof(buf), "[EXITDBG t=%llu.%06llu tid=srv/%#x %s]\n", (us / 1000000) % 100000, us % 1000000,
                  (unsigned)pthread_mach_thread_np( pthread_self() ), msg );
    if (n > 0) { ssize_t r = write( 2, buf, n ); (void)r; }
}
#define igx_srv_dbg( fmt, a, b ) do { if (__builtin_expect( igx_srv_dbg_state != 0, 0 )) igx_srv_dbg_slow( (fmt), (a), (b) ); } while (0)
#else
#define igx_srv_dbg( fmt, a, b ) ((void)0)
#endif
#endif
