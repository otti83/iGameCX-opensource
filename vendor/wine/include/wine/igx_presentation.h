#ifndef __WINE_IGX_PRESENTATION_H
#define __WINE_IGX_PRESENTATION_H

#include <stddef.h>
#include <stdint.h>

#define IGX_PRESENTATION_VERSION 1

typedef struct igx_host_presentation_v1
{
    uint32_t version, struct_size;
    uint64_t (*prepare_surface)( int slot, uint32_t wine_pid, uint64_t hwnd, uint64_t root_hwnd, int api, uint32_t width,
                                 uint32_t height, void **layer );
    void (*commit_surface)( uint64_t token, void *native_swapchain );
    void (*cancel_surface)( uint64_t token );
    int (*resize_surface)( uint64_t token, uint32_t width, uint32_t height );
    int (*query_visibility)( uint64_t token );
    void (*release_surface)( uint64_t token );
    void (*retire_client)( int slot, uint32_t wine_pid );
    void (*set_foreground)( uint32_t wine_pid, uint64_t hwnd, uint64_t seq );
    int (*presenter_visible)( void );
    void (*presented)( uint64_t token );
    void (*set_frame)( uint64_t token, int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t root_width,
                       uint32_t root_height );
} igx_host_presentation_v1;

#define IGX_PRESENTATION_BASE_SIZE offsetof( igx_host_presentation_v1, presented )

#define IGX_PRESENTATION_HAS( table, field ) \
    ((table)->struct_size >= offsetof( igx_host_presentation_v1, field ) + sizeof((table)->field) && (table)->field)

typedef const igx_host_presentation_v1 *(*igx_host_presentation_get_v1_fn)( void );

#endif
