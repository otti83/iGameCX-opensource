/*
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

#if 0
#pragma makedep unix
#endif

#include "config.h"

#ifdef HAVE_FFMPEG

#include <stdarg.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <pthread.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include "ntstatus.h"
#include "winternl.h"
#include "windef.h"
#include "winbase.h"
#include "initguid.h"
#include "d3d9types.h"
#include "mfapi.h"
#include "mferror.h"

#include "dxva.h"
#include "unixlib.h"
#include "wine/igamecx_guest_ptr.h"

static inline uint8_t *client_data(uint64_t address)
{
    return igamecx_winevulkan_client_handle_to_host(address);
}

#define TIME_BASE_100NS ((AVRational){1, 10000000})
#define QUEUE_LIMIT (64 * 1024 * 1024)

#define say(...) do { fprintf(stderr, "winegstreamer(ffmpeg): " __VA_ARGS__); } while (0)

DEFINE_MEDIATYPE_GUID(MFVideoFormat_CVID_, MAKEFOURCC('c','v','i','d'));

static enum AVPixelFormat pix_from_wg(wg_video_format format)
{
    switch (format)
    {
    case WG_VIDEO_FORMAT_BGRA: return AV_PIX_FMT_BGRA;
    case WG_VIDEO_FORMAT_BGRx: return AV_PIX_FMT_BGR0;
    case WG_VIDEO_FORMAT_BGR: return AV_PIX_FMT_BGR24;
    case WG_VIDEO_FORMAT_RGB15: return AV_PIX_FMT_RGB555LE;
    case WG_VIDEO_FORMAT_RGB16: return AV_PIX_FMT_RGB565LE;
    case WG_VIDEO_FORMAT_RGBA: return AV_PIX_FMT_RGBA;
    case WG_VIDEO_FORMAT_AYUV: return AV_PIX_FMT_AYUV;
    case WG_VIDEO_FORMAT_I420:
    case WG_VIDEO_FORMAT_YV12: return AV_PIX_FMT_YUV420P;
    case WG_VIDEO_FORMAT_NV12: return AV_PIX_FMT_NV12;
    case WG_VIDEO_FORMAT_P010_10LE: return AV_PIX_FMT_P010LE;
    case WG_VIDEO_FORMAT_UYVY: return AV_PIX_FMT_UYVY422;
    case WG_VIDEO_FORMAT_YUY2: return AV_PIX_FMT_YUYV422;
    case WG_VIDEO_FORMAT_YVYU: return AV_PIX_FMT_YVYU422;
    default: return AV_PIX_FMT_NONE;
    }
}

static wg_video_format wg_from_pix(enum AVPixelFormat pix)
{
    switch (pix)
    {
    case AV_PIX_FMT_BGRA: return WG_VIDEO_FORMAT_BGRA;
    case AV_PIX_FMT_BGR0: return WG_VIDEO_FORMAT_BGRx;
    case AV_PIX_FMT_BGR24: return WG_VIDEO_FORMAT_BGR;
    case AV_PIX_FMT_RGB555LE: return WG_VIDEO_FORMAT_RGB15;
    case AV_PIX_FMT_RGB565LE: return WG_VIDEO_FORMAT_RGB16;
    case AV_PIX_FMT_NV12: return WG_VIDEO_FORMAT_NV12;
    case AV_PIX_FMT_UYVY422: return WG_VIDEO_FORMAT_UYVY;
    case AV_PIX_FMT_YUYV422: return WG_VIDEO_FORMAT_YUY2;
    case AV_PIX_FMT_YUV420P:
    case AV_PIX_FMT_YUVJ420P: return WG_VIDEO_FORMAT_I420;
    default:
    {
        const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(pix);
        if (desc && (desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_ALPHA)))
            return WG_VIDEO_FORMAT_BGRx;
        return WG_VIDEO_FORMAT_I420;
    }
    }
}

struct plane_layout { uint8_t *data[4]; int stride[4]; uint32_t size; };

static bool picture_layout(wg_video_format format, int width, int height, int stride, bool bottom_up,
        uint8_t *base, struct plane_layout *out)
{
    int even_h = (height + 1) & ~1, ys, cs, rows;

    memset(out, 0, sizeof(*out));
    switch (format)
    {
    case WG_VIDEO_FORMAT_BGRA: case WG_VIDEO_FORMAT_BGRx: case WG_VIDEO_FORMAT_RGBA: case WG_VIDEO_FORMAT_AYUV:
        ys = width * 4; goto packed;
    case WG_VIDEO_FORMAT_BGR:
        ys = (width * 3 + 3) & ~3; goto packed;
    case WG_VIDEO_FORMAT_RGB15: case WG_VIDEO_FORMAT_RGB16:
    case WG_VIDEO_FORMAT_UYVY: case WG_VIDEO_FORMAT_YUY2: case WG_VIDEO_FORMAT_YVYU:
        ys = (width * 2 + 3) & ~3;
    packed:
        if (stride) ys = abs(stride);
        out->data[0] = base;
        out->stride[0] = ys;
        out->size = ys * height;
        rows = height;
        if (bottom_up && base)
        {
            out->data[0] = base + (size_t)ys * (rows - 1);
            out->stride[0] = -ys;
        }
        return true;
    case WG_VIDEO_FORMAT_NV12: case WG_VIDEO_FORMAT_P010_10LE:
        ys = stride ? abs(stride) : ((width + 3) & ~3) * (format == WG_VIDEO_FORMAT_P010_10LE ? 2 : 1);
        out->data[0] = base;
        out->data[1] = base ? base + (size_t)ys * even_h : NULL;
        out->stride[0] = out->stride[1] = ys;
        out->size = ys * even_h * 3 / 2;
        return true;
    case WG_VIDEO_FORMAT_I420: case WG_VIDEO_FORMAT_YV12:
        ys = stride ? abs(stride) : (width + 3) & ~3;
        cs = stride ? ys / 2 : (((width + 1) / 2) + 3) & ~3;
        out->data[0] = base;
        out->data[1] = base ? base + (size_t)ys * even_h : NULL;
        out->data[2] = base ? out->data[1] + (size_t)cs * even_h / 2 : NULL;
        out->stride[0] = ys;
        out->stride[1] = out->stride[2] = cs;
        out->size = ys * even_h + cs * even_h;
        if (format == WG_VIDEO_FORMAT_YV12)
        {
            uint8_t *v = out->data[1];
            out->data[1] = out->data[2];
            out->data[2] = v;
        }
        return true;
    default:
        return false;
    }
}

static bool convert_picture(struct SwsContext **sws, const AVFrame *frame, wg_video_format format,
        int out_w, int out_h, const struct plane_layout *layout)
{
    enum AVPixelFormat pix = pix_from_wg(format), src = frame->format;
    int src_range = frame->color_range == AVCOL_RANGE_JPEG, dst_range;
    const int *coefs;
    uint8_t *data[4];
    int stride[4];

    if (pix == AV_PIX_FMT_NONE) return false;
    if (src == AV_PIX_FMT_YUVJ420P) { src = AV_PIX_FMT_YUV420P; src_range = 1; }
    if (src == AV_PIX_FMT_YUVJ422P) { src = AV_PIX_FMT_YUV422P; src_range = 1; }
    if (src == AV_PIX_FMT_YUVJ444P) { src = AV_PIX_FMT_YUV444P; src_range = 1; }
    if (!(*sws = sws_getCachedContext(*sws, frame->width, frame->height, src, out_w, out_h, pix,
            SWS_BILINEAR, NULL, NULL, NULL)))
        return false;
    dst_range = !!(av_pix_fmt_desc_get(pix)->flags & AV_PIX_FMT_FLAG_RGB);
    coefs = sws_getCoefficients(frame->colorspace == AVCOL_SPC_BT709
            || (frame->colorspace == AVCOL_SPC_UNSPECIFIED && frame->height >= 720) ? SWS_CS_ITU709 : SWS_CS_ITU601);
    sws_setColorspaceDetails(*sws, coefs, src_range, coefs, dst_range ? 1 : src_range, 0, 1 << 16, 1 << 16);
    memcpy(data, layout->data, sizeof(data));
    memcpy(stride, layout->stride, sizeof(stride));
    return sws_scale(*sws, (const uint8_t *const *)frame->data, frame->linesize, 0, frame->height, data, stride) > 0;
}

static enum AVSampleFormat sample_from_wg(wg_audio_format format)
{
    switch (format)
    {
    case WG_AUDIO_FORMAT_U8: return AV_SAMPLE_FMT_U8;
    case WG_AUDIO_FORMAT_S16LE: return AV_SAMPLE_FMT_S16;
    case WG_AUDIO_FORMAT_S24LE:
    case WG_AUDIO_FORMAT_S32LE: return AV_SAMPLE_FMT_S32;
    case WG_AUDIO_FORMAT_F32LE: return AV_SAMPLE_FMT_FLT;
    case WG_AUDIO_FORMAT_F64LE: return AV_SAMPLE_FMT_DBL;
    default: return AV_SAMPLE_FMT_NONE;
    }
}

static wg_audio_format wg_from_sample(enum AVSampleFormat format)
{
    switch (av_get_packed_sample_fmt(format))
    {
    case AV_SAMPLE_FMT_U8: return WG_AUDIO_FORMAT_U8;
    case AV_SAMPLE_FMT_S16: return WG_AUDIO_FORMAT_S16LE;
    case AV_SAMPLE_FMT_S32: return WG_AUDIO_FORMAT_S32LE;
    case AV_SAMPLE_FMT_DBL: return WG_AUDIO_FORMAT_F64LE;
    default: return WG_AUDIO_FORMAT_F32LE;
    }
}

static int audio_frame_bytes(wg_audio_format format, int channels)
{
    switch (format)
    {
    case WG_AUDIO_FORMAT_U8: return channels;
    case WG_AUDIO_FORMAT_S16LE: return 2 * channels;
    case WG_AUDIO_FORMAT_S24LE: return 3 * channels;
    case WG_AUDIO_FORMAT_F64LE: return 8 * channels;
    default: return 4 * channels;
    }
}

struct buffer
{
    uint8_t *data;
    uint32_t size, capacity;
};

static bool buffer_reserve(struct buffer *buffer, uint32_t size)
{
    uint8_t *data;
    if (size <= buffer->capacity) return true;
    if (!(data = realloc(buffer->data, size))) return false;
    buffer->data = data;
    buffer->capacity = size;
    return true;
}

struct resampler
{
    SwrContext *swr;
    int in_format, in_rate, in_channels;
    uint64_t in_mask;
};

static void layout_from_mask(AVChannelLayout *layout, int channels, uint64_t mask)
{
    if (mask && av_popcount64(mask) == channels && !av_channel_layout_from_mask(layout, mask)) return;
    av_channel_layout_default(layout, channels);
}

static bool convert_audio(struct resampler *r, const AVFrame *frame, wg_audio_format format,
        int rate, int channels, uint64_t mask, struct buffer *out)
{
    AVChannelLayout in_layout, out_layout;
    int count, capacity, bytes = audio_frame_bytes(format, channels);
    enum AVSampleFormat sample = sample_from_wg(format);
    uint8_t *dst, *tmp = NULL;
    uint32_t used = out->size;

    if (sample == AV_SAMPLE_FMT_NONE || !rate || !channels) return false;
    if (frame && (!r->swr || r->in_format != frame->format || r->in_rate != frame->sample_rate
            || r->in_channels != frame->ch_layout.nb_channels))
    {
        swr_free(&r->swr);
        if (frame->ch_layout.order == AV_CHANNEL_ORDER_NATIVE) av_channel_layout_copy(&in_layout, &frame->ch_layout);
        else av_channel_layout_default(&in_layout, frame->ch_layout.nb_channels);
        layout_from_mask(&out_layout, channels, mask);
        if (swr_alloc_set_opts2(&r->swr, &out_layout, sample, rate, &in_layout, frame->format, frame->sample_rate, 0, NULL) < 0
                || swr_init(r->swr) < 0)
        {
            swr_free(&r->swr);
            av_channel_layout_uninit(&in_layout);
            return false;
        }
        av_channel_layout_uninit(&in_layout);
        r->in_format = frame->format;
        r->in_rate = frame->sample_rate;
        r->in_channels = frame->ch_layout.nb_channels;
    }
    if (!r->swr) return true;

    capacity = swr_get_out_samples(r->swr, frame ? frame->nb_samples : 0);
    if (capacity <= 0) return true;
    if (!buffer_reserve(out, used + capacity * bytes)) return false;
    dst = out->data + used;
    if (format == WG_AUDIO_FORMAT_S24LE && !(tmp = malloc((size_t)capacity * 4 * channels))) return false;
    if (tmp) dst = tmp;
    count = swr_convert(r->swr, &dst, capacity, frame ? (const uint8_t **)frame->extended_data : NULL,
            frame ? frame->nb_samples : 0);
    if (count < 0) { free(tmp); return false; }
    if (tmp)
    {
        uint8_t *packed = out->data + used;
        int i;
        for (i = 0; i < count * channels; ++i) memcpy(packed + i * 3, tmp + i * 4 + 1, 3);
        free(tmp);
    }
    out->size = used + count * bytes;
    return true;
}

static enum AVPixelFormat pick_hw_format(AVCodecContext *ctx, const enum AVPixelFormat *formats)
{
    const enum AVPixelFormat *f;
    for (f = formats; *f != AV_PIX_FMT_NONE; ++f)
        if (*f == AV_PIX_FMT_VIDEOTOOLBOX && ctx->hw_device_ctx) return *f;
    for (f = formats; *f != AV_PIX_FMT_NONE; ++f)
        if (!(av_pix_fmt_desc_get(*f)->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *f;
    return formats[0];
}

static const AVCodec *find_decoder(enum AVCodecID id)
{
    const AVCodec *codec = NULL;
    if (id == AV_CODEC_ID_AAC) codec = avcodec_find_decoder_by_name("aac_at");
    return codec ? codec : avcodec_find_decoder(id);
}

static AVCodecContext *open_decoder(const AVCodecParameters *par, bool low_latency)
{
    const AVCodec *codec = find_decoder(par->codec_id);
    AVCodecContext *ctx;
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);

    if (!codec || !(ctx = avcodec_alloc_context3(codec)))
    {
        say("no decoder for %s\n", avcodec_get_name(par->codec_id));
        return NULL;
    }
    if (avcodec_parameters_to_context(ctx, par) < 0) goto fail;
    ctx->pkt_timebase = TIME_BASE_100NS;
    if (par->codec_type == AVMEDIA_TYPE_VIDEO)
    {
        ctx->thread_count = cpus > 4 ? 4 : cpus;
        ctx->thread_type = low_latency ? FF_THREAD_SLICE : FF_THREAD_FRAME | FF_THREAD_SLICE;
        if (low_latency) ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
        if (par->codec_id == AV_CODEC_ID_H264 || par->codec_id == AV_CODEC_ID_HEVC)
        {
            if (av_hwdevice_ctx_create(&ctx->hw_device_ctx, AV_HWDEVICE_TYPE_VIDEOTOOLBOX, NULL, NULL, 0) < 0)
                say("VideoToolbox is not available, decoding %s in software\n", avcodec_get_name(par->codec_id));
            else
            {
                ctx->get_format = pick_hw_format;
                ctx->thread_count = 1;
            }
        }
    }
    if (avcodec_open2(ctx, codec, NULL) < 0)
    {
        say("cannot open the %s decoder\n", codec->name);
        goto fail;
    }
    return ctx;
fail:
    avcodec_free_context(&ctx);
    return NULL;
}

static bool download_frame(AVFrame *frame)
{
    AVFrame *sw;
    if (frame->format != AV_PIX_FMT_VIDEOTOOLBOX) return true;
    if (!(sw = av_frame_alloc())) return false;
    if (av_hwframe_transfer_data(sw, frame, 0) < 0 || av_frame_copy_props(sw, frame) < 0)
    {
        av_frame_free(&sw);
        return false;
    }
    av_frame_unref(frame);
    av_frame_move_ref(frame, sw);
    av_frame_free(&sw);
    return true;
}

struct packet_entry
{
    struct packet_entry *next;
    AVPacket *packet;
};

struct stream
{
    struct parser *parser;
    unsigned int number;
    AVStream *av;
    bool enabled;
    struct wg_format codec_format, current_format, format;
    bool passthrough;
    struct packet_entry *head, *tail;
    size_t queued;
    AVCodecContext *dec;
    bool dec_failed, drained, eos;
    struct SwsContext *sws;
    struct resampler resampler;
    AVFrame *frame;

    struct buffer out;
    bool has_out, get_called;
    int64_t pts, duration, next_pts, skip_to, stop_at;
    bool has_pts, has_duration, delta, discontinuity;
};

struct parser
{
    pthread_mutex_t mutex;
    pthread_cond_t read_cond, read_done_cond;
    struct
    {
        void *data;
        uint64_t offset;
        uint32_t size;
        int result;
        bool done;
    } request;
    bool connected;

    pthread_mutex_t lock;
    AVFormatContext *fmt;
    AVIOContext *avio;
    uint64_t file_size, position;
    int64_t start_time;
    int64_t duration;
    uint32_t flags;
    struct stream **streams;
    unsigned int stream_count;
    bool eof;
};

static struct parser *get_parser(wg_parser_t parser)
{
    return (struct parser *)(ULONG_PTR)parser;
}

static struct stream *get_stream(wg_parser_stream_t stream)
{
    return (struct stream *)(ULONG_PTR)stream;
}

static int io_read(void *opaque, uint8_t *data, int size)
{
    struct parser *parser = opaque;
    int result;

    if (parser->position >= parser->file_size) return AVERROR_EOF;
    if ((uint64_t)size > parser->file_size - parser->position) size = parser->file_size - parser->position;

    pthread_mutex_lock(&parser->mutex);
    if (!parser->connected)
    {
        pthread_mutex_unlock(&parser->mutex);
        return AVERROR_EXIT;
    }
    parser->request.data = data;
    parser->request.offset = parser->position;
    parser->request.size = size;
    parser->request.done = false;
    pthread_cond_signal(&parser->read_cond);
    while (!parser->request.done && parser->connected)
        pthread_cond_wait(&parser->read_done_cond, &parser->mutex);
    result = parser->request.done ? parser->request.result : AVERROR_EXIT;
    parser->request.data = NULL;
    parser->request.size = 0;
    pthread_mutex_unlock(&parser->mutex);

    if (result > 0) parser->position += result;
    return result;
}

static int64_t io_seek(void *opaque, int64_t offset, int whence)
{
    struct parser *parser = opaque;

    if (whence & AVSEEK_SIZE) return parser->file_size;
    switch (whence & ~AVSEEK_FORCE)
    {
    case SEEK_CUR: offset += parser->position; break;
    case SEEK_END: offset += parser->file_size; break;
    default: break;
    }
    if (offset < 0) return AVERROR(EINVAL);
    return parser->position = offset;
}

static NTSTATUS wg_parser_get_next_read_offset(void *args)
{
    struct wg_parser_get_next_read_offset_params *params = args;
    struct parser *parser = get_parser(params->parser);

    pthread_mutex_lock(&parser->mutex);
    while (parser->connected && (!parser->request.size || parser->request.done))
        pthread_cond_wait(&parser->read_cond, &parser->mutex);
    if (!parser->connected)
    {
        pthread_mutex_unlock(&parser->mutex);
        return VFW_E_WRONG_STATE;
    }
    params->offset = parser->request.offset;
    params->size = parser->request.size;
    pthread_mutex_unlock(&parser->mutex);
    return S_OK;
}

static NTSTATUS wg_parser_push_data(void *args)
{
    const struct wg_parser_push_data_params *params = args;
    struct parser *parser = get_parser(params->parser);

    pthread_mutex_lock(&parser->mutex);
    if (parser->request.data && !parser->request.done)
    {
        if (!params->data) parser->request.result = AVERROR(EIO);
        else if (!params->size) parser->request.result = AVERROR_EOF;
        else
        {
            uint32_t size = params->size < parser->request.size ? params->size : parser->request.size;
            memcpy(parser->request.data, params->data, size);
            parser->request.result = size;
        }
        parser->request.done = true;
    }
    pthread_mutex_unlock(&parser->mutex);
    pthread_cond_signal(&parser->read_done_cond);
    return S_OK;
}

static void mpeg1_sequence_header(struct wg_format *format, const AVCodecParameters *par, AVRational rate)
{
    static const AVRational rates[] = {{24000,1001}, {24,1}, {25,1}, {30000,1001}, {30,1}, {50,1}, {60000,1001}, {60,1}};
    uint8_t *h = format->u.video.codec_data;
    unsigned int i, code = 3;

    if (format->u.video.codec_data_len >= 12 && !memcmp(h, "\0\0\1\xb3", 4)) return;
    for (i = 0; i < ARRAY_SIZE(rates); ++i)
        if (!av_cmp_q(rate, rates[i])) code = i + 1;
    memcpy(h, "\0\0\1\xb3", 4);
    h[4] = par->width >> 4;
    h[5] = (par->width << 4) | (par->height >> 8);
    h[6] = par->height;
    h[7] = 0x10 | code;
    h[8] = h[9] = 0xff;
    h[10] = 0xe0 | 0x04;
    h[11] = 0x00;
    format->u.video.codec_data_len = 12;
}

static void format_from_codec(struct wg_format *format, const AVStream *stream)
{
    const AVCodecParameters *par = stream->codecpar;
    AVRational rate = stream->avg_frame_rate.num ? stream->avg_frame_rate : stream->r_frame_rate;

    memset(format, 0, sizeof(*format));
    if (par->codec_type == AVMEDIA_TYPE_AUDIO)
    {
        int version = 0;
        format->u.audio.channels = par->ch_layout.nb_channels;
        format->u.audio.rate = par->sample_rate;
        format->u.audio.channel_mask = par->ch_layout.order == AV_CHANNEL_ORDER_NATIVE ? par->ch_layout.u.mask : 0;
        format->u.audio.bitrate = par->bit_rate;
        format->u.audio.depth = par->bits_per_coded_sample;
        format->u.audio.block_align = par->block_align;
        if (par->extradata_size > 0 && par->extradata_size <= (int)sizeof(format->u.audio.codec_data))
        {
            memcpy(format->u.audio.codec_data, par->extradata, par->extradata_size);
            format->u.audio.codec_data_len = par->extradata_size;
        }
        switch (par->codec_id)
        {
        case AV_CODEC_ID_MP1: format->u.audio.layer = 1; format->major_type = WG_MAJOR_TYPE_AUDIO_MPEG1; break;
        case AV_CODEC_ID_MP2: format->u.audio.layer = 2; format->major_type = WG_MAJOR_TYPE_AUDIO_MPEG1; break;
        case AV_CODEC_ID_MP3: format->u.audio.layer = 3; format->major_type = WG_MAJOR_TYPE_AUDIO_MPEG1; break;
        case AV_CODEC_ID_AAC: format->major_type = WG_MAJOR_TYPE_AUDIO_MPEG4; break;
        case AV_CODEC_ID_WMAV1: version = 1; break;
        case AV_CODEC_ID_WMAV2: version = 2; break;
        case AV_CODEC_ID_WMAPRO: version = 3; break;
        case AV_CODEC_ID_WMALOSSLESS: version = 4; break;
        default: break;
        }
        if (version)
        {
            format->u.audio.version = version;
            format->major_type = WG_MAJOR_TYPE_AUDIO_WMA;
        }
    }
    else if (par->codec_type == AVMEDIA_TYPE_VIDEO)
    {
        format->u.video.width = par->width;
        format->u.video.height = par->height;
        format->u.video.fps_n = rate.num;
        format->u.video.fps_d = rate.den ? rate.den : 1;
        format->u.video.profile = par->profile > 0 ? par->profile : 0;
        format->u.video.level = par->level > 0 ? par->level : 0;
        if (par->extradata_size > 0 && par->extradata_size <= (int)sizeof(format->u.video.codec_data))
        {
            memcpy(format->u.video.codec_data, par->extradata, par->extradata_size);
            format->u.video.codec_data_len = par->extradata_size;
        }
        switch (par->codec_id)
        {
        case AV_CODEC_ID_H264: format->major_type = WG_MAJOR_TYPE_VIDEO_H264; break;
        case AV_CODEC_ID_CINEPAK: format->major_type = WG_MAJOR_TYPE_VIDEO_CINEPAK; break;
        case AV_CODEC_ID_INDEO3: format->major_type = WG_MAJOR_TYPE_VIDEO_INDEO; format->u.video.version = 3; break;
        case AV_CODEC_ID_INDEO4: format->major_type = WG_MAJOR_TYPE_VIDEO_INDEO; format->u.video.version = 4; break;
        case AV_CODEC_ID_INDEO5: format->major_type = WG_MAJOR_TYPE_VIDEO_INDEO; format->u.video.version = 5; break;
        case AV_CODEC_ID_MPEG1VIDEO:
            format->major_type = WG_MAJOR_TYPE_VIDEO_MPEG1;
            mpeg1_sequence_header(format, par, rate);
            break;
        case AV_CODEC_ID_WMV1: format->u.video.format = WG_VIDEO_FORMAT_WMV1; goto wmv;
        case AV_CODEC_ID_WMV2: format->u.video.format = WG_VIDEO_FORMAT_WMV2; goto wmv;
        case AV_CODEC_ID_WMV3: format->u.video.format = WG_VIDEO_FORMAT_WMV3; goto wmv;
        case AV_CODEC_ID_VC1:
            format->u.video.format = par->codec_tag == MKTAG('W','M','V','A') ? WG_VIDEO_FORMAT_WMVA : WG_VIDEO_FORMAT_WVC1;
        wmv:
            format->major_type = WG_MAJOR_TYPE_VIDEO_WMV;
            break;
        default: break;
        }
    }
}

static void format_from_raw(struct wg_format *format, const AVStream *stream)
{
    const AVCodecParameters *par = stream->codecpar;
    AVRational rate = stream->avg_frame_rate.num ? stream->avg_frame_rate : stream->r_frame_rate;

    memset(format, 0, sizeof(*format));
    if (par->codec_type == AVMEDIA_TYPE_AUDIO)
    {
        enum AVSampleFormat sample = par->format;
        if (sample == AV_SAMPLE_FMT_NONE) sample = par->bits_per_coded_sample == 8 ? AV_SAMPLE_FMT_U8 : AV_SAMPLE_FMT_S16;
        format->major_type = WG_MAJOR_TYPE_AUDIO;
        format->u.audio.format = wg_from_sample(sample);
        format->u.audio.channels = par->ch_layout.nb_channels;
        format->u.audio.rate = par->sample_rate;
        format->u.audio.channel_mask = par->ch_layout.order == AV_CHANNEL_ORDER_NATIVE ? par->ch_layout.u.mask
                : par->ch_layout.nb_channels == 1 ? SPEAKER_FRONT_CENTER
                : par->ch_layout.nb_channels == 2 ? SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT : 0;
    }
    else
    {
        format->major_type = WG_MAJOR_TYPE_VIDEO;
        format->u.video.format = wg_from_pix(par->format);
        format->u.video.width = par->width;
        format->u.video.height = par->height;
        format->u.video.fps_n = rate.num;
        format->u.video.fps_d = rate.den ? rate.den : 1;
    }
}

static void stream_clear_queue(struct stream *stream)
{
    struct packet_entry *entry;
    while ((entry = stream->head))
    {
        stream->head = entry->next;
        av_packet_free(&entry->packet);
        free(entry);
    }
    stream->tail = NULL;
    stream->queued = 0;
}

static void stream_free(struct stream *stream)
{
    stream_clear_queue(stream);
    avcodec_free_context(&stream->dec);
    sws_freeContext(stream->sws);
    swr_free(&stream->resampler.swr);
    av_frame_free(&stream->frame);
    free(stream->out.data);
    free(stream);
}

static AVPacket *stream_pop(struct stream *stream)
{
    struct packet_entry *entry = stream->head;
    AVPacket *packet;

    if (!entry) return NULL;
    if (!(stream->head = entry->next)) stream->tail = NULL;
    packet = entry->packet;
    stream->queued -= packet->size;
    free(entry);
    return packet;
}

static void parser_demux(struct parser *parser)
{
    AVPacket *packet = av_packet_alloc();
    struct packet_entry *entry;
    unsigned int i;

    if (!packet || av_read_frame(parser->fmt, packet) < 0)
    {
        av_packet_free(&packet);
        parser->eof = true;
        return;
    }
    for (i = 0; i < parser->stream_count; ++i)
        if (parser->streams[i]->av->index == packet->stream_index) break;
    if (i == parser->stream_count || !parser->streams[i]->enabled || !(entry = malloc(sizeof(*entry))))
    {
        av_packet_free(&packet);
        return;
    }
    entry->next = NULL;
    entry->packet = packet;
    if (parser->streams[i]->tail) parser->streams[i]->tail->next = entry;
    else parser->streams[i]->head = entry;
    parser->streams[i]->tail = entry;
    parser->streams[i]->queued += packet->size;
    while (parser->streams[i]->queued > QUEUE_LIMIT)
    {
        AVPacket *old = stream_pop(parser->streams[i]);
        av_packet_free(&old);
    }
}

static int64_t stream_time(struct stream *stream, int64_t ts)
{
    return av_rescale_q(ts, stream->av->time_base, TIME_BASE_100NS) - stream->parser->start_time;
}

static bool stream_output_frame(struct stream *stream)
{
    AVFrame *frame = stream->frame;
    int64_t ts = frame->best_effort_timestamp;

    stream->has_pts = true;
    stream->pts = ts != AV_NOPTS_VALUE ? stream_time(stream, ts) : stream->next_pts;
    if (stream->format.major_type == WG_MAJOR_TYPE_AUDIO)
        stream->duration = av_rescale(frame->nb_samples, 10000000, frame->sample_rate);
    else if (frame->duration > 0)
        stream->duration = av_rescale_q(frame->duration, stream->av->time_base, TIME_BASE_100NS);
    else if (stream->format.u.video.fps_n)
        stream->duration = av_rescale(stream->format.u.video.fps_d, 10000000, stream->format.u.video.fps_n);
    else
        stream->duration = 0;
    stream->has_duration = stream->duration > 0;
    stream->next_pts = stream->pts + stream->duration;

    if (stream->pts + stream->duration <= stream->skip_to && stream->skip_to) return false;
    if (stream->stop_at > 0 && stream->pts >= stream->stop_at)
    {
        stream->eos = true;
        return false;
    }

    stream->out.size = 0;
    if (stream->format.major_type == WG_MAJOR_TYPE_AUDIO)
    {
        if (!convert_audio(&stream->resampler, frame, stream->format.u.audio.format, stream->format.u.audio.rate,
                stream->format.u.audio.channels, stream->format.u.audio.channel_mask, &stream->out))
            return false;
    }
    else
    {
        int width = stream->format.u.video.width, height = abs(stream->format.u.video.height);
        bool bottom_up = stream->format.u.video.height < 0;
        struct plane_layout layout;

        if (!width) width = frame->width;
        if (!height) height = frame->height;
        if (!download_frame(frame)
                || !picture_layout(stream->format.u.video.format, width, height, 0, false, NULL, &layout)
                || !buffer_reserve(&stream->out, layout.size))
            return false;
        picture_layout(stream->format.u.video.format, width, height, 0, bottom_up, stream->out.data, &layout);
        if (!convert_picture(&stream->sws, frame, stream->format.u.video.format, width, height, &layout))
            return false;
        stream->out.size = layout.size;
    }
    stream->delta = false;
    return stream->out.size != 0;
}

static void stream_output_packet(struct stream *stream, const AVPacket *packet)
{
    int64_t ts = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;

    if (!buffer_reserve(&stream->out, packet->size)) return;
    memcpy(stream->out.data, packet->data, packet->size);
    stream->out.size = packet->size;
    stream->has_pts = ts != AV_NOPTS_VALUE;
    stream->pts = stream->has_pts ? stream_time(stream, ts) : stream->next_pts;
    stream->duration = packet->duration > 0 ? av_rescale_q(packet->duration, stream->av->time_base, TIME_BASE_100NS) : 0;
    stream->has_duration = stream->duration > 0;
    stream->next_pts = stream->pts + stream->duration;
    stream->delta = !(packet->flags & AV_PKT_FLAG_KEY);
    if (stream->stop_at > 0 && stream->pts >= stream->stop_at)
    {
        stream->eos = true;
        stream->out.size = 0;
    }
}

static bool stream_step(struct stream *stream)
{
    struct parser *parser = stream->parser;
    AVPacket *packet;
    int ret;

    if (stream->eos) return false;

    if (stream->passthrough)
    {
        if ((packet = stream_pop(stream)))
        {
            stream_output_packet(stream, packet);
            stream->has_out = stream->out.size != 0;
            av_packet_free(&packet);
            return true;
        }
        if (parser->eof) stream->eos = true;
        else parser_demux(parser);
        return true;
    }

    if (!stream->dec)
    {
        if (stream->dec_failed || !(stream->dec = open_decoder(stream->av->codecpar, false))
                || !(stream->frame = stream->frame ? stream->frame : av_frame_alloc()))
        {
            stream->dec_failed = true;
            stream->eos = true;
            return false;
        }
    }

    ret = avcodec_receive_frame(stream->dec, stream->frame);
    if (!ret)
    {
        stream->has_out = stream_output_frame(stream);
        av_frame_unref(stream->frame);
        return true;
    }
    if (ret == AVERROR_EOF)
    {
        stream->eos = true;
        return true;
    }
    if (ret != AVERROR(EAGAIN))
    {
        say("decoding %s failed (%d)\n", avcodec_get_name(stream->av->codecpar->codec_id), ret);
        stream->eos = true;
        return false;
    }
    if ((packet = stream_pop(stream)))
    {
        if (packet->pts != AV_NOPTS_VALUE || packet->dts != AV_NOPTS_VALUE)
            av_packet_rescale_ts(packet, stream->av->time_base, stream->av->time_base);
        avcodec_send_packet(stream->dec, packet);
        av_packet_free(&packet);
    }
    else if (parser->eof)
    {
        if (stream->drained) stream->eos = true;
        else avcodec_send_packet(stream->dec, NULL);
        stream->drained = true;
    }
    else parser_demux(parser);
    return true;
}

static bool stream_fill(struct stream *stream)
{
    while (!stream->has_out && stream->enabled)
        if (!stream_step(stream)) break;
    return stream->has_out;
}

static NTSTATUS wg_parser_stream_get_buffer(void *args)
{
    const struct wg_parser_stream_get_buffer_params *params = args;
    struct wg_parser_buffer *buffer = params->buffer;
    struct parser *parser = get_parser(params->parser);
    struct stream *stream = get_stream(params->stream);
    unsigned int i;

    pthread_mutex_lock(&parser->lock);
    if (stream)
    {
        if (!stream_fill(stream)) stream = NULL;
    }
    else
    {
        for (i = 0; i < parser->stream_count; ++i)
        {
            struct stream *s = parser->streams[i];
            if (stream_fill(s) && (!stream || s->pts < stream->pts)) stream = s;
        }
    }
    if (!stream)
    {
        pthread_mutex_unlock(&parser->lock);
        return S_FALSE;
    }
    buffer->has_pts = stream->has_pts;
    buffer->pts = stream->pts > 0 ? stream->pts : 0;
    buffer->has_duration = stream->has_duration;
    buffer->duration = stream->duration;
    buffer->discontinuity = stream->discontinuity;
    buffer->preroll = 0;
    buffer->delta = stream->delta;
    buffer->size = stream->out.size;
    buffer->stream = stream->number;
    stream->get_called = true;
    pthread_mutex_unlock(&parser->lock);
    return S_OK;
}

static NTSTATUS wg_parser_stream_copy_buffer(void *args)
{
    const struct wg_parser_stream_copy_buffer_params *params = args;
    struct stream *stream = get_stream(params->stream);
    NTSTATUS status = S_OK;

    pthread_mutex_lock(&stream->parser->lock);
    if (!stream->has_out || !stream->get_called || params->offset > stream->out.size
            || params->size > stream->out.size - params->offset)
        status = VFW_E_WRONG_STATE;
    else
        memcpy(params->data, stream->out.data + params->offset, params->size);
    pthread_mutex_unlock(&stream->parser->lock);
    return status;
}

static NTSTATUS wg_parser_stream_release_buffer(void *args)
{
    struct stream *stream = get_stream(*(wg_parser_stream_t *)args);

    pthread_mutex_lock(&stream->parser->lock);
    if (stream->get_called)
    {
        stream->has_out = false;
        stream->discontinuity = false;
    }
    stream->get_called = false;
    pthread_mutex_unlock(&stream->parser->lock);
    return S_OK;
}

static NTSTATUS wg_parser_get_stream_count(void *args)
{
    struct wg_parser_get_stream_count_params *params = args;
    params->count = get_parser(params->parser)->stream_count;
    return S_OK;
}

static NTSTATUS wg_parser_get_stream(void *args)
{
    struct wg_parser_get_stream_params *params = args;
    params->stream = (wg_parser_stream_t)(ULONG_PTR)get_parser(params->parser)->streams[params->index];
    return S_OK;
}

static NTSTATUS wg_parser_stream_get_current_format(void *args)
{
    const struct wg_parser_stream_get_current_format_params *params = args;
    *params->format = get_stream(params->stream)->current_format;
    return S_OK;
}

static NTSTATUS wg_parser_stream_get_codec_format(void *args)
{
    struct wg_parser_stream_get_codec_format_params *params = args;
    struct stream *stream = get_stream(params->stream);
    *params->format = stream->codec_format.major_type ? stream->codec_format : stream->current_format;
    return S_OK;
}

static NTSTATUS wg_parser_stream_enable(void *args)
{
    const struct wg_parser_stream_enable_params *params = args;
    struct stream *stream = get_stream(params->stream);
    const struct wg_format *format = params->format;

    pthread_mutex_lock(&stream->parser->lock);
    stream->enabled = true;
    stream->format = *format;
    stream->passthrough = format->major_type != WG_MAJOR_TYPE_AUDIO && format->major_type != WG_MAJOR_TYPE_VIDEO;
    stream->has_out = stream->get_called = false;
    swr_free(&stream->resampler.swr);
    pthread_mutex_unlock(&stream->parser->lock);
    return S_OK;
}

static NTSTATUS wg_parser_stream_disable(void *args)
{
    struct stream *stream = get_stream(*(wg_parser_stream_t *)args);

    pthread_mutex_lock(&stream->parser->lock);
    stream->enabled = false;
    stream->has_out = stream->get_called = false;
    stream_clear_queue(stream);
    pthread_mutex_unlock(&stream->parser->lock);
    return S_OK;
}

static NTSTATUS wg_parser_stream_get_duration(void *args)
{
    struct wg_parser_stream_get_duration_params *params = args;
    params->duration = get_stream(params->stream)->parser->duration;
    return S_OK;
}

static NTSTATUS wg_parser_stream_get_tag(void *args)
{
    struct wg_parser_stream_get_tag_params *params = args;
    struct stream *stream = get_stream(params->stream);
    const AVDictionaryEntry *entry;
    uint32_t len;

    if (params->tag >= WG_PARSER_TAG_COUNT) return STATUS_INVALID_PARAMETER;
    entry = av_dict_get(stream->av->metadata, params->tag == WG_PARSER_TAG_LANGUAGE ? "language" : "title", NULL, 0);
    if (!entry) return STATUS_NOT_FOUND;
    if ((len = strlen(entry->value) + 1) > *params->size)
    {
        *params->size = len;
        return STATUS_BUFFER_TOO_SMALL;
    }
    memcpy(params->buffer, entry->value, len);
    return STATUS_SUCCESS;
}

static NTSTATUS wg_parser_stream_seek(void *args)
{
    const struct wg_parser_stream_seek_params *params = args;
    struct parser *parser = get_stream(params->stream)->parser;
    bool positioning = (params->start_flags & AM_SEEKING_PositioningBitsMask) != AM_SEEKING_NoPositioning;
    bool stop = (params->stop_flags & AM_SEEKING_PositioningBitsMask) != AM_SEEKING_NoPositioning;
    unsigned int i;

    pthread_mutex_lock(&parser->lock);
    if (positioning)
    {
        int64_t target = av_rescale_q(params->start_pos + parser->start_time, TIME_BASE_100NS, AV_TIME_BASE_Q);
        if (av_seek_frame(parser->fmt, -1, target, AVSEEK_FLAG_BACKWARD) < 0
                && av_seek_frame(parser->fmt, -1, target, 0) < 0 && !params->start_pos)
            say("cannot seek to the start\n");
        parser->eof = false;
    }
    for (i = 0; i < parser->stream_count; ++i)
    {
        struct stream *stream = parser->streams[i];
        if (stop) stream->stop_at = params->stop_pos == (uint64_t)parser->duration ? 0 : params->stop_pos;
        if (!positioning) continue;
        stream_clear_queue(stream);
        if (stream->dec) avcodec_flush_buffers(stream->dec);
        swr_free(&stream->resampler.swr);
        stream->has_out = stream->get_called = false;
        stream->eos = stream->drained = false;
        stream->skip_to = stream->passthrough ? 0 : params->start_pos;
        stream->next_pts = params->start_pos;
        stream->discontinuity = true;
    }
    pthread_mutex_unlock(&parser->lock);
    return S_OK;
}

static NTSTATUS wg_parser_stream_notify_qos(void *args)
{
    return S_OK;
}

static void parser_close(struct parser *parser)
{
    unsigned int i;

    for (i = 0; i < parser->stream_count; ++i) stream_free(parser->streams[i]);
    free(parser->streams);
    parser->streams = NULL;
    parser->stream_count = 0;
    avformat_close_input(&parser->fmt);
    if (parser->avio)
    {
        av_freep(&parser->avio->buffer);
        avio_context_free(&parser->avio);
    }
}

static void parser_set_connected(struct parser *parser, bool connected)
{
    pthread_mutex_lock(&parser->mutex);
    parser->connected = connected;
    pthread_mutex_unlock(&parser->mutex);
    pthread_cond_broadcast(&parser->read_cond);
    pthread_cond_broadcast(&parser->read_done_cond);
}

static NTSTATUS wg_parser_connect(void *args)
{
    const struct wg_parser_connect_params *params = args;
    struct parser *parser = get_parser(params->parser);
    bool compressed = parser->flags & WG_PARSER_CREATE_FLAG_OUTPUT_COMPRESSED;
    char url[512] = "";
    uint8_t *io_buffer;
    unsigned int i;
    int ret;

    parser->file_size = params->file_size;
    parser->position = 0;
    parser->eof = false;
    parser_set_connected(parser, true);

    if (params->uri)
    {
        const WCHAR *end = params->uri, *ext = NULL;
        unsigned int n = 0;
        while (*end) { if (*end == '.') ext = end; ++end; }
        if (ext && end - ext < 10)
        {
            url[n++] = 'x';
            while (*ext) url[n++] = *ext++ & 0x7f;
            url[n] = 0;
        }
    }

    if (!(io_buffer = av_malloc(65536))
            || !(parser->avio = avio_alloc_context(io_buffer, 65536, 0, parser, io_read, NULL, io_seek))
            || !(parser->fmt = avformat_alloc_context()))
        goto fail;
    parser->fmt->pb = parser->avio;
    parser->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    if ((ret = avformat_open_input(&parser->fmt, url, NULL, NULL)) < 0)
    {
        say("not a media file this build reads (%d)\n", ret);
        goto fail;
    }
    if (avformat_find_stream_info(parser->fmt, NULL) < 0) goto fail;

    parser->start_time = parser->fmt->start_time != AV_NOPTS_VALUE
            ? av_rescale_q(parser->fmt->start_time, AV_TIME_BASE_Q, TIME_BASE_100NS) : 0;
    parser->duration = parser->fmt->duration != AV_NOPTS_VALUE
            ? av_rescale_q(parser->fmt->duration, AV_TIME_BASE_Q, TIME_BASE_100NS) : 0;

    if (!(parser->streams = calloc(parser->fmt->nb_streams ? parser->fmt->nb_streams : 1, sizeof(*parser->streams))))
        goto fail;
    for (i = 0; i < parser->fmt->nb_streams; ++i)
    {
        AVStream *av = parser->fmt->streams[i];
        const AVCodecParameters *par = av->codecpar;
        struct stream *stream;

        if (par->codec_type != AVMEDIA_TYPE_VIDEO && par->codec_type != AVMEDIA_TYPE_AUDIO) continue;
        if (av->disposition & AV_DISPOSITION_ATTACHED_PIC) continue;
        if (!find_decoder(par->codec_id))
        {
            say("stream %u is %s, which this build does not decode: left out\n", i, avcodec_get_name(par->codec_id));
            continue;
        }
        if (!(stream = calloc(1, sizeof(*stream)))) goto fail;
        stream->parser = parser;
        stream->number = parser->stream_count;
        stream->av = av;
        stream->enabled = true;
        stream->discontinuity = true;
        format_from_codec(&stream->codec_format, av);
        if (compressed && stream->codec_format.major_type != WG_MAJOR_TYPE_UNKNOWN
                && stream->codec_format.major_type != WG_MAJOR_TYPE_VIDEO_H264
                && stream->codec_format.major_type != WG_MAJOR_TYPE_AUDIO_MPEG4)
        {
            stream->current_format = stream->codec_format;
            stream->passthrough = true;
        }
        else
            format_from_raw(&stream->current_format, av);
        stream->format = stream->current_format;
        parser->streams[parser->stream_count++] = stream;
    }
    if (!parser->stream_count) goto fail;
    return S_OK;

fail:
    parser_close(parser);
    parser_set_connected(parser, false);
    return E_FAIL;
}

static NTSTATUS wg_parser_disconnect(void *args)
{
    struct parser *parser = get_parser(*(wg_parser_t *)args);

    parser_set_connected(parser, false);
    pthread_mutex_lock(&parser->lock);
    parser_close(parser);
    pthread_mutex_unlock(&parser->lock);
    return S_OK;
}

static NTSTATUS wg_parser_create(void *args)
{
    struct wg_parser_create_params *params = args;
    struct parser *parser;

    if (!(parser = calloc(1, sizeof(*parser)))) return E_OUTOFMEMORY;
    pthread_mutex_init(&parser->mutex, NULL);
    pthread_mutex_init(&parser->lock, NULL);
    pthread_cond_init(&parser->read_cond, NULL);
    pthread_cond_init(&parser->read_done_cond, NULL);
    parser->flags = params->flags;
    params->parser = (wg_parser_t)(ULONG_PTR)parser;
    return S_OK;
}

static NTSTATUS wg_parser_destroy(void *args)
{
    struct parser *parser = get_parser(*(wg_parser_t *)args);

    pthread_mutex_destroy(&parser->mutex);
    pthread_mutex_destroy(&parser->lock);
    pthread_cond_destroy(&parser->read_cond);
    pthread_cond_destroy(&parser->read_done_cond);
    free(parser);
    return S_OK;
}

struct media_info
{
    bool video, raw;
    AVCodecParameters *par;
    wg_audio_format audio;
    int channels, rate;
    uint64_t mask;
    wg_video_format format;
    GUID subtype;
    int width, height;
    int visible_w, visible_h;
    bool bottom_up;
    MFRatio fps, par_ratio;
};

struct transform
{
    struct wg_transform_attrs attrs;
    struct media_info input, output;
    AVCodecContext *dec;
    struct packet_entry *head, *tail;
    unsigned int queued;
    bool draining, sent_eof;
    AVFrame *frame;
    bool has_frame;
    int out_w, out_h;
    struct SwsContext *sws;
    struct resampler resampler;
    struct buffer audio;
    int64_t audio_pts, next_pts;
    bool audio_has_pts;
};

static struct transform *get_transform(wg_transform_t transform)
{
    return (struct transform *)(ULONG_PTR)transform;
}

static wg_video_format format_from_subtype(const GUID *subtype)
{
    GUID base = *subtype;
    base.Data1 = 0;
    if (!IsEqualGUID(&base, &MFVideoFormat_Base)) return WG_VIDEO_FORMAT_UNKNOWN;
    switch (subtype->Data1)
    {
    case D3DFMT_A8R8G8B8: return WG_VIDEO_FORMAT_BGRA;
    case D3DFMT_X8R8G8B8: return WG_VIDEO_FORMAT_BGRx;
    case D3DFMT_R8G8B8: return WG_VIDEO_FORMAT_BGR;
    case D3DFMT_A8B8G8R8: return WG_VIDEO_FORMAT_RGBA;
    case D3DFMT_X1R5G5B5: return WG_VIDEO_FORMAT_RGB15;
    case D3DFMT_R5G6B5: return WG_VIDEO_FORMAT_RGB16;
    case MAKEFOURCC('A','Y','U','V'): return WG_VIDEO_FORMAT_AYUV;
    case MAKEFOURCC('I','Y','U','V'):
    case MAKEFOURCC('I','4','2','0'): return WG_VIDEO_FORMAT_I420;
    case MAKEFOURCC('N','V','1','2'): return WG_VIDEO_FORMAT_NV12;
    case MAKEFOURCC('P','0','1','0'): return WG_VIDEO_FORMAT_P010_10LE;
    case MAKEFOURCC('U','Y','V','Y'): return WG_VIDEO_FORMAT_UYVY;
    case MAKEFOURCC('Y','U','Y','2'): return WG_VIDEO_FORMAT_YUY2;
    case MAKEFOURCC('Y','V','1','2'): return WG_VIDEO_FORMAT_YV12;
    case MAKEFOURCC('Y','V','Y','U'): return WG_VIDEO_FORMAT_YVYU;
    default: return WG_VIDEO_FORMAT_UNKNOWN;
    }
}

static bool set_extradata(AVCodecParameters *par, const void *data, size_t size)
{
    if (!size) return true;
    if (!(par->extradata = av_mallocz(size + AV_INPUT_BUFFER_PADDING_SIZE))) return false;
    memcpy(par->extradata, data, size);
    par->extradata_size = size;
    return true;
}

static bool media_info_from_audio(struct media_info *info, const WAVEFORMATEX *wfx, UINT32 size, bool input)
{
    const uint8_t *extra = (const uint8_t *)(wfx + 1);
    UINT32 extra_size = wfx->cbSize;
    WORD tag = wfx->wFormatTag;
    enum AVCodecID id = AV_CODEC_ID_NONE;

    info->channels = wfx->nChannels;
    info->rate = wfx->nSamplesPerSec;
    info->mask = 0;
    if (size < sizeof(*wfx)) extra_size = 0;
    else if (extra_size > size - sizeof(*wfx)) extra_size = size - sizeof(*wfx);
    if (tag == WAVE_FORMAT_EXTENSIBLE && extra_size >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(*wfx))
    {
        const WAVEFORMATEXTENSIBLE *ext = (const WAVEFORMATEXTENSIBLE *)wfx;
        tag = ext->SubFormat.Data1;
        info->mask = ext->dwChannelMask;
        extra += sizeof(*ext) - sizeof(*wfx);
        extra_size -= sizeof(*ext) - sizeof(*wfx);
    }

    if (tag == WAVE_FORMAT_PCM || tag == WAVE_FORMAT_IEEE_FLOAT)
    {
        info->raw = true;
        if (tag == WAVE_FORMAT_IEEE_FLOAT)
            info->audio = wfx->wBitsPerSample == 64 ? WG_AUDIO_FORMAT_F64LE : WG_AUDIO_FORMAT_F32LE;
        else
            info->audio = wfx->wBitsPerSample == 8 ? WG_AUDIO_FORMAT_U8 : wfx->wBitsPerSample == 24 ? WG_AUDIO_FORMAT_S24LE
                    : wfx->wBitsPerSample == 32 ? WG_AUDIO_FORMAT_S32LE : WG_AUDIO_FORMAT_S16LE;
        return true;
    }
    if (!input) return false;

    switch (tag)
    {
    case WAVE_FORMAT_MPEG:
        id = extra_size >= 2 && (extra[0] & 1) ? AV_CODEC_ID_MP1 : AV_CODEC_ID_MP2;
        extra_size = 0;
        break;
    case WAVE_FORMAT_MPEGLAYER3: id = AV_CODEC_ID_MP3; extra_size = 0; break;
    case WAVE_FORMAT_MPEG_HEAAC:
        id = AV_CODEC_ID_AAC;
        if (extra_size < 12) extra_size = 0;
        else
        {
            if (extra[0] == 1) extra_size = 12;
            extra += 12;
            extra_size -= 12;
        }
        break;
    case WAVE_FORMAT_RAW_AAC1: id = AV_CODEC_ID_AAC; break;
    case WAVE_FORMAT_MSAUDIO1: id = AV_CODEC_ID_WMAV1; break;
    case WAVE_FORMAT_WMAUDIO2: id = AV_CODEC_ID_WMAV2; break;
    case WAVE_FORMAT_WMAUDIO3: id = AV_CODEC_ID_WMAPRO; break;
    case WAVE_FORMAT_WMAUDIO_LOSSLESS: id = AV_CODEC_ID_WMALOSSLESS; break;
    case WAVE_FORMAT_ADPCM: id = AV_CODEC_ID_ADPCM_MS; break;
    case WAVE_FORMAT_IMA_ADPCM: id = AV_CODEC_ID_ADPCM_IMA_WAV; break;
    default:
        say("no decoder for wave format %#x\n", tag);
        return false;
    }
    if (!(info->par = avcodec_parameters_alloc())) return false;
    info->par->codec_type = AVMEDIA_TYPE_AUDIO;
    info->par->codec_id = id;
    info->par->sample_rate = info->rate;
    layout_from_mask(&info->par->ch_layout, info->channels ? info->channels : 2, info->mask);
    info->par->block_align = wfx->nBlockAlign;
    info->par->bit_rate = wfx->nAvgBytesPerSec * 8;
    info->par->bits_per_coded_sample = wfx->wBitsPerSample;
    return set_extradata(info->par, extra, extra_size);
}

static bool media_info_from_video(struct media_info *info, const MFVIDEOFORMAT *video, UINT32 size, bool input)
{
    const MFVideoArea *aperture = &video->videoInfo.MinimumDisplayAperture;
    const uint8_t *extra = (const uint8_t *)(video + 1);
    size_t extra_size = size > sizeof(*video) ? size - sizeof(*video) : 0;
    enum AVCodecID id = AV_CODEC_ID_NONE;
    DWORD tag = video->guidFormat.Data1, codec_tag = tag;

    info->video = true;
    info->subtype = video->guidFormat;
    info->width = video->videoInfo.dwWidth;
    info->height = video->videoInfo.dwHeight;
    info->visible_w = aperture->Area.cx ? aperture->Area.cx : info->width;
    info->visible_h = aperture->Area.cy ? aperture->Area.cy : info->height;
    info->bottom_up = !!(video->videoInfo.VideoFlags & MFVideoFlag_BottomUpLinearRep);
    info->fps = video->videoInfo.FramesPerSecond;
    info->par_ratio = video->videoInfo.PixelAspectRatio;

    if ((info->format = format_from_subtype(&video->guidFormat)) != WG_VIDEO_FORMAT_UNKNOWN)
    {
        info->raw = true;
        return true;
    }
    if (!input) return false;

    switch (tag)
    {
    case MAKEFOURCC('H','2','6','4'):
    case MAKEFOURCC('h','2','6','4'):
    case MAKEFOURCC('A','V','C','1'): id = AV_CODEC_ID_H264; codec_tag = 0; break;
    case MAKEFOURCC('H','E','V','C'):
    case MAKEFOURCC('H','2','6','5'): id = AV_CODEC_ID_HEVC; codec_tag = 0; break;
    case MAKEFOURCC('W','M','V','1'): id = AV_CODEC_ID_WMV1; break;
    case MAKEFOURCC('W','M','V','2'): id = AV_CODEC_ID_WMV2; break;
    case MAKEFOURCC('W','M','V','3'): id = AV_CODEC_ID_WMV3; break;
    case MAKEFOURCC('W','M','V','A'):
    case MAKEFOURCC('W','V','C','1'): id = AV_CODEC_ID_VC1; break;
    case MAKEFOURCC('c','v','i','d'): id = AV_CODEC_ID_CINEPAK; break;
    case MAKEFOURCC('I','V','3','1'):
    case MAKEFOURCC('I','V','3','2'): id = AV_CODEC_ID_INDEO3; break;
    case MAKEFOURCC('I','V','4','1'): id = AV_CODEC_ID_INDEO4; break;
    case MAKEFOURCC('I','V','5','0'): id = AV_CODEC_ID_INDEO5; break;
    case MAKEFOURCC('M','J','P','G'): id = AV_CODEC_ID_MJPEG; break;
    case MAKEFOURCC('M','P','4','V'):
    case MAKEFOURCC('M','4','S','2'):
    case MAKEFOURCC('X','V','I','D'): id = AV_CODEC_ID_MPEG4; break;
    default: break;
    }
    if (IsEqualGUID(&video->guidFormat, &MEDIASUBTYPE_MPEG1Payload) || IsEqualGUID(&video->guidFormat, &MEDIASUBTYPE_MPEG1Packet)
            || IsEqualGUID(&video->guidFormat, &MEDIASUBTYPE_MPEG2_VIDEO))
    {
        const struct mpeg_video_format *mpeg = (const struct mpeg_video_format *)video;
        id = IsEqualGUID(&video->guidFormat, &MEDIASUBTYPE_MPEG2_VIDEO) ? AV_CODEC_ID_MPEG2VIDEO : AV_CODEC_ID_MPEG1VIDEO;
        extra = mpeg->sequence_header;
        extra_size = size >= sizeof(*mpeg) ? min(mpeg->sequence_header_count, size - sizeof(*mpeg)) : 0;
        codec_tag = 0;
    }
    if (id == AV_CODEC_ID_NONE)
    {
        say("no decoder for video format %#x\n", (int)tag);
        return false;
    }
    if (!(info->par = avcodec_parameters_alloc())) return false;
    info->par->codec_type = AVMEDIA_TYPE_VIDEO;
    info->par->codec_id = id;
    info->par->codec_tag = codec_tag;
    info->par->width = info->visible_w;
    info->par->height = info->visible_h;
    return set_extradata(info->par, extra, extra_size);
}

static bool media_info_init(struct media_info *info, const struct wg_media_type *type, bool input)
{
    memset(info, 0, sizeof(*info));
    if (IsEqualGUID(&type->major, &MFMediaType_Audio))
        return media_info_from_audio(info, type->u.audio, type->format_size, input);
    if (IsEqualGUID(&type->major, &MFMediaType_Video))
        return media_info_from_video(info, type->u.video, type->format_size, input);
    return false;
}

static void transform_clear_input(struct transform *transform)
{
    struct packet_entry *entry;
    while ((entry = transform->head))
    {
        transform->head = entry->next;
        av_packet_free(&entry->packet);
        free(entry);
    }
    transform->tail = NULL;
    transform->queued = 0;
}

static NTSTATUS wg_transform_destroy(void *args)
{
    struct transform *transform = get_transform(*(wg_transform_t *)args);

    transform_clear_input(transform);
    avcodec_free_context(&transform->dec);
    avcodec_parameters_free(&transform->input.par);
    av_frame_free(&transform->frame);
    sws_freeContext(transform->sws);
    swr_free(&transform->resampler.swr);
    free(transform->audio.data);
    free(transform);
    return STATUS_SUCCESS;
}

static NTSTATUS wg_transform_create(void *args)
{
    struct wg_transform_create_params *params = args;
    struct transform *transform;
    wg_transform_t handle;

    if (!(transform = calloc(1, sizeof(*transform)))) return STATUS_NO_MEMORY;
    transform->attrs = params->attrs;
    handle = (wg_transform_t)(ULONG_PTR)transform;
    if (!media_info_init(&transform->input, &params->input_type, true)
            || !media_info_init(&transform->output, &params->output_type, false)
            || transform->input.video != transform->output.video
            || !(transform->frame = av_frame_alloc()))
        goto fail;
    if (!transform->input.raw && !(transform->dec = open_decoder(transform->input.par,
            transform->attrs.low_latency)))
        goto fail;
    if (!transform->output.channels) transform->output.channels = transform->input.channels;
    if (!transform->output.rate) transform->output.rate = transform->input.rate;
    transform->out_w = transform->output.visible_w ? transform->output.visible_w : transform->input.visible_w;
    transform->out_h = transform->output.visible_h ? transform->output.visible_h : transform->input.visible_h;
    params->transform = handle;
    return STATUS_SUCCESS;

fail:
    wg_transform_destroy(&handle);
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS wg_transform_push_data(void *args)
{
    struct wg_transform_push_data_params *params = args;
    struct transform *transform = get_transform(params->transform);
    struct wg_sample *sample = params->sample;
    struct packet_entry *entry;
    AVPacket *packet;

    if (transform->draining || transform->queued >= transform->attrs.input_queue_length + 1)
    {
        params->result = MF_E_NOTACCEPTING;
        return STATUS_SUCCESS;
    }
    if (!(entry = malloc(sizeof(*entry))) || !(packet = av_packet_alloc())) { free(entry); return STATUS_NO_MEMORY; }
    if (av_new_packet(packet, sample->stride ? sample->max_size : sample->size) < 0)
    {
        av_packet_free(&packet);
        free(entry);
        return STATUS_NO_MEMORY;
    }
    memcpy(packet->data, client_data(sample->data), packet->size);
    packet->pts = sample->flags & WG_SAMPLE_FLAG_HAS_PTS ? sample->pts : AV_NOPTS_VALUE;
    packet->duration = sample->flags & WG_SAMPLE_FLAG_HAS_DURATION ? sample->duration : 0;
    packet->pos = sample->stride;
    if (sample->flags & WG_SAMPLE_FLAG_SYNC_POINT) packet->flags |= AV_PKT_FLAG_KEY;
    entry->next = NULL;
    entry->packet = packet;
    if (transform->tail) transform->tail->next = entry;
    else transform->head = entry;
    transform->tail = entry;
    transform->queued++;
    params->result = S_OK;
    return STATUS_SUCCESS;
}

static AVPacket *transform_pop(struct transform *transform)
{
    struct packet_entry *entry = transform->head;
    AVPacket *packet;
    if (!entry) return NULL;
    if (!(transform->head = entry->next)) transform->tail = NULL;
    packet = entry->packet;
    transform->queued--;
    free(entry);
    return packet;
}

static bool frame_from_raw(struct transform *transform, AVFrame *frame, const AVPacket *packet)
{
    const struct media_info *in = &transform->input;

    frame->pts = frame->best_effort_timestamp = packet->pts;
    frame->duration = packet->duration;
    if (in->video)
    {
        struct plane_layout layout;
        int stride = packet->pos > 0 || packet->pos < -1 ? packet->pos : 0;
        bool bottom_up = stride ? stride < 0 : in->bottom_up;
        uint8_t *data;
        unsigned int i;

        frame->format = pix_from_wg(in->format);
        frame->width = in->width;
        frame->height = abs(in->height);
        if (frame->format == AV_PIX_FMT_NONE || av_frame_get_buffer(frame, 0) < 0) return false;
        frame->width = in->visible_w;
        frame->height = abs(in->visible_h);
        if (!picture_layout(in->format, in->width, abs(in->height), stride, false, NULL, &layout)
                || layout.size > (uint32_t)packet->size)
            return false;
        data = packet->data;
        picture_layout(in->format, in->width, abs(in->height), stride, bottom_up, data, &layout);
        for (i = 0; i < 4 && layout.data[i]; ++i)
        {
            int planar = in->format == WG_VIDEO_FORMAT_I420 || in->format == WG_VIDEO_FORMAT_YV12
                    || in->format == WG_VIDEO_FORMAT_NV12 || in->format == WG_VIDEO_FORMAT_P010_10LE;
            int rows = i && planar ? (frame->height + 1) / 2 : frame->height;
            int bytes = av_image_get_linesize(frame->format, frame->width, i);
            av_image_copy_plane(frame->data[i], frame->linesize[i], layout.data[i], layout.stride[i], bytes, rows);
        }
    }
    else
    {
        int bytes = audio_frame_bytes(in->audio, in->channels), i;
        int count = bytes ? packet->size / bytes : 0;

        frame->format = sample_from_wg(in->audio);
        frame->sample_rate = in->rate;
        layout_from_mask(&frame->ch_layout, in->channels, in->mask);
        frame->nb_samples = count;
        if (!count || av_frame_get_buffer(frame, 0) < 0) return false;
        if (in->audio == WG_AUDIO_FORMAT_S24LE)
        {
            int32_t *dst = (int32_t *)frame->data[0];
            for (i = 0; i < count * in->channels; ++i)
                dst[i] = (uint32_t)packet->data[i * 3] << 8 | (uint32_t)packet->data[i * 3 + 1] << 16
                        | (uint32_t)packet->data[i * 3 + 2] << 24;
        }
        else memcpy(frame->data[0], packet->data, (size_t)count * bytes);
    }
    return true;
}

static bool transform_next_frame(struct transform *transform)
{
    AVPacket *packet;
    int ret;

    if (!transform->dec)
    {
        while ((packet = transform_pop(transform)))
        {
            bool ok = frame_from_raw(transform, transform->frame, packet);
            av_packet_free(&packet);
            if (ok) return true;
            av_frame_unref(transform->frame);
        }
        transform->draining = false;
        return false;
    }

    for (;;)
    {
        ret = avcodec_receive_frame(transform->dec, transform->frame);
        if (!ret) return download_frame(transform->frame);
        if (ret == AVERROR_EOF)
        {
            avcodec_flush_buffers(transform->dec);
            transform->draining = transform->sent_eof = false;
        }
        if ((packet = transform_pop(transform)))
        {
            ret = avcodec_send_packet(transform->dec, packet);
            if (ret < 0 && ret != AVERROR(EAGAIN)) say("decoder rejected %d bytes (%d)\n", packet->size, ret);
            av_packet_free(&packet);
            continue;
        }
        if (transform->draining && !transform->sent_eof)
        {
            avcodec_send_packet(transform->dec, NULL);
            transform->sent_eof = true;
            continue;
        }
        return false;
    }
}

static NTSTATUS wg_transform_read_data(void *args)
{
    struct wg_transform_read_data_params *params = args;
    struct transform *transform = get_transform(params->transform);
    struct wg_sample *sample = params->sample;
    struct media_info *out = &transform->output;
    uint8_t *data = client_data(sample->data);
    AVFrame *frame = transform->frame;

    params->result = S_OK;
    if (out->video)
    {
        int align = transform->attrs.output_plane_align, stride = sample->stride, width, height;
        struct plane_layout layout;
        bool bottom_up;

        if (!transform->has_frame && !(transform->has_frame = transform_next_frame(transform))) goto need_input;
        if ((frame->width != transform->out_w || frame->height != transform->out_h) && transform->dec
                && transform->attrs.allow_format_change)
        {
            transform->out_w = frame->width;
            transform->out_h = frame->height;
            out->width = out->height = 0;
            sample->size = 0;
            params->result = MF_E_TRANSFORM_STREAM_CHANGE;
            return STATUS_SUCCESS;
        }
        width = max(out->width, (transform->out_w + align) & ~align);
        height = max(abs(out->height), (transform->out_h + align) & ~align);
        bottom_up = stride ? stride < 0 : out->bottom_up;
        if (!picture_layout(out->format, width, height, stride, false, NULL, &layout)) return STATUS_UNSUCCESSFUL;
        if (layout.size > sample->max_size)
        {
            say("output buffer of %u bytes is too small for %u\n", (int)sample->max_size, (int)layout.size);
            return STATUS_BUFFER_TOO_SMALL;
        }
        memset(data, 0, layout.size);
        picture_layout(out->format, width, height, stride, bottom_up, data, &layout);
        if (!convert_picture(&transform->sws, frame, out->format, transform->out_w, transform->out_h, &layout))
            return STATUS_UNSUCCESSFUL;
        sample->size = layout.size;
        if (frame->pts != AV_NOPTS_VALUE)
        {
            sample->flags |= WG_SAMPLE_FLAG_HAS_PTS;
            sample->pts = frame->pts;
        }
        if (frame->duration > 0)
        {
            sample->flags |= WG_SAMPLE_FLAG_HAS_DURATION;
            sample->duration = frame->duration;
        }
        else if (out->fps.Numerator)
        {
            sample->flags |= WG_SAMPLE_FLAG_HAS_DURATION;
            sample->duration = (int64_t)10000000 * out->fps.Denominator / out->fps.Numerator;
        }
        av_frame_unref(frame);
        transform->has_frame = false;
    }
    else
    {
        uint32_t bytes = audio_frame_bytes(out->audio, out->channels), size;

        while (!transform->audio.size)
        {
            if (!transform_next_frame(transform)) goto need_input;
            transform->audio_has_pts = frame->best_effort_timestamp != AV_NOPTS_VALUE;
            transform->audio_pts = transform->audio_has_pts ? frame->best_effort_timestamp : transform->next_pts;
            if (!convert_audio(&transform->resampler, frame, out->audio, out->rate, out->channels, out->mask,
                    &transform->audio))
            {
                av_frame_unref(frame);
                return STATUS_UNSUCCESSFUL;
            }
            av_frame_unref(frame);
        }
        size = transform->audio.size;
        if (size > sample->max_size)
        {
            size = sample->max_size - sample->max_size % bytes;
            if (!size) return STATUS_BUFFER_TOO_SMALL;
            sample->flags |= WG_SAMPLE_FLAG_INCOMPLETE;
        }
        memcpy(data, transform->audio.data, size);
        memmove(transform->audio.data, transform->audio.data + size, transform->audio.size - size);
        transform->audio.size -= size;
        sample->size = size;
        sample->duration = (int64_t)(size / bytes) * 10000000 / out->rate;
        sample->pts = transform->audio_pts;
        sample->flags |= WG_SAMPLE_FLAG_HAS_DURATION | WG_SAMPLE_FLAG_HAS_PTS;
        transform->audio_pts += sample->duration;
        transform->next_pts = transform->audio_pts;
    }
    sample->flags |= WG_SAMPLE_FLAG_SYNC_POINT;
    if (transform->attrs.preserve_timestamps && (sample->flags & WG_SAMPLE_FLAG_HAS_PTS))
        sample->flags |= WG_SAMPLE_FLAG_PRESERVE_TIMESTAMPS;
    return STATUS_SUCCESS;

need_input:
    sample->size = 0;
    params->result = MF_E_TRANSFORM_NEED_MORE_INPUT;
    return STATUS_SUCCESS;
}

static NTSTATUS wg_transform_get_output_type(void *args)
{
    struct wg_transform_get_output_type_params *params = args;
    struct transform *transform = get_transform(params->transform);
    const struct media_info *out = &transform->output;
    UINT32 capacity = params->media_type.format_size;

    if (out->video)
    {
        int align = transform->attrs.output_plane_align;
        MFVIDEOFORMAT *video = params->media_type.u.video;

        params->media_type.major = MFMediaType_Video;
        params->media_type.format_size = sizeof(*video);
        if (capacity < sizeof(*video)) return STATUS_BUFFER_TOO_SMALL;
        memset(video, 0, sizeof(*video));
        video->dwSize = sizeof(*video);
        video->guidFormat = out->subtype;
        video->videoInfo.dwWidth = max(out->width, (transform->out_w + align) & ~align);
        video->videoInfo.dwHeight = max(abs(out->height), (transform->out_h + align) & ~align);
        if (video->videoInfo.dwWidth != transform->out_w || video->videoInfo.dwHeight != transform->out_h)
        {
            video->videoInfo.MinimumDisplayAperture.Area.cx = transform->out_w;
            video->videoInfo.MinimumDisplayAperture.Area.cy = transform->out_h;
        }
        video->videoInfo.GeometricAperture = video->videoInfo.MinimumDisplayAperture;
        video->videoInfo.PanScanAperture = video->videoInfo.MinimumDisplayAperture;
        video->videoInfo.FramesPerSecond = out->fps;
        video->videoInfo.PixelAspectRatio = out->par_ratio;
    }
    else
    {
        bool ext = out->channels > 2;
        UINT32 size = ext ? sizeof(WAVEFORMATEXTENSIBLE) : sizeof(WAVEFORMATEX);
        WAVEFORMATEX *wfx = params->media_type.u.audio;
        bool is_float = out->audio == WG_AUDIO_FORMAT_F32LE || out->audio == WG_AUDIO_FORMAT_F64LE;

        params->media_type.major = MFMediaType_Audio;
        params->media_type.format_size = size;
        if (capacity < size) return STATUS_BUFFER_TOO_SMALL;
        memset(wfx, 0, size);
        wfx->wFormatTag = is_float ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
        wfx->nChannels = out->channels;
        wfx->nSamplesPerSec = out->rate;
        wfx->nBlockAlign = audio_frame_bytes(out->audio, out->channels);
        wfx->wBitsPerSample = wfx->nBlockAlign * 8 / out->channels;
        wfx->nAvgBytesPerSec = wfx->nBlockAlign * out->rate;
        if (ext)
        {
            WAVEFORMATEXTENSIBLE *e = (WAVEFORMATEXTENSIBLE *)wfx;
            e->SubFormat = MFAudioFormat_Base;
            e->SubFormat.Data1 = wfx->wFormatTag;
            e->Samples.wValidBitsPerSample = wfx->wBitsPerSample;
            e->dwChannelMask = out->mask ? out->mask : out->channels == 6 ? 0x3f : out->channels == 8 ? 0x63f
                    : (1u << out->channels) - 1;
            wfx->wFormatTag = WAVE_FORMAT_EXTENSIBLE;
            wfx->cbSize = sizeof(*e) - sizeof(*wfx);
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS wg_transform_set_output_type(void *args)
{
    struct wg_transform_set_output_type_params *params = args;
    struct transform *transform = get_transform(params->transform);
    struct media_info info;

    if (!media_info_init(&info, &params->media_type, false) || info.video != transform->output.video)
        return STATUS_UNSUCCESSFUL;
    if (!info.channels) info.channels = transform->output.channels;
    if (!info.rate) info.rate = transform->output.rate;
    if (info.video && info.visible_w && info.visible_h)
    {
        if (!transform->attrs.allow_format_change)
        {
            transform->out_w = info.visible_w;
            transform->out_h = info.visible_h;
        }
    }
    else swr_free(&transform->resampler.swr);
    transform->output = info;
    transform->audio.size = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS wg_transform_get_status(void *args)
{
    struct wg_transform_get_status_params *params = args;
    struct transform *transform = get_transform(params->transform);
    params->accepts_input = transform->queued < transform->attrs.input_queue_length + 1;
    return STATUS_SUCCESS;
}

static NTSTATUS wg_transform_drain(void *args)
{
    struct transform *transform = get_transform(*(wg_transform_t *)args);
    transform->draining = true;
    return STATUS_SUCCESS;
}

static NTSTATUS wg_transform_flush(void *args)
{
    struct transform *transform = get_transform(*(wg_transform_t *)args);

    transform_clear_input(transform);
    if (transform->dec) avcodec_flush_buffers(transform->dec);
    av_frame_unref(transform->frame);
    swr_free(&transform->resampler.swr);
    transform->has_frame = false;
    transform->audio.size = 0;
    transform->draining = transform->sent_eof = false;
    return STATUS_SUCCESS;
}

static NTSTATUS wg_transform_notify_qos(void *args)
{
    return STATUS_SUCCESS;
}

static NTSTATUS wg_init_gstreamer(void *args)
{
    av_log_set_level(AV_LOG_ERROR);
    return STATUS_SUCCESS;
}

static NTSTATUS wg_muxer_create(void *args)
{
    say("writing media files is not supported\n");
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS wg_muxer_unsupported(void *args)
{
    return STATUS_NOT_SUPPORTED;
}

#define wg_muxer_destroy wg_muxer_unsupported
#define wg_muxer_add_stream wg_muxer_unsupported
#define wg_muxer_start wg_muxer_unsupported
#define wg_muxer_push_sample wg_muxer_unsupported
#define wg_muxer_read_data wg_muxer_unsupported
#define wg_muxer_finalize wg_muxer_unsupported

struct vfw_decoder
{
    AVCodecContext *ctx;
    AVPacket *packet;
    AVFrame *frame;
    struct SwsContext *sws;
};

static enum AVCodecID vfw_codec(uint32_t fourcc)
{
    static const struct { char tag[5]; enum AVCodecID id; } codecs[] =
    {
        {"IV31", AV_CODEC_ID_INDEO3}, {"IV32", AV_CODEC_ID_INDEO3}, {"IV41", AV_CODEC_ID_INDEO4}, {"IV50", AV_CODEC_ID_INDEO5},
        {"CVID", AV_CODEC_ID_CINEPAK}, {"MJPG", AV_CODEC_ID_MJPEG},
        {"XVID", AV_CODEC_ID_MPEG4}, {"DIVX", AV_CODEC_ID_MPEG4}, {"DX50", AV_CODEC_ID_MPEG4}, {"FMP4", AV_CODEC_ID_MPEG4},
        {"MP4V", AV_CODEC_ID_MPEG4}, {"M4S2", AV_CODEC_ID_MPEG4},
        {"MPG4", AV_CODEC_ID_MSMPEG4V1}, {"MP42", AV_CODEC_ID_MSMPEG4V2}, {"MP43", AV_CODEC_ID_MSMPEG4V3},
        {"DIV3", AV_CODEC_ID_MSMPEG4V3},
        {"H264", AV_CODEC_ID_H264}, {"X264", AV_CODEC_ID_H264}, {"AVC1", AV_CODEC_ID_H264},
        {"WMV1", AV_CODEC_ID_WMV1}, {"WMV2", AV_CODEC_ID_WMV2}, {"WMV3", AV_CODEC_ID_WMV3},
        {"MPG1", AV_CODEC_ID_MPEG1VIDEO}, {"MPG2", AV_CODEC_ID_MPEG2VIDEO},
        {"TSCC", AV_CODEC_ID_TSCC}, {"ZMBV", AV_CODEC_ID_ZMBV}, {"HFYU", AV_CODEC_ID_HUFFYUV}, {"DVSD", AV_CODEC_ID_DVVIDEO},
        {"VP60", AV_CODEC_ID_VP6}, {"VP61", AV_CODEC_ID_VP6}, {"VP62", AV_CODEC_ID_VP6}, {"VP80", AV_CODEC_ID_VP8},
        {"VP90", AV_CODEC_ID_VP9},
    };
    char tag[4];
    unsigned int i;

    for (i = 0; i < 4; ++i) tag[i] = toupper((fourcc >> (8 * i)) & 0xff);
    for (i = 0; i < ARRAY_SIZE(codecs); ++i)
        if (!memcmp(tag, codecs[i].tag, 4)) return codecs[i].id;
    return AV_CODEC_ID_NONE;
}

static void vfw_free(struct vfw_decoder *decoder)
{
    avcodec_free_context(&decoder->ctx);
    av_packet_free(&decoder->packet);
    av_frame_free(&decoder->frame);
    sws_freeContext(decoder->sws);
    free(decoder);
}

static NTSTATUS wg_vfw_open(void *args)
{
    struct wg_vfw_open_params *params = args;
    enum AVCodecID id = vfw_codec(params->fourcc);
    const AVCodec *codec = id == AV_CODEC_ID_NONE ? NULL : find_decoder(id);
    struct vfw_decoder *decoder;
    AVCodecContext *ctx;

    params->handle = 0;
    if (!codec) return STATUS_NOT_SUPPORTED;
    if (!(decoder = calloc(1, sizeof(*decoder)))) return STATUS_NO_MEMORY;
    decoder->packet = av_packet_alloc();
    decoder->frame = av_frame_alloc();
    if (!(decoder->ctx = ctx = avcodec_alloc_context3(codec)) || !decoder->packet || !decoder->frame) goto fail;
    ctx->width = params->width;
    ctx->height = params->height;
    ctx->bits_per_coded_sample = params->bits;
    ctx->codec_tag = params->fourcc;
    ctx->thread_count = 1;
    ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    if (params->extra_size)
    {
        if (!(ctx->extradata = av_mallocz(params->extra_size + AV_INPUT_BUFFER_PADDING_SIZE))) goto fail;
        memcpy(ctx->extradata, client_data(params->extra), params->extra_size);
        ctx->extradata_size = params->extra_size;
    }
    if (avcodec_open2(ctx, codec, NULL) < 0)
    {
        say("cannot open the %s decoder\n", codec->name);
        goto fail;
    }
    params->handle = (UINT_PTR)decoder;
    return STATUS_SUCCESS;

fail:
    vfw_free(decoder);
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS wg_vfw_decode(void *args)
{
    static const enum AVPixelFormat formats[] = {AV_PIX_FMT_BGR0, AV_PIX_FMT_BGR24, AV_PIX_FMT_RGB555LE, AV_PIX_FMT_RGB565LE};
    struct wg_vfw_decode_params *params = args;
    struct vfw_decoder *decoder = (struct vfw_decoder *)(UINT_PTR)params->handle;
    AVFrame *frame = decoder->frame;
    uint8_t *planes[4] = {0};
    int strides[4] = {0}, ret;

    if (!params->src_size) return STATUS_SUCCESS;
    if (params->format >= ARRAY_SIZE(formats)) return STATUS_INVALID_PARAMETER;
    if (av_new_packet(decoder->packet, params->src_size) < 0) return STATUS_NO_MEMORY;
    memcpy(decoder->packet->data, client_data(params->src), params->src_size);
    ret = avcodec_send_packet(decoder->ctx, decoder->packet);
    av_packet_unref(decoder->packet);
    if (ret < 0 && ret != AVERROR(EAGAIN)) return STATUS_UNSUCCESSFUL;
    ret = avcodec_receive_frame(decoder->ctx, frame);
    if (ret == AVERROR(EAGAIN)) return STATUS_SUCCESS;
    if (ret < 0) return STATUS_UNSUCCESSFUL;
    if (params->dst)
    {
        decoder->sws = sws_getCachedContext(decoder->sws, frame->width, frame->height, frame->format, params->width,
                params->height, formats[params->format], SWS_BILINEAR, NULL, NULL, NULL);
        if (!decoder->sws)
        {
            av_frame_unref(frame);
            return STATUS_UNSUCCESSFUL;
        }
        strides[0] = params->stride;
        planes[0] = (uint8_t *)client_data(params->dst);
        if (params->stride < 0) planes[0] += (size_t)(params->height - 1) * -params->stride;
        sws_scale(decoder->sws, (const uint8_t * const *)frame->data, frame->linesize, 0, frame->height, planes, strides);
    }
    av_frame_unref(frame);
    return STATUS_SUCCESS;
}

static NTSTATUS wg_vfw_close(void *args)
{
    struct wg_vfw_close_params *params = args;
    vfw_free((struct vfw_decoder *)(UINT_PTR)params->handle);
    return STATUS_SUCCESS;
}

#include "ff_dxva.h"

const unixlib_entry_t __wine_unix_call_funcs[] =
{
#define X(name) [unix_ ## name] = name
    X(wg_init_gstreamer),
    X(wg_parser_create),
    X(wg_parser_destroy),
    X(wg_parser_connect),
    X(wg_parser_disconnect),
    X(wg_parser_get_next_read_offset),
    X(wg_parser_push_data),
    X(wg_parser_get_stream_count),
    X(wg_parser_get_stream),
    X(wg_parser_stream_get_current_format),
    X(wg_parser_stream_get_codec_format),
    X(wg_parser_stream_enable),
    X(wg_parser_stream_disable),
    X(wg_parser_stream_get_buffer),
    X(wg_parser_stream_copy_buffer),
    X(wg_parser_stream_release_buffer),
    X(wg_parser_stream_notify_qos),
    X(wg_parser_stream_get_duration),
    X(wg_parser_stream_get_tag),
    X(wg_parser_stream_seek),
    X(wg_transform_create),
    X(wg_transform_destroy),
    X(wg_transform_get_output_type),
    X(wg_transform_set_output_type),
    X(wg_transform_push_data),
    X(wg_transform_read_data),
    X(wg_transform_get_status),
    X(wg_transform_drain),
    X(wg_transform_flush),
    X(wg_transform_notify_qos),
    X(wg_muxer_create),
    X(wg_muxer_destroy),
    X(wg_muxer_add_stream),
    X(wg_muxer_start),
    X(wg_muxer_push_sample),
    X(wg_muxer_read_data),
    X(wg_muxer_finalize),

    X(wg_vfw_open),
    X(wg_vfw_decode),
    X(wg_vfw_close),

    X(wg_dxva_open),
    X(wg_dxva_decode),
    X(wg_dxva_close),
};

C_ASSERT(ARRAYSIZE(__wine_unix_call_funcs) == unix_wg_funcs_count);

#ifdef _WIN64

typedef ULONG PTR32;

#undef ULongToPtr
#define ULongToPtr(x) igamecx_guest_to_host32(x)

struct wg_media_type32
{
    GUID major;
    UINT32 format_size;
    PTR32 format;
};

static NTSTATUS wow64_wg_parser_connect(void *args)
{
    struct { wg_parser_t parser; PTR32 uri; UINT64 file_size; } *params32 = args;
    struct wg_parser_connect_params params =
    {
        .parser = params32->parser, .uri = ULongToPtr(params32->uri), .file_size = params32->file_size,
    };
    return wg_parser_connect(&params);
}

static NTSTATUS wow64_wg_parser_push_data(void *args)
{
    struct { wg_parser_t parser; PTR32 data; UINT32 size; } *params32 = args;
    struct wg_parser_push_data_params params =
    {
        .parser = params32->parser, .data = ULongToPtr(params32->data), .size = params32->size,
    };
    return wg_parser_push_data(&params);
}

static NTSTATUS wow64_wg_parser_stream_get_current_format(void *args)
{
    struct { wg_parser_stream_t stream; PTR32 format; } *params32 = args;
    struct wg_parser_stream_get_current_format_params params =
    {
        .stream = params32->stream, .format = ULongToPtr(params32->format),
    };
    return wg_parser_stream_get_current_format(&params);
}

static NTSTATUS wow64_wg_parser_stream_get_codec_format(void *args)
{
    struct { wg_parser_stream_t stream; PTR32 format; } *params32 = args;
    struct wg_parser_stream_get_codec_format_params params =
    {
        .stream = params32->stream, .format = ULongToPtr(params32->format),
    };
    return wg_parser_stream_get_codec_format(&params);
}

static NTSTATUS wow64_wg_parser_stream_enable(void *args)
{
    struct { wg_parser_stream_t stream; PTR32 format; } *params32 = args;
    struct wg_parser_stream_enable_params params =
    {
        .stream = params32->stream, .format = ULongToPtr(params32->format),
    };
    return wg_parser_stream_enable(&params);
}

static NTSTATUS wow64_wg_parser_stream_get_buffer(void *args)
{
    struct { wg_parser_t parser; wg_parser_stream_t stream; PTR32 buffer; } *params32 = args;
    struct wg_parser_stream_get_buffer_params params =
    {
        .parser = params32->parser, .stream = params32->stream, .buffer = ULongToPtr(params32->buffer),
    };
    return wg_parser_stream_get_buffer(&params);
}

static NTSTATUS wow64_wg_parser_stream_copy_buffer(void *args)
{
    struct { wg_parser_stream_t stream; PTR32 data; UINT32 offset; UINT32 size; } *params32 = args;
    struct wg_parser_stream_copy_buffer_params params =
    {
        .stream = params32->stream, .data = ULongToPtr(params32->data),
        .offset = params32->offset, .size = params32->size,
    };
    return wg_parser_stream_copy_buffer(&params);
}

static NTSTATUS wow64_wg_parser_stream_get_tag(void *args)
{
    struct { wg_parser_stream_t stream; wg_parser_tag tag; PTR32 buffer; PTR32 size; } *params32 = args;
    struct wg_parser_stream_get_tag_params params =
    {
        .stream = params32->stream, .tag = params32->tag,
        .buffer = ULongToPtr(params32->buffer), .size = ULongToPtr(params32->size),
    };
    return wg_parser_stream_get_tag(&params);
}

static NTSTATUS wow64_wg_transform_create(void *args)
{
    struct
    {
        wg_transform_t transform;
        struct wg_media_type32 input_type;
        struct wg_media_type32 output_type;
        struct wg_transform_attrs attrs;
    } *params32 = args;
    struct wg_transform_create_params params =
    {
        .input_type =
        {
            .major = params32->input_type.major,
            .format_size = params32->input_type.format_size,
            .u.format = ULongToPtr(params32->input_type.format),
        },
        .output_type =
        {
            .major = params32->output_type.major,
            .format_size = params32->output_type.format_size,
            .u.format = ULongToPtr(params32->output_type.format),
        },
        .attrs = params32->attrs,
    };
    NTSTATUS ret = wg_transform_create(&params);
    params32->transform = params.transform;
    return ret;
}

static NTSTATUS wow64_wg_transform_get_output_type(void *args)
{
    struct { wg_transform_t transform; struct wg_media_type32 media_type; } *params32 = args;
    struct wg_transform_get_output_type_params params =
    {
        .transform = params32->transform,
        .media_type =
        {
            .major = params32->media_type.major,
            .format_size = params32->media_type.format_size,
            .u.format = ULongToPtr(params32->media_type.format),
        },
    };
    NTSTATUS status = wg_transform_get_output_type(&params);
    params32->media_type.major = params.media_type.major;
    params32->media_type.format_size = params.media_type.format_size;
    return status;
}

static NTSTATUS wow64_wg_transform_set_output_type(void *args)
{
    struct { wg_transform_t transform; struct wg_media_type32 media_type; } *params32 = args;
    struct wg_transform_set_output_type_params params =
    {
        .transform = params32->transform,
        .media_type =
        {
            .major = params32->media_type.major,
            .format_size = params32->media_type.format_size,
            .u.format = ULongToPtr(params32->media_type.format),
        },
    };
    return wg_transform_set_output_type(&params);
}

static NTSTATUS wow64_wg_transform_push_data(void *args)
{
    struct { wg_transform_t transform; PTR32 sample; HRESULT result; } *params32 = args;
    struct wg_transform_push_data_params params =
    {
        .transform = params32->transform, .sample = ULongToPtr(params32->sample),
    };
    NTSTATUS ret = wg_transform_push_data(&params);
    params32->result = params.result;
    return ret;
}

static NTSTATUS wow64_wg_transform_read_data(void *args)
{
    struct { wg_transform_t transform; PTR32 sample; HRESULT result; } *params32 = args;
    struct wg_transform_read_data_params params =
    {
        .transform = params32->transform, .sample = ULongToPtr(params32->sample),
    };
    NTSTATUS ret = wg_transform_read_data(&params);
    params32->result = params.result;
    return ret;
}

const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
#define X64(name) [unix_ ## name] = wow64_ ## name
    X(wg_init_gstreamer),
    X(wg_parser_create),
    X(wg_parser_destroy),
    X64(wg_parser_connect),
    X(wg_parser_disconnect),
    X(wg_parser_get_next_read_offset),
    X64(wg_parser_push_data),
    X(wg_parser_get_stream_count),
    X(wg_parser_get_stream),
    X64(wg_parser_stream_get_current_format),
    X64(wg_parser_stream_get_codec_format),
    X64(wg_parser_stream_enable),
    X(wg_parser_stream_disable),
    X64(wg_parser_stream_get_buffer),
    X64(wg_parser_stream_copy_buffer),
    X(wg_parser_stream_release_buffer),
    X(wg_parser_stream_notify_qos),
    X(wg_parser_stream_get_duration),
    X64(wg_parser_stream_get_tag),
    X(wg_parser_stream_seek),
    X64(wg_transform_create),
    X(wg_transform_destroy),
    X64(wg_transform_get_output_type),
    X64(wg_transform_set_output_type),
    X64(wg_transform_push_data),
    X64(wg_transform_read_data),
    X(wg_transform_get_status),
    X(wg_transform_drain),
    X(wg_transform_flush),
    X(wg_transform_notify_qos),
    X(wg_muxer_create),
    X(wg_muxer_destroy),
    X(wg_muxer_add_stream),
    X(wg_muxer_start),
    X(wg_muxer_push_sample),
    X(wg_muxer_read_data),
    X(wg_muxer_finalize),

    X(wg_vfw_open),
    X(wg_vfw_decode),
    X(wg_vfw_close),

    X(wg_dxva_open),
    X(wg_dxva_decode),
    X(wg_dxva_close),
};

C_ASSERT(ARRAYSIZE(__wine_unix_call_wow64_funcs) == unix_wg_funcs_count);

#endif

#endif
