// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Native macOS VideoToolbox hardware encoder ARC shim for `planck.encode_vt`.
// Supports H.264 (8-bit NV12) and HEVC (8-bit NV12, 10-bit P010 HDR10),
// real-time low-latency rate control, force-IDR, dynamic bitrate updates,
// zero-copy CVPixelBuffer / IOSurface input, and keyframe parameter-set
// extraction from CMVideoFormatDescription.

#import <CoreFoundation/CoreFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <VideoToolbox/VideoToolbox.h>
#import <dispatch/dispatch.h>
#import <errno.h>
#import <mach/mach_time.h>
#import <pthread.h>
#import <stdarg.h>
#import <stdbool.h>
#import <stddef.h>
#import <stdint.h>
#import <stdio.h>
#import <stdlib.h>
#import <string.h>
#import <time.h>

#if !__has_feature(objc_arc)
#error "vt_enc_darwin_shim.m must be compiled with -fobjc-arc"
#endif

enum {
    PLANCK_VT_ENC_OK = 0,
    PLANCK_VT_ENC_ERR_INVALID_ARG = -1,
    PLANCK_VT_ENC_ERR_UNSUPPORTED = -2,
    PLANCK_VT_ENC_ERR_DROPPED = -3,
    PLANCK_VT_ENC_ERR_CLOSED = -4,
    PLANCK_VT_ENC_ERR_VT = -5,
    PLANCK_VT_ENC_ERR_BUF_TOO_SMALL = -6,
};

static mach_timebase_info_data_t g_enc_tb = {0, 0};
static dispatch_once_t g_enc_tb_once;

static int64_t vt_now_ns(void) {
    dispatch_once(&g_enc_tb_once, ^{
        mach_timebase_info(&g_enc_tb);
        if (g_enc_tb.denom == 0) {
            g_enc_tb.numer = 1;
            g_enc_tb.denom = 1;
        }
    });
    uint64_t ticks = mach_absolute_time();
    uint64_t n = (uint64_t)g_enc_tb.numer;
    uint64_t d = (uint64_t)g_enc_tb.denom;
    if (n == d) return (int64_t)ticks;
    return (int64_t)((ticks / d) * n + ((ticks % d) * n) / d);
}

static void write_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0) return;
    if (!msg) {
        buf[0] = 0;
        return;
    }
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1;
    memcpy(buf, msg, n);
    buf[n] = 0;
}

static void write_err_fmt(uint8_t *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf((char *)buf, cap, fmt, ap);
    va_end(ap);
}

static void put_u32_be(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)((v >> 24u) & 0xffu);
    dst[1] = (uint8_t)((v >> 16u) & 0xffu);
    dst[2] = (uint8_t)((v >> 8u) & 0xffu);
    dst[3] = (uint8_t)(v & 0xffu);
}

typedef struct {
    VTCompressionSessionRef session;
    CFMutableDictionaryRef force_key_props;
    uint32_t codec_fourcc;
    uint32_t fps;
    uint32_t width, height;
    bool used_ll;
    bool zero_delay;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool ready;
    OSStatus cb_status;
    bool cb_keyframe;
    int64_t cb_done_ns;
    uint8_t *payload_buf;
    size_t payload_cap;
    size_t payload_len;
    uint8_t *ps_buf;
    size_t ps_cap;
    size_t ps_len;
} planck_vt_enc_t;

static bool ensure_buf(uint8_t **buf, size_t *cap, size_t need) {
    if (need <= *cap) return true;
    size_t next = *cap ? *cap : 4096u;
    while (next < need) {
        next *= 2u;
    }
    uint8_t *p = (uint8_t *)realloc(*buf, next);
    if (!p) return false;
    *buf = p;
    *cap = next;
    return true;
}

static bool sample_is_keyframe(CMSampleBufferRef sbuf) {
    CFArrayRef arr = CMSampleBufferGetSampleAttachmentsArray(sbuf, false);
    if (!arr || CFArrayGetCount(arr) == 0) {
        return true;
    }
    CFDictionaryRef d = (CFDictionaryRef)CFArrayGetValueAtIndex(arr, 0);
    if (!d) {
        return true;
    }
    const void *not_sync = CFDictionaryGetValue(d, kCMSampleAttachmentKey_NotSync);
    return not_sync == NULL || not_sync == kCFBooleanFalse;
}

