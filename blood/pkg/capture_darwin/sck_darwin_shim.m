// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Native macOS ScreenCaptureKit ARC shim for `planck.capture_darwin`.
// Supports display enumeration, BGRA / 10-bit l10r HDR / NV12 / P010 streams,
// cursor visibility, dynamic reconfiguration, optional SCK audio tap capture,
// and zero-copy CVPixelBufferRef / IOSurfaceRef handoff.

#import <CoreFoundation/CoreFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <dispatch/dispatch.h>
#import <errno.h>
#import <mach/mach_time.h>
#import <pthread.h>
#import <stdbool.h>
#import <stddef.h>
#import <stdint.h>
#import <stdio.h>
#import <stdlib.h>
#import <string.h>
#import <time.h>

#if !__has_feature(objc_arc)
#error "sck_darwin_shim.m must be compiled with -fobjc-arc"
#endif

enum {
    PLANCK_SCK_OK = 0,
    PLANCK_SCK_ERR_INVALID_ARG = -1,
    PLANCK_SCK_ERR_NO_DISPLAY = -2,
    PLANCK_SCK_ERR_PERMISSION = -3,
    PLANCK_SCK_ERR_TIMEOUT = -4,
    PLANCK_SCK_ERR_ACCESS_LOST = -5,
    PLANCK_SCK_ERR_CLOSED = -6,
    PLANCK_SCK_ERR_BUF_TOO_SMALL = -7,
    PLANCK_SCK_ERR_BACKEND = -8,
    PLANCK_SCK_ERR_NO_AUDIO = -9,
};

enum {
    FLAG_SHOWS_CURSOR = 1u,
    FLAG_HDR = 2u,
    FLAG_CAPTURES_AUDIO = 4u,
    FLAG_EXCLUDES_CURRENT_AUDIO = 8u,
};

enum {
    DISPLAY_RECORD_BYTES = 28u,
    DISPLAY_FLAG_PRIMARY = 1u,
    DISPLAY_FLAG_HDR = 2u,
    VIDEO_RING_CAP = 2u,
    AUDIO_RING_CAP = 8u,
    AUDIO_MAX_SAMPLES = 4096u,
};

static mach_timebase_info_data_t g_tb = {0, 0};
static dispatch_once_t g_tb_once;

static int64_t sck_ticks_to_ns(uint64_t ticks) {
    dispatch_once(&g_tb_once, ^{
        mach_timebase_info(&g_tb);
        if (g_tb.denom == 0) {
            g_tb.numer = 1;
            g_tb.denom = 1;
        }
    });
    uint64_t n = (uint64_t)g_tb.numer;
    uint64_t d = (uint64_t)g_tb.denom;
    if (n == d) {
        return (int64_t)ticks;
    }
    return (int64_t)((ticks / d) * n + ((ticks % d) * n) / d);
}

static int64_t sck_now_ns(void) {
    return sck_ticks_to_ns(mach_absolute_time());
}

static void write_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0) {
        return;
    }
    if (!msg) {
        buf[0] = 0;
        return;
    }
    size_t n = strlen(msg);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(buf, msg, n);
    buf[n] = 0;
}

static void write_ns_err(uint8_t *buf, size_t cap, const char *prefix, NSError *err) {
    if (!buf || cap == 0) {
        return;
    }
    const char *desc = err ? [[err localizedDescription] UTF8String] : "unknown error";
    snprintf((char *)buf, cap, "%s: %s", prefix, desc ? desc : "unknown error");
}

static void put_u32_le(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xffu);
    dst[1] = (uint8_t)((v >> 8u) & 0xffu);
    dst[2] = (uint8_t)((v >> 16u) & 0xffu);
    dst[3] = (uint8_t)((v >> 24u) & 0xffu);
}

