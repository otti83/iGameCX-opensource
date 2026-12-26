#ifndef __WINE_DXGI_D12MT_PROVIDER_H
#define __WINE_DXGI_D12MT_PROVIDER_H

#include <stdint.h>

#define DXGI_D12MT_SNAPSHOT_VERSION 1u

struct dxgi_d12mt_snapshot
{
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
};

enum dxgi_d12mt_unix_func
{
    unix_dxgi_d12mt_get_snapshot,
    unix_dxgi_d12mt_func_count,
};

struct dxgi_d12mt_snapshot_params
{
    struct dxgi_d12mt_snapshot snapshot;
    uint32_t result;
    char error[128];
};

#ifndef WINE_UNIX_LIB
BOOL dxgi_d12mt_provider_requested(void);
HRESULT dxgi_d12mt_provider_get_snapshot(struct dxgi_d12mt_snapshot *snapshot);
#endif

#endif