static void extract_param_sets(planck_vt_enc_t *enc, CMSampleBufferRef sbuf) {
    enc->ps_len = 0;
    CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sbuf);
    if (!fmt) {
        return;
    }
    size_t count = 0;
    if (enc->codec_fourcc == kCMVideoCodecType_H264) {
        if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, 0, NULL, NULL, &count, NULL) != noErr) {
            return;
        }
    } else {
        if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, 0, NULL, NULL, &count, NULL) != noErr) {
            return;
        }
    }
    for (size_t i = 0; i < count; i++) {
        const uint8_t *ptr = NULL;
        size_t sz = 0;
        OSStatus st = noErr;
        if (enc->codec_fourcc == kCMVideoCodecType_H264) {
            st = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, i, &ptr, &sz, NULL, NULL);
        } else {
            st = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, i, &ptr, &sz, NULL, NULL);
        }
        if (st != noErr || !ptr || sz == 0) {
            continue;
        }
        if (!ensure_buf(&enc->ps_buf, &enc->ps_cap, enc->ps_len + 4u + sz)) {
            return;
        }
        put_u32_be(enc->ps_buf + enc->ps_len, (uint32_t)sz);
        memcpy(enc->ps_buf + enc->ps_len + 4u, ptr, sz);
        enc->ps_len += 4u + sz;
    }
}

static void vt_encode_output_cb(
    void *outputCallbackRefCon,
    void *sourceFrameRefCon,
    OSStatus status,
    VTEncodeInfoFlags infoFlags,
    CMSampleBufferRef sampleBuffer
) {
    (void)sourceFrameRefCon;
    (void)infoFlags;
    planck_vt_enc_t *enc = (planck_vt_enc_t *)outputCallbackRefCon;
    if (!enc) return;

    int64_t done_ns = vt_now_ns();
    pthread_mutex_lock(&enc->mu);
    enc->cb_status = status;
    enc->cb_done_ns = done_ns;
    enc->payload_len = 0;
    enc->ps_len = 0;
    enc->cb_keyframe = false;

    if (status == noErr && sampleBuffer != NULL) {
        enc->cb_keyframe = sample_is_keyframe(sampleBuffer);
        CMBlockBufferRef bb = CMSampleBufferGetDataBuffer(sampleBuffer);
        if (bb != NULL) {
            size_t len = CMBlockBufferGetDataLength(bb);
            if (len > 0 && ensure_buf(&enc->payload_buf, &enc->payload_cap, len)) {
                if (CMBlockBufferCopyDataBytes(bb, 0, len, enc->payload_buf) == noErr) {
                    enc->payload_len = len;
                } else {
                    enc->cb_status = kCMBlockBufferBadLengthParameterErr;
                }
            }
        }
        if (enc->cb_keyframe) {
            extract_param_sets(enc, sampleBuffer);
        }
    }
    enc->ready = true;
    pthread_cond_signal(&enc->cv);
    pthread_mutex_unlock(&enc->mu);
}

int32_t planck_vt_enc_is_darwin(void) {
    return 1;
}

int32_t planck_vt_enc_hw_decode_supported(uint32_t codec_fourcc) {
    if (@available(macOS 11.0, *)) {
        return VTIsHardwareDecodeSupported((CMVideoCodecType)codec_fourcc) ? 1 : 0;
    }
    return 0;
}