typedef struct {
    CVPixelBufferRef pixel_buffer;
    uint64_t io_surface;
    uint32_t width;
    uint32_t height;
    uint32_t pixel_format;
    int64_t display_time_ns;
    int64_t delivered_ns;
} planck_sck_video_slot_t;

typedef struct {
    float pcm[AUDIO_MAX_SAMPLES];
    uint32_t frames;
    uint32_t sample_rate;
    uint32_t channels;
    int64_t pts_ns;
} planck_sck_audio_slot_t;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    planck_sck_video_slot_t vring[VIDEO_RING_CAP];
    size_t vhead;
    size_t vcount;
    planck_sck_audio_slot_t aring[AUDIO_RING_CAP];
    size_t ahead;
    size_t acount;
    uint64_t stat_complete;
    uint64_t stat_idle;
    uint64_t stat_other;
    uint64_t stat_dropped;
    uint64_t stat_audio_packets;
    uint64_t stat_audio_dropped;
    bool access_lost;
    bool closed;
    char last_error[256];
} planck_sck_ring_t;

@interface PlanckSckSession : NSObject <SCStreamOutput, SCStreamDelegate>
@property(nonatomic, strong) SCStream *stream;
@property(nonatomic, strong) dispatch_queue_t videoQueue;
@property(nonatomic, strong) dispatch_queue_t audioQueue;
@property(nonatomic, assign) planck_sck_ring_t *ring;
@property(nonatomic, assign) uint32_t audioSampleRate;
@property(nonatomic, assign) uint32_t audioChannels;
@end

@implementation PlanckSckSession

