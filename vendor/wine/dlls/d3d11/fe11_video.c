/*
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#define COBJMACROS
#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "d3d11_4.h"
#include "d3dcompiler.h"
#include "winternl.h"
#include "../winegstreamer/unixlib_dxva.h"
#include "fe11_video.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d11);

#define MAX_STREAMS 8

struct video_device
{
    ID3D11VideoDevice1 ID3D11VideoDevice1_iface;
    ID3D11Device *device;
};

struct video_context
{
    ID3D11VideoContext1 ID3D11VideoContext1_iface;
    ID3D11DeviceContext *context;
};

struct video_enumerator
{
    ID3D11VideoProcessorEnumerator1 ID3D11VideoProcessorEnumerator1_iface;
    LONG ref;
    ID3D11Device *device;
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc;
};

struct stream_state
{
    BOOL source_set, dest_set, alpha_set, mirror_set, mirror_h, mirror_v;
    RECT source, dest;
    float alpha;
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE space;
    int space1;
    D3D11_VIDEO_PROCESSOR_ROTATION rotation;
    D3D11_VIDEO_FRAME_FORMAT frame_format;
};

struct constants
{
    float source[4];
    float limit[4];
    float chroma[4];
    float yuv[3][4];
    float out[3][4];
    float color[4];
    int in_type, out_type, turn, mirror;
    float alpha, scale, pad[2];
};

struct video_processor
{
    ID3D11VideoProcessor ID3D11VideoProcessor_iface;
    LONG ref;
    ID3D11Device *device;
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content;

    BOOL target_set, background_yuv;
    RECT target;
    D3D11_VIDEO_COLOR background;
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE space;
    int space1;
    struct stream_state streams[MAX_STREAMS];

    ID3D11DeviceContext *deferred;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11Buffer *cb;
    ID3D11SamplerState *sampler;
    ID3D11BlendState *blend;
    ID3D11RasterizerState *raster;
};

struct video_input_view
{
    ID3D11VideoProcessorInputView ID3D11VideoProcessorInputView_iface;
    LONG ref;
    ID3D11Device *device;
    ID3D11Resource *resource;
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC desc;
    D3D11_TEXTURE2D_DESC texture;
    ID3D11Texture2D *copy;
    ID3D11ShaderResourceView *srv[2];
};

struct video_output_view
{
    ID3D11VideoProcessorOutputView ID3D11VideoProcessorOutputView_iface;
    LONG ref;
    ID3D11Device *device;
    ID3D11Resource *resource;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC desc;
    UINT width, height;
    DXGI_FORMAT format;
    ID3D11RenderTargetView *rtv[2];
};

static const char shader_source[] =
"cbuffer c : register(b0) { float4 source, limit, chroma; float4 yuv0, yuv1, yuv2, out0, out1, out2, color;\n"
"    int in_type, out_type, turn, mirror; float alpha, scale; };\n"
"Texture2D<float4> t0 : register(t0); Texture2D<float4> t1 : register(t1); SamplerState s : register(s0);\n"
"void vs(uint i : SV_VertexID, out float4 pos : SV_Position, out float2 uv : TEXCOORD) {\n"
"    uv = float2(i & 1, i >> 1); pos = float4(uv.x * 2 - 1, 1 - uv.y * 2, 0, 1); }\n"
"float luma(int2 p, int w, int h) { p = clamp(p, int2(0, 0), int2(w * 2 - 1, h - 1));\n"
"    float4 v = t0.Load(int3(p.x >> 1, p.y, 0)); return (p.x & 1) ? v.b : v.r; }\n"
"float4 ps(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target {\n"
"    float4 c = color;\n"
"    if (in_type != 3) {\n"
"        if (mirror & 1) uv.x = 1 - uv.x;\n"
"        if (mirror & 2) uv.y = 1 - uv.y;\n"
"        if (turn == 1) uv = float2(uv.y, 1 - uv.x);\n"
"        else if (turn == 2) uv = 1 - uv;\n"
"        else if (turn == 3) uv = float2(1 - uv.y, uv.x);\n"
"        float2 at = clamp(source.xy + uv * source.zw, limit.xy, limit.zw);\n"
"        if (in_type == 2) { c = t0.SampleLevel(s, at, 0); c.rgb = saturate(float3(dot(yuv0, float4(c.rgb, 1)),\n"
"                dot(yuv1, float4(c.rgb, 1)), dot(yuv2, float4(c.rgb, 1)))); }\n"
"        else {\n"
"            float3 v;\n"
"            if (in_type == 0) { v.x = t0.SampleLevel(s, at, 0).r; v.yz = t1.SampleLevel(s, at + chroma.xy, 0).rg; }\n"
"            else {\n"
"                uint w, h; t0.GetDimensions(w, h);\n"
"                float2 p = at * float2(w * 2, h) - .5; int2 q = (int2)floor(p); float2 f = p - q;\n"
"                v.x = lerp(lerp(luma(q, w, h), luma(q + int2(1, 0), w, h), f.x),\n"
"                        lerp(luma(q + int2(0, 1), w, h), luma(q + int2(1, 1), w, h), f.x), f.y);\n"
"                v.yz = t0.SampleLevel(s, at + chroma.xy, 0).ga; }\n"
"            float4 y = float4(v * scale, 1);\n"
"            c = float4(saturate(float3(dot(yuv0, y), dot(yuv1, y), dot(yuv2, y))), 1); }\n"
"    }\n"
"    c.a *= alpha;\n"
"    float4 r = float4(c.rgb, 1);\n"
"    if (out_type == 0) return float4(dot(out0, r), dot(out1, r), dot(out2, r), c.a);\n"
"    if (out_type == 1) return float4(dot(out0, r), 0, 0, c.a);\n"
"    return float4(dot(out1, r), dot(out2, r), 0, c.a); }\n";

static BOOL is_yuv(DXGI_FORMAT format)
{
    return format == DXGI_FORMAT_NV12 || format == DXGI_FORMAT_P010 || format == DXGI_FORMAT_P016
            || format == DXGI_FORMAT_YUY2;
}

static BOOL is_input_format(DXGI_FORMAT format)
{
    return is_yuv(format) || format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8X8_UNORM
            || format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R10G10B10A2_UNORM
            || format == DXGI_FORMAT_R16G16B16A16_FLOAT;
}

static BOOL is_output_format(DXGI_FORMAT format)
{
    return format != DXGI_FORMAT_YUY2 && is_input_format(format);
}

BOOL d3d11_video_format(DXGI_FORMAT format, BOOL *output)
{
    *output = is_output_format(format);
    return is_input_format(format);
}

struct coding
{
    float kr, kb;
    BOOL full;
    BOOL rgb_studio;
};

static struct coding coding_of(const D3D11_VIDEO_PROCESSOR_COLOR_SPACE *space, int space1)
{
    struct coding c = {0.299f, 0.114f, FALSE, FALSE};

    if (space1 < 0)
    {
        if (space->YCbCr_Matrix) { c.kr = 0.2126f; c.kb = 0.0722f; }
        c.full = space->Nominal_Range == D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        c.rgb_studio = space->RGB_Range;
        return c;
    }
    switch (space1)
    {
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020:
            c.rgb_studio = TRUE;
            break;
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_NONE_P709_X601:
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601:
            c.full = TRUE;
            break;
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601:
            break;
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709:
            c.full = TRUE;
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709:
            c.kr = 0.2126f; c.kb = 0.0722f;
            break;
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020:
            c.full = TRUE;
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020:
            c.kr = 0.2627f; c.kb = 0.0593f;
            break;
        default:
            break;
    }
    return c;
}

static void set_row(float *row, float a, float b, float c, float d)
{
    row[0] = a; row[1] = b; row[2] = c; row[3] = d;
}

static void ranges(BOOL ten_bits, BOOL full, float *black, float *luma, float *chroma, float *middle)
{
    const float max = ten_bits ? 1023.0f : 255.0f, step = ten_bits ? 4.0f : 1.0f;

    *black = full ? 0.0f : 16.0f * step / max;
    *luma = full ? 1.0f : 219.0f * step / max;
    *chroma = full ? 1.0f : 224.0f * step / max;
    *middle = 128.0f * step / max;
}

static void yuv_to_rgb(struct constants *cb, const struct coding *c, BOOL ten_bits)
{
    float black, ys, cs, mid, y, r, b, gu, gv, kg = 1.0f - c->kr - c->kb;

    ranges(ten_bits, c->full, &black, &ys, &cs, &mid);
    y = 1.0f / ys;
    r = 2.0f * (1.0f - c->kr) / cs;
    b = 2.0f * (1.0f - c->kb) / cs;
    gu = -2.0f * c->kb * (1.0f - c->kb) / kg / cs;
    gv = -2.0f * c->kr * (1.0f - c->kr) / kg / cs;
    set_row(cb->yuv[0], y, 0, r, -y * black - r * mid);
    set_row(cb->yuv[1], y, gu, gv, -y * black - (gu + gv) * mid);
    set_row(cb->yuv[2], y, b, 0, -y * black - b * mid);
}

static void rgb_to_full(struct constants *cb, BOOL studio)
{
    const float s = studio ? 255.0f / 219.0f : 1.0f, o = studio ? -16.0f / 219.0f : 0.0f;

    set_row(cb->yuv[0], s, 0, 0, o);
    set_row(cb->yuv[1], 0, s, 0, o);
    set_row(cb->yuv[2], 0, 0, s, o);
}

static void output_matrix(struct constants *cb, DXGI_FORMAT format, const struct coding *c)
{
    float black, ys, cs, mid, store = 1.0f, kg = 1.0f - c->kr - c->kb, u, v;
    BOOL ten_bits = format == DXGI_FORMAT_P010 || format == DXGI_FORMAT_P016;

    if (format != DXGI_FORMAT_NV12 && !ten_bits)
    {
        const float s = c->rgb_studio ? 219.0f / 255.0f : 1.0f, o = c->rgb_studio ? 16.0f / 255.0f : 0.0f;

        set_row(cb->out[0], s, 0, 0, o);
        set_row(cb->out[1], 0, s, 0, o);
        set_row(cb->out[2], 0, 0, s, o);
        return;
    }
    ranges(ten_bits, c->full, &black, &ys, &cs, &mid);
    if (ten_bits) store = 65472.0f / 65535.0f;
    u = cs * store / (2.0f * (1.0f - c->kb));
    v = cs * store / (2.0f * (1.0f - c->kr));
    set_row(cb->out[0], c->kr * ys * store, kg * ys * store, c->kb * ys * store, black * store);
    set_row(cb->out[1], -c->kr * u, -kg * u, (1.0f - c->kb) * u, mid * store);
    set_row(cb->out[2], (1.0f - c->kr) * v, -kg * v, -c->kb * v, mid * store);
}

#define CHILD_METHODS(prefix, type, field, iface_type) \
static HRESULT STDMETHODCALLTYPE prefix##_QueryInterface(iface_type *iface, REFIID riid, void **out) \
{ \
    if (!prefix##_supports(riid)) \
    { \
        *out = NULL; \
        return E_NOINTERFACE; \
    } \
    *out = iface; \
    prefix##_AddRef(iface); \
    return S_OK; \
} \
static void STDMETHODCALLTYPE prefix##_GetDevice(iface_type *iface, ID3D11Device **device) \
{ \
    struct type *object = CONTAINING_RECORD(iface, struct type, field); \
    *device = object->device; \
    ID3D11Device_AddRef(*device); \
} \
static HRESULT STDMETHODCALLTYPE prefix##_GetPrivateData(iface_type *iface, REFGUID guid, UINT *size, void *data) \
{ \
    if (size) *size = 0; \
    return DXGI_ERROR_NOT_FOUND; \
} \
static HRESULT STDMETHODCALLTYPE prefix##_SetPrivateData(iface_type *iface, REFGUID guid, UINT size, const void *data) \
{ \
    return S_OK; \
} \
static HRESULT STDMETHODCALLTYPE prefix##_SetPrivateDataInterface(iface_type *iface, REFGUID guid, const IUnknown *data) \
{ \
    FIXME("Private interface %s is not kept.\n", debugstr_guid(guid)); \
    return E_NOTIMPL; \
}

static struct video_enumerator *impl_from_enumerator(ID3D11VideoProcessorEnumerator1 *iface)
{
    return CONTAINING_RECORD(iface, struct video_enumerator, ID3D11VideoProcessorEnumerator1_iface);
}

static BOOL ve_supports(REFIID riid)
{
    return IsEqualGUID(riid, &IID_ID3D11VideoProcessorEnumerator) || IsEqualGUID(riid, &IID_ID3D11VideoProcessorEnumerator1)
            || IsEqualGUID(riid, &IID_ID3D11DeviceChild) || IsEqualGUID(riid, &IID_IUnknown);
}

static ULONG STDMETHODCALLTYPE ve_AddRef(ID3D11VideoProcessorEnumerator1 *iface)
{
    return InterlockedIncrement(&impl_from_enumerator(iface)->ref);
}

static ULONG STDMETHODCALLTYPE ve_Release(ID3D11VideoProcessorEnumerator1 *iface)
{
    struct video_enumerator *e = impl_from_enumerator(iface);
    ULONG ref = InterlockedDecrement(&e->ref);

    if (!ref)
    {
        ID3D11Device_Release(e->device);
        free(e);
    }
    return ref;
}

CHILD_METHODS(ve, video_enumerator, ID3D11VideoProcessorEnumerator1_iface, ID3D11VideoProcessorEnumerator1)

static HRESULT STDMETHODCALLTYPE ve_GetVideoProcessorContentDesc(ID3D11VideoProcessorEnumerator1 *iface,
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC *desc)
{
    *desc = impl_from_enumerator(iface)->desc;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ve_CheckVideoProcessorFormat(ID3D11VideoProcessorEnumerator1 *iface,
        DXGI_FORMAT format, UINT *flags)
{
    if (!flags) return E_POINTER;
    *flags = 0;
    if (is_input_format(format)) *flags |= D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT;
    if (is_output_format(format)) *flags |= D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ve_GetVideoProcessorCaps(ID3D11VideoProcessorEnumerator1 *iface,
        D3D11_VIDEO_PROCESSOR_CAPS *caps)
{
    memset(caps, 0, sizeof(*caps));
    caps->DeviceCaps = D3D11_VIDEO_PROCESSOR_DEVICE_CAPS_LINEAR_SPACE;
    caps->FeatureCaps = D3D11_VIDEO_PROCESSOR_FEATURE_CAPS_ALPHA_STREAM | D3D11_VIDEO_PROCESSOR_FEATURE_CAPS_ROTATION
            | D3D11_VIDEO_PROCESSOR_FEATURE_CAPS_ALPHA_PALETTE;
    caps->FeatureCaps = D3D11_VIDEO_PROCESSOR_FEATURE_CAPS_ALPHA_STREAM | D3D11_VIDEO_PROCESSOR_FEATURE_CAPS_ROTATION;
    caps->MaxInputStreams = MAX_STREAMS;
    caps->MaxStreamStates = MAX_STREAMS;
    caps->RateConversionCapsCount = 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ve_GetVideoProcessorRateConversionCaps(ID3D11VideoProcessorEnumerator1 *iface,
        UINT index, D3D11_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS *caps)
{
    if (index) return E_INVALIDARG;
    memset(caps, 0, sizeof(*caps));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ve_GetVideoProcessorCustomRate(ID3D11VideoProcessorEnumerator1 *iface,
        UINT type, UINT index, D3D11_VIDEO_PROCESSOR_CUSTOM_RATE *rate)
{
    return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE ve_GetVideoProcessorFilterRange(ID3D11VideoProcessorEnumerator1 *iface,
        D3D11_VIDEO_PROCESSOR_FILTER filter, D3D11_VIDEO_PROCESSOR_FILTER_RANGE *range)
{
    return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE ve_CheckVideoProcessorFormatConversion(ID3D11VideoProcessorEnumerator1 *iface,
        DXGI_FORMAT input, DXGI_COLOR_SPACE_TYPE input_space, DXGI_FORMAT output, DXGI_COLOR_SPACE_TYPE output_space,
        BOOL *supported)
{
    *supported = is_input_format(input) && is_output_format(output);
    return S_OK;
}

static struct video_processor *impl_from_processor(ID3D11VideoProcessor *iface)
{
    return CONTAINING_RECORD(iface, struct video_processor, ID3D11VideoProcessor_iface);
}

static BOOL vp_supports(REFIID riid)
{
    return IsEqualGUID(riid, &IID_ID3D11VideoProcessor) || IsEqualGUID(riid, &IID_ID3D11DeviceChild)
            || IsEqualGUID(riid, &IID_IUnknown);
}

static ULONG STDMETHODCALLTYPE vp_AddRef(ID3D11VideoProcessor *iface)
{
    return InterlockedIncrement(&impl_from_processor(iface)->ref);
}

static ULONG STDMETHODCALLTYPE vp_Release(ID3D11VideoProcessor *iface)
{
    struct video_processor *p = impl_from_processor(iface);
    ULONG ref = InterlockedDecrement(&p->ref);

    if (!ref)
    {
        if (p->raster) ID3D11RasterizerState_Release(p->raster);
        if (p->blend) ID3D11BlendState_Release(p->blend);
        if (p->sampler) ID3D11SamplerState_Release(p->sampler);
        if (p->cb) ID3D11Buffer_Release(p->cb);
        if (p->ps) ID3D11PixelShader_Release(p->ps);
        if (p->vs) ID3D11VertexShader_Release(p->vs);
        if (p->deferred) ID3D11DeviceContext_Release(p->deferred);
        ID3D11Device_Release(p->device);
        free(p);
    }
    return ref;
}

CHILD_METHODS(vp, video_processor, ID3D11VideoProcessor_iface, ID3D11VideoProcessor)

static void STDMETHODCALLTYPE vp_GetContentDesc(ID3D11VideoProcessor *iface, D3D11_VIDEO_PROCESSOR_CONTENT_DESC *desc)
{
    *desc = impl_from_processor(iface)->content;
}

static void STDMETHODCALLTYPE vp_GetRateConversionCaps(ID3D11VideoProcessor *iface,
        D3D11_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS *caps)
{
    memset(caps, 0, sizeof(*caps));
}

static HRESULT compile(const char *entry, const char *target, ID3DBlob **code)
{
    static pD3DCompile d3dcompile;
    ID3DBlob *log = NULL;
    HRESULT hr;

    if (!d3dcompile && !(d3dcompile = (void *)GetProcAddress(LoadLibraryA("d3dcompiler_47.dll"), "D3DCompile")))
        return E_FAIL;
    hr = d3dcompile(shader_source, strlen(shader_source), "video", NULL, NULL, entry, target, 0, 0, code, &log);
    if (FAILED(hr)) ERR("%s: %s\n", entry, log ? debugstr_a(ID3D10Blob_GetBufferPointer(log)) : "");
    if (log) ID3D10Blob_Release(log);
    return hr;
}

static HRESULT processor_prepare(struct video_processor *p)
{
    D3D11_BUFFER_DESC bd = {sizeof(struct constants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SAMPLER_DESC sd = {D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP,
            D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, {0}, 0,
            D3D11_FLOAT32_MAX};
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE};
    D3D11_BLEND_DESC blend = {0};
    ID3DBlob *code;
    HRESULT hr;

    if (p->deferred) return S_OK;
    if (FAILED(hr = compile("vs", "vs_4_0", &code))) return hr;
    hr = ID3D11Device_CreateVertexShader(p->device, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code),
            NULL, &p->vs);
    ID3D10Blob_Release(code);
    if (FAILED(hr) || FAILED(hr = compile("ps", "ps_4_0", &code))) return hr;
    hr = ID3D11Device_CreatePixelShader(p->device, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code),
            NULL, &p->ps);
    ID3D10Blob_Release(code);
    if (FAILED(hr)) return hr;
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    rd.ScissorEnable = TRUE;
    rd.DepthClipEnable = TRUE;
    if (FAILED(hr = ID3D11Device_CreateBuffer(p->device, &bd, NULL, &p->cb))
            || FAILED(hr = ID3D11Device_CreateSamplerState(p->device, &sd, &p->sampler))
            || FAILED(hr = ID3D11Device_CreateBlendState(p->device, &blend, &p->blend))
            || FAILED(hr = ID3D11Device_CreateRasterizerState(p->device, &rd, &p->raster)))
        return hr;
    return ID3D11Device_CreateDeferredContext(p->device, 0, &p->deferred);
}

static struct video_input_view *impl_from_input_view(ID3D11VideoProcessorInputView *iface)
{
    return CONTAINING_RECORD(iface, struct video_input_view, ID3D11VideoProcessorInputView_iface);
}

static BOOL vi_supports(REFIID riid)
{
    return IsEqualGUID(riid, &IID_ID3D11VideoProcessorInputView) || IsEqualGUID(riid, &IID_ID3D11View)
            || IsEqualGUID(riid, &IID_ID3D11DeviceChild) || IsEqualGUID(riid, &IID_IUnknown);
}

static ULONG STDMETHODCALLTYPE vi_AddRef(ID3D11VideoProcessorInputView *iface)
{
    return InterlockedIncrement(&impl_from_input_view(iface)->ref);
}

static ULONG STDMETHODCALLTYPE vi_Release(ID3D11VideoProcessorInputView *iface)
{
    struct video_input_view *v = impl_from_input_view(iface);
    ULONG ref = InterlockedDecrement(&v->ref);
    unsigned int i;

    if (!ref)
    {
        for (i = 0; i < 2; ++i)
            if (v->srv[i]) ID3D11ShaderResourceView_Release(v->srv[i]);
        if (v->copy) ID3D11Texture2D_Release(v->copy);
        ID3D11Resource_Release(v->resource);
        ID3D11Device_Release(v->device);
        free(v);
    }
    return ref;
}

CHILD_METHODS(vi, video_input_view, ID3D11VideoProcessorInputView_iface, ID3D11VideoProcessorInputView)

static void STDMETHODCALLTYPE vi_GetResource(ID3D11VideoProcessorInputView *iface, ID3D11Resource **resource)
{
    *resource = impl_from_input_view(iface)->resource;
    ID3D11Resource_AddRef(*resource);
}

static void STDMETHODCALLTYPE vi_GetDesc(ID3D11VideoProcessorInputView *iface,
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC *desc)
{
    *desc = impl_from_input_view(iface)->desc;
}

static HRESULT input_view_create(struct video_input_view *v)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {0};
    ID3D11Resource *source = v->resource;
    DXGI_FORMAT format = v->texture.Format;
    HRESULT hr;

    if (!(v->texture.BindFlags & D3D11_BIND_SHADER_RESOURCE) || v->texture.ArraySize != 1 || v->texture.MipLevels != 1)
    {
        D3D11_TEXTURE2D_DESC desc = v->texture;

        desc.Width = max(1, desc.Width >> v->desc.Texture2D.MipSlice);
        desc.Height = max(1, desc.Height >> v->desc.Texture2D.MipSlice);
        desc.MipLevels = desc.ArraySize = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = desc.MiscFlags = 0;
        if (FAILED(hr = ID3D11Device_CreateTexture2D(v->device, &desc, NULL, &v->copy))) return hr;
        source = (ID3D11Resource *)v->copy;
    }
    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    vd.Texture2D.MipLevels = 1;
    switch (format)
    {
        case DXGI_FORMAT_NV12:
            vd.Format = DXGI_FORMAT_R8_UNORM;
            break;
        case DXGI_FORMAT_P010:
        case DXGI_FORMAT_P016:
            vd.Format = DXGI_FORMAT_R16_UNORM;
            break;
        case DXGI_FORMAT_YUY2:
            vd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            break;
        default:
            vd.Format = format;
    }
    if (FAILED(hr = ID3D11Device_CreateShaderResourceView(v->device, source, &vd, &v->srv[0]))) return hr;
    if (format == DXGI_FORMAT_NV12 || format == DXGI_FORMAT_P010 || format == DXGI_FORMAT_P016)
    {
        vd.Format = format == DXGI_FORMAT_NV12 ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R16G16_UNORM;
        hr = ID3D11Device_CreateShaderResourceView(v->device, source, &vd, &v->srv[1]);
    }
    return hr;
}

static struct video_output_view *impl_from_output_view(ID3D11VideoProcessorOutputView *iface)
{
    return CONTAINING_RECORD(iface, struct video_output_view, ID3D11VideoProcessorOutputView_iface);
}

static BOOL vo_supports(REFIID riid)
{
    return IsEqualGUID(riid, &IID_ID3D11VideoProcessorOutputView) || IsEqualGUID(riid, &IID_ID3D11View)
            || IsEqualGUID(riid, &IID_ID3D11DeviceChild) || IsEqualGUID(riid, &IID_IUnknown);
}

static ULONG STDMETHODCALLTYPE vo_AddRef(ID3D11VideoProcessorOutputView *iface)
{
    return InterlockedIncrement(&impl_from_output_view(iface)->ref);
}

static ULONG STDMETHODCALLTYPE vo_Release(ID3D11VideoProcessorOutputView *iface)
{
    struct video_output_view *v = impl_from_output_view(iface);
    ULONG ref = InterlockedDecrement(&v->ref);
    unsigned int i;

    if (!ref)
    {
        for (i = 0; i < 2; ++i)
            if (v->rtv[i]) ID3D11RenderTargetView_Release(v->rtv[i]);
        ID3D11Resource_Release(v->resource);
        ID3D11Device_Release(v->device);
        free(v);
    }
    return ref;
}

CHILD_METHODS(vo, video_output_view, ID3D11VideoProcessorOutputView_iface, ID3D11VideoProcessorOutputView)

static void STDMETHODCALLTYPE vo_GetResource(ID3D11VideoProcessorOutputView *iface, ID3D11Resource **resource)
{
    *resource = impl_from_output_view(iface)->resource;
    ID3D11Resource_AddRef(*resource);
}

static void STDMETHODCALLTYPE vo_GetDesc(ID3D11VideoProcessorOutputView *iface,
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC *desc)
{
    *desc = impl_from_output_view(iface)->desc;
}

static HRESULT output_view_create(struct video_output_view *v)
{
    D3D11_RENDER_TARGET_VIEW_DESC vd = {0};
    UINT planes = 1, i;
    HRESULT hr = S_OK;

    if (v->desc.ViewDimension == D3D11_VPOV_DIMENSION_TEXTURE2DARRAY)
    {
        vd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        vd.Texture2DArray.MipSlice = v->desc.Texture2DArray.MipSlice;
        vd.Texture2DArray.FirstArraySlice = v->desc.Texture2DArray.FirstArraySlice;
        vd.Texture2DArray.ArraySize = 1;
    }
    else
    {
        vd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipSlice = v->desc.Texture2D.MipSlice;
    }
    vd.Format = v->format;
    if (v->format == DXGI_FORMAT_NV12 || v->format == DXGI_FORMAT_P010 || v->format == DXGI_FORMAT_P016)
        planes = 2;
    for (i = 0; i < planes && SUCCEEDED(hr); ++i)
    {
        if (planes == 2)
            vd.Format = v->format == DXGI_FORMAT_NV12 ? (i ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R8_UNORM)
                    : (i ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R16_UNORM);
        hr = ID3D11Device_CreateRenderTargetView(v->device, v->resource, &vd, &v->rtv[i]);
    }
    return hr;
}

static void draw(struct video_processor *p, struct video_output_view *out, unsigned int plane,
        const struct constants *cb, const RECT *area, const D3D11_RECT *scissor, BOOL blend)
{
    ID3D11DeviceContext *c = p->deferred;
    const float shrink = plane ? 0.5f : 1.0f;
    D3D11_VIEWPORT vp = {area->left * shrink, area->top * shrink,
            (area->right - area->left) * shrink, (area->bottom - area->top) * shrink, 0, 1};
    D3D11_RECT clip = {scissor->left >> plane, scissor->top >> plane, scissor->right >> plane, scissor->bottom >> plane};

    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)p->cb, 0, NULL, cb, 0, 0);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &out->rtv[plane], NULL);
    ID3D11DeviceContext_OMSetBlendState(c, blend ? p->blend : NULL, NULL, ~0u);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_RSSetScissorRects(c, 1, &clip);
    ID3D11DeviceContext_Draw(c, 4, 0);
}

static HRESULT blit(struct video_processor *p, ID3D11DeviceContext *immediate, struct video_output_view *out,
        UINT count, const D3D11_VIDEO_PROCESSOR_STREAM *streams)
{
    struct coding out_coding = coding_of(&p->space, p->space1);
    const unsigned int planes = out->rtv[1] ? 2 : 1;
    ID3D11CommandList *list = NULL;
    struct constants cb = {0};
    D3D11_RECT scissor;
    unsigned int i, plane;
    ID3D11DeviceContext *c;
    RECT target;
    HRESULT hr;

    if (FAILED(hr = processor_prepare(p))) return hr;
    c = p->deferred;

    SetRect(&target, 0, 0, out->width, out->height);
    if (p->target_set) IntersectRect(&target, &target, &p->target);
    scissor.left = target.left; scissor.top = target.top; scissor.right = target.right; scissor.bottom = target.bottom;

    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_VSSetShader(c, p->vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, p->ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &p->cb);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &p->sampler);
    ID3D11DeviceContext_RSSetState(c, p->raster);

    output_matrix(&cb, out->format, &out_coding);
    cb.in_type = 3;
    cb.alpha = 1.0f;
    if (p->background_yuv)
    {
        struct constants m = {0};
        const float y[4] = {p->background.YCbCr.Y, p->background.YCbCr.Cb, p->background.YCbCr.Cr, 1.0f};

        yuv_to_rgb(&m, &out_coding, FALSE);
        for (i = 0; i < 3; ++i)
            cb.color[i] = m.yuv[i][0] * y[0] + m.yuv[i][1] * y[1] + m.yuv[i][2] * y[2] + m.yuv[i][3];
        cb.color[3] = p->background.YCbCr.A;
    }
    else
    {
        cb.color[0] = p->background.RGBA.R; cb.color[1] = p->background.RGBA.G;
        cb.color[2] = p->background.RGBA.B; cb.color[3] = p->background.RGBA.A;
    }
    if (!IsRectEmpty(&target))
        for (plane = 0; plane < planes; ++plane)
        {
            cb.out_type = planes == 2 ? plane + 1 : 0;
            draw(p, out, plane, &cb, &target, &scissor, FALSE);
        }

    for (i = 0; i < count && i < MAX_STREAMS; ++i)
    {
        const struct stream_state *s = &p->streams[i];
        struct video_input_view *in;
        struct coding coding;
        UINT width, height;
        RECT source, dest;
        BOOL yuv;

        if (!streams[i].Enable || !streams[i].pInputSurface) continue;
        in = impl_from_input_view(streams[i].pInputSurface);
        width = max(1, in->texture.Width >> in->desc.Texture2D.MipSlice);
        height = max(1, in->texture.Height >> in->desc.Texture2D.MipSlice);
        yuv = is_yuv(in->texture.Format);
        coding = coding_of(&s->space, s->space1);
        SetRect(&source, 0, 0, width, height);
        if (s->source_set) source = s->source;
        SetRect(&dest, 0, 0, out->width, out->height);
        if (s->dest_set) dest = s->dest;
        if (IsRectEmpty(&source) || IsRectEmpty(&dest) || IsRectEmpty(&target)) continue;

        if (in->copy)
            ID3D11DeviceContext_CopySubresourceRegion(c, (ID3D11Resource *)in->copy, 0, 0, 0, 0, in->resource,
                    in->desc.Texture2D.MipSlice + in->desc.Texture2D.ArraySlice * in->texture.MipLevels, NULL);

        cb.source[0] = (float)source.left / width;
        cb.source[1] = (float)source.top / height;
        cb.source[2] = (float)(source.right - source.left) / width;
        cb.source[3] = (float)(source.bottom - source.top) / height;
        cb.limit[0] = (source.left + 0.5f) / width;
        cb.limit[1] = (source.top + 0.5f) / height;
        cb.limit[2] = (source.right - 0.5f) / width;
        cb.limit[3] = (source.bottom - 0.5f) / height;
        cb.chroma[0] = yuv ? 0.5f / width : 0.0f;
        cb.in_type = !yuv ? 2 : in->texture.Format == DXGI_FORMAT_YUY2 ? 1 : 0;
        cb.scale = 1.0f;
        if (in->texture.Format == DXGI_FORMAT_P010 || in->texture.Format == DXGI_FORMAT_P016)
            cb.scale = 65535.0f / 65472.0f;
        if (yuv)
            yuv_to_rgb(&cb, &coding, cb.scale != 1.0f);
        else
            rgb_to_full(&cb, coding.rgb_studio);
        cb.turn = s->rotation;
        cb.mirror = s->mirror_set ? (s->mirror_h ? 1 : 0) | (s->mirror_v ? 2 : 0) : 0;
        cb.alpha = s->alpha_set ? s->alpha : 1.0f;

        ID3D11DeviceContext_PSSetShaderResources(c, 0, 2, in->srv);
        for (plane = 0; plane < planes; ++plane)
        {
            cb.out_type = planes == 2 ? plane + 1 : 0;
            draw(p, out, plane, &cb, &dest, &scissor, TRUE);
        }
    }

    if (FAILED(hr = ID3D11DeviceContext_FinishCommandList(c, FALSE, &list))) return hr;
    ID3D11DeviceContext_ExecuteCommandList(immediate, list, TRUE);
    ID3D11CommandList_Release(list);
    return S_OK;
}

static struct video_device *impl_from_video_device(ID3D11VideoDevice1 *iface)
{
    return CONTAINING_RECORD(iface, struct video_device, ID3D11VideoDevice1_iface);
}

static HRESULT STDMETHODCALLTYPE vd_QueryInterface(ID3D11VideoDevice1 *iface, REFIID riid, void **out)
{
    struct video_device *v = impl_from_video_device(iface);

    if (IsEqualGUID(riid, &IID_ID3D11VideoDevice) || IsEqualGUID(riid, &IID_ID3D11VideoDevice1))
    {
        *out = iface;
        ID3D11Device_AddRef(v->device);
        return S_OK;
    }
    return ID3D11Device_QueryInterface(v->device, riid, out);
}

static ULONG STDMETHODCALLTYPE vd_AddRef(ID3D11VideoDevice1 *iface)
{
    return ID3D11Device_AddRef(impl_from_video_device(iface)->device);
}

static ULONG STDMETHODCALLTYPE vd_Release(ID3D11VideoDevice1 *iface)
{
    return ID3D11Device_Release(impl_from_video_device(iface)->device);
}

static HRESULT STDMETHODCALLTYPE vd_CreateVideoProcessorEnumerator(ID3D11VideoDevice1 *iface,
        const D3D11_VIDEO_PROCESSOR_CONTENT_DESC *desc, ID3D11VideoProcessorEnumerator **out);

static const struct ID3D11VideoProcessorVtbl processor_vtbl;
static const struct ID3D11VideoProcessorInputViewVtbl input_view_vtbl;
static const struct ID3D11VideoProcessorOutputViewVtbl output_view_vtbl;
static const struct ID3D11VideoProcessorEnumerator1Vtbl enumerator_vtbl;

static HRESULT STDMETHODCALLTYPE vd_CreateVideoProcessorEnumerator(ID3D11VideoDevice1 *iface,
        const D3D11_VIDEO_PROCESSOR_CONTENT_DESC *desc, ID3D11VideoProcessorEnumerator **out)
{
    struct video_enumerator *e;

    if (!desc) return E_INVALIDARG;
    if (!out) return S_FALSE;
    if (!(e = calloc(1, sizeof(*e)))) return E_OUTOFMEMORY;
    e->ID3D11VideoProcessorEnumerator1_iface.lpVtbl = &enumerator_vtbl;
    e->ref = 1;
    e->device = impl_from_video_device(iface)->device;
    ID3D11Device_AddRef(e->device);
    e->desc = *desc;
    *out = (ID3D11VideoProcessorEnumerator *)&e->ID3D11VideoProcessorEnumerator1_iface;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vd_CreateVideoProcessor(ID3D11VideoDevice1 *iface,
        ID3D11VideoProcessorEnumerator *enumerator, UINT rate, ID3D11VideoProcessor **out)
{
    struct video_processor *p;
    unsigned int i;

    if (!enumerator || rate) return E_INVALIDARG;
    if (!out) return S_FALSE;
    if (!(p = calloc(1, sizeof(*p)))) return E_OUTOFMEMORY;
    p->ID3D11VideoProcessor_iface.lpVtbl = &processor_vtbl;
    p->ref = 1;
    p->device = impl_from_video_device(iface)->device;
    ID3D11Device_AddRef(p->device);
    ID3D11VideoProcessorEnumerator_GetVideoProcessorContentDesc(enumerator, &p->content);
    p->space1 = -1;
    p->background.RGBA.A = 1.0f;
    for (i = 0; i < MAX_STREAMS; ++i)
        p->streams[i].space1 = -1;
    *out = &p->ID3D11VideoProcessor_iface;
    return S_OK;
}

static BOOL texture_of(ID3D11Resource *resource, D3D11_TEXTURE2D_DESC *desc)
{
    D3D11_RESOURCE_DIMENSION dimension;

    ID3D11Resource_GetType(resource, &dimension);
    if (dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return FALSE;
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)resource, desc);
    return desc->SampleDesc.Count == 1;
}

static HRESULT STDMETHODCALLTYPE vd_CreateVideoProcessorInputView(ID3D11VideoDevice1 *iface,
        ID3D11Resource *resource, ID3D11VideoProcessorEnumerator *enumerator,
        const D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC *desc, ID3D11VideoProcessorInputView **out)
{
    D3D11_TEXTURE2D_DESC texture;
    struct video_input_view *v;
    HRESULT hr;

    if (!resource || !desc || desc->ViewDimension != D3D11_VPIV_DIMENSION_TEXTURE2D
            || !texture_of(resource, &texture) || !is_input_format(texture.Format)
            || desc->Texture2D.MipSlice >= texture.MipLevels || desc->Texture2D.ArraySlice >= texture.ArraySize
            || texture.Usage == D3D11_USAGE_STAGING)
        return E_INVALIDARG;
    if (!out) return S_FALSE;
    if (!(v = calloc(1, sizeof(*v)))) return E_OUTOFMEMORY;
    v->ID3D11VideoProcessorInputView_iface.lpVtbl = &input_view_vtbl;
    v->ref = 1;
    v->device = impl_from_video_device(iface)->device;
    ID3D11Device_AddRef(v->device);
    v->resource = resource;
    ID3D11Resource_AddRef(resource);
    v->desc = *desc;
    v->texture = texture;
    if (FAILED(hr = input_view_create(v)))
    {
        ID3D11VideoProcessorInputView_Release(&v->ID3D11VideoProcessorInputView_iface);
        return hr;
    }
    *out = &v->ID3D11VideoProcessorInputView_iface;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vd_CreateVideoProcessorOutputView(ID3D11VideoDevice1 *iface,
        ID3D11Resource *resource, ID3D11VideoProcessorEnumerator *enumerator,
        const D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC *desc, ID3D11VideoProcessorOutputView **out)
{
    D3D11_TEXTURE2D_DESC texture;
    struct video_output_view *v;
    UINT mip;
    HRESULT hr;

    if (!resource || !desc || !texture_of(resource, &texture) || !is_output_format(texture.Format)
            || !(texture.BindFlags & D3D11_BIND_RENDER_TARGET)
            || (desc->ViewDimension != D3D11_VPOV_DIMENSION_TEXTURE2D
            && desc->ViewDimension != D3D11_VPOV_DIMENSION_TEXTURE2DARRAY))
        return E_INVALIDARG;
    mip = desc->Texture2D.MipSlice;
    if (mip >= texture.MipLevels) return E_INVALIDARG;
    if (!out) return S_FALSE;
    if (!(v = calloc(1, sizeof(*v)))) return E_OUTOFMEMORY;
    v->ID3D11VideoProcessorOutputView_iface.lpVtbl = &output_view_vtbl;
    v->ref = 1;
    v->device = impl_from_video_device(iface)->device;
    ID3D11Device_AddRef(v->device);
    v->resource = resource;
    ID3D11Resource_AddRef(resource);
    v->desc = *desc;
    v->format = texture.Format;
    v->width = max(1, texture.Width >> mip);
    v->height = max(1, texture.Height >> mip);
    if (FAILED(hr = output_view_create(v)))
    {
        ID3D11VideoProcessorOutputView_Release(&v->ID3D11VideoProcessorOutputView_iface);
        return hr;
    }
    *out = &v->ID3D11VideoProcessorOutputView_iface;
    return S_OK;
}



static struct video_context *impl_from_video_context(ID3D11VideoContext1 *iface)
{
    return CONTAINING_RECORD(iface, struct video_context, ID3D11VideoContext1_iface);
}

static HRESULT STDMETHODCALLTYPE vc_QueryInterface(ID3D11VideoContext1 *iface, REFIID riid, void **out)
{
    struct video_context *v = impl_from_video_context(iface);

    if (IsEqualGUID(riid, &IID_ID3D11VideoContext) || IsEqualGUID(riid, &IID_ID3D11VideoContext1))
    {
        *out = iface;
        ID3D11DeviceContext_AddRef(v->context);
        return S_OK;
    }
    return ID3D11DeviceContext_QueryInterface(v->context, riid, out);
}

static ULONG STDMETHODCALLTYPE vc_AddRef(ID3D11VideoContext1 *iface)
{
    return ID3D11DeviceContext_AddRef(impl_from_video_context(iface)->context);
}

static ULONG STDMETHODCALLTYPE vc_Release(ID3D11VideoContext1 *iface)
{
    return ID3D11DeviceContext_Release(impl_from_video_context(iface)->context);
}

static void STDMETHODCALLTYPE vc_GetDevice(ID3D11VideoContext1 *iface, ID3D11Device **device)
{
    ID3D11DeviceContext_GetDevice(impl_from_video_context(iface)->context, device);
}

#define PROCESSOR(p) struct video_processor *p = impl_from_processor(processor)
#define STREAM(s) struct stream_state *s; \
    if (stream >= MAX_STREAMS) return; \
    s = &impl_from_processor(processor)->streams[stream]

static void STDMETHODCALLTYPE vc_VideoProcessorSetOutputTargetRect(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, BOOL enable, const RECT *rect)
{
    PROCESSOR(p);

    p->target_set = enable && rect;
    if (p->target_set) p->target = *rect;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetOutputTargetRect(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, BOOL *enabled, RECT *rect)
{
    PROCESSOR(p);

    *enabled = p->target_set;
    *rect = p->target;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetOutputBackgroundColor(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, BOOL yuv, const D3D11_VIDEO_COLOR *color)
{
    PROCESSOR(p);

    p->background_yuv = yuv;
    p->background = *color;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetOutputBackgroundColor(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, BOOL *yuv, D3D11_VIDEO_COLOR *color)
{
    PROCESSOR(p);

    *yuv = p->background_yuv;
    *color = p->background;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetOutputColorSpace(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, const D3D11_VIDEO_PROCESSOR_COLOR_SPACE *space)
{
    PROCESSOR(p);

    p->space = *space;
    p->space1 = -1;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetOutputColorSpace(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, D3D11_VIDEO_PROCESSOR_COLOR_SPACE *space)
{
    PROCESSOR(p);

    *space = p->space;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetOutputColorSpace1(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, DXGI_COLOR_SPACE_TYPE space)
{
    PROCESSOR(p);

    p->space1 = space;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetOutputColorSpace1(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, DXGI_COLOR_SPACE_TYPE *space)
{
    PROCESSOR(p);

    *space = p->space1 < 0 ? DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 : p->space1;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamColorSpace(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, const D3D11_VIDEO_PROCESSOR_COLOR_SPACE *space)
{
    STREAM(s);

    s->space = *space;
    s->space1 = -1;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamColorSpace(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, D3D11_VIDEO_PROCESSOR_COLOR_SPACE *space)
{
    STREAM(s);

    *space = s->space;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamColorSpace1(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, DXGI_COLOR_SPACE_TYPE space)
{
    STREAM(s);

    s->space1 = space;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamColorSpace1(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, DXGI_COLOR_SPACE_TYPE *space)
{
    STREAM(s);

    *space = s->space1 < 0 ? DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601 : s->space1;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamFrameFormat(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, D3D11_VIDEO_FRAME_FORMAT format)
{
    STREAM(s);

    s->frame_format = format;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamFrameFormat(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, D3D11_VIDEO_FRAME_FORMAT *format)
{
    STREAM(s);

    *format = s->frame_format;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamSourceRect(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, BOOL enable, const RECT *rect)
{
    STREAM(s);

    s->source_set = enable && rect;
    if (s->source_set) s->source = *rect;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamSourceRect(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, BOOL *enabled, RECT *rect)
{
    STREAM(s);

    *enabled = s->source_set;
    *rect = s->source;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamDestRect(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, BOOL enable, const RECT *rect)
{
    STREAM(s);

    s->dest_set = enable && rect;
    if (s->dest_set) s->dest = *rect;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamDestRect(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, BOOL *enabled, RECT *rect)
{
    STREAM(s);

    *enabled = s->dest_set;
    *rect = s->dest;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamAlpha(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, BOOL enable, float alpha)
{
    STREAM(s);

    s->alpha_set = enable;
    s->alpha = alpha;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamAlpha(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, BOOL *enabled, float *alpha)
{
    STREAM(s);

    *enabled = s->alpha_set;
    *alpha = s->alpha;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamRotation(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, BOOL enable, D3D11_VIDEO_PROCESSOR_ROTATION rotation)
{
    STREAM(s);

    s->rotation = enable ? rotation : D3D11_VIDEO_PROCESSOR_ROTATION_IDENTITY;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamRotation(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, BOOL *enabled, D3D11_VIDEO_PROCESSOR_ROTATION *rotation)
{
    STREAM(s);

    *enabled = s->rotation != D3D11_VIDEO_PROCESSOR_ROTATION_IDENTITY;
    *rotation = s->rotation;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamMirror(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, BOOL enable, BOOL horizontal, BOOL vertical)
{
    STREAM(s);

    s->mirror_set = enable;
    s->mirror_h = horizontal;
    s->mirror_v = vertical;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamMirror(ID3D11VideoContext1 *iface,
        ID3D11VideoProcessor *processor, UINT stream, BOOL *enabled, BOOL *horizontal, BOOL *vertical)
{
    STREAM(s);

    *enabled = s->mirror_set;
    *horizontal = s->mirror_h;
    *vertical = s->mirror_v;
}

static HRESULT STDMETHODCALLTYPE vc_VideoProcessorBlt(ID3D11VideoContext1 *iface, ID3D11VideoProcessor *processor,
        ID3D11VideoProcessorOutputView *view, UINT frame, UINT count, const D3D11_VIDEO_PROCESSOR_STREAM *streams)
{
    if (!processor || !view || (count && !streams) || count > MAX_STREAMS) return E_INVALIDARG;
    return blit(impl_from_processor(processor), impl_from_video_context(iface)->context,
            impl_from_output_view(view), count, streams);
}


#define BUFFER_TYPES 9

struct video_decoder
{
    ID3D11VideoDecoder ID3D11VideoDecoder_iface;
    LONG ref;
    ID3D11Device *device;
    D3D11_VIDEO_DECODER_DESC desc;
    D3D11_VIDEO_DECODER_CONFIG config;
    UINT64 handle;
    void *buffer[BUFFER_TYPES];
    UINT size[BUFFER_TYPES], submitted[BUFFER_TYPES];
    struct video_decoder_view *view;
    BYTE *picture;
};

struct video_decoder_view
{
    ID3D11VideoDecoderOutputView ID3D11VideoDecoderOutputView_iface;
    LONG ref;
    ID3D11Device *device;
    ID3D11Resource *resource;
    D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC desc;
    D3D11_TEXTURE2D_DESC texture;
};

static const GUID decoder_profiles[] =
{
    {0x1b81be68, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}},
    {0x5b11d51b, 0x2f4c, 0x4452, {0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0}},
    {0x107af0e0, 0xef1a, 0x4d19, {0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13}},
};
static const GUID no_encryption = {0x1b81bed0, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};

static NTSTATUS dxva_call(unsigned int code, void *params)
{
    static NTSTATUS (WINAPI *call)(unsigned int, void *);
    HMODULE module;

    if (!call && (!(module = LoadLibraryA("winegstreamer.dll"))
            || !(call = (void *)GetProcAddress(module, "winegstreamer_dxva"))))
        return (NTSTATUS)0xc00000bb;
    return call(code, params);
}

static DXGI_FORMAT profile_format(int index)
{
    return index == 2 ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
}

static int profile_index(const GUID *profile)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(decoder_profiles); ++i)
        if (IsEqualGUID(profile, &decoder_profiles[i])) return i;
    return -1;
}

static struct video_decoder *impl_from_decoder(ID3D11VideoDecoder *iface)
{
    return CONTAINING_RECORD(iface, struct video_decoder, ID3D11VideoDecoder_iface);
}

static BOOL dc_supports(REFIID riid)
{
    return IsEqualGUID(riid, &IID_ID3D11VideoDecoder) || IsEqualGUID(riid, &IID_ID3D11DeviceChild)
            || IsEqualGUID(riid, &IID_IUnknown);
}

static ULONG STDMETHODCALLTYPE dc_AddRef(ID3D11VideoDecoder *iface)
{
    return InterlockedIncrement(&impl_from_decoder(iface)->ref);
}

static ULONG STDMETHODCALLTYPE dc_Release(ID3D11VideoDecoder *iface)
{
    struct video_decoder *d = impl_from_decoder(iface);
    ULONG ref = InterlockedDecrement(&d->ref);
    unsigned int i;

    if (!ref)
    {
        struct wg_dxva_close_params params = {d->handle};

        dxva_call(unix_wg_dxva_close, &params);
        for (i = 0; i < BUFFER_TYPES; ++i)
            free(d->buffer[i]);
        free(d->picture);
        if (d->view) ID3D11VideoDecoderOutputView_Release(&d->view->ID3D11VideoDecoderOutputView_iface);
        ID3D11Device_Release(d->device);
        free(d);
    }
    return ref;
}

CHILD_METHODS(dc, video_decoder, ID3D11VideoDecoder_iface, ID3D11VideoDecoder)

static HRESULT STDMETHODCALLTYPE dc_GetCreationParameters(ID3D11VideoDecoder *iface, D3D11_VIDEO_DECODER_DESC *desc,
        D3D11_VIDEO_DECODER_CONFIG *config)
{
    *desc = impl_from_decoder(iface)->desc;
    *config = impl_from_decoder(iface)->config;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dc_GetDriverHandle(ID3D11VideoDecoder *iface, HANDLE *handle)
{
    return E_NOTIMPL;
}

static const struct ID3D11VideoDecoderVtbl decoder_vtbl =
{
    dc_QueryInterface, dc_AddRef, dc_Release, dc_GetDevice, dc_GetPrivateData, dc_SetPrivateData,
    dc_SetPrivateDataInterface, dc_GetCreationParameters, dc_GetDriverHandle,
};

static struct video_decoder_view *impl_from_decoder_view(ID3D11VideoDecoderOutputView *iface)
{
    return CONTAINING_RECORD(iface, struct video_decoder_view, ID3D11VideoDecoderOutputView_iface);
}

static BOOL dv_supports(REFIID riid)
{
    return IsEqualGUID(riid, &IID_ID3D11VideoDecoderOutputView) || IsEqualGUID(riid, &IID_ID3D11View)
            || IsEqualGUID(riid, &IID_ID3D11DeviceChild) || IsEqualGUID(riid, &IID_IUnknown);
}

static ULONG STDMETHODCALLTYPE dv_AddRef(ID3D11VideoDecoderOutputView *iface)
{
    return InterlockedIncrement(&impl_from_decoder_view(iface)->ref);
}

static ULONG STDMETHODCALLTYPE dv_Release(ID3D11VideoDecoderOutputView *iface)
{
    struct video_decoder_view *v = impl_from_decoder_view(iface);
    ULONG ref = InterlockedDecrement(&v->ref);

    if (!ref)
    {
        ID3D11Resource_Release(v->resource);
        ID3D11Device_Release(v->device);
        free(v);
    }
    return ref;
}

CHILD_METHODS(dv, video_decoder_view, ID3D11VideoDecoderOutputView_iface, ID3D11VideoDecoderOutputView)

static void STDMETHODCALLTYPE dv_GetResource(ID3D11VideoDecoderOutputView *iface, ID3D11Resource **resource)
{
    *resource = impl_from_decoder_view(iface)->resource;
    ID3D11Resource_AddRef(*resource);
}

static void STDMETHODCALLTYPE dv_GetDesc(ID3D11VideoDecoderOutputView *iface,
        D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC *desc)
{
    *desc = impl_from_decoder_view(iface)->desc;
}

static const struct ID3D11VideoDecoderOutputViewVtbl decoder_view_vtbl =
{
    dv_QueryInterface, dv_AddRef, dv_Release, dv_GetDevice, dv_GetPrivateData, dv_SetPrivateData,
    dv_SetPrivateDataInterface, dv_GetResource, dv_GetDesc,
};

static UINT STDMETHODCALLTYPE vd_GetVideoDecoderProfileCount(ID3D11VideoDevice1 *iface)
{
    return ARRAY_SIZE(decoder_profiles);
}

static HRESULT STDMETHODCALLTYPE vd_GetVideoDecoderProfile(ID3D11VideoDevice1 *iface, UINT index, GUID *profile)
{
    if (index >= ARRAY_SIZE(decoder_profiles) || !profile) return E_INVALIDARG;
    *profile = decoder_profiles[index];
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vd_CheckVideoDecoderFormat(ID3D11VideoDevice1 *iface, const GUID *profile,
        DXGI_FORMAT format, BOOL *supported)
{
    if (!profile || !supported) return E_INVALIDARG;
    *supported = FALSE;
    if (profile_index(profile) < 0) return E_INVALIDARG;
    *supported = format == profile_format(profile_index(profile));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vd_GetVideoDecoderConfigCount(ID3D11VideoDevice1 *iface,
        const D3D11_VIDEO_DECODER_DESC *desc, UINT *count)
{
    if (!desc || !count) return E_INVALIDARG;
    *count = 0;
    if (profile_index(&desc->Guid) < 0 || desc->OutputFormat != profile_format(profile_index(&desc->Guid)))
        return E_INVALIDARG;
    *count = 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vd_GetVideoDecoderConfig(ID3D11VideoDevice1 *iface,
        const D3D11_VIDEO_DECODER_DESC *desc, UINT index, D3D11_VIDEO_DECODER_CONFIG *config)
{
    if (!desc || !config || index || profile_index(&desc->Guid) < 0) return E_INVALIDARG;
    memset(config, 0, sizeof(*config));
    config->guidConfigBitstreamEncryption = no_encryption;
    config->guidConfigMBcontrolEncryption = no_encryption;
    config->guidConfigResidDiffEncryption = no_encryption;
    config->ConfigBitstreamRaw = profile_index(&desc->Guid) ? 1 : 2;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vd_CreateVideoDecoder(ID3D11VideoDevice1 *iface,
        const D3D11_VIDEO_DECODER_DESC *desc, const D3D11_VIDEO_DECODER_CONFIG *config, ID3D11VideoDecoder **out)
{
    struct wg_dxva_open_params params = {0};
    struct video_decoder *d;

    int index;

    if (!desc || !config || !out || (index = profile_index(&desc->Guid)) < 0
            || desc->OutputFormat != profile_format(index) || !desc->SampleWidth || !desc->SampleHeight
            || config->ConfigBitstreamRaw != (index ? 1 : 2))
        return E_INVALIDARG;
    params.codec = index ? WG_DXVA_HEVC : WG_DXVA_H264;
    if (dxva_call(unix_wg_dxva_open, &params)) return E_FAIL;
    if (!(d = calloc(1, sizeof(*d))))
    {
        struct wg_dxva_close_params close = {params.handle};
        dxva_call(unix_wg_dxva_close, &close);
        return E_OUTOFMEMORY;
    }
    d->ID3D11VideoDecoder_iface.lpVtbl = &decoder_vtbl;
    d->ref = 1;
    d->device = impl_from_video_device(iface)->device;
    ID3D11Device_AddRef(d->device);
    d->desc = *desc;
    d->config = *config;
    d->handle = params.handle;
    *out = &d->ID3D11VideoDecoder_iface;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vd_CreateVideoDecoderOutputView(ID3D11VideoDevice1 *iface, ID3D11Resource *resource,
        const D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC *desc, ID3D11VideoDecoderOutputView **out)
{
    D3D11_TEXTURE2D_DESC texture;
    struct video_decoder_view *v;

    if (!resource || !desc || profile_index(&desc->DecodeProfile) < 0
            || desc->ViewDimension != D3D11_VDOV_DIMENSION_TEXTURE2D || !texture_of(resource, &texture)
            || texture.Format != profile_format(profile_index(&desc->DecodeProfile))
            || !(texture.BindFlags & D3D11_BIND_DECODER)
            || desc->Texture2D.ArraySlice >= texture.ArraySize)
        return E_INVALIDARG;
    if (!out) return S_FALSE;
    if (!(v = calloc(1, sizeof(*v)))) return E_OUTOFMEMORY;
    v->ID3D11VideoDecoderOutputView_iface.lpVtbl = &decoder_view_vtbl;
    v->ref = 1;
    v->device = impl_from_video_device(iface)->device;
    ID3D11Device_AddRef(v->device);
    v->resource = resource;
    ID3D11Resource_AddRef(resource);
    v->desc = *desc;
    v->texture = texture;
    *out = &v->ID3D11VideoDecoderOutputView_iface;
    return S_OK;
}

static UINT decoder_buffer_size(const struct video_decoder *d, D3D11_VIDEO_DECODER_BUFFER_TYPE type)
{
    switch (type)
    {
        case D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS:
        case D3D11_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX:
            return 2048;
        case D3D11_VIDEO_DECODER_BUFFER_SLICE_CONTROL:
            return 64 * 1024;
        case D3D11_VIDEO_DECODER_BUFFER_BITSTREAM:
            return max(d->desc.SampleWidth * d->desc.SampleHeight * 3 / 2, 2u * 1024 * 1024);
        default:
            return 0;
    }
}

static HRESULT STDMETHODCALLTYPE vc_GetDecoderBuffer(ID3D11VideoContext1 *iface, ID3D11VideoDecoder *decoder,
        D3D11_VIDEO_DECODER_BUFFER_TYPE type, UINT *size, void **data)
{
    struct video_decoder *d;

    if (!decoder || !size || !data) return E_INVALIDARG;
    d = impl_from_decoder(decoder);
    if ((unsigned int)type >= BUFFER_TYPES || !decoder_buffer_size(d, type)) return E_INVALIDARG;
    if (!d->buffer[type])
    {
        if (!(d->buffer[type] = calloc(1, decoder_buffer_size(d, type)))) return E_OUTOFMEMORY;
        d->size[type] = decoder_buffer_size(d, type);
    }
    *size = d->size[type];
    *data = d->buffer[type];
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vc_ReleaseDecoderBuffer(ID3D11VideoContext1 *iface, ID3D11VideoDecoder *decoder,
        D3D11_VIDEO_DECODER_BUFFER_TYPE type)
{
    return decoder ? S_OK : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE vc_DecoderBeginFrame(ID3D11VideoContext1 *iface, ID3D11VideoDecoder *decoder,
        ID3D11VideoDecoderOutputView *view, UINT key_size, const void *key)
{
    struct video_decoder *d;

    if (!decoder || !view || key_size) return E_INVALIDARG;
    d = impl_from_decoder(decoder);
    ID3D11VideoDecoderOutputView_AddRef(view);
    if (d->view) ID3D11VideoDecoderOutputView_Release(&d->view->ID3D11VideoDecoderOutputView_iface);
    d->view = impl_from_decoder_view(view);
    memset(d->submitted, 0, sizeof(d->submitted));
    return S_OK;
}

static void submit(struct video_decoder *d, UINT type, UINT offset, UINT size)
{
    if (type < BUFFER_TYPES && !offset && size <= d->size[type])
        d->submitted[type] = size;
    else
        WARN("Buffer %u (offset %u, size %u) is not taken.\n", type, offset, size);
}

static HRESULT STDMETHODCALLTYPE vc_SubmitDecoderBuffers(ID3D11VideoContext1 *iface, ID3D11VideoDecoder *decoder,
        UINT count, const D3D11_VIDEO_DECODER_BUFFER_DESC *descs)
{
    UINT i;

    if (!decoder || !descs) return E_INVALIDARG;
    for (i = 0; i < count; ++i)
        submit(impl_from_decoder(decoder), descs[i].BufferType, descs[i].DataOffset, descs[i].DataSize);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vc_SubmitDecoderBuffers1(ID3D11VideoContext1 *iface, ID3D11VideoDecoder *decoder,
        UINT count, const D3D11_VIDEO_DECODER_BUFFER_DESC1 *descs)
{
    UINT i;

    if (!decoder || !descs) return E_INVALIDARG;
    for (i = 0; i < count; ++i)
        submit(impl_from_decoder(decoder), descs[i].BufferType, descs[i].DataOffset, descs[i].DataSize);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vc_DecoderEndFrame(ID3D11VideoContext1 *iface, ID3D11VideoDecoder *decoder)
{
    struct wg_dxva_decode_params params = {0};
    struct video_decoder_view *view;
    struct video_decoder *d;
    UINT pitch, height;
    HRESULT hr = S_OK;

    if (!decoder) return E_INVALIDARG;
    d = impl_from_decoder(decoder);
    if (!(view = d->view)) return E_INVALIDARG;
    d->view = NULL;
    params.ten_bit = view->texture.Format == DXGI_FORMAT_P010;
    pitch = view->texture.Width << params.ten_bit;
    height = view->texture.Height;
    if (!d->picture && !(d->picture = malloc((size_t)pitch * height * 3 / 2)))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    params.handle = d->handle;
    params.picture = (UINT_PTR)d->buffer[D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS];
    params.picture_size = d->submitted[D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS];
    if (d->submitted[D3D11_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX])
    {
        params.matrices = (UINT_PTR)d->buffer[D3D11_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX];
        params.matrices_size = d->submitted[D3D11_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX];
    }
    params.data = (UINT_PTR)d->buffer[D3D11_VIDEO_DECODER_BUFFER_BITSTREAM];
    params.data_size = d->submitted[D3D11_VIDEO_DECODER_BUFFER_BITSTREAM];
    params.output = (UINT_PTR)d->picture;
    params.pitch = pitch;
    params.width = view->texture.Width;
    params.height = height;
    if (params.picture_size && params.data_size)
    {
        if (dxva_call(unix_wg_dxva_decode, &params))
            hr = E_FAIL;
        else if (params.got)
            ID3D11DeviceContext_UpdateSubresource(impl_from_video_context(iface)->context, view->resource,
                    view->desc.Texture2D.ArraySlice, NULL, d->picture, pitch, 0);
    }
done:
    ID3D11VideoDecoderOutputView_Release(&view->ID3D11VideoDecoderOutputView_iface);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vd_CreateAuthenticatedChannel(ID3D11VideoDevice1 *This, D3D11_AUTHENTICATED_CHANNEL_TYPE ChannelType, ID3D11AuthenticatedChannel **ppAuthenticatedChannel)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vd_CreateCryptoSession(ID3D11VideoDevice1 *This, const GUID *pCryptoType, const GUID *pDecoderProfile, const GUID *pKeyExchangeType, ID3D11CryptoSession **ppCryptoSession)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}





static HRESULT STDMETHODCALLTYPE vd_GetContentProtectionCaps(ID3D11VideoDevice1 *This, const GUID *pCryptoType, const GUID *pDecoderProfile, D3D11_VIDEO_CONTENT_PROTECTION_CAPS *pCaps)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vd_CheckCryptoKeyExchange(ID3D11VideoDevice1 *This, const GUID *pCryptoType, const GUID *pDecoderProfile, UINT Index, GUID *pKeyExchangeType)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vd_SetPrivateData(ID3D11VideoDevice1 *This, REFGUID guid, UINT DataSize, const void *pData)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vd_SetPrivateDataInterface(ID3D11VideoDevice1 *This, REFGUID guid, const IUnknown *pData)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vd_GetCryptoSessionPrivateDataSize(ID3D11VideoDevice1 *This, const GUID *crypto_type, const GUID *decoder_profile, const GUID *key_exchange_type, UINT *input_size, UINT *output_size)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vd_GetVideoDecoderCaps(ID3D11VideoDevice1 *This, const GUID *decoder_profile, UINT sample_width, UINT sample_height, const DXGI_RATIONAL *framerate, UINT bitrate, const GUID *crypto_type, UINT *decoder_caps)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vd_CheckVideoDecoderDownsampling(ID3D11VideoDevice1 *This, const D3D11_VIDEO_DECODER_DESC *input_desc, DXGI_COLOR_SPACE_TYPE input_colour_space, const D3D11_VIDEO_DECODER_CONFIG *input_config, const DXGI_RATIONAL *framerate, const D3D11_VIDEO_SAMPLE_DESC *output_desc, BOOL *supported, BOOL *real_time_hint)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vd_RecommendVideoDecoderDownsampleParameters(ID3D11VideoDevice1 *This, const D3D11_VIDEO_DECODER_DESC *input_desc, DXGI_COLOR_SPACE_TYPE input_colour_space, const D3D11_VIDEO_DECODER_CONFIG *input_config, const DXGI_RATIONAL *framerate, D3D11_VIDEO_SAMPLE_DESC *recommended_output_desc)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vc_GetPrivateData(ID3D11VideoContext1 *This, REFGUID guid, UINT *pDataSize, void *pData)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vc_SetPrivateData(ID3D11VideoContext1 *This, REFGUID guid, UINT DataSize, const void *pData)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vc_SetPrivateDataInterface(ID3D11VideoContext1 *This, REFGUID guid, const IUnknown *pData)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}






static HRESULT STDMETHODCALLTYPE vc_DecoderExtension(ID3D11VideoContext1 *This, ID3D11VideoDecoder *decoder, const D3D11_VIDEO_DECODER_EXTENSION *extension)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetOutputAlphaFillMode(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, D3D11_VIDEO_PROCESSOR_ALPHA_FILL_MODE alpha_fill_mode, UINT stream_idx)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetOutputConstriction(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, BOOL enable, SIZE size)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetOutputStereoMode(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, BOOL enable)
{
    FIXME("stub\n");
}

static HRESULT STDMETHODCALLTYPE vc_VideoProcessorSetOutputExtension(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, const GUID *guid, UINT data_size, void *data)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetOutputAlphaFillMode(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, D3D11_VIDEO_PROCESSOR_ALPHA_FILL_MODE *alpha_fill_mode, UINT *stream_idx)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetOutputConstriction(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, BOOL *enabled, SIZE *size)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetOutputStereoMode(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, BOOL *enabled)
{
    FIXME("stub\n");
}

static HRESULT STDMETHODCALLTYPE vc_VideoProcessorGetOutputExtension(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, const GUID *guid, UINT data_size, void *data)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamOutputRate(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, D3D11_VIDEO_PROCESSOR_OUTPUT_RATE rate, BOOL repeat, const DXGI_RATIONAL *custom_rate)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamPalette(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, UINT entry_count, const UINT *entries)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamPixelAspectRatio(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, BOOL enable, const DXGI_RATIONAL *src_aspect_ratio, const DXGI_RATIONAL *dst_aspect_ratio)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamLumaKey(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, BOOL enable, float lower, float upper)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamStereoFormat(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, BOOL enable, D3D11_VIDEO_PROCESSOR_STEREO_FORMAT format, BOOL left_view_frame0, BOOL base_view_frame0, D3D11_VIDEO_PROCESSOR_STEREO_FLIP_MODE flip_mode, int mono_offset)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamAutoProcessingMode(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, BOOL enable)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetStreamFilter(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, D3D11_VIDEO_PROCESSOR_FILTER filter, BOOL enable, int level)
{
    FIXME("stub\n");
}

static HRESULT STDMETHODCALLTYPE vc_VideoProcessorSetStreamExtension(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, const GUID *guid, UINT data_size, void *data)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamOutputRate(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, D3D11_VIDEO_PROCESSOR_OUTPUT_RATE *rate, BOOL *repeat, DXGI_RATIONAL *custom_rate)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamPalette(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, UINT entry_count, UINT *entries)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamPixelAspectRatio(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, BOOL *enabled, DXGI_RATIONAL *src_aspect_ratio, DXGI_RATIONAL *dst_aspect_ratio)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamLumaKey(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, BOOL *enabled, float *lower, float *upper)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamStereoFormat(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, BOOL *enabled, D3D11_VIDEO_PROCESSOR_STEREO_FORMAT *format, BOOL *left_view_frame0, BOOL *base_view_frame0, D3D11_VIDEO_PROCESSOR_STEREO_FLIP_MODE *flip_mode, int *mono_offset)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamAutoProcessingMode(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, BOOL *enabled)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetStreamFilter(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, D3D11_VIDEO_PROCESSOR_FILTER filter, BOOL *enabled, int *level)
{
    FIXME("stub\n");
}

static HRESULT STDMETHODCALLTYPE vc_VideoProcessorGetStreamExtension(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT stream_idx, const GUID *guid, UINT data_size, void *data)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vc_NegotiateCryptoSessionKeyExchange(ID3D11VideoContext1 *This, ID3D11CryptoSession *session, UINT data_size, void *data)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE vc_EncryptionBlt(ID3D11VideoContext1 *This, ID3D11CryptoSession *session, ID3D11Texture2D *src_surface, ID3D11Texture2D *dst_surface, UINT iv_size, void *iv)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_DecryptionBlt(ID3D11VideoContext1 *This, ID3D11CryptoSession *session, ID3D11Texture2D *src_surface, ID3D11Texture2D *dst_surface, D3D11_ENCRYPTED_BLOCK_INFO *block_info, UINT key_size, const void *key, UINT iv_size, void *iv)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_StartSessionKeyRefresh(ID3D11VideoContext1 *This, ID3D11CryptoSession *session, UINT random_number_size, void *random_number)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_FinishSessionKeyRefresh(ID3D11VideoContext1 *This, ID3D11CryptoSession *session)
{
    FIXME("stub\n");
}

static HRESULT STDMETHODCALLTYPE vc_GetEncryptionBltKey(ID3D11VideoContext1 *This, ID3D11CryptoSession *session, UINT key_size, void *key)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vc_NegotiateAuthenticatedChannelKeyExchange(ID3D11VideoContext1 *This, ID3D11AuthenticatedChannel *channel, UINT data_size, void *data)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vc_QueryAuthenticatedChannel(ID3D11VideoContext1 *This, ID3D11AuthenticatedChannel *channel, UINT input_size, const void *input, UINT output_size, void *output)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vc_ConfigureAuthenticatedChannel(ID3D11VideoContext1 *This, ID3D11AuthenticatedChannel *channel, UINT input_size, const void *input, D3D11_AUTHENTICATED_CONFIGURE_OUTPUT *output)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}


static HRESULT STDMETHODCALLTYPE vc_GetDataForNewHardwareKey(ID3D11VideoContext1 *This, ID3D11CryptoSession *session, UINT input_size, const void *input_data, UINT64 *output_data)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vc_CheckCryptoSessionStatus(ID3D11VideoContext1 *This, ID3D11CryptoSession *session, D3D11_CRYPTO_SESSION_STATUS *status)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vc_DecoderEnableDownsampling(ID3D11VideoContext1 *This, ID3D11VideoDecoder *decoder, DXGI_COLOR_SPACE_TYPE colour_space, const D3D11_VIDEO_SAMPLE_DESC *output_desc, UINT reference_frame_count)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE vc_DecoderUpdateDownsampling(ID3D11VideoContext1 *This, ID3D11VideoDecoder *decoder, const D3D11_VIDEO_SAMPLE_DESC *output_desc)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE vc_VideoProcessorSetOutputShaderUsage(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, BOOL shader_usage)
{
    FIXME("stub\n");
}

static void STDMETHODCALLTYPE vc_VideoProcessorGetOutputShaderUsage(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, BOOL *shader_usage)
{
    FIXME("stub\n");
}

static HRESULT STDMETHODCALLTYPE vc_VideoProcessorGetBehaviorHints(ID3D11VideoContext1 *This, ID3D11VideoProcessor *processor, UINT output_width, UINT output_height, DXGI_FORMAT output_format, UINT stream_count, const D3D11_VIDEO_PROCESSOR_STREAM_BEHAVIOR_HINT *streams, UINT *behaviour_hints)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static const struct ID3D11VideoDevice1Vtbl video_device_vtbl =
{
    .QueryInterface = vd_QueryInterface,
    .AddRef = vd_AddRef,
    .Release = vd_Release,
    .CreateVideoDecoder = vd_CreateVideoDecoder,
    .CreateVideoProcessor = vd_CreateVideoProcessor,
    .CreateAuthenticatedChannel = vd_CreateAuthenticatedChannel,
    .CreateCryptoSession = vd_CreateCryptoSession,
    .CreateVideoDecoderOutputView = vd_CreateVideoDecoderOutputView,
    .CreateVideoProcessorInputView = vd_CreateVideoProcessorInputView,
    .CreateVideoProcessorOutputView = vd_CreateVideoProcessorOutputView,
    .CreateVideoProcessorEnumerator = vd_CreateVideoProcessorEnumerator,
    .GetVideoDecoderProfileCount = vd_GetVideoDecoderProfileCount,
    .GetVideoDecoderProfile = vd_GetVideoDecoderProfile,
    .CheckVideoDecoderFormat = vd_CheckVideoDecoderFormat,
    .GetVideoDecoderConfigCount = vd_GetVideoDecoderConfigCount,
    .GetVideoDecoderConfig = vd_GetVideoDecoderConfig,
    .GetContentProtectionCaps = vd_GetContentProtectionCaps,
    .CheckCryptoKeyExchange = vd_CheckCryptoKeyExchange,
    .SetPrivateData = vd_SetPrivateData,
    .SetPrivateDataInterface = vd_SetPrivateDataInterface,
    .GetCryptoSessionPrivateDataSize = vd_GetCryptoSessionPrivateDataSize,
    .GetVideoDecoderCaps = vd_GetVideoDecoderCaps,
    .CheckVideoDecoderDownsampling = vd_CheckVideoDecoderDownsampling,
    .RecommendVideoDecoderDownsampleParameters = vd_RecommendVideoDecoderDownsampleParameters,
};

static const struct ID3D11VideoContext1Vtbl video_context_vtbl =
{
    .QueryInterface = vc_QueryInterface,
    .AddRef = vc_AddRef,
    .Release = vc_Release,
    .GetDevice = vc_GetDevice,
    .GetPrivateData = vc_GetPrivateData,
    .SetPrivateData = vc_SetPrivateData,
    .SetPrivateDataInterface = vc_SetPrivateDataInterface,
    .GetDecoderBuffer = vc_GetDecoderBuffer,
    .ReleaseDecoderBuffer = vc_ReleaseDecoderBuffer,
    .DecoderBeginFrame = vc_DecoderBeginFrame,
    .DecoderEndFrame = vc_DecoderEndFrame,
    .SubmitDecoderBuffers = vc_SubmitDecoderBuffers,
    .DecoderExtension = vc_DecoderExtension,
    .VideoProcessorSetOutputTargetRect = vc_VideoProcessorSetOutputTargetRect,
    .VideoProcessorSetOutputBackgroundColor = vc_VideoProcessorSetOutputBackgroundColor,
    .VideoProcessorSetOutputColorSpace = vc_VideoProcessorSetOutputColorSpace,
    .VideoProcessorSetOutputAlphaFillMode = vc_VideoProcessorSetOutputAlphaFillMode,
    .VideoProcessorSetOutputConstriction = vc_VideoProcessorSetOutputConstriction,
    .VideoProcessorSetOutputStereoMode = vc_VideoProcessorSetOutputStereoMode,
    .VideoProcessorSetOutputExtension = vc_VideoProcessorSetOutputExtension,
    .VideoProcessorGetOutputTargetRect = vc_VideoProcessorGetOutputTargetRect,
    .VideoProcessorGetOutputBackgroundColor = vc_VideoProcessorGetOutputBackgroundColor,
    .VideoProcessorGetOutputColorSpace = vc_VideoProcessorGetOutputColorSpace,
    .VideoProcessorGetOutputAlphaFillMode = vc_VideoProcessorGetOutputAlphaFillMode,
    .VideoProcessorGetOutputConstriction = vc_VideoProcessorGetOutputConstriction,
    .VideoProcessorGetOutputStereoMode = vc_VideoProcessorGetOutputStereoMode,
    .VideoProcessorGetOutputExtension = vc_VideoProcessorGetOutputExtension,
    .VideoProcessorSetStreamFrameFormat = vc_VideoProcessorSetStreamFrameFormat,
    .VideoProcessorSetStreamColorSpace = vc_VideoProcessorSetStreamColorSpace,
    .VideoProcessorSetStreamOutputRate = vc_VideoProcessorSetStreamOutputRate,
    .VideoProcessorSetStreamSourceRect = vc_VideoProcessorSetStreamSourceRect,
    .VideoProcessorSetStreamDestRect = vc_VideoProcessorSetStreamDestRect,
    .VideoProcessorSetStreamAlpha = vc_VideoProcessorSetStreamAlpha,
    .VideoProcessorSetStreamPalette = vc_VideoProcessorSetStreamPalette,
    .VideoProcessorSetStreamPixelAspectRatio = vc_VideoProcessorSetStreamPixelAspectRatio,
    .VideoProcessorSetStreamLumaKey = vc_VideoProcessorSetStreamLumaKey,
    .VideoProcessorSetStreamStereoFormat = vc_VideoProcessorSetStreamStereoFormat,
    .VideoProcessorSetStreamAutoProcessingMode = vc_VideoProcessorSetStreamAutoProcessingMode,
    .VideoProcessorSetStreamFilter = vc_VideoProcessorSetStreamFilter,
    .VideoProcessorSetStreamExtension = vc_VideoProcessorSetStreamExtension,
    .VideoProcessorGetStreamFrameFormat = vc_VideoProcessorGetStreamFrameFormat,
    .VideoProcessorGetStreamColorSpace = vc_VideoProcessorGetStreamColorSpace,
    .VideoProcessorGetStreamOutputRate = vc_VideoProcessorGetStreamOutputRate,
    .VideoProcessorGetStreamSourceRect = vc_VideoProcessorGetStreamSourceRect,
    .VideoProcessorGetStreamDestRect = vc_VideoProcessorGetStreamDestRect,
    .VideoProcessorGetStreamAlpha = vc_VideoProcessorGetStreamAlpha,
    .VideoProcessorGetStreamPalette = vc_VideoProcessorGetStreamPalette,
    .VideoProcessorGetStreamPixelAspectRatio = vc_VideoProcessorGetStreamPixelAspectRatio,
    .VideoProcessorGetStreamLumaKey = vc_VideoProcessorGetStreamLumaKey,
    .VideoProcessorGetStreamStereoFormat = vc_VideoProcessorGetStreamStereoFormat,
    .VideoProcessorGetStreamAutoProcessingMode = vc_VideoProcessorGetStreamAutoProcessingMode,
    .VideoProcessorGetStreamFilter = vc_VideoProcessorGetStreamFilter,
    .VideoProcessorGetStreamExtension = vc_VideoProcessorGetStreamExtension,
    .VideoProcessorBlt = vc_VideoProcessorBlt,
    .NegotiateCryptoSessionKeyExchange = vc_NegotiateCryptoSessionKeyExchange,
    .EncryptionBlt = vc_EncryptionBlt,
    .DecryptionBlt = vc_DecryptionBlt,
    .StartSessionKeyRefresh = vc_StartSessionKeyRefresh,
    .FinishSessionKeyRefresh = vc_FinishSessionKeyRefresh,
    .GetEncryptionBltKey = vc_GetEncryptionBltKey,
    .NegotiateAuthenticatedChannelKeyExchange = vc_NegotiateAuthenticatedChannelKeyExchange,
    .QueryAuthenticatedChannel = vc_QueryAuthenticatedChannel,
    .ConfigureAuthenticatedChannel = vc_ConfigureAuthenticatedChannel,
    .VideoProcessorSetStreamRotation = vc_VideoProcessorSetStreamRotation,
    .VideoProcessorGetStreamRotation = vc_VideoProcessorGetStreamRotation,
    .SubmitDecoderBuffers1 = vc_SubmitDecoderBuffers1,
    .GetDataForNewHardwareKey = vc_GetDataForNewHardwareKey,
    .CheckCryptoSessionStatus = vc_CheckCryptoSessionStatus,
    .DecoderEnableDownsampling = vc_DecoderEnableDownsampling,
    .DecoderUpdateDownsampling = vc_DecoderUpdateDownsampling,
    .VideoProcessorSetOutputColorSpace1 = vc_VideoProcessorSetOutputColorSpace1,
    .VideoProcessorSetOutputShaderUsage = vc_VideoProcessorSetOutputShaderUsage,
    .VideoProcessorGetOutputColorSpace1 = vc_VideoProcessorGetOutputColorSpace1,
    .VideoProcessorGetOutputShaderUsage = vc_VideoProcessorGetOutputShaderUsage,
    .VideoProcessorSetStreamColorSpace1 = vc_VideoProcessorSetStreamColorSpace1,
    .VideoProcessorSetStreamMirror = vc_VideoProcessorSetStreamMirror,
    .VideoProcessorGetStreamColorSpace1 = vc_VideoProcessorGetStreamColorSpace1,
    .VideoProcessorGetStreamMirror = vc_VideoProcessorGetStreamMirror,
    .VideoProcessorGetBehaviorHints = vc_VideoProcessorGetBehaviorHints,
};

static const struct ID3D11VideoProcessorEnumerator1Vtbl enumerator_vtbl =
{
    .QueryInterface = ve_QueryInterface,
    .AddRef = ve_AddRef,
    .Release = ve_Release,
    .GetDevice = ve_GetDevice,
    .GetPrivateData = ve_GetPrivateData,
    .SetPrivateData = ve_SetPrivateData,
    .SetPrivateDataInterface = ve_SetPrivateDataInterface,
    .GetVideoProcessorContentDesc = ve_GetVideoProcessorContentDesc,
    .CheckVideoProcessorFormat = ve_CheckVideoProcessorFormat,
    .GetVideoProcessorCaps = ve_GetVideoProcessorCaps,
    .GetVideoProcessorRateConversionCaps = ve_GetVideoProcessorRateConversionCaps,
    .GetVideoProcessorCustomRate = ve_GetVideoProcessorCustomRate,
    .GetVideoProcessorFilterRange = ve_GetVideoProcessorFilterRange,
    .CheckVideoProcessorFormatConversion = ve_CheckVideoProcessorFormatConversion,
};

static const struct ID3D11VideoProcessorVtbl processor_vtbl =
{
    .QueryInterface = vp_QueryInterface,
    .AddRef = vp_AddRef,
    .Release = vp_Release,
    .GetDevice = vp_GetDevice,
    .GetPrivateData = vp_GetPrivateData,
    .SetPrivateData = vp_SetPrivateData,
    .SetPrivateDataInterface = vp_SetPrivateDataInterface,
    .GetContentDesc = vp_GetContentDesc,
    .GetRateConversionCaps = vp_GetRateConversionCaps,
};

static const struct ID3D11VideoProcessorInputViewVtbl input_view_vtbl =
{
    .QueryInterface = vi_QueryInterface,
    .AddRef = vi_AddRef,
    .Release = vi_Release,
    .GetDevice = vi_GetDevice,
    .GetPrivateData = vi_GetPrivateData,
    .SetPrivateData = vi_SetPrivateData,
    .SetPrivateDataInterface = vi_SetPrivateDataInterface,
    .GetResource = vi_GetResource,
    .GetDesc = vi_GetDesc,
};

static const struct ID3D11VideoProcessorOutputViewVtbl output_view_vtbl =
{
    .QueryInterface = vo_QueryInterface,
    .AddRef = vo_AddRef,
    .Release = vo_Release,
    .GetDevice = vo_GetDevice,
    .GetPrivateData = vo_GetPrivateData,
    .SetPrivateData = vo_SetPrivateData,
    .SetPrivateDataInterface = vo_SetPrivateDataInterface,
    .GetResource = vo_GetResource,
    .GetDesc = vo_GetDesc,
};

HRESULT d3d11_video_device_query(void **slot, ID3D11Device *device, REFIID riid, void **out)
{
    struct video_device *v = *slot;

    if (!v)
    {
        if (!(v = calloc(1, sizeof(*v)))) return E_OUTOFMEMORY;
        v->ID3D11VideoDevice1_iface.lpVtbl = &video_device_vtbl;
        v->device = device;
        if (InterlockedCompareExchangePointer(slot, v, NULL))
        {
            free(v);
            v = *slot;
        }
    }
    return ID3D11VideoDevice1_QueryInterface(&v->ID3D11VideoDevice1_iface, riid, out);
}

HRESULT d3d11_video_context_query(void **slot, ID3D11DeviceContext *context, REFIID riid, void **out)
{
    struct video_context *v = *slot;

    if (!v)
    {
        if (!(v = calloc(1, sizeof(*v)))) return E_OUTOFMEMORY;
        v->ID3D11VideoContext1_iface.lpVtbl = &video_context_vtbl;
        v->context = context;
        if (InterlockedCompareExchangePointer(slot, v, NULL))
        {
            free(v);
            v = *slot;
        }
    }
    return ID3D11VideoContext1_QueryInterface(&v->ID3D11VideoContext1_iface, riid, out);
}