int32_t planck_vt_enc_hw_encode_supported(uint32_t codec_fourcc) {
    if (codec_fourcc != kCMVideoCodecType_H264 && codec_fourcc != kCMVideoCodecType_HEVC) {
        return 0;
    }
    CFArrayRef list = NULL;
    if (VTCopyVideoEncoderList(NULL, &list) != noErr || list == NULL) {
        return 0;
    }
    int32_t found = 0;
    CFIndex count = CFArrayGetCount(list);
    for (CFIndex i = 0; i < count; i++) {
        CFDictionaryRef entry = (CFDictionaryRef)CFArrayGetValueAtIndex(list, i);
        if (!entry || CFGetTypeID(entry) != CFDictionaryGetTypeID()) {
            continue;
        }
        CFNumberRef ct = (CFNumberRef)CFDictionaryGetValue(entry, kVTVideoEncoderList_CodecType);
        if (!ct || CFGetTypeID(ct) != CFNumberGetTypeID()) {
            continue;
        }
        int32_t entry_codec = 0;
        if (!CFNumberGetValue(ct, kCFNumberSInt32Type, &entry_codec) ||
            (uint32_t)entry_codec != codec_fourcc) {
            continue;
        }
        CFTypeRef hw = CFDictionaryGetValue(entry, kVTVideoEncoderList_IsHardwareAccelerated);
        if (hw == kCFBooleanTrue) {
            found = 1;
            break;
        }
    }
    CFRelease(list);
    return found;
}

static OSStatus set_prop_i64(VTCompressionSessionRef s, CFStringRef key, int64_t val) {
    CFNumberRef n = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &val);
    if (!n) return kVTAllocationFailedErr;
    OSStatus st = VTSessionSetProperty(s, key, n);
    CFRelease(n);
    return st;
}

static OSStatus set_prop_f64(VTCompressionSessionRef s, CFStringRef key, double val) {
    CFNumberRef n = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat64Type, &val);
    if (!n) return kVTAllocationFailedErr;
    OSStatus st = VTSessionSetProperty(s, key, n);
    CFRelease(n);
    return st;
}