- (void)stream:(SCStream *)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
                   ofType:(SCStreamOutputType)type {
    (void)stream;
    int64_t delivered = sck_now_ns();
    planck_sck_ring_t *r = self.ring;
    if (!r || !sampleBuffer) {
        return;
    }

    if (type == SCStreamOutputTypeScreen) {
        int64_t status = -1;
        int64_t display_ns = 0;
        CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
        if (attachments && CFArrayGetCount(attachments) > 0) {
            CFDictionaryRef dict = (CFDictionaryRef)CFArrayGetValueAtIndex(attachments, 0);
            if (dict) {
                CFNumberRef st_num = (CFNumberRef)CFDictionaryGetValue(dict, (__bridge const void *)SCStreamFrameInfoStatus);
                if (st_num && CFGetTypeID(st_num) == CFNumberGetTypeID()) {
                    CFNumberGetValue(st_num, kCFNumberSInt64Type, &status);
                }
                CFNumberRef dt_num = (CFNumberRef)CFDictionaryGetValue(dict, (__bridge const void *)SCStreamFrameInfoDisplayTime);
                if (dt_num && CFGetTypeID(dt_num) == CFNumberGetTypeID()) {
                    int64_t dt_ticks = 0;
                    if (CFNumberGetValue(dt_num, kCFNumberSInt64Type, &dt_ticks) && dt_ticks > 0) {
                        display_ns = sck_ticks_to_ns((uint64_t)dt_ticks);
                    }
                }
            }
        }

        pthread_mutex_lock(&r->mu);
        if (r->closed) {
            pthread_mutex_unlock(&r->mu);
            return;
        }
        if (status == (int64_t)SCFrameStatusComplete) {
            r->stat_complete += 1;
        } else if (status == (int64_t)SCFrameStatusIdle) {
            r->stat_idle += 1;
            pthread_mutex_unlock(&r->mu);
            return;
        } else {
            r->stat_other += 1;
            pthread_mutex_unlock(&r->mu);
            return;
        }

        CVImageBufferRef img = CMSampleBufferGetImageBuffer(sampleBuffer);
        if (!img) {
            pthread_mutex_unlock(&r->mu);
            return;
        }
        if (r->vcount >= VIDEO_RING_CAP) {
            r->stat_dropped += 1;
            pthread_mutex_unlock(&r->mu);
            return;
        }
        CFRetain(img);
        size_t idx = (r->vhead + r->vcount) % VIDEO_RING_CAP;
        r->vring[idx].pixel_buffer = img;
        r->vring[idx].io_surface = (uint64_t)(uintptr_t)CVPixelBufferGetIOSurface(img);
        r->vring[idx].width = (uint32_t)CVPixelBufferGetWidth(img);
        r->vring[idx].height = (uint32_t)CVPixelBufferGetHeight(img);
        r->vring[idx].pixel_format = (uint32_t)CVPixelBufferGetPixelFormatType(img);
        r->vring[idx].display_time_ns = display_ns;
        r->vring[idx].delivered_ns = delivered;
        r->vcount += 1;
        pthread_cond_signal(&r->cv);
        pthread_mutex_unlock(&r->mu);
        return;
    }

    if (type == SCStreamOutputTypeAudio) {
        CMBlockBufferRef blockBuf = NULL;
        union {
            AudioBufferList list;
            uint8_t bytes[sizeof(AudioBufferList) + sizeof(AudioBuffer)];
        } abl_storage;
        memset(&abl_storage, 0, sizeof(abl_storage));
        OSStatus st = CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(
            sampleBuffer,
            NULL,
            &abl_storage.list,
            sizeof(abl_storage),
            kCFAllocatorDefault,
            kCFAllocatorDefault,
            kCMSampleBufferFlag_AudioBufferList_Assure16ByteAlignment,
            &blockBuf
        );
        if (st != noErr) {
            if (blockBuf) CFRelease(blockBuf);
            return;
        }
        AudioBufferList *abl = &abl_storage.list;
        CMFormatDescriptionRef fmtDesc = CMSampleBufferGetFormatDescription(sampleBuffer);
        const AudioStreamBasicDescription *asbd = fmtDesc ? CMAudioFormatDescriptionGetStreamBasicDescription(fmtDesc) : NULL;
        uint32_t chans = asbd && asbd->mChannelsPerFrame > 0 ? asbd->mChannelsPerFrame : self.audioChannels;
        uint32_t rate = asbd && asbd->mSampleRate > 0 ? (uint32_t)asbd->mSampleRate : self.audioSampleRate;
        CMTime pts = CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
        int64_t pts_ns = (pts.timescale > 0 && (pts.flags & kCMTimeFlags_Valid))
            ? (int64_t)((pts.value * 1000000000LL) / pts.timescale)
            : delivered;

        pthread_mutex_lock(&r->mu);
        if (r->closed) {
            pthread_mutex_unlock(&r->mu);
            if (blockBuf) CFRelease(blockBuf);
            return;
        }
        if (r->acount >= AUDIO_RING_CAP) {
            r->stat_audio_dropped += 1;
            pthread_mutex_unlock(&r->mu);
            if (blockBuf) CFRelease(blockBuf);
            return;
        }
        size_t idx = (r->ahead + r->acount) % AUDIO_RING_CAP;
        planck_sck_audio_slot_t *slot = &r->aring[idx];
        slot->sample_rate = rate;
        slot->channels = chans;
        slot->pts_ns = pts_ns;
        slot->frames = 0;

        if (abl->mNumberBuffers == 1 && abl->mBuffers[0].mData && chans > 0) {
            size_t total_floats = abl->mBuffers[0].mDataByteSize / sizeof(float);
            if (total_floats > AUDIO_MAX_SAMPLES) {
                total_floats = AUDIO_MAX_SAMPLES;
            }
            uint32_t nframes = (uint32_t)(total_floats / chans);
            memcpy(slot->pcm, abl->mBuffers[0].mData, (size_t)nframes * chans * sizeof(float));
            slot->frames = nframes;
        } else if (abl->mNumberBuffers >= 2 && abl->mBuffers[0].mData && abl->mBuffers[1].mData) {
            // Non-interleaved stereo planar float32 (ScreenCaptureKit default).
            size_t f0 = abl->mBuffers[0].mDataByteSize / sizeof(float);
            size_t f1 = abl->mBuffers[1].mDataByteSize / sizeof(float);
            size_t nframes = f0 < f1 ? f0 : f1;
            if (nframes * 2u > AUDIO_MAX_SAMPLES) {
                nframes = AUDIO_MAX_SAMPLES / 2u;
            }
            const float *left = (const float *)abl->mBuffers[0].mData;
            const float *right = (const float *)abl->mBuffers[1].mData;
            for (size_t i = 0; i < nframes; i++) {
                slot->pcm[i * 2u] = left[i];
                slot->pcm[i * 2u + 1u] = right[i];
            }
            slot->channels = 2u;
            slot->frames = (uint32_t)nframes;
        }
        if (slot->frames > 0) {
            r->acount += 1;
            r->stat_audio_packets += 1;
        }
        pthread_mutex_unlock(&r->mu);
        if (blockBuf) {
            CFRelease(blockBuf);
        }
    }
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream;
    planck_sck_ring_t *r = self.ring;
    if (!r) {
        return;
    }
    pthread_mutex_lock(&r->mu);
    r->access_lost = true;
    const char *desc = error ? [[error localizedDescription] UTF8String] : "stream stopped";
    snprintf(r->last_error, sizeof(r->last_error), "sck: %s", desc ? desc : "stream stopped");
    pthread_cond_broadcast(&r->cv);
    pthread_mutex_unlock(&r->mu);
}

