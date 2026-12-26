#ifndef __IGAMECX_SHARED_SURFACE_MACH_H
#define __IGAMECX_SHARED_SURFACE_MACH_H

#include <mach/mach.h>
#include <stddef.h>
#include <stdint.h>

#define IGX_SHARED_BROKER_CREATE 0x69534701
#define IGX_SHARED_BROKER_OPEN   0x69534702
#define IGX_SHARED_BROKER_RESULT 0x69534703
#define IGX_SHARED_BROKER_NAME_FORMAT "igamecx.surface.%016llx"

struct igx_shared_create_message {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t port;
    uint64_t lease;
};
struct igx_shared_open_message {
    mach_msg_header_t header;
    uint64_t lease;
};
struct igx_shared_simple_reply {
    mach_msg_header_t header;
    uint32_t status;
};
struct igx_shared_open_reply {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t port;
    uint32_t status;
};

_Static_assert(sizeof(struct igx_shared_create_message) == 48, "Mach create size");
_Static_assert(offsetof(struct igx_shared_create_message, lease) == 40, "Mach create lease");
_Static_assert(sizeof(struct igx_shared_open_message) == 32, "Mach open size");
_Static_assert(sizeof(struct igx_shared_simple_reply) == 28, "Mach simple reply size");
_Static_assert(sizeof(struct igx_shared_open_reply) == 44, "Mach open reply size");
_Static_assert(offsetof(struct igx_shared_open_reply, status) == 40, "Mach open status");

#endif
