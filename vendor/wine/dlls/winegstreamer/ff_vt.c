#if 0
#pragma makedep unix
#endif

#include <stdlib.h>
#include <string.h>
#include <VideoToolbox/VideoToolbox.h>

#include "ff_vt.h"

struct igx_vt
{
    VTDecompressionSessionRef session;
    CMVideoFormatDescriptionRef format;
    CVImageBufferRef picture;
    OSStatus failed;
    int ten_bit;
};

struct igx_vt *igx_vt_create(void)
{
    return calloc(1, sizeof(struct igx_vt));
}

static void close_session(struct igx_vt *vt)
{
    if (!vt->session) return;
    VTDecompressionSessionInvalidate(vt->session);
    CFRelease(vt->session);
    vt->session = NULL;
}

void igx_vt_destroy(struct igx_vt *vt)
{
    if (!vt) return;
    close_session(vt);
    if (vt->format) CFRelease(vt->format);
    free(vt);
}

static void decoded(void *context, void *frame, OSStatus status, VTDecodeInfoFlags flags, CVImageBufferRef image,
        CMTime time, CMTime duration)
{
    struct igx_vt *vt = context;

    if (status) vt->failed = status;
    else if (image) vt->picture = CVPixelBufferRetain(image);
}

static OSStatus open_session(struct igx_vt *vt)
{
    const void *keys[1] = {kCVPixelBufferPixelFormatTypeKey};
    const int pixel = vt->ten_bit ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
            : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    VTDecompressionOutputCallbackRecord callback = {decoded, vt};
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberIntType, &pixel);
    CFDictionaryRef attributes = CFDictionaryCreate(NULL, keys, (const void **)&number, 1,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    OSStatus status = VTDecompressionSessionCreate(NULL, vt->format, NULL, attributes, &callback, &vt->session);

    CFRelease(attributes);
    CFRelease(number);
    return status;
}

static void copy_plane(uint8_t *out, size_t pitch, CVImageBufferRef image, size_t plane, size_t bytes, size_t rows)
{
    const uint8_t *from = CVPixelBufferGetBaseAddressOfPlane(image, plane);
    const size_t stride = CVPixelBufferGetBytesPerRowOfPlane(image, plane);
    size_t y;

    if (rows > CVPixelBufferGetHeightOfPlane(image, plane)) rows = CVPixelBufferGetHeightOfPlane(image, plane);
    for (y = 0; y < rows; ++y)
        memcpy(out + y * pitch, from + y * stride, bytes);
}

int igx_vt_decode(struct igx_vt *vt, int hevc, int ten_bit, const uint8_t *const *sets, const size_t *set_sizes,
        int set_count, const uint8_t *data, size_t size, uint8_t *luma, uint8_t *chroma, size_t pitch,
        unsigned int width, unsigned int height)
{
    CMVideoFormatDescriptionRef format = NULL;
    CMBlockBufferRef block = NULL;
    CMSampleBufferRef sample = NULL;
    size_t shown;
    OSStatus status;

    if (hevc)
        status = CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL, set_count, sets, set_sizes, 4, NULL, &format);
    else
        status = CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL, set_count, sets, set_sizes, 4, &format);
    if (status) return status;
    if (vt->session && (vt->ten_bit != ten_bit || !VTDecompressionSessionCanAcceptFormatDescription(vt->session, format)))
        close_session(vt);
    if (vt->format) CFRelease(vt->format);
    vt->format = format;
    vt->ten_bit = ten_bit;
    if (!vt->session && (status = open_session(vt))) return status;

    status = CMBlockBufferCreateWithMemoryBlock(NULL, (void *)data, size, kCFAllocatorNull, NULL, 0, size, 0, &block);
    if (!status) status = CMSampleBufferCreateReady(NULL, block, format, 1, 0, NULL, 1, &size, &sample);
    if (!status)
    {
        vt->picture = NULL;
        vt->failed = 0;
        status = VTDecompressionSessionDecodeFrame(vt->session, sample, 0, NULL, NULL);
        VTDecompressionSessionWaitForAsynchronousFrames(vt->session);
        if (!status) status = vt->failed;
    }
    if (sample) CFRelease(sample);
    if (block) CFRelease(block);
    if (status)
    {
        if (vt->picture) CVPixelBufferRelease(vt->picture);
        vt->picture = NULL;
        if (status == kVTInvalidSessionErr) close_session(vt);
        return status < 0 ? status : -status;
    }
    if (!vt->picture) return 0;
    status = CVPixelBufferLockBaseAddress(vt->picture, kCVPixelBufferLock_ReadOnly);
    if (!status)
    {
        shown = CVPixelBufferGetWidthOfPlane(vt->picture, 0);
        if (shown > width) shown = width;
        copy_plane(luma, pitch, vt->picture, 0, shown * (ten_bit ? 2 : 1), height);
        copy_plane(chroma, pitch, vt->picture, 1, ((shown + 1) & ~(size_t)1) * (ten_bit ? 2 : 1), height / 2);
        CVPixelBufferUnlockBaseAddress(vt->picture, kCVPixelBufferLock_ReadOnly);
    }
    CVPixelBufferRelease(vt->picture);
    vt->picture = NULL;
    return status ? status : 1;
}
