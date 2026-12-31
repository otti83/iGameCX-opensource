enum wg_vfw_format
{
    WG_VFW_BGRX32,
    WG_VFW_BGR24,
    WG_VFW_RGB555,
    WG_VFW_RGB565,
};

struct wg_vfw_open_params
{
    UINT64 handle;
    UINT32 fourcc, width, height, bits;
    UINT64 extra;
    UINT32 extra_size, pad;
};

struct wg_vfw_decode_params
{
    UINT64 handle, src, dst;
    UINT32 src_size, format, width, height;
    INT32 stride;
    UINT32 pad;
};

struct wg_vfw_close_params
{
    UINT64 handle;
};

#define IGX_WG_VFW_FIRST 37
#ifndef __WINE_WINEGSTREAMER_UNIXLIB_H
enum { unix_wg_vfw_open = IGX_WG_VFW_FIRST, unix_wg_vfw_decode, unix_wg_vfw_close };
#endif
NTSTATUS WINAPI winegstreamer_vfw(unsigned int code, void *params);
