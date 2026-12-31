// SPDX-License-Identifier: MIT
#ifndef D12MT_PRESENT_H
#define D12MT_PRESENT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define D12MT_STATUS_DRAWABLE_UNAVAILABLE ((HRESULT)0x0D12A001L)

#define D12MT_STATUS_SURFACE_CHANGED ((HRESULT)0x0D12A002L)

#define D12MT_ABI_VERSION_MAKE(major, minor) (((uint32_t)(major) << 16) | (uint32_t)(minor))
#define D12MT_ABI_VERSION_M1 D12MT_ABI_VERSION_MAKE(1, 0)
#define D12MT_ABI_VERSION_M2_PRESENT D12MT_ABI_VERSION_MAKE(1, 1)

uint32_t d12mt_abi_version(void);

typedef struct d12mt_swapchain d12mt_swapchain;

typedef struct d12mt_swapchain_desc {
    uint32_t struct_size;
    uint32_t width, height;
    uint32_t format;
    uint32_t buffer_count;
    uint32_t flags;
} d12mt_swapchain_desc;

HRESULT d12mt_swapchain_create(ID3D12CommandQueue *queue, void *ca_metal_layer,
        const d12mt_swapchain_desc *desc, d12mt_swapchain **out);

HRESULT d12mt_swapchain_get_buffer(d12mt_swapchain *sc, uint32_t index,
        ID3D12Resource **out);

uint32_t d12mt_swapchain_get_current_index(d12mt_swapchain *sc);

typedef struct d12mt_present_desc {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t minimum_display_duration_ns;
} d12mt_present_desc;

HRESULT d12mt_swapchain_set_gamma(d12mt_swapchain *sc, const uint16_t *ramp);

HRESULT d12mt_swapchain_set_source_size(d12mt_swapchain *sc, uint32_t width, uint32_t height);

HRESULT d12mt_swapchain_set_color_space(d12mt_swapchain *sc, uint32_t color_space);

HRESULT d12mt_swapchain_set_hdr_metadata(d12mt_swapchain *sc, float min_nits, float max_nits);

float d12mt_display_headroom(void);

HRESULT d12mt_swapchain_get_shown(d12mt_swapchain *sc, uint32_t *behind, uint64_t *age_ns);

HRESULT d12mt_swapchain_present(d12mt_swapchain *sc, const d12mt_present_desc *desc);

HRESULT d12mt_swapchain_resize(d12mt_swapchain *sc, const d12mt_swapchain_desc *desc);

void d12mt_swapchain_destroy(d12mt_swapchain *sc);


#define D12MT_PRESENT_STATS_VERSION 2u
#define D12MT_PRESENT_STATS_RING 128u

#define D12MT_API_UNKNOWN 0u
#define D12MT_API_D3D9    9u
#define D12MT_API_D3D11   11u
#define D12MT_API_D3D12   12u

typedef struct d12mt_present_stats {
    uint32_t struct_size;
    uint32_t version;
    uint32_t api;
    uint32_t generation;
    uint32_t width, height;
    uint32_t format;
    uint32_t live_swapchains;
    uint64_t present_ok;
    uint64_t present_skipped;
    uint64_t present_failed;
    uint64_t last_present_ns;
    uint64_t interval_count;
    uint64_t interval_ns[D12MT_PRESENT_STATS_RING];
} d12mt_present_stats;

const d12mt_present_stats *d12mt_present_stats_get(void);

#define D12MT_E_CAPTURE_NO_FRAME ((HRESULT)0x8D12A010L)
#define D12MT_E_CAPTURE_FORMAT   ((HRESULT)0x8D12A011L)

typedef struct d12mt_present_capture_result {
    uint32_t struct_size;
    uint32_t width;
    uint32_t height;
    uint32_t reserved;
    uint8_t *rgba;
} d12mt_present_capture_result;

HRESULT d12mt_present_capture(uint32_t timeout_ms, d12mt_present_capture_result *out);

#ifdef __cplusplus
}
#endif

#endif