int32_t planck_vt_enc_open(
    uint32_t codec_fourcc,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    uint32_t bitrate_kbps,
    uint32_t ten_bit,
    uint32_t hdr10,
    uint32_t want_low_latency,
    uint32_t *got_low_latency_out,
    uint64_t *handle_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (got_low_latency_out) *got_low_latency_out = 0;
    if (handle_out) *handle_out = 0;
    if (status_out) *status_out = 0;
    if (!handle_out || width == 0 || height == 0 || fps == 0 || bitrate_kbps == 0) {
        write_err(err_buf, err_cap, "vt-enc: invalid configuration");
        return PLANCK_VT_ENC_ERR_INVALID_ARG;
    }

    planck_vt_enc_t *enc = (planck_vt_enc_t *)calloc(1, sizeof(planck_vt_enc_t));
    if (!enc) {
        write_err(err_buf, err_cap, "vt-enc: out of memory");
        return PLANCK_VT_ENC_ERR_VT;
    }
    enc->codec_fourcc = codec_fourcc;
    enc->fps = fps;
    enc->width = width;
    enc->height = height;
    pthread_mutex_init(&enc->mu, NULL);
    pthread_cond_init(&enc->cv, NULL);

    enc->force_key_props = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    CFDictionarySetValue(enc->force_key_props, kVTEncodeFrameOptionKey_ForceKeyFrame, kCFBooleanTrue);

    OSStatus st = noErr;
    bool used_ll = false;
    for (int attempt = 0; attempt < 2; attempt++) {
        bool try_ll = (attempt == 0 && want_low_latency != 0);
        if (attempt == 1 && want_low_latency == 0) {
            break;
        }
        CFMutableDictionaryRef spec = CFDictionaryCreateMutable(
            kCFAllocatorDefault, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
        );
        CFDictionarySetValue(spec, kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder, kCFBooleanTrue);
        if (try_ll) {
            CFDictionarySetValue(spec, kVTVideoEncoderSpecification_EnableLowLatencyRateControl, kCFBooleanTrue);
        }
        st = VTCompressionSessionCreate(
            kCFAllocatorDefault,
            (int32_t)width,
            (int32_t)height,
            (CMVideoCodecType)codec_fourcc,
            spec,
            NULL,
            kCFAllocatorDefault,
            vt_encode_output_cb,
            enc,
            &enc->session
        );
        CFRelease(spec);
        if (st == noErr && enc->session != NULL) {
            used_ll = try_ll;
            break;
        }
    }

    if (st != noErr || enc->session == NULL) {
        if (status_out) *status_out = (int32_t)st;
        write_err_fmt(err_buf, err_cap, "vt-enc: VTCompressionSessionCreate failed (%d)", (int)st);
        CFRelease(enc->force_key_props);
        pthread_cond_destroy(&enc->cv);
        pthread_mutex_destroy(&enc->mu);
        free(enc);
        return PLANCK_VT_ENC_ERR_VT;
    }

    CFStringRef profile = kVTProfileLevel_HEVC_Main_AutoLevel;
    if (codec_fourcc == kCMVideoCodecType_H264) {
        profile = kVTProfileLevel_H264_High_AutoLevel;
    } else if (ten_bit != 0) {
        profile = kVTProfileLevel_HEVC_Main10_AutoLevel;
    }

    OSStatus prop_st = noErr;
    if ((prop_st = VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue)) != noErr ||
        (prop_st = VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse)) != noErr ||
        (prop_st = VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_ProfileLevel, profile)) != noErr ||
        (prop_st = set_prop_i64(enc->session, kVTCompressionPropertyKey_AverageBitRate, (int64_t)bitrate_kbps * 1000LL)) != noErr ||
        (prop_st = set_prop_f64(enc->session, kVTCompressionPropertyKey_ExpectedFrameRate, (double)fps)) != noErr ||
        (prop_st = set_prop_i64(enc->session, kVTCompressionPropertyKey_MaxKeyFrameInterval, 1LL << 30)) != noErr) {
        if (status_out) *status_out = (int32_t)prop_st;
        write_err_fmt(err_buf, err_cap, "vt-enc: VTSessionSetProperty failed (%d)", (int)prop_st);
        VTCompressionSessionInvalidate(enc->session);
        CFRelease(enc->session);
        CFRelease(enc->force_key_props);
        pthread_cond_destroy(&enc->cv);
        pthread_mutex_destroy(&enc->mu);
        free(enc);
        return PLANCK_VT_ENC_ERR_VT;
    }

    // Best-effort low-latency hints; track whether zero-frame-delay was applied
    // so fallback sessions synchronously flush each submitted frame instead of stalling.
    (void)VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kCFBooleanTrue);
    enc->used_ll = used_ll;
    enc->zero_delay = (set_prop_i64(enc->session, kVTCompressionPropertyKey_MaxFrameDelayCount, 0) == noErr);

    if (hdr10 != 0) {
        (void)VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_ITU_R_2020);
        (void)VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_TransferFunction, kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ);
        (void)VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_YCbCrMatrix, kCVImageBufferYCbCrMatrix_ITU_R_2020);
    }

    st = VTCompressionSessionPrepareToEncodeFrames(enc->session);
    if (st != noErr) {
        if (status_out) *status_out = (int32_t)st;
        write_err_fmt(err_buf, err_cap, "vt-enc: VTCompressionSessionPrepareToEncodeFrames failed (%d)", (int)st);
        VTCompressionSessionInvalidate(enc->session);
        CFRelease(enc->session);
        CFRelease(enc->force_key_props);
        pthread_cond_destroy(&enc->cv);
        pthread_mutex_destroy(&enc->mu);
        free(enc);
        return PLANCK_VT_ENC_ERR_VT;
    }

    if (got_low_latency_out) *got_low_latency_out = used_ll ? 1u : 0u;
    *handle_out = (uint64_t)(uintptr_t)enc;
    return PLANCK_VT_ENC_OK;
}

int32_t planck_vt_enc_set_bitrate(
    uint64_t handle,
    uint32_t bitrate_kbps,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (status_out) *status_out = 0;
    if (handle == 0) {
        write_err(err_buf, err_cap, "vt-enc: encoder is closed");
        return PLANCK_VT_ENC_ERR_CLOSED;
    }
    planck_vt_enc_t *enc = (planck_vt_enc_t *)(uintptr_t)handle;
    OSStatus st = set_prop_i64(enc->session, kVTCompressionPropertyKey_AverageBitRate, (int64_t)bitrate_kbps * 1000LL);
    if (st != noErr) {
        if (status_out) *status_out = (int32_t)st;
        write_err_fmt(err_buf, err_cap, "vt-enc: set bitrate failed (%d)", (int)st);
        return PLANCK_VT_ENC_ERR_VT;
    }
    return PLANCK_VT_ENC_OK;
}