@end

static SCShareableContent *fetch_shareable_content(uint8_t *err_buf, size_t err_cap, int32_t *rc_out) {
    __block SCShareableContent *content = nil;
    __block NSError *scErr = nil;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent * _Nullable c, NSError * _Nullable e) {
        content = c;
        scErr = e;
        dispatch_semaphore_signal(sem);
    }];
    dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5 * NSEC_PER_SEC));
    if (dispatch_semaphore_wait(sem, deadline) != 0) {
        write_err(err_buf, err_cap, "sck: shareable content timed out");
        *rc_out = PLANCK_SCK_ERR_TIMEOUT;
        return nil;
    }
    if (scErr != nil || content == nil) {
        write_ns_err(err_buf, err_cap, "sck: shareable content", scErr);
        *rc_out = CGPreflightScreenCaptureAccess() ? PLANCK_SCK_ERR_BACKEND : PLANCK_SCK_ERR_PERMISSION;
        return nil;
    }
    *rc_out = PLANCK_SCK_OK;
    return content;
}

static SCStreamConfiguration *build_stream_config(
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    uint32_t pixel_format,
    uint32_t queue_depth,
    uint32_t flags,
    uint32_t audio_sample_rate,
    uint32_t audio_channels
) {
    SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
    cfg.width = (size_t)width;
    cfg.height = (size_t)height;
    cfg.minimumFrameInterval = CMTimeMake(1, (int32_t)fps);
    cfg.pixelFormat = (OSType)pixel_format;
    cfg.queueDepth = (NSInteger)queue_depth;
    cfg.showsCursor = (flags & FLAG_SHOWS_CURSOR) != 0 ? YES : NO;

    if ((flags & FLAG_HDR) != 0) {
        cfg.colorSpaceName = kCGColorSpaceITUR_2100_PQ;
        if (@available(macOS 15.0, *)) {
            cfg.captureDynamicRange = SCCaptureDynamicRangeHDRLocalDisplay;
        }
    }
    if ((flags & FLAG_CAPTURES_AUDIO) != 0) {
        cfg.capturesAudio = YES;
        cfg.excludesCurrentProcessAudio = (flags & FLAG_EXCLUDES_CURRENT_AUDIO) != 0 ? YES : NO;
        cfg.sampleRate = (NSInteger)audio_sample_rate;
        cfg.channelCount = (NSInteger)audio_channels;
    }
    return cfg;
}

int32_t planck_sck_is_darwin(void) {
    return 1;
}

