// SPDX-License-Identifier: MIT
#ifndef D12MT_HOST_MEMORY_ABI_H
#define D12MT_HOST_MEMORY_ABI_H

#include <stddef.h>
#include <stdint.h>

#define D12MT_HOST_MEMORY_VERSION 1u

#define D12MT_HOST_MEMORY_GUID \
    { 0x6f0c9a52, 0x3d1e, 0x4b7a, { 0x9e, 0x64, 0x0b, 0x8f, 0x5c, 0x2a, 0x7d, 0x41 } }

struct d12mt_host_memory
{
    uint32_t struct_size;
    uint32_t version;
    void *context;
    void *(*allocate)(void *context, size_t bytes);
    void (*release)(void *context, void *address, size_t bytes);
};

struct d12mt_host_memory_stats
{
    uint32_t struct_size;
    uint32_t version;
    uint64_t live_bytes;
    uint64_t live_buffers;
    uint64_t made;
    uint64_t declined;
};

#endif