int32_t planck_vt_enc_encode_surface(
    uint64_t handle,
    uint64_t surface_handle,
    uint32_t is_iosurface,
    int64_t pts,
    uint32_t force_key,
    uint32_t *keyframe_out,
    int64_t *done_ns_out,
    size_t *payload_len_out,
    size_t *ps_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (keyframe_out) *keyframe_out = 0;
    if (done_ns_out) *done_ns_out = 0;
    if (payload_len_out) *payload_len_out = 0;
    if (ps_len_out) *ps_len_out = 0;
    if (status_out) *status_out = 0;
    if (handle == 0) {
        write_err(err_buf, err_cap, "vt-enc: encoder is closed");
        return PLANCK_VT_ENC_ERR_CLOSED;
    }
    if (surface_handle == 0) {
        write_err(err_buf, err_cap, "vt-enc: null surface handle");
        return PLANCK_VT_ENC_ERR_INVALID_ARG;
    }

    planck_vt_enc_t *enc = (planck_vt_enc_t *)(uintptr_t)handle;
    CVPixelBufferRef pb = NULL;
    bool owned_pb = false;
    if (is_iosurface != 0) {
        CVReturn cvr = CVPixelBufferCreateWithIOSurface(
            kCFAllocatorDefault,
            (IOSurfaceRef)(uintptr_t)surface_handle,
            NULL,
            &pb
        );
        if (cvr != kCVReturnSuccess || pb == NULL) {
            if (status_out) *status_out = (int32_t)cvr;
            write_err_fmt(err_buf, err_cap, "vt-enc: CVPixelBufferCreateWithIOSurface failed (%d)", (int)cvr);
            return PLANCK_VT_ENC_ERR_VT;
        }
        owned_pb = true;
    } else {
        pb = (CVPixelBufferRef)(uintptr_t)surface_handle;
    }

    if (CVPixelBufferGetWidth(pb) != enc->width || CVPixelBufferGetHeight(pb) != enc->height) {
        write_err_fmt(err_buf, err_cap, "vt-enc: CVPixelBuffer %zux%zu does not match encoder %ux%u",
                      CVPixelBufferGetWidth(pb), CVPixelBufferGetHeight(pb), enc->width, enc->height);
        if (owned_pb) CFRelease(pb);
        return PLANCK_VT_ENC_ERR_INVALID_ARG;
    }

    pthread_mutex_lock(&enc->mu);
    enc->ready = false;
    pthread_mutex_unlock(&enc->mu);

    CMTime cm_pts = CMTimeMake(pts, (int32_t)enc->fps);
    VTEncodeInfoFlags flags = 0;
    CFDictionaryRef props = force_key != 0 ? enc->force_key_props : NULL;
    OSStatus st = VTCompressionSessionEncodeFrame(
        enc->session, pb, cm_pts, kCMTimeInvalid, props, NULL, &flags
    );
    if (owned_pb) {
        CFRelease(pb);
    }
    if (st != noErr) {
        if (status_out) *status_out = (int32_t)st;
        write_err_fmt(err_buf, err_cap, "vt-enc: VTCompressionSessionEncodeFrame failed (%d)", (int)st);
        return PLANCK_VT_ENC_ERR_VT;
    }

    // If neither low-latency rate control nor zero-frame-delay was applied,
    // explicitly flush this frame so VideoToolbox cannot buffer it indefinitely.
    if (!enc->used_ll && !enc->zero_delay) {
        OSStatus flush_st = VTCompressionSessionCompleteFrames(enc->session, cm_pts);
        if (flush_st != noErr) {
            if (status_out) *status_out = (int32_t)flush_st;
            write_err_fmt(err_buf, err_cap, "vt-enc: VTCompressionSessionCompleteFrames failed (%d)", (int)flush_st);
            return PLANCK_VT_ENC_ERR_VT;
        }
    }

    bool timed_out = false;
    pthread_mutex_lock(&enc->mu);
    if (!enc->ready) {
        struct timespec wait_rel = { 2, 0 };
        while (!enc->ready) {
            int wrc = pthread_cond_timedwait_relative_np(&enc->cv, &enc->mu, &wait_rel);
            if (wrc == ETIMEDOUT) {
                timed_out = true;
                break;
            }
        }
    }
    pthread_mutex_unlock(&enc->mu);

    if (timed_out) {
        (void)VTCompressionSessionCompleteFrames(enc->session, cm_pts);
        pthread_mutex_lock(&enc->mu);
        if (!enc->ready) {
            struct timespec flush_rel = { 0, 500000000L };
            while (!enc->ready) {
                int wrc = pthread_cond_timedwait_relative_np(&enc->cv, &enc->mu, &flush_rel);
                if (wrc == ETIMEDOUT) {
                    break;
                }
            }
        }
        bool still_unready = !enc->ready;
        pthread_mutex_unlock(&enc->mu);
        if (still_unready) {
            write_err(err_buf, err_cap, "vt-enc: timed out waiting for encoded frame");
            return PLANCK_VT_ENC_ERR_VT;
        }
    }

    pthread_mutex_lock(&enc->mu);
    OSStatus cb_st = enc->cb_status;
    bool key = enc->cb_keyframe;
    int64_t done_ns = enc->cb_done_ns;
    size_t plen = enc->payload_len;
    size_t pslen = enc->ps_len;
    pthread_mutex_unlock(&enc->mu);

    if (cb_st != noErr) {
        if (status_out) *status_out = (int32_t)cb_st;
        write_err_fmt(err_buf, err_cap, "vt-enc: encode callback status %d", (int)cb_st);
        return PLANCK_VT_ENC_ERR_VT;
    }
    if (plen == 0) {
        return PLANCK_VT_ENC_ERR_DROPPED;
    }

    if (keyframe_out) *keyframe_out = key ? 1u : 0u;
    if (done_ns_out) *done_ns_out = done_ns;
    if (payload_len_out) *payload_len_out = plen;
    if (ps_len_out) *ps_len_out = pslen;
    return PLANCK_VT_ENC_OK;
}