int32_t planck_sck_allowed(void) {
    return CGPreflightScreenCaptureAccess() ? 1 : 0;
}

int32_t planck_sck_main_display_id(uint32_t *id_out) {
    if (!id_out) {
        return PLANCK_SCK_ERR_INVALID_ARG;
    }
    *id_out = (uint32_t)CGMainDisplayID();
    return PLANCK_SCK_OK;
}

int32_t planck_sck_list_displays(
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (out_len) *out_len = 0;
    if (!out_buf || !out_len) {
        write_err(err_buf, err_cap, "sck: invalid display output buffer");
        return PLANCK_SCK_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        int32_t rc = PLANCK_SCK_OK;
        SCShareableContent *content = fetch_shareable_content(err_buf, err_cap, &rc);
        if (!content) {
            return rc;
        }
        CGDirectDisplayID main_id = CGMainDisplayID();
        NSArray<SCDisplay *> *displays = content.displays;
        size_t need = (size_t)displays.count * DISPLAY_RECORD_BYTES;
        if (need > out_cap) {
            write_err(err_buf, err_cap, "sck: display output buffer too small");
            return PLANCK_SCK_ERR_BUF_TOO_SMALL;
        }
        size_t pos = 0;
        for (SCDisplay *d in displays) {
            CGDirectDisplayID did = d.displayID;
            CGRect bounds = CGDisplayBounds(did);
            uint32_t px_w = (uint32_t)d.width;
            uint32_t px_h = (uint32_t)d.height;
            double refresh = 60.0;
            CGDisplayModeRef mode = CGDisplayCopyDisplayMode(did);
            if (mode) {
                px_w = (uint32_t)CGDisplayModeGetPixelWidth(mode);
                px_h = (uint32_t)CGDisplayModeGetPixelHeight(mode);
                double r = CGDisplayModeGetRefreshRate(mode);
                if (r > 0.0) {
                    refresh = r;
                }
                CGDisplayModeRelease(mode);
            }
            uint32_t flags = (did == main_id) ? DISPLAY_FLAG_PRIMARY : 0u;
            uint32_t refresh_mhz = (uint32_t)(refresh * 1000.0 + 0.5);
            put_u32_le(out_buf + pos + 0, (uint32_t)did);
            put_u32_le(out_buf + pos + 4, (uint32_t)(int32_t)bounds.origin.x);
            put_u32_le(out_buf + pos + 8, (uint32_t)(int32_t)bounds.origin.y);
            put_u32_le(out_buf + pos + 12, px_w);
            put_u32_le(out_buf + pos + 16, px_h);
            put_u32_le(out_buf + pos + 20, refresh_mhz);
            put_u32_le(out_buf + pos + 24, flags);
            pos += DISPLAY_RECORD_BYTES;
        }
        *out_len = pos;
    }
    return PLANCK_SCK_OK;
}

