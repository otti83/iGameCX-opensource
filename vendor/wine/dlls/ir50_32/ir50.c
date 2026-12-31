/*
 * AVI video decoders (Intel Indeo 3/4/5, MJPEG, MPEG-4, ...) as a VFW codec
 * Copyright 2023 Shaun Ren for CodeWeavers
 * Copyright 2026 iGameCX: every codec goes to winegstreamer's FFmpeg decoders
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <stdlib.h>
#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wingdi.h"
#include "winuser.h"
#include "mmsystem.h"
#include "vfw.h"
#include "ir50_private.h"
#include "../winegstreamer/unixlib_vfw.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ir50_32);

static HINSTANCE IR50_32_hModule;

#define IV50_MAGIC mmioFOURCC('I','V','5','0')

struct codec
{
    UINT64 handle;
    DWORD in_fourcc;
    UINT width, height;
};

static DWORD upper(DWORD fourcc)
{
    BYTE *c = (BYTE *)&fourcc;
    int i;
    for (i = 0; i < 4; i++) if (c[i] >= 'a' && c[i] <= 'z') c[i] -= 'a' - 'A';
    return fourcc;
}

static BOOL handles(DWORD fourcc)
{
    static const char tags[][5] =
    {
        "IV31", "IV32", "IV41", "IV50", "MJPG", "XVID", "DIVX", "DX50", "FMP4", "MP4V", "M4S2", "MPG4", "MP42", "MP43",
        "DIV3", "H264", "X264", "AVC1", "WMV1", "WMV2", "WMV3", "MPG1", "MPG2", "TSCC", "ZMBV", "HFYU", "DVSD",
        "VP60", "VP61", "VP62", "VP80", "VP90",
    };
    unsigned int i;

    fourcc = upper(fourcc);
    for (i = 0; i < ARRAY_SIZE(tags); i++)
        if (fourcc == mmioFOURCC(tags[i][0], tags[i][1], tags[i][2], tags[i][3])) return TRUE;
    return FALSE;
}

static int output_format(const BITMAPINFOHEADER *out)
{
    if (out->biCompression == BI_BITFIELDS)
    {
        const DWORD *masks = (const DWORD *)((const BITMAPINFO *)out)->bmiColors;
        return out->biBitCount == 16 && masks[0] == 0xf800 && masks[1] == 0x07e0 && masks[2] == 0x001f ? WG_VFW_RGB565 : -1;
    }
    if (out->biCompression != BI_RGB) return -1;
    if (out->biBitCount == 32) return WG_VFW_BGRX32;
    if (out->biBitCount == 24) return WG_VFW_BGR24;
    if (out->biBitCount == 16) return WG_VFW_RGB555;
    return -1;
}

static LRESULT decompress_query(const BITMAPINFOHEADER *in, const BITMAPINFOHEADER *out)
{
    if (!in || !handles(in->biCompression) || in->biWidth <= 0 || !in->biHeight) return ICERR_BADFORMAT;
    if (!out) return ICERR_OK;
    if (output_format(out) < 0) return ICERR_BADFORMAT;
    if (out->biWidth != in->biWidth || abs(out->biHeight) != abs(in->biHeight)) return ICERR_BADPARAM;
    return ICERR_OK;
}

static LRESULT decompress_get_format(const BITMAPINFOHEADER *in, BITMAPINFOHEADER *out)
{
    if (!in || !handles(in->biCompression)) return ICERR_BADFORMAT;
    if (!out) return sizeof(BITMAPINFOHEADER);
    memset(out, 0, sizeof(*out));
    out->biSize = sizeof(*out);
    out->biWidth = in->biWidth;
    out->biHeight = abs(in->biHeight);
    out->biPlanes = 1;
    out->biBitCount = 24;
    out->biCompression = BI_RGB;
    out->biSizeImage = ((out->biWidth * 3 + 3) & ~3) * out->biHeight;
    return ICERR_OK;
}

static void decompress_end(struct codec *codec)
{
    struct wg_vfw_close_params params = {codec->handle};
    if (codec->handle) winegstreamer_vfw(unix_wg_vfw_close, &params);
    codec->handle = 0;
}

static LRESULT decompress_begin(struct codec *codec, const BITMAPINFOHEADER *in, const BITMAPINFOHEADER *out)
{
    struct wg_vfw_open_params params = {0};
    LRESULT ret;

    if (!codec) return ICERR_BADPARAM;
    if ((ret = decompress_query(in, out))) return ret;
    decompress_end(codec);
    params.fourcc = in->biCompression;
    params.width = in->biWidth;
    params.height = abs(in->biHeight);
    params.bits = in->biBitCount;
    if (in->biSize > sizeof(*in))
    {
        params.extra = (UINT_PTR)(in + 1);
        params.extra_size = in->biSize - sizeof(*in);
    }
    if (winegstreamer_vfw(unix_wg_vfw_open, &params)) return ICERR_BADFORMAT;
    codec->handle = params.handle;
    codec->in_fourcc = in->biCompression;
    codec->width = params.width;
    codec->height = params.height;
    return ICERR_OK;
}

static LRESULT decompress(struct codec *codec, DWORD flags, const BITMAPINFOHEADER *in, const void *src,
        const BITMAPINFOHEADER *out, void *dst)
{
    struct wg_vfw_decode_params params = {0};
    int format, stride;
    LRESULT ret;

    if (!codec || !in || !out || (!dst && !(flags & (ICDECOMPRESS_PREROLL | ICDECOMPRESS_HURRYUP)))) return ICERR_BADPARAM;
    if ((format = output_format(out)) < 0) return ICERR_BADFORMAT;
    if ((!codec->handle || codec->in_fourcc != in->biCompression || codec->width != in->biWidth
            || codec->height != abs(in->biHeight)) && (ret = decompress_begin(codec, in, out)))
        return ret;
    if (abs(out->biHeight) != codec->height || out->biWidth != codec->width) return ICERR_BADPARAM;

    stride = ((out->biWidth * (out->biBitCount / 8)) + 3) & ~3;
    params.handle = codec->handle;
    params.src = (UINT_PTR)src;
    params.src_size = flags & ICDECOMPRESS_NULLFRAME ? 0 : in->biSizeImage;
    params.dst = flags & (ICDECOMPRESS_PREROLL | ICDECOMPRESS_HURRYUP) ? 0 : (UINT_PTR)dst;
    params.format = format;
    params.width = codec->width;
    params.height = codec->height;
    params.stride = out->biHeight > 0 ? -stride : stride;
    return winegstreamer_vfw(unix_wg_vfw_decode, &params) ? ICERR_ERROR : ICERR_OK;
}

static LRESULT get_info(ICINFO *icinfo, DWORD size)
{
    if (!icinfo) return sizeof(ICINFO);
    if (size < sizeof(ICINFO)) return 0;

    icinfo->dwSize       = sizeof(ICINFO);
    icinfo->fccType      = ICTYPE_VIDEO;
    icinfo->fccHandler   = IV50_MAGIC;
    icinfo->dwFlags      = 0;
    icinfo->dwVersion    = ICVERSION;
    icinfo->dwVersionICM = ICVERSION;

    LoadStringW( IR50_32_hModule, IDS_NAME, icinfo->szName, ARRAY_SIZE(icinfo->szName) );
    LoadStringW( IR50_32_hModule, IDS_DESCRIPTION, icinfo->szDescription, ARRAY_SIZE(icinfo->szDescription) );
    /* msvfw32 will fill icinfo->szDriver for us */

    return sizeof(ICINFO);
}

