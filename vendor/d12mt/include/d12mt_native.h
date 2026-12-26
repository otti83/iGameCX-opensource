// SPDX-License-Identifier: MIT
#ifndef D12MT_NATIVE_H
#define D12MT_NATIVE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct d12mt_event d12mt_event;

d12mt_event *d12mt_event_create(void);
void d12mt_event_destroy(d12mt_event *event);
void d12mt_event_signal(d12mt_event *event);
void d12mt_event_reset(d12mt_event *event);
int d12mt_event_wait(d12mt_event *event, uint32_t timeout_ms);

#define D12MT_ADAPTER_SNAPSHOT_VERSION 1u
typedef struct d12mt_adapter_snapshot {
    uint32_t size;
    uint32_t version;
    uint32_t luid_low;
    int32_t luid_high;
    uint64_t registry_id;
    uint64_t budget_bytes;
    uint64_t current_usage_bytes;
    uint64_t shared_capacity_bytes;
    uint32_t unified_memory;
    uint32_t reserved;
    char name_utf8[128];
} d12mt_adapter_snapshot;

int d12mt_get_default_adapter_snapshot(d12mt_adapter_snapshot *snapshot);

#ifdef __cplusplus
}
#endif

#endif