int32_t planck_sck_open(
    uint32_t display_id,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    uint32_t pixel_format,
    uint32_t queue_depth,
    uint32_t flags,
    uint32_t audio_sample_rate,
    uint32_t audio_channels,
    uint64_t *handle_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (!handle_out || width == 0 || height == 0 || fps == 0) {
        write_err(err_buf, err_cap, "sck: invalid stream configuration");
        return PLANCK_SCK_ERR_INVALID_ARG;
    }
    *handle_out = 0;

    @autoreleasepool {
        int32_t rc = PLANCK_SCK_OK;
        SCShareableContent *content = fetch_shareable_content(err_buf, err_cap, &rc);
        if (!content) {
            return rc;
        }
        CGDirectDisplayID want = display_id != 0 ? (CGDirectDisplayID)display_id : CGMainDisplayID();
        SCDisplay *target = nil;
        for (SCDisplay *d in content.displays) {
            if (d.displayID == want) {
                target = d;
                break;
            }
        }
        if (target == nil) {
            write_err(err_buf, err_cap, "sck: display not in shareable content");
            return PLANCK_SCK_ERR_NO_DISPLAY;
        }

        SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:target excludingWindows:@[]];
        SCStreamConfiguration *cfg = build_stream_config(
            width, height, fps, pixel_format, queue_depth, flags, audio_sample_rate, audio_channels
        );

        planck_sck_ring_t *ring = (planck_sck_ring_t *)calloc(1, sizeof(planck_sck_ring_t));
        if (!ring) {
            write_err(err_buf, err_cap, "sck: out of memory");
            return PLANCK_SCK_ERR_BACKEND;
        }
        pthread_mutex_init(&ring->mu, NULL);
        pthread_cond_init(&ring->cv, NULL);

        PlanckSckSession *session = [[PlanckSckSession alloc] init];
        session.ring = ring;
        session.audioSampleRate = audio_sample_rate;
        session.audioChannels = audio_channels;
        session.videoQueue = dispatch_queue_create("gg.planck.sck.video", DISPATCH_QUEUE_SERIAL);
        session.stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:session];

        NSError *addErr = nil;
        if (![session.stream addStreamOutput:session
                                        type:SCStreamOutputTypeScreen
                          sampleHandlerQueue:session.videoQueue
                                       error:&addErr]) {
            write_ns_err(err_buf, err_cap, "sck: addStreamOutput(screen)", addErr);
            session.ring = NULL;
            pthread_cond_destroy(&ring->cv);
            pthread_mutex_destroy(&ring->mu);
            free(ring);
            return PLANCK_SCK_ERR_BACKEND;
        }
        if ((flags & FLAG_CAPTURES_AUDIO) != 0) {
            session.audioQueue = dispatch_queue_create("gg.planck.sck.audio", DISPATCH_QUEUE_SERIAL);
            NSError *audioErr = nil;
            if (![session.stream addStreamOutput:session
                                            type:SCStreamOutputTypeAudio
                              sampleHandlerQueue:session.audioQueue
                                           error:&audioErr]) {
                write_ns_err(err_buf, err_cap, "sck: addStreamOutput(audio)", audioErr);
                session.ring = NULL;
                pthread_cond_destroy(&ring->cv);
                pthread_mutex_destroy(&ring->mu);
                free(ring);
                return PLANCK_SCK_ERR_BACKEND;
            }
        }

        __block NSError *startErr = nil;
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        [session.stream startCaptureWithCompletionHandler:^(NSError * _Nullable e) {
            startErr = e;
            dispatch_semaphore_signal(sem);
        }];
        dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5 * NSEC_PER_SEC));
        if (dispatch_semaphore_wait(sem, deadline) != 0) {
            write_err(err_buf, err_cap, "sck: startCapture timed out");
            session.ring = NULL;
            pthread_cond_destroy(&ring->cv);
            pthread_mutex_destroy(&ring->mu);
            free(ring);
            return PLANCK_SCK_ERR_TIMEOUT;
        }
        if (startErr != nil) {
            write_ns_err(err_buf, err_cap, "sck: startCapture", startErr);
            session.ring = NULL;
            pthread_cond_destroy(&ring->cv);
            pthread_mutex_destroy(&ring->mu);
            free(ring);
            return PLANCK_SCK_ERR_BACKEND;
        }

        void *retained = (__bridge_retained void *)session;
        *handle_out = (uint64_t)(uintptr_t)retained;
    }
    return PLANCK_SCK_OK;
}

