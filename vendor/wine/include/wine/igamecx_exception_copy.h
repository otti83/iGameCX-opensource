#ifndef __WINE_IGAMECX_EXCEPTION_COPY_H
#define __WINE_IGAMECX_EXCEPTION_COPY_H

#define IGX_EXCEPTION_COPY_VERSION 2
#define IGX_EXCEPTION_COPY_SIZE 1024
#define IGX_EXCEPTION_COPY_GUEST_FRAME 1
#define IGX_EXCEPTION_COPY_LOCAL_RECORD 2
#define IGX_EXCEPTION_COPY_PASS_TO_GUEST 1
#define IGX_EXCEPTION_COPY_RAISE 2
#define IGX_EXCEPTION_COPY_MARKER "IGX-WOW64-EXCEPTION-COPY-V2-1024"

struct igx_exception_copy_token
{
    ULONG version, size;
    ULONG guest_dst, dst_size;
    ULONG64 guest_base, host_dst;
    ULONG context_offset, context_size, context_length, flags;
    ULONG fingerprint_valid, fingerprint_match;
    ULONG writer, caller;
    ULONG64 opaque[120];
};

struct igx_exception_copy_call
{
    ULONG phase, version, size, reserved;
    ULONG64 token;
};

C_ASSERT( sizeof(struct igx_exception_copy_token) == IGX_EXCEPTION_COPY_SIZE );
C_ASSERT( offsetof(struct igx_exception_copy_token, opaque) == 64 );
C_ASSERT( offsetof(struct igx_exception_copy_token, writer) == 56 );
C_ASSERT( offsetof(struct igx_exception_copy_token, caller) == 60 );
C_ASSERT( sizeof(struct igx_exception_copy_call) == 24 );
C_ASSERT( offsetof(struct igx_exception_copy_call, token) == 16 );
#endif
