// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Native macOS VideoToolbox hardware decoder shim (ARC Objective-C).
// Implements H.264, HEVC (8-bit NV12 / 10-bit P010), and AV1 hardware decoding
// into IOSurface-backed CVPixelBuffers with real-time priority and session reuse.

#import <Foundation/Foundation.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <IOSurface/IOSurface.h>
#import <VideoToolbox/VideoToolbox.h>

#include <mach/mach_time.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#if !__has_feature(objc_arc)
#error "vt_dec_darwin_shim.m must be compiled with -fobjc-arc"
#endif

#define PLANCK_VT_DEC_OK 0
#define PLANCK_VT_DEC_ERR_INVALID_ARG -1
#define PLANCK_VT_DEC_ERR_UNSUPPORTED -2
#define PLANCK_VT_DEC_ERR_VT -3
#define PLANCK_VT_DEC_ERR_TIMEOUT -4
#define PLANCK_VT_DEC_ERR_CLOSED -5
#define PLANCK_VT_DEC_ERR_NO_FRAME -6

#define PLANCK_PIXEL_420V 0x34323076u
#define PLANCK_PIXEL_X420 0x78343230u

static void write_err(uint8_t *buf, size_t len, const char *fmt, ...) {
    if (!buf || len == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf((char *)buf, len, fmt, ap);
    va_end(ap);
}

static int64_t now_monotonic_ns(const mach_timebase_info_data_t *tb) {
    uint64_t t = mach_absolute_time();
    if (tb->denom == 0) {
        return (int64_t)t;
    }
    __uint128_t ns = ((__uint128_t)t * (__uint128_t)tb->numer) / (__uint128_t)tb->denom;
    return (int64_t)ns;
}

typedef struct PlanckVTDecSession {
    uint32_t codec_fourcc;
    uint32_t fps;
    int ten_bit;
    mach_timebase_info_data_t tb;

    CMVideoFormatDescriptionRef format;
    VTDecompressionSessionRef session;

    pthread_mutex_t mu;
    pthread_cond_t cv;
    int ready;
    OSStatus cb_status;
    CVImageBufferRef cb_image;
    int64_t cb_pts;
    int64_t cb_done_ns;
} PlanckVTDecSession;

static void vt_dec_output_callback(
    void *decompressionOutputRefCon,
    void *sourceFrameRefCon,
    OSStatus status,
    VTDecodeInfoFlags infoFlags,
    CVImageBufferRef imageBuffer,
    CMTime presentationTimeStamp,
    CMTime presentationDuration
) {
    (void)sourceFrameRefCon;
    (void)infoFlags;
    (void)presentationDuration;

    PlanckVTDecSession *s = (PlanckVTDecSession *)decompressionOutputRefCon;
    if (!s) {
        return;
    }

    int64_t done_ns = now_monotonic_ns(&s->tb);
    CVImageBufferRef retained = NULL;
    if (status == noErr && imageBuffer != NULL) {
        retained = (CVImageBufferRef)CFRetain(imageBuffer);
    }

    pthread_mutex_lock(&s->mu);
    if (s->cb_image != NULL) {
        CFRelease(s->cb_image);
        s->cb_image = NULL;
    }
    s->cb_status = status;
    s->cb_image = retained;
    s->cb_pts = presentationTimeStamp.value;
    s->cb_done_ns = done_ns;
    s->ready = 1;
    pthread_cond_signal(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

static void close_vt_session(PlanckVTDecSession *s) {
    if (s->session != NULL) {
        VTDecompressionSessionInvalidate(s->session);
        CFRelease(s->session);
        s->session = NULL;
    }
}

static int32_t reopen_session(
    PlanckVTDecSession *s,
    CMVideoFormatDescriptionRef new_fmt,
    int ten_bit,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    if (s->format != NULL) {
        CFRelease(s->format);
    }
    s->format = new_fmt;

    if (s->session != NULL && s->ten_bit == ten_bit &&
        VTDecompressionSessionCanAcceptFormatDescription(s->session, new_fmt)) {
        return PLANCK_VT_DEC_OK;
    }

    close_vt_session(s);
    s->ten_bit = ten_bit;

    uint32_t pixfmt = ten_bit ? PLANCK_PIXEL_X420 : PLANCK_PIXEL_420V;
    @autoreleasepool {
        NSDictionary *attrs = @{
            (__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey : @{},
            (__bridge NSString *)kCVPixelBufferPixelFormatTypeKey : @(pixfmt),
        };
        VTDecompressionOutputCallbackRecord cb = {
            .decompressionOutputCallback = vt_dec_output_callback,
            .decompressionOutputRefCon = s,
        };
        NSDictionary *spec = @{
            (__bridge NSString *)kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder : @YES,
        };
        OSStatus st = VTDecompressionSessionCreate(
            kCFAllocatorDefault,
            new_fmt,
            (__bridge CFDictionaryRef)spec,
            (__bridge CFDictionaryRef)attrs,
            &cb,
            &s->session
        );
        if (st != noErr || s->session == NULL) {
            s->session = NULL;
            if (out_status) {
                *out_status = (int32_t)st;
            }
            write_err(err_buf, err_len, "vt-dec: VTDecompressionSessionCreate failed (%d)", (int)st);
            return PLANCK_VT_DEC_ERR_UNSUPPORTED;
        }
    }

    // Real-time decode priority matching Planck's Go decoder.
    VTSessionSetProperty(s->session, kVTDecompressionPropertyKey_RealTime, kCFBooleanTrue);
    return PLANCK_VT_DEC_OK;
}

static int32_t unpack_ps_arrays(
    const uint8_t *packed,
    size_t packed_len,
    const uint8_t ***out_ptrs,
    size_t **out_sizes,
    size_t *out_count,
    uint8_t *err_buf,
    size_t err_len
) {
    size_t count = 0;
    size_t pos = 0;
    while (pos < packed_len) {
        if (pos + 4 > packed_len) {
            write_err(err_buf, err_len, "vt-dec: truncated packed parameter set header");
            return PLANCK_VT_DEC_ERR_INVALID_ARG;
        }
        uint32_t n = ((uint32_t)packed[pos] << 24)
            | ((uint32_t)packed[pos + 1] << 16)
            | ((uint32_t)packed[pos + 2] << 8)
            | (uint32_t)packed[pos + 3];
        pos += 4;
        if (n == 0 || pos + (size_t)n > packed_len) {
            write_err(err_buf, err_len, "vt-dec: invalid packed parameter set length");
            return PLANCK_VT_DEC_ERR_INVALID_ARG;
        }
        pos += (size_t)n;
        count++;
    }
    if (count == 0) {
        write_err(err_buf, err_len, "vt-dec: empty parameter set list");
        return PLANCK_VT_DEC_ERR_INVALID_ARG;
    }

    const uint8_t **ptrs = (const uint8_t **)calloc(count, sizeof(const uint8_t *));
    size_t *sizes = (size_t *)calloc(count, sizeof(size_t));
    if (!ptrs || !sizes) {
        free(ptrs);
        free(sizes);
        write_err(err_buf, err_len, "vt-dec: out of memory unpacking parameter sets");
        return PLANCK_VT_DEC_ERR_VT;
    }

    pos = 0;
    for (size_t i = 0; i < count; i++) {
        uint32_t n = ((uint32_t)packed[pos] << 24)
            | ((uint32_t)packed[pos + 1] << 16)
            | ((uint32_t)packed[pos + 2] << 8)
            | (uint32_t)packed[pos + 3];
        pos += 4;
        ptrs[i] = packed + pos;
        sizes[i] = (size_t)n;
        pos += (size_t)n;
    }

    *out_ptrs = ptrs;
    *out_sizes = sizes;
    *out_count = count;
    return PLANCK_VT_DEC_OK;
}

int32_t planck_vt_dec_is_darwin(void) {
    return 1;
}

int32_t planck_vt_dec_hardware_supported(uint32_t codec_fourcc) {
    if (@available(macOS 11.0, *)) {
        return VTIsHardwareDecodeSupported((CMVideoCodecType)codec_fourcc) ? 1 : 0;
    }
    return 0;
}

int32_t planck_vt_dec_open(
    uint32_t codec_fourcc,
    uint32_t fps,
    uint64_t *out_handle,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    if (out_status) {
        *out_status = 0;
    }
    if (!out_handle || fps == 0) {
        write_err(err_buf, err_len, "vt-dec: invalid open arguments");
        return PLANCK_VT_DEC_ERR_INVALID_ARG;
    }

    PlanckVTDecSession *s = (PlanckVTDecSession *)calloc(1, sizeof(PlanckVTDecSession));
    if (!s) {
        write_err(err_buf, err_len, "vt-dec: failed to allocate decoder session");
        return PLANCK_VT_DEC_ERR_VT;
    }
    s->codec_fourcc = codec_fourcc;
    s->fps = fps;
    mach_timebase_info(&s->tb);
    pthread_mutex_init(&s->mu, NULL);
    pthread_cond_init(&s->cv, NULL);

    *out_handle = (uint64_t)(uintptr_t)s;
    return PLANCK_VT_DEC_OK;
}

int32_t planck_vt_dec_set_h264_format(
    uint64_t handle,
    const uint8_t *packed_ps,
    size_t packed_ps_len,
    uint32_t nal_len_size,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    if (out_status) {
        *out_status = 0;
    }
    if (handle == 0 || !packed_ps || packed_ps_len == 0) {
        write_err(err_buf, err_len, "vt-dec: invalid H.264 parameter sets");
        return PLANCK_VT_DEC_ERR_INVALID_ARG;
    }
    PlanckVTDecSession *s = (PlanckVTDecSession *)(uintptr_t)handle;

    const uint8_t **ptrs = NULL;
    size_t *sizes = NULL;
    size_t count = 0;
    int32_t rc = unpack_ps_arrays(packed_ps, packed_ps_len, &ptrs, &sizes, &count, err_buf, err_len);
    if (rc != PLANCK_VT_DEC_OK) {
        return rc;
    }

    CMVideoFormatDescriptionRef fmt = NULL;
    OSStatus st = CMVideoFormatDescriptionCreateFromH264ParameterSets(
        kCFAllocatorDefault,
        count,
        ptrs,
        sizes,
        (int)nal_len_size,
        &fmt
    );
    free(ptrs);
    free(sizes);
    if (st != noErr || fmt == NULL) {
        if (out_status) {
            *out_status = (int32_t)st;
        }
        write_err(err_buf, err_len, "vt-dec: H.264 format description failed (%d)", (int)st);
        return PLANCK_VT_DEC_ERR_VT;
    }
    return reopen_session(s, fmt, 0, out_status, err_buf, err_len);
}

int32_t planck_vt_dec_set_hevc_format(
    uint64_t handle,
    const uint8_t *packed_ps,
    size_t packed_ps_len,
    uint32_t ten_bit,
    uint32_t nal_len_size,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    if (out_status) {
        *out_status = 0;
    }
    if (handle == 0 || !packed_ps || packed_ps_len == 0) {
        write_err(err_buf, err_len, "vt-dec: invalid HEVC parameter sets");
        return PLANCK_VT_DEC_ERR_INVALID_ARG;
    }
    PlanckVTDecSession *s = (PlanckVTDecSession *)(uintptr_t)handle;

    const uint8_t **ptrs = NULL;
    size_t *sizes = NULL;
    size_t count = 0;
    int32_t rc = unpack_ps_arrays(packed_ps, packed_ps_len, &ptrs, &sizes, &count, err_buf, err_len);
    if (rc != PLANCK_VT_DEC_OK) {
        return rc;
    }

    CMVideoFormatDescriptionRef fmt = NULL;
    OSStatus st = CMVideoFormatDescriptionCreateFromHEVCParameterSets(
        kCFAllocatorDefault,
        count,
        ptrs,
        sizes,
        (int)nal_len_size,
        NULL,
        &fmt
    );
    free(ptrs);
    free(sizes);
    if (st != noErr || fmt == NULL) {
        if (out_status) {
            *out_status = (int32_t)st;
        }
        write_err(err_buf, err_len, "vt-dec: HEVC format description failed (%d)", (int)st);
        return PLANCK_VT_DEC_ERR_VT;
    }
    return reopen_session(s, fmt, ten_bit ? 1 : 0, out_status, err_buf, err_len);
}

int32_t planck_vt_dec_set_av1_format(
    uint64_t handle,
    uint32_t width,
    uint32_t height,
    uint32_t ten_bit,
    const uint8_t *av1c,
    size_t av1c_len,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    if (out_status) {
        *out_status = 0;
    }
    if (handle == 0 || width == 0 || height == 0 || !av1c || av1c_len < 4) {
        write_err(err_buf, err_len, "vt-dec: invalid AV1 format arguments");
        return PLANCK_VT_DEC_ERR_INVALID_ARG;
    }
    PlanckVTDecSession *s = (PlanckVTDecSession *)(uintptr_t)handle;

    CMVideoFormatDescriptionRef fmt = NULL;
    OSStatus st = noErr;
    @autoreleasepool {
        NSData *av1cData = [NSData dataWithBytes:av1c length:av1c_len];
        NSDictionary *atoms = @{ @"av1C" : av1cData };
        NSDictionary *ext = @{
            (__bridge NSString *)kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms : atoms,
        };
        st = CMVideoFormatDescriptionCreate(
            kCFAllocatorDefault,
            (CMVideoCodecType)0x61763031u, // 'av01'
            (int32_t)width,
            (int32_t)height,
            (__bridge CFDictionaryRef)ext,
            &fmt
        );
    }
    if (st != noErr || fmt == NULL) {
        if (out_status) {
            *out_status = (int32_t)st;
        }
        write_err(err_buf, err_len, "vt-dec: AV1 format description failed (%d)", (int)st);
        return PLANCK_VT_DEC_ERR_VT;
    }
    return reopen_session(s, fmt, ten_bit ? 1 : 0, out_status, err_buf, err_len);
}

int32_t planck_vt_dec_decode_sample(
    uint64_t handle,
    const uint8_t *sample,
    size_t sample_len,
    int64_t pts,
    uint32_t timeout_ms,
    uint64_t *out_pixel_buffer,
    uint64_t *out_io_surface,
    uint32_t *out_width,
    uint32_t *out_height,
    uint32_t *out_pixel_format,
    int64_t *out_pts,
    int64_t *out_latency_ns,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    if (out_status) {
        *out_status = 0;
    }
    if (handle == 0 || !sample || sample_len == 0) {
        write_err(err_buf, err_len, "vt-dec: invalid sample input");
        return PLANCK_VT_DEC_ERR_INVALID_ARG;
    }
    PlanckVTDecSession *s = (PlanckVTDecSession *)(uintptr_t)handle;
    if (s->session == NULL || s->format == NULL) {
        write_err(err_buf, err_len, "vt-dec: no parameter sets seen yet");
        return PLANCK_VT_DEC_ERR_NO_FRAME;
    }

    int64_t start_ns = now_monotonic_ns(&s->tb);

    CMBlockBufferRef bb = NULL;
    OSStatus st = CMBlockBufferCreateWithMemoryBlock(
        kCFAllocatorDefault,
        NULL,
        sample_len,
        kCFAllocatorDefault,
        NULL,
        0,
        sample_len,
        0,
        &bb
    );
    if (st != noErr || bb == NULL) {
        if (out_status) {
            *out_status = (int32_t)st;
        }
        write_err(err_buf, err_len, "vt-dec: CMBlockBufferCreateWithMemoryBlock failed (%d)", (int)st);
        return PLANCK_VT_DEC_ERR_VT;
    }

    st = CMBlockBufferReplaceDataBytes(sample, bb, 0, sample_len);
    if (st != noErr) {
        CFRelease(bb);
        if (out_status) {
            *out_status = (int32_t)st;
        }
        write_err(err_buf, err_len, "vt-dec: CMBlockBufferReplaceDataBytes failed (%d)", (int)st);
        return PLANCK_VT_DEC_ERR_VT;
    }

    int32_t fps = s->fps > 0 ? (int32_t)s->fps : 1;
    CMSampleTimingInfo timing = {
        .duration = CMTimeMake(1, fps),
        .presentationTimeStamp = CMTimeMake(pts, fps),
        .decodeTimeStamp = kCMTimeInvalid,
    };
    size_t sample_size = sample_len;
    CMSampleBufferRef sbuf = NULL;
    st = CMSampleBufferCreateReady(
        kCFAllocatorDefault,
        bb,
        s->format,
        1,
        1,
        &timing,
        1,
        &sample_size,
        &sbuf
    );
    CFRelease(bb);
    if (st != noErr || sbuf == NULL) {
        if (out_status) {
            *out_status = (int32_t)st;
        }
        write_err(err_buf, err_len, "vt-dec: CMSampleBufferCreateReady failed (%d)", (int)st);
        return PLANCK_VT_DEC_ERR_VT;
    }

    pthread_mutex_lock(&s->mu);
    s->ready = 0;
    if (s->cb_image != NULL) {
        CFRelease(s->cb_image);
        s->cb_image = NULL;
    }
    pthread_mutex_unlock(&s->mu);

    VTDecodeInfoFlags info_out = 0;
    st = VTDecompressionSessionDecodeFrame(s->session, sbuf, 0, NULL, &info_out);
    CFRelease(sbuf);
    if (st != noErr) {
        if (out_status) {
            *out_status = (int32_t)st;
        }
        write_err(err_buf, err_len, "vt-dec: VTDecompressionSessionDecodeFrame failed (%d)", (int)st);
        return PLANCK_VT_DEC_ERR_VT;
    }

    struct timeval tv;
    gettimeofday(&tv, NULL);
    uint64_t ns_total = (uint64_t)tv.tv_usec * 1000ull + (uint64_t)(timeout_ms % 1000u) * 1000000ull;
    struct timespec ts;
    ts.tv_sec = tv.tv_sec + (time_t)(timeout_ms / 1000u) + (time_t)(ns_total / 1000000000ull);
    ts.tv_nsec = (long)(ns_total % 1000000000ull);

    pthread_mutex_lock(&s->mu);
    int wait_rc = 0;
    while (!s->ready && wait_rc == 0) {
        wait_rc = pthread_cond_timedwait(&s->cv, &s->mu, &ts);
    }
    if (!s->ready) {
        pthread_mutex_unlock(&s->mu);
        write_err(err_buf, err_len, "vt-dec: no decode callback within %u ms", timeout_ms);
        return PLANCK_VT_DEC_ERR_TIMEOUT;
    }
    OSStatus cb_status = s->cb_status;
    CVImageBufferRef img = s->cb_image;
    s->cb_image = NULL;
    int64_t cb_pts = s->cb_pts;
    int64_t cb_done = s->cb_done_ns;
    pthread_mutex_unlock(&s->mu);

    if (cb_status != noErr || img == NULL) {
        if (img != NULL) {
            CFRelease(img);
        }
        if (out_status) {
            *out_status = (int32_t)cb_status;
        }
        write_err(err_buf, err_len, "vt-dec: decode callback status %d", (int)cb_status);
        return PLANCK_VT_DEC_ERR_VT;
    }

    IOSurfaceRef surf = CVPixelBufferGetIOSurface(img);
    OSType actual = CVPixelBufferGetPixelFormatType(img);
    OSType expected = s->ten_bit ? PLANCK_PIXEL_X420 : PLANCK_PIXEL_420V;
    if (!out_pixel_buffer || !surf || actual != expected) {
        CFRelease(img);
        write_err(err_buf, err_len, "vt-dec: expected IOSurface-backed format %u, got %u", expected, actual);
        return PLANCK_VT_DEC_ERR_VT;
    }
    *out_pixel_buffer = (uint64_t)(uintptr_t)img;
    if (out_io_surface) {
        *out_io_surface = (uint64_t)(uintptr_t)surf;
    }
    if (out_width) {
        *out_width = (uint32_t)CVPixelBufferGetWidth(img);
    }
    if (out_height) {
        *out_height = (uint32_t)CVPixelBufferGetHeight(img);
    }
    if (out_pixel_format) {
        *out_pixel_format = (uint32_t)CVPixelBufferGetPixelFormatType(img);
    }
    if (out_pts) {
        *out_pts = cb_pts;
    }
    if (out_latency_ns) {
        *out_latency_ns = cb_done >= start_ns ? (cb_done - start_ns) : 0;
    }
    return PLANCK_VT_DEC_OK;
}

int32_t planck_vt_dec_is_real_time(
    uint64_t handle,
    uint32_t *out_real_time,
    int32_t *out_status
) {
    if (out_status) {
        *out_status = 0;
    }
    if (handle == 0 || !out_real_time) {
        return PLANCK_VT_DEC_ERR_INVALID_ARG;
    }
    PlanckVTDecSession *s = (PlanckVTDecSession *)(uintptr_t)handle;
    if (s->session == NULL) {
        return PLANCK_VT_DEC_ERR_NO_FRAME;
    }
    CFTypeRef val = NULL;
    OSStatus st = VTSessionCopyProperty(
        s->session,
        kVTDecompressionPropertyKey_RealTime,
        kCFAllocatorDefault,
        &val
    );
    if (st != noErr) {
        if (out_status) {
            *out_status = (int32_t)st;
        }
        return PLANCK_VT_DEC_ERR_VT;
    }
    *out_real_time = (val == kCFBooleanTrue) ? 1u : 0u;
    if (val != NULL) {
        CFRelease(val);
    }
    return PLANCK_VT_DEC_OK;
}

int32_t planck_vt_dec_pixel_buffer_luma_copy(
    uint64_t pb_handle,
    uint8_t *dst,
    size_t dst_len,
    uint32_t *out_width,
    uint32_t *out_height,
    uint32_t *out_stride,
    uint32_t *out_pixel_format
) {
    if (pb_handle == 0 || !dst) {
        return PLANCK_VT_DEC_ERR_INVALID_ARG;
    }
    CVPixelBufferRef pb = (CVPixelBufferRef)(uintptr_t)pb_handle;
    CVReturn cr = CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
    if (cr != kCVReturnSuccess) {
        return PLANCK_VT_DEC_ERR_VT;
    }
    size_t w = CVPixelBufferGetWidth(pb);
    size_t h = CVPixelBufferGetHeight(pb);
    size_t stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    const uint8_t *base = (const uint8_t *)CVPixelBufferGetBaseAddressOfPlane(pb, 0);
    uint32_t pixfmt = (uint32_t)CVPixelBufferGetPixelFormatType(pb);

    if (out_width) {
        *out_width = (uint32_t)w;
    }
    if (out_height) {
        *out_height = (uint32_t)h;
    }
    if (out_stride) {
        *out_stride = (uint32_t)stride;
    }
    if (out_pixel_format) {
        *out_pixel_format = pixfmt;
    }

    int32_t rc = PLANCK_VT_DEC_OK;
    if (!base || dst_len < h * stride) {
        rc = PLANCK_VT_DEC_ERR_INVALID_ARG;
    } else {
        memcpy(dst, base, h * stride);
    }
    CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
    return rc;
}

void planck_vt_dec_release_pixel_buffer(uint64_t pb_handle) {
    if (pb_handle != 0) {
        CFRelease((CFTypeRef)(uintptr_t)pb_handle);
    }
}

void planck_vt_dec_close(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    PlanckVTDecSession *s = (PlanckVTDecSession *)(uintptr_t)handle;
    close_vt_session(s);
    if (s->format != NULL) {
        CFRelease(s->format);
        s->format = NULL;
    }
    pthread_mutex_lock(&s->mu);
    if (s->cb_image != NULL) {
        CFRelease(s->cb_image);
        s->cb_image = NULL;
    }
    pthread_mutex_unlock(&s->mu);
    pthread_cond_destroy(&s->cv);
    pthread_mutex_destroy(&s->mu);
    free(s);
}

#import <CoreImage/CoreImage.h>

// Blood's image API accepts straight RGBA. Core Image reads both NV12 and
// P010 using the buffer's color attachments before the decoder releases it.
int32_t planck_vt_dec_copy_rgba(uint64_t handle, uint8_t *out, size_t cap) {
    @autoreleasepool {
        CVPixelBufferRef pb = (CVPixelBufferRef)(uintptr_t)handle;
        if (!pb || !out) return -1;
        size_t w = CVPixelBufferGetWidth(pb), h = CVPixelBufferGetHeight(pb);
        if (!w || !h || w > cap / 4 / h) return -1;
        static CIContext *context;
        static dispatch_once_t once;
        dispatch_once(&once, ^{ context = [CIContext contextWithOptions:nil]; });
        CIImage *image = [CIImage imageWithCVPixelBuffer:pb];
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (!space || !context || !image) {
            if (space) CGColorSpaceRelease(space);
            return -1;
        }
        [context render:image toBitmap:out rowBytes:w * 4 bounds:image.extent
                 format:kCIFormatRGBA8 colorSpace:space];
        CGColorSpaceRelease(space);
        return 0;
    }
}