int32_t planck_sck_reconfigure(
    uint64_t handle,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    uint32_t pixel_format,
    uint32_t queue_depth,
    uint32_t flags,
    uint32_t audio_sample_rate,
    uint32_t audio_channels,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0) {
        write_err(err_buf, err_cap, "sck: stream is closed");
        return PLANCK_SCK_ERR_CLOSED;
    }
    @autoreleasepool {
        PlanckSckSession *session = (__bridge PlanckSckSession *)(void *)(uintptr_t)handle;
        SCStreamConfiguration *cfg = build_stream_config(
            width, height, fps, pixel_format, queue_depth, flags, audio_sample_rate, audio_channels
        );
        __block NSError *updErr = nil;
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        [session.stream updateConfiguration:cfg completionHandler:^(NSError * _Nullable e) {
            updErr = e;
            dispatch_semaphore_signal(sem);
        }];
        dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5 * NSEC_PER_SEC));
        if (dispatch_semaphore_wait(sem, deadline) != 0) {
            write_err(err_buf, err_cap, "sck: updateConfiguration timed out");
            return PLANCK_SCK_ERR_TIMEOUT;
        }
        if (updErr != nil) {
            write_ns_err(err_buf, err_cap, "sck: updateConfiguration", updErr);
            return PLANCK_SCK_ERR_BACKEND;
        }
    }
    return PLANCK_SCK_OK;
}

int32_t planck_sck_next_sample(
    uint64_t handle,
    uint32_t timeout_ms,
    uint64_t *pixel_buffer_out,
    uint64_t *io_surface_out,
    uint32_t *width_out,
    uint32_t *height_out,
    uint32_t *pixel_format_out,
    int64_t *display_time_ns_out,
    int64_t *delivered_ns_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (pixel_buffer_out) *pixel_buffer_out = 0;
    if (io_surface_out) *io_surface_out = 0;
    if (handle == 0) {
        write_err(err_buf, err_cap, "sck: stream is closed");
        return PLANCK_SCK_ERR_CLOSED;
    }
    PlanckSckSession *session = (__bridge PlanckSckSession *)(void *)(uintptr_t)handle;
    planck_sck_ring_t *r = session.ring;

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)(timeout_ms / 1000u);
    ts.tv_nsec += (long)((timeout_ms % 1000u) * 1000000u);
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&r->mu);
    while (r->vcount == 0 && !r->closed && !r->access_lost) {
        int wrc = pthread_cond_timedwait(&r->cv, &r->mu, &ts);
        if (wrc == ETIMEDOUT) {
            break;
        }
    }
    if (r->closed) {
        pthread_mutex_unlock(&r->mu);
        return PLANCK_SCK_ERR_CLOSED;
    }
    if (r->vcount == 0) {
        int32_t rc = r->access_lost ? PLANCK_SCK_ERR_ACCESS_LOST : PLANCK_SCK_ERR_TIMEOUT;
        if (r->access_lost) {
            write_err(err_buf, err_cap, r->last_error[0] ? r->last_error : "sck: access lost");
        }
        pthread_mutex_unlock(&r->mu);
        return rc;
    }

    planck_sck_video_slot_t slot = r->vring[r->vhead];
    r->vhead = (r->vhead + 1u) % VIDEO_RING_CAP;
    r->vcount -= 1;
    pthread_mutex_unlock(&r->mu);

    if (pixel_buffer_out) *pixel_buffer_out = (uint64_t)(uintptr_t)slot.pixel_buffer;
    if (io_surface_out) *io_surface_out = slot.io_surface;
    if (width_out) *width_out = slot.width;
    if (height_out) *height_out = slot.height;
    if (pixel_format_out) *pixel_format_out = slot.pixel_format;
    if (display_time_ns_out) *display_time_ns_out = slot.display_time_ns;
    if (delivered_ns_out) *delivered_ns_out = slot.delivered_ns;
    return PLANCK_SCK_OK;
}