int32_t planck_vt_enc_copy_output(
    uint64_t handle,
    uint8_t *ps_dst,
    size_t ps_cap,
    uint8_t *payload_dst,
    size_t payload_cap
) {
    if (handle == 0) {
        return PLANCK_VT_ENC_ERR_CLOSED;
    }
    planck_vt_enc_t *enc = (planck_vt_enc_t *)(uintptr_t)handle;
    pthread_mutex_lock(&enc->mu);
    if (enc->ps_len > ps_cap || enc->payload_len > payload_cap) {
        pthread_mutex_unlock(&enc->mu);
        return PLANCK_VT_ENC_ERR_BUF_TOO_SMALL;
    }
    if (enc->ps_len > 0 && ps_dst) {
        memcpy(ps_dst, enc->ps_buf, enc->ps_len);
    }
    if (enc->payload_len > 0 && payload_dst) {
        memcpy(payload_dst, enc->payload_buf, enc->payload_len);
    }
    pthread_mutex_unlock(&enc->mu);
    return PLANCK_VT_ENC_OK;
}

void planck_vt_enc_close(uint64_t handle) {
    if (handle == 0) return;
    planck_vt_enc_t *enc = (planck_vt_enc_t *)(uintptr_t)handle;
    if (enc->session) {
        VTCompressionSessionInvalidate(enc->session);
        CFRelease(enc->session);
        enc->session = NULL;
    }
    if (enc->force_key_props) {
        CFRelease(enc->force_key_props);
        enc->force_key_props = NULL;
    }
    free(enc->payload_buf);
    free(enc->ps_buf);
    pthread_cond_destroy(&enc->cv);
    pthread_mutex_destroy(&enc->mu);
    free(enc);
}

