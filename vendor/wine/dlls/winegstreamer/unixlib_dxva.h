enum wg_dxva_codec
{
    WG_DXVA_H264,
    WG_DXVA_HEVC,
};

struct wg_dxva_open_params
{
    UINT64 handle;
    UINT32 codec, pad;
};

struct wg_dxva_decode_params
{
    UINT64 handle;
    UINT64 picture, matrices, data;
    UINT64 output;
    UINT32 picture_size, matrices_size, data_size;
    UINT32 pitch, width, height;
    UINT32 ten_bit;
    UINT32 got;
};

struct wg_dxva_close_params
{
    UINT64 handle;
};

#define IGX_WG_DXVA_FIRST 40
#ifndef __WINE_WINEGSTREAMER_UNIXLIB_H
enum { unix_wg_dxva_open = IGX_WG_DXVA_FIRST, unix_wg_dxva_decode, unix_wg_dxva_close };
#endif
NTSTATUS WINAPI winegstreamer_dxva(unsigned int code, void *params);