int32_t planck_sck_poll_audio(
    uint64_t handle,
    float *pcm_out,
    size_t pcm_cap,
    uint32_t *frames_out,
    uint32_t *sample_rate_out,
    uint32_t *channels_out,
    int64_t *pts_ns_out
) {
    if (frames_out) *frames_out = 0;
    if (handle == 0 || !pcm_out || pcm_cap == 0) {
        return PLANCK_SCK_ERR_INVALID_ARG;
    }
    PlanckSckSession *session = (__bridge PlanckSckSession *)(void *)(uintptr_t)handle;
    planck_sck_ring_t *r = session.ring;

    pthread_mutex_lock(&r->mu);
    if (r->acount == 0) {
        pthread_mutex_unlock(&r->mu);
        return PLANCK_SCK_ERR_NO_AUDIO;
    }
    planck_sck_audio_slot_t slot = r->aring[r->ahead];
    r->ahead = (r->ahead + 1u) % AUDIO_RING_CAP;
    r->acount -= 1;
    pthread_mutex_unlock(&r->mu);

    size_t need = (size_t)slot.frames * (size_t)slot.channels;
    if (need > pcm_cap) {
        slot.frames = (uint32_t)(pcm_cap / (slot.channels > 0 ? slot.channels : 1u));
        need = (size_t)slot.frames * (size_t)slot.channels;
    }
    memcpy(pcm_out, slot.pcm, need * sizeof(float));
    if (frames_out) *frames_out = slot.frames;
    if (sample_rate_out) *sample_rate_out = slot.sample_rate;
    if (channels_out) *channels_out = slot.channels;
    if (pts_ns_out) *pts_ns_out = slot.pts_ns;
    return PLANCK_SCK_OK;
}

void planck_sck_release_pixel_buffer(uint64_t pixel_buffer) {
    if (pixel_buffer != 0) {
        CFRelease((CFTypeRef)(uintptr_t)pixel_buffer);
    }
}

int32_t planck_sck_stats(uint64_t handle, uint64_t *out_counts, size_t out_len) {
    if (handle == 0 || !out_counts || out_len < 6u) {
        return PLANCK_SCK_ERR_INVALID_ARG;
    }
    PlanckSckSession *session = (__bridge PlanckSckSession *)(void *)(uintptr_t)handle;
    planck_sck_ring_t *r = session.ring;
    pthread_mutex_lock(&r->mu);
    out_counts[0] = r->stat_complete;
    out_counts[1] = r->stat_idle;
    out_counts[2] = r->stat_other;
    out_counts[3] = r->stat_dropped;
    out_counts[4] = r->stat_audio_packets;
    out_counts[5] = r->stat_audio_dropped;
    pthread_mutex_unlock(&r->mu);
    return PLANCK_SCK_OK;
}

void planck_sck_close(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    @autoreleasepool {
        PlanckSckSession *session = (__bridge_transfer PlanckSckSession *)(void *)(uintptr_t)handle;
        planck_sck_ring_t *r = session.ring;

        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        [session.stream stopCaptureWithCompletionHandler:^(NSError * _Nullable e) {
            (void)e;
            dispatch_semaphore_signal(sem);
        }];
        dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2 * NSEC_PER_SEC));
        (void)dispatch_semaphore_wait(sem, deadline);

        if (r) {
            pthread_mutex_lock(&r->mu);
            r->closed = true;
            for (size_t i = 0; i < r->vcount; i++) {
                size_t idx = (r->vhead + i) % VIDEO_RING_CAP;
                if (r->vring[idx].pixel_buffer) {
                    CFRelease(r->vring[idx].pixel_buffer);
                    r->vring[idx].pixel_buffer = NULL;
                }
            }
            r->vcount = 0;
            pthread_cond_broadcast(&r->cv);
            pthread_mutex_unlock(&r->mu);

            // Drain serial GCD callback queues before freeing ring storage.
            if (session.videoQueue) {
                dispatch_sync(session.videoQueue, ^{});
            }
            if (session.audioQueue) {
                dispatch_sync(session.audioQueue, ^{});
            }
            session.ring = NULL;
            pthread_cond_destroy(&r->cv);
            pthread_mutex_destroy(&r->mu);
            free(r);
        }
    }
}
