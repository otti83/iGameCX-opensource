#ifndef __WINE_IGAMECX_CHILD_FRAME_H
#define __WINE_IGAMECX_CHILD_FRAME_H

#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

#define IGX_CF_MAGIC              0x49474643u
#define IGX_CF_VERSION            1u
#define IGX_CF_HEADER_BYTES       256u
#define IGX_CF_SLOT_BYTES         128u
#define IGX_CF_SLOT_COUNT         3u
#define IGX_CF_CAP_WIDTH          512u
#define IGX_CF_CAP_HEIGHT         512u
#define IGX_CF_SLOT_CAPACITY      (IGX_CF_CAP_WIDTH * IGX_CF_CAP_HEIGHT * 4u)
#define IGX_CF_FIXED_BYTES        (IGX_CF_HEADER_BYTES + IGX_CF_SLOT_COUNT * IGX_CF_SLOT_BYTES)
#define IGX_CF_TOTAL_BYTES        (IGX_CF_FIXED_BYTES + IGX_CF_SLOT_COUNT * IGX_CF_SLOT_CAPACITY)

enum igx_cf_lifecycle { IGX_CF_LIFE_INIT = 0, IGX_CF_LIFE_READY = 1,
                        IGX_CF_LIFE_END = 2, IGX_CF_LIFE_ORPHANED = 3 };
enum igx_cf_producer_state { IGX_CF_PRODUCER_NONE = 0, IGX_CF_PRODUCER_CLAIMING = 1,
                             IGX_CF_PRODUCER_ACTIVE = 2, IGX_CF_PRODUCER_ENDED = 3 };
enum igx_cf_slot_state { IGX_CF_SLOT_FREE = 0, IGX_CF_SLOT_WRITING = 1,
                         IGX_CF_SLOT_READY = 2, IGX_CF_SLOT_READING = 3 };
enum igx_cf_format { IGX_CF_FORMAT_BGRA8_UNORM = 1 };
enum igx_cf_color_space { IGX_CF_COLOR_SRGB = 1 };
enum igx_cf_alpha_mode { IGX_CF_ALPHA_OPAQUE = 1 };
enum igx_cf_orientation { IGX_CF_ORIENTATION_TOP_LEFT = 1 };

struct igx_cf_header_v1
{
    uint32_t magic, version, header_bytes, total_bytes;
    uint64_t session_epoch, session_cookie;
    _Atomic(uint32_t) lifecycle, producer_state;
    uint32_t slot_count, cap_width, cap_height, slot_capacity;
    uint32_t producer_pid, producer_generation;
    uint64_t producer_cookie;
    _Atomic(uint64_t) heartbeat, produced, consumed, dropped, rejected, failed_swap, stale;
    uint8_t reserved[128];
};

struct igx_cf_slot_v1
{
    _Atomic(uint32_t) state;
    uint32_t descriptor_bytes;
    _Atomic(uint64_t) advertised_sequence;
    uint64_t session_epoch, producer_cookie, sequence;
    uint32_t producer_pid, producer_generation, frame_generation, window_handle;
    uint32_t width, height, row_bytes, payload_bytes;
    uint32_t format, color_space, alpha_mode, orientation;
    uint32_t client_width, client_height, crc32, payload_offset;
    uint32_t payload_capacity;
    uint8_t reserved[20];
};

struct igx_cf_copy
{
    uint64_t session_epoch, session_cookie, sequence;
    uint32_t producer_generation, frame_generation, window_handle;
    uint32_t width, height, row_bytes, payload_bytes;
    uint32_t format, orientation, crc32, lifecycle;
};

_Static_assert(sizeof(_Atomic(uint32_t)) == 4, "shared atomic u32 ABI");
_Static_assert(sizeof(_Atomic(uint64_t)) == 8, "shared atomic u64 ABI");
_Static_assert(sizeof(struct igx_cf_header_v1) == IGX_CF_HEADER_BYTES, "child frame header ABI");
_Static_assert(sizeof(struct igx_cf_slot_v1) == IGX_CF_SLOT_BYTES, "child frame slot ABI");
_Static_assert(offsetof(struct igx_cf_header_v1, lifecycle) % 4 == 0, "lifecycle alignment");
_Static_assert(offsetof(struct igx_cf_header_v1, heartbeat) % 8 == 0, "counter alignment");
_Static_assert(offsetof(struct igx_cf_slot_v1, advertised_sequence) % 8 == 0, "sequence alignment");

static inline struct igx_cf_slot_v1 *igx_cf_slot(struct igx_cf_header_v1 *h, uint32_t index)
{
    return (struct igx_cf_slot_v1 *)((uint8_t *)h + IGX_CF_HEADER_BYTES + index * IGX_CF_SLOT_BYTES);
}

static inline uint32_t igx_cf_crc32(const void *bytes, size_t count)
{
    const uint8_t *p = bytes;
    uint32_t crc = 0xffffffffu;
    size_t i;
    for (i = 0; i < count; ++i)
    {
        unsigned int bit;
        crc ^= p[i];
        for (bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(crc & 1));
    }
    return ~crc;
}

#endif