/***********************************************************************
 *              DriverProc (IR50_32.@)
 */
LRESULT WINAPI IV50_DriverProc( DWORD_PTR dwDriverId, HDRVR hdrvr, UINT msg,
                                LPARAM lParam1, LPARAM lParam2 )
{
    struct codec *codec = (struct codec *)dwDriverId;

    TRACE("%Id %p %04x %08Ix %08Ix\n", dwDriverId, hdrvr, msg, lParam1, lParam2);

    switch( msg )
    {
    case DRV_LOAD:
        return 1;

    case DRV_OPEN:
    {
        const ICOPEN *open = (const ICOPEN *)lParam2;
        if (open && open->fccType && upper(open->fccType) != mmioFOURCC('V','I','D','C')) return 0;
        return (LRESULT)calloc(1, sizeof(struct codec));
    }

    case DRV_CLOSE:
        if (codec)
        {
            decompress_end(codec);
            free(codec);
        }
        return 1;

    case DRV_ENABLE:
    case DRV_DISABLE:
    case DRV_FREE:
        return 1;

    case ICM_GETINFO:
        return get_info((ICINFO *)lParam1, lParam2);

    case ICM_DECOMPRESS_QUERY:
        return decompress_query((BITMAPINFOHEADER *)lParam1, (BITMAPINFOHEADER *)lParam2);

    case ICM_DECOMPRESS_GET_FORMAT:
        return decompress_get_format((BITMAPINFOHEADER *)lParam1, (BITMAPINFOHEADER *)lParam2);

    case ICM_DECOMPRESS_BEGIN:
        return decompress_begin(codec, (BITMAPINFOHEADER *)lParam1, (BITMAPINFOHEADER *)lParam2);

    case ICM_DECOMPRESS:
    {
        const ICDECOMPRESS *p = (const ICDECOMPRESS *)lParam1;
        return decompress(codec, p->dwFlags, p->lpbiInput, p->lpInput, p->lpbiOutput, p->lpOutput);
    }

    case ICM_DECOMPRESSEX_QUERY:
    {
        const ICDECOMPRESSEX *p = (const ICDECOMPRESSEX *)lParam1;
        return decompress_query(p->lpbiSrc, p->lpbiDst);
    }

    case ICM_DECOMPRESSEX_BEGIN:
    {
        const ICDECOMPRESSEX *p = (const ICDECOMPRESSEX *)lParam1;
        return decompress_begin(codec, p->lpbiSrc, p->lpbiDst);
    }

    case ICM_DECOMPRESSEX:
    {
        const ICDECOMPRESSEX *p = (const ICDECOMPRESSEX *)lParam1;
        if (p->xSrc || p->ySrc || p->xDst || p->yDst || (p->lpbiSrc && p->lpbiDst
                && (p->dxDst != p->lpbiSrc->biWidth || p->dyDst != abs(p->lpbiSrc->biHeight))))
            return ICERR_BADPARAM;
        return decompress(codec, p->dwFlags, p->lpbiSrc, p->lpSrc, p->lpbiDst, p->lpDst);
    }

    case ICM_DECOMPRESS_END:
    case ICM_DECOMPRESSEX_END:
        if (codec) decompress_end(codec);
        return ICERR_OK;

    case ICM_CONFIGURE:
    case ICM_ABOUT:
    default:
        TRACE("unsupported message %#x\n", msg);
        return ICERR_UNSUPPORTED;
    }
}

/***********************************************************************
 *              DllMain
 */
BOOL WINAPI DllMain(HINSTANCE hModule, DWORD dwReason, LPVOID lpReserved)
{
    TRACE("(%p,%lu,%p)\n", hModule, dwReason, lpReserved);

    switch (dwReason)
    {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(hModule);
        IR50_32_hModule = hModule;
        break;
    }
    return TRUE;
}