int32_t planck_vt_enc_pixel_buffer_create(
    uint32_t width,
    uint32_t height,
    uint32_t pixel_format,
    uint64_t *pb_out,
    uint64_t *iosurface_out,
    int32_t *status_out
) {
    if (pb_out) *pb_out = 0;
    if (iosurface_out) *iosurface_out = 0;
    if (status_out) *status_out = 0;
    if (!pb_out || width == 0 || height == 0) {
        return PLANCK_VT_ENC_ERR_INVALID_ARG;
    }
    CFMutableDictionaryRef empty = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    CFMutableDictionaryRef attrs = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    CFDictionarySetValue(attrs, kCVPixelBufferIOSurfacePropertiesKey, empty);
    CVPixelBufferRef pb = NULL;
    CVReturn r = CVPixelBufferCreate(
        kCFAllocatorDefault, (size_t)width, (size_t)height, (OSType)pixel_format, attrs, &pb
    );
    CFRelease(attrs);
    CFRelease(empty);
    if (r != kCVReturnSuccess || pb == NULL) {
        if (status_out) *status_out = (int32_t)r;
        return PLANCK_VT_ENC_ERR_VT;
    }
    *pb_out = (uint64_t)(uintptr_t)pb;
    if (iosurface_out) {
        *iosurface_out = (uint64_t)(uintptr_t)CVPixelBufferGetIOSurface(pb);
    }
    return PLANCK_VT_ENC_OK;
}

int32_t planck_vt_enc_pixel_buffer_fill(
    uint64_t pixel_buffer,
    const uint8_t *plane0,
    size_t plane0_len,
    uint32_t row_bytes0,
    const uint8_t *plane1,
    size_t plane1_len,
    uint32_t row_bytes1,
    int32_t *status_out
) {
    if (status_out) *status_out = 0;
    if (pixel_buffer == 0 || !plane0 || row_bytes0 == 0) {
        return PLANCK_VT_ENC_ERR_INVALID_ARG;
    }
    CVPixelBufferRef pb = (CVPixelBufferRef)(uintptr_t)pixel_buffer;
    CVReturn lr = CVPixelBufferLockBaseAddress(pb, 0);
    if (lr != kCVReturnSuccess) {
        if (status_out) *status_out = (int32_t)lr;
        return PLANCK_VT_ENC_ERR_VT;
    }

    size_t nplanes = CVPixelBufferGetPlaneCount(pb);
    const uint8_t *srcs[2] = { plane0, plane1 };
    size_t slens[2] = { plane0_len, plane1_len };
    uint32_t rbs[2] = { row_bytes0, row_bytes1 };

    if (nplanes == 0) {
        uint8_t *dst = (uint8_t *)CVPixelBufferGetBaseAddress(pb);
        size_t stride = CVPixelBufferGetBytesPerRow(pb);
        size_t rows = CVPixelBufferGetHeight(pb);
        if (dst) {
            size_t copy_w = rbs[0] < stride ? (size_t)rbs[0] : stride;
            for (size_t y = 0; y < rows && (y + 1u) * rbs[0] <= slens[0]; y++) {
                memcpy(dst + y * stride, srcs[0] + y * rbs[0], copy_w);
            }
        }
    } else {
        size_t lim = nplanes < 2u ? nplanes : 2u;
        for (size_t i = 0; i < lim; i++) {
            if (!srcs[i] || rbs[i] == 0) continue;
            uint8_t *dst = (uint8_t *)CVPixelBufferGetBaseAddressOfPlane(pb, i);
            size_t stride = CVPixelBufferGetBytesPerRowOfPlane(pb, i);
            size_t rows = CVPixelBufferGetHeightOfPlane(pb, i);
            if (!dst) continue;
            size_t copy_w = rbs[i] < stride ? (size_t)rbs[i] : stride;
            for (size_t y = 0; y < rows && (y + 1u) * rbs[i] <= slens[i]; y++) {
                memcpy(dst + y * stride, srcs[i] + y * rbs[i], copy_w);
            }
        }
    }

    CVPixelBufferUnlockBaseAddress(pb, 0);
    return PLANCK_VT_ENC_OK;
}

void planck_vt_enc_pixel_buffer_release(uint64_t pixel_buffer) {
    if (pixel_buffer != 0) {
        CFRelease((CFTypeRef)(uintptr_t)pixel_buffer);
    }
}
