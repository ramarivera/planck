/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* macOS Objective-C ARC audio shim: CoreAudio HAL, sysctl running apps,
 * CoreAudio Process Tap (macOS 14.2+), ScreenCaptureKit audio fallback,
 * AudioQueue microphone capture, and AudioQueue output/virtual-mic sink. */

#import "darwin_io_shim.h"

#ifdef __APPLE__

#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreMedia/CoreMedia.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <mach/mach_time.h>
#import <pthread.h>
#include <stdatomic.h>
#import <stdio.h>
#import <stdlib.h>
#import <string.h>
#import <sys/sysctl.h>
#import <sys/time.h>
#import <unistd.h>

#if __has_include(<CoreAudio/AudioHardwareTapping.h>)
#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#define PLANCK_HAS_PROCESS_TAP_SDK 1
#else
#define PLANCK_HAS_PROCESS_TAP_SDK 0
#endif

static void set_err(uint8_t *err_ptr, size_t err_len, const char *msg) {
    if (!err_ptr || err_len == 0) return;
    if (!msg) {
        err_ptr[0] = 0;
        return;
    }
    size_t n = strlen(msg);
    if (n >= err_len) n = err_len - 1;
    memcpy(err_ptr, msg, n);
    err_ptr[n] = 0;
}

static int64_t now_mono_ns(void) {
    static mach_timebase_info_data_t tb = {0, 0};
    if (tb.denom == 0) {
        mach_timebase_info(&tb);
    }
    uint64_t t = mach_absolute_time();
    return (int64_t)((__uint128_t)t * tb.numer / tb.denom);
}

static int16_t float_to_i16(float x) {
    if (x >= 1.0f) return 32767;
    if (x <= -1.0f) return -32768;
    float scaled = x * 32767.0f;
    if (scaled >= 32767.0f) return 32767;
    if (scaled <= -32768.0f) return -32768;
    return (int16_t)scaled;
}

static void sanitize_append(NSMutableString *dst, NSString *s) {
    if (!s) return;
    NSString *clean = [[s stringByReplacingOccurrencesOfString:@"\t" withString:@" "]
        stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
    [dst appendString:clean];
}

static NSString *hal_copy_string(AudioObjectID obj, AudioObjectPropertySelector sel) {
    AudioObjectPropertyAddress addr = {
        .mSelector = sel,
        .mScope = kAudioObjectPropertyScopeGlobal,
        .mElement = kAudioObjectPropertyElementMain,
    };
    CFStringRef cf = NULL;
    UInt32 size = sizeof(cf);
    OSStatus st = AudioObjectGetPropertyData(obj, &addr, 0, NULL, &size, &cf);
    if (st != noErr || !cf) return nil;
    return (__bridge_transfer NSString *)cf;
}

static bool hal_has_streams(AudioObjectID dev, AudioObjectPropertyScope scope) {
    AudioObjectPropertyAddress addr = {
        .mSelector = kAudioDevicePropertyStreams,
        .mScope = scope,
        .mElement = kAudioObjectPropertyElementMain,
    };
    UInt32 size = 0;
    OSStatus st = AudioObjectGetPropertyDataSize(dev, &addr, 0, NULL, &size);
    return st == noErr && size > 0;
}

static AudioObjectID hal_default_device(AudioObjectPropertySelector sel) {
    AudioObjectPropertyAddress addr = {
        .mSelector = sel,
        .mScope = kAudioObjectPropertyScopeGlobal,
        .mElement = kAudioObjectPropertyElementMain,
    };
    AudioObjectID dev = kAudioObjectUnknown;
    UInt32 size = sizeof(dev);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, NULL, &size, &dev) != noErr) {
        return kAudioObjectUnknown;
    }
    return dev;
}

int32_t planck_darwin_audio_list_devices(
    uint32_t is_input, uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        AudioObjectPropertyAddress addr = {
            .mSelector = kAudioHardwarePropertyDevices,
            .mScope = kAudioObjectPropertyScopeGlobal,
            .mElement = kAudioObjectPropertyElementMain,
        };
        UInt32 size = 0;
        OSStatus st = AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, NULL, &size);
        if (st != noErr) {
            set_err(err_ptr, err_len, "AudioObjectGetPropertyDataSize(devices) failed");
            return PLANCK_DARWIN_ERR_BACKEND;
        }
        size_t count = size / sizeof(AudioObjectID);
        AudioObjectID *devs = (AudioObjectID *)calloc(count ? count : 1, sizeof(AudioObjectID));
        if (!devs) {
            set_err(err_ptr, err_len, "out of memory listing CoreAudio devices");
            return PLANCK_DARWIN_ERR_NOMEM;
        }
        st = AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, NULL, &size, devs);
        if (st != noErr) {
            free(devs);
            set_err(err_ptr, err_len, "AudioObjectGetPropertyData(devices) failed");
            return PLANCK_DARWIN_ERR_BACKEND;
        }
        AudioObjectPropertyScope scope = is_input
            ? kAudioDevicePropertyScopeInput
            : kAudioDevicePropertyScopeOutput;
        AudioObjectID def_dev = hal_default_device(is_input
            ? kAudioHardwarePropertyDefaultInputDevice
            : kAudioHardwarePropertyDefaultOutputDevice);

        NSMutableString *lines = [NSMutableString string];
        for (size_t i = 0; i < count; i++) {
            if (!hal_has_streams(devs[i], scope)) continue;
            NSString *uid = hal_copy_string(devs[i], kAudioDevicePropertyDeviceUID);
            if (!uid || uid.length == 0) continue;
            NSString *name = hal_copy_string(devs[i], kAudioObjectPropertyName);
            if (!name) name = uid;
            [lines appendString:(devs[i] == def_dev ? @"1\t" : @"0\t")];
            sanitize_append(lines, uid);
            [lines appendString:@"\t"];
            sanitize_append(lines, name);
            [lines appendString:@"\n"];
        }
        free(devs);

        NSData *utf8 = [lines dataUsingEncoding:NSUTF8StringEncoding];
        size_t n = utf8 ? utf8.length : 0;
        if (needed_out) *needed_out = n;
        if (out_ptr && out_len > 0 && n > 0) {
            size_t copy_n = n < out_len ? n : out_len;
            memcpy(out_ptr, utf8.bytes, copy_n);
        }
        return PLANCK_DARWIN_OK;
    }
}

int32_t planck_darwin_audio_running_apps(
    uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_UID, (int)getuid()};
        size_t size = 0;
        if (sysctl(mib, 4, NULL, &size, NULL, 0) != 0) {
            set_err(err_ptr, err_len, "sysctl(KERN_PROC_UID) size failed");
            return PLANCK_DARWIN_ERR_BACKEND;
        }
        size += size / 4 + sizeof(struct kinfo_proc) * 16;
        struct kinfo_proc *procs = (struct kinfo_proc *)malloc(size);
        if (!procs) {
            set_err(err_ptr, err_len, "out of memory listing running apps");
            return PLANCK_DARWIN_ERR_NOMEM;
        }
        if (sysctl(mib, 4, procs, &size, NULL, 0) != 0) {
            free(procs);
            set_err(err_ptr, err_len, "sysctl(KERN_PROC_UID) read failed");
            return PLANCK_DARWIN_ERR_BACKEND;
        }
        size_t count = size / sizeof(struct kinfo_proc);
        NSMutableString *lines = [NSMutableString string];
        for (size_t i = 0; i < count; i++) {
            pid_t pid = procs[i].kp_proc.p_pid;
            const char *comm = procs[i].kp_proc.p_comm;
            if (pid <= 0 || !comm[0]) continue;
            NSString *name = [NSString stringWithUTF8String:comm];
            if (!name) continue;
            [lines appendFormat:@"%d\t", (int)pid];
            sanitize_append(lines, name);
            [lines appendString:@"\n"];
        }
        free(procs);

        NSData *utf8 = [lines dataUsingEncoding:NSUTF8StringEncoding];
        size_t n = utf8 ? utf8.length : 0;
        if (needed_out) *needed_out = n;
        if (out_ptr && out_len > 0 && n > 0) {
            size_t copy_n = n < out_len ? n : out_len;
            memcpy(out_ptr, utf8.bytes, copy_n);
        }
        return PLANCK_DARWIN_OK;
    }
}

static bool hal_set_mute_element(AudioObjectID dev, UInt32 elem, UInt32 val) {
    AudioObjectPropertyAddress addr = {
        .mSelector = kAudioDevicePropertyMute,
        .mScope = kAudioDevicePropertyScopeOutput,
        .mElement = elem,
    };
    Boolean settable = false;
    if (AudioObjectIsPropertySettable(dev, &addr, &settable) != noErr || !settable) {
        return false;
    }
    return AudioObjectSetPropertyData(dev, &addr, 0, NULL, sizeof(val), &val) == noErr;
}

static bool hal_get_mute_element(AudioObjectID dev, UInt32 elem, UInt32 *val_out) {
    AudioObjectPropertyAddress addr = {
        .mSelector = kAudioDevicePropertyMute,
        .mScope = kAudioDevicePropertyScopeOutput,
        .mElement = elem,
    };
    UInt32 size = sizeof(UInt32);
    UInt32 val = 0;
    if (AudioObjectGetPropertyData(dev, &addr, 0, NULL, &size, &val) != noErr) {
        return false;
    }
    *val_out = val;
    return true;
}

int32_t planck_darwin_audio_mute_default_output(
    uint32_t *dev_id_out, uint32_t *ch_mask_out, uint32_t *prev_mask_out,
    uint8_t *err_ptr, size_t err_len) {
    AudioObjectID dev = hal_default_device(kAudioHardwarePropertyDefaultOutputDevice);
    if (dev == kAudioObjectUnknown) {
        set_err(err_ptr, err_len, "no default CoreAudio output device");
        return PLANCK_DARWIN_ERR_NOT_FOUND;
    }
    UInt32 prev = 0;
    if (hal_get_mute_element(dev, 0, &prev) && hal_set_mute_element(dev, 0, 1)) {
        if (dev_id_out) *dev_id_out = (uint32_t)dev;
        if (ch_mask_out) *ch_mask_out = (1u << 0);
        if (prev_mask_out) *prev_mask_out = prev ? (1u << 0) : 0u;
        return PLANCK_DARWIN_OK;
    }
    uint32_t ch_mask = 0;
    uint32_t prev_mask = 0;
    for (UInt32 ch = 1; ch <= 2; ch++) {
        UInt32 p = 0;
        if (hal_get_mute_element(dev, ch, &p) && hal_set_mute_element(dev, ch, 1)) {
            ch_mask |= (1u << ch);
            if (p) prev_mask |= (1u << ch);
        }
    }
    if (ch_mask == 0) {
        set_err(err_ptr, err_len, "default output device does not support mute");
        return PLANCK_DARWIN_ERR_BACKEND;
    }
    if (dev_id_out) *dev_id_out = (uint32_t)dev;
    if (ch_mask_out) *ch_mask_out = ch_mask;
    if (prev_mask_out) *prev_mask_out = prev_mask;
    return PLANCK_DARWIN_OK;
}

int32_t planck_darwin_audio_restore_output_mute(
    uint32_t dev_id, uint32_t ch_mask, uint32_t prev_mask,
    uint8_t *err_ptr, size_t err_len) {
    bool any_ok = false;
    for (UInt32 elem = 0; elem <= 2; elem++) {
        if ((ch_mask & (1u << elem)) != 0) {
            UInt32 v = (prev_mask & (1u << elem)) ? 1u : 0u;
            if (hal_set_mute_element((AudioObjectID)dev_id, elem, v)) {
                any_ok = true;
            }
        }
    }
    if (ch_mask != 0 && !any_ok) {
        set_err(err_ptr, err_len, "failed to restore CoreAudio output mute");
        return PLANCK_DARWIN_ERR_BACKEND;
    }
    return PLANCK_DARWIN_OK;
}

/* ---------- Shared Lock-Protected PCM Ring Buffer for Capturers ---------- */

#define PLANCK_CAP_RING_SAMPLES (48000 * 2) /* 1 second stereo / 2 seconds mono */

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int16_t buf[PLANCK_CAP_RING_SAMPLES];
    size_t head;
    size_t tail;
    size_t count;
    int64_t last_pts_ns;
    bool stopped;
} planck_pcm_queue_t;

static void pcm_queue_init(planck_pcm_queue_t *q) {
    memset(q, 0, sizeof(*q));
    pthread_mutex_init(&q->mu, NULL);
    pthread_cond_init(&q->cv, NULL);
}

static void pcm_queue_destroy(planck_pcm_queue_t *q) {
    pthread_cond_destroy(&q->cv);
    pthread_mutex_destroy(&q->mu);
}

static void pcm_queue_push(planck_pcm_queue_t *q, const int16_t *samples, size_t n, int64_t pts_ns) {
    pthread_mutex_lock(&q->mu);
    if (!q->stopped && n > 0) {
        if (n >= PLANCK_CAP_RING_SAMPLES) {
            samples += (n - PLANCK_CAP_RING_SAMPLES);
            n = PLANCK_CAP_RING_SAMPLES;
            q->head = 0;
            q->tail = 0;
            q->count = 0;
        }
        size_t free_space = PLANCK_CAP_RING_SAMPLES - q->count;
        if (n > free_space) {
            size_t drop = n - free_space;
            q->head = (q->head + drop) % PLANCK_CAP_RING_SAMPLES;
            q->count -= drop;
        }
        size_t first = PLANCK_CAP_RING_SAMPLES - q->tail;
        if (first > n) first = n;
        memcpy(q->buf + q->tail, samples, first * sizeof(int16_t));
        if (n > first) {
            memcpy(q->buf, samples + first, (n - first) * sizeof(int16_t));
        }
        q->tail = (q->tail + n) % PLANCK_CAP_RING_SAMPLES;
        q->count += n;
        q->last_pts_ns = pts_ns;
        pthread_cond_signal(&q->cv);
    }
    pthread_mutex_unlock(&q->mu);
}

static void pcm_queue_stop(planck_pcm_queue_t *q) {
    pthread_mutex_lock(&q->mu);
    q->stopped = true;
    pthread_cond_broadcast(&q->cv);
    pthread_mutex_unlock(&q->mu);
}

static int32_t pcm_queue_read(
    planck_pcm_queue_t *q, int16_t *out, size_t out_len, int64_t *pts_ns_out, uint32_t timeout_ms) {
    if (!out || out_len == 0) return PLANCK_DARWIN_ERR_INVALID;
    pthread_mutex_lock(&q->mu);
    if (q->count == 0 && !q->stopped && timeout_ms > 0) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        uint64_t deadline_us = (uint64_t)tv.tv_sec * 1000000ULL + (uint64_t)tv.tv_usec + (uint64_t)timeout_ms * 1000ULL;
        struct timespec ts;
        ts.tv_sec = (time_t)(deadline_us / 1000000ULL);
        ts.tv_nsec = (long)((deadline_us % 1000000ULL) * 1000ULL);
        while (q->count == 0 && !q->stopped) {
            int rc = pthread_cond_timedwait(&q->cv, &q->mu, &ts);
            if (rc != 0) break;
        }
    }
    if (q->count == 0) {
        bool stopped = q->stopped;
        pthread_mutex_unlock(&q->mu);
        return stopped ? PLANCK_DARWIN_ERR_CLOSED : PLANCK_DARWIN_ERR_TIMEOUT;
    }
    size_t n = q->count < out_len ? q->count : out_len;
    size_t first = PLANCK_CAP_RING_SAMPLES - q->head;
    if (first > n) first = n;
    memcpy(out, q->buf + q->head, first * sizeof(int16_t));
    if (n > first) {
        memcpy(out + first, q->buf, (n - first) * sizeof(int16_t));
    }
    q->head = (q->head + n) % PLANCK_CAP_RING_SAMPLES;
    q->count -= n;
    if (pts_ns_out) *pts_ns_out = q->last_pts_ns;
    pthread_mutex_unlock(&q->mu);
    return (int32_t)n;
}

/* ---------- CoreAudio Process Tap (macOS 14.2+) ---------- */

typedef struct {
    planck_pcm_queue_t q;
    AudioObjectID tap_id;
    AudioObjectID agg_id;
    AudioDeviceIOProcID io_proc;
    bool running;
} planck_tap_ctx_t;

#if PLANCK_HAS_PROCESS_TAP_SDK
static OSStatus tap_io_proc(
    AudioObjectID inDevice,
    const AudioTimeStamp *inNow,
    const AudioBufferList *inInputData,
    const AudioTimeStamp *inInputTime,
    AudioBufferList *outOutputData,
    const AudioTimeStamp *inOutputTime,
    void *inClientData) {
    (void)inDevice; (void)inNow; (void)inInputTime; (void)outOutputData; (void)inOutputTime;
    planck_tap_ctx_t *ctx = (planck_tap_ctx_t *)inClientData;
    if (!ctx || !inInputData || inInputData->mNumberBuffers == 0) return noErr;
    int64_t pts = now_mono_ns();
    int16_t scratch[4096];

    if (inInputData->mNumberBuffers == 1) {
        const AudioBuffer *b = &inInputData->mBuffers[0];
        const float *f = (const float *)b->mData;
        uint32_t ch = b->mNumberChannels ? b->mNumberChannels : 2;
        size_t total_floats = b->mDataByteSize / sizeof(float);
        size_t frames = total_floats / ch;
        size_t idx = 0;
        while (idx < frames) {
            size_t chunk = frames - idx;
            if (chunk > 2048) chunk = 2048;
            for (size_t i = 0; i < chunk; i++) {
                size_t base = (idx + i) * ch;
                float l = f[base];
                float r = ch >= 2 ? f[base + 1] : l;
                scratch[i * 2] = float_to_i16(l);
                scratch[i * 2 + 1] = float_to_i16(r);
            }
            pcm_queue_push(&ctx->q, scratch, chunk * 2, pts);
            idx += chunk;
        }
    } else {
        const AudioBuffer *b0 = &inInputData->mBuffers[0];
        const AudioBuffer *b1 = &inInputData->mBuffers[1];
        const float *f0 = (const float *)b0->mData;
        const float *f1 = (const float *)b1->mData;
        size_t frames = b0->mDataByteSize / sizeof(float);
        size_t frames1 = b1->mDataByteSize / sizeof(float);
        if (frames1 < frames) frames = frames1;
        size_t idx = 0;
        while (idx < frames) {
            size_t chunk = frames - idx;
            if (chunk > 2048) chunk = 2048;
            for (size_t i = 0; i < chunk; i++) {
                scratch[i * 2] = float_to_i16(f0[idx + i]);
                scratch[i * 2 + 1] = float_to_i16(f1[idx + i]);
            }
            pcm_queue_push(&ctx->q, scratch, chunk * 2, pts);
            idx += chunk;
        }
    }
    return noErr;
}

static AudioObjectID pid_to_audio_process_object(pid_t pid) {
    AudioObjectPropertyAddress addr = {
        .mSelector = kAudioHardwarePropertyTranslatePIDToProcessObject,
        .mScope = kAudioObjectPropertyScopeGlobal,
        .mElement = kAudioObjectPropertyElementMain,
    };
    AudioObjectID proc_obj = kAudioObjectUnknown;
    UInt32 out_size = sizeof(proc_obj);
    OSStatus st = AudioObjectGetPropertyData(
        kAudioObjectSystemObject, &addr, sizeof(pid), &pid, &out_size, &proc_obj);
    return st == noErr ? proc_obj : kAudioObjectUnknown;
}
#endif

void *planck_darwin_audio_tap_open(
    const int32_t *exclude_pids_ptr, size_t exclude_pids_len,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
#if PLANCK_HAS_PROCESS_TAP_SDK
        if (@available(macOS 14.2, *)) {
            NSMutableArray<NSNumber *> *excluded = [NSMutableArray array];
            AudioObjectID self_obj = pid_to_audio_process_object(getpid());
            if (self_obj != kAudioObjectUnknown) {
                [excluded addObject:@(self_obj)];
            }
            for (size_t i = 0; i < exclude_pids_len; i++) {
                AudioObjectID obj = pid_to_audio_process_object((pid_t)exclude_pids_ptr[i]);
                if (obj != kAudioObjectUnknown) {
                    [excluded addObject:@(obj)];
                }
            }
            CATapDescription *desc = [[CATapDescription alloc] initStereoGlobalTapButExcludeProcesses:excluded];
            desc.UUID = [NSUUID UUID];
            desc.muteBehavior = CATapUnmuted;
            desc.privateTap = YES;

            AudioObjectID tap_id = kAudioObjectUnknown;
            OSStatus st = AudioHardwareCreateProcessTap(desc, &tap_id);
            if (st != noErr || tap_id == kAudioObjectUnknown) {
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                set_err(err_ptr, err_len, "AudioHardwareCreateProcessTap failed");
                return NULL;
            }

            AudioObjectPropertyAddress fmt_addr = {
                .mSelector = kAudioTapPropertyFormat,
                .mScope = kAudioObjectPropertyScopeGlobal,
                .mElement = kAudioObjectPropertyElementMain,
            };
            AudioStreamBasicDescription asbd;
            memset(&asbd, 0, sizeof(asbd));
            UInt32 asbd_size = sizeof(asbd);
            st = AudioObjectGetPropertyData(tap_id, &fmt_addr, 0, NULL, &asbd_size, &asbd);
            if (st != noErr || asbd.mFormatID != kAudioFormatLinearPCM ||
                (asbd.mFormatFlags & kAudioFormatFlagIsFloat) == 0 ||
                asbd.mBitsPerChannel != 32) {
                AudioHardwareDestroyProcessTap(tap_id);
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_FORMAT;
                set_err(err_ptr, err_len, "process tap format is not 32-bit float LPCM");
                return NULL;
            }

            NSString *agg_uid = [NSString stringWithFormat:@"gg.planck.tap.%@", desc.UUID.UUIDString];
            NSDictionary *agg_desc = @{
                @kAudioAggregateDeviceNameKey: @"Planck Audio Tap",
                @kAudioAggregateDeviceUIDKey: agg_uid,
                @kAudioAggregateDeviceIsPrivateKey: @YES,
                @kAudioAggregateDeviceIsStackedKey: @NO,
                @kAudioAggregateDeviceTapAutoStartKey: @YES,
                @kAudioAggregateDeviceTapListKey: @[
                    @{
                        @kAudioSubTapUIDKey: desc.UUID.UUIDString,
                        @kAudioSubTapDriftCompensationKey: @YES,
                    }
                ],
            };
            AudioObjectID agg_id = kAudioObjectUnknown;
            st = AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef)agg_desc, &agg_id);
            if (st != noErr || agg_id == kAudioObjectUnknown) {
                AudioHardwareDestroyProcessTap(tap_id);
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                set_err(err_ptr, err_len, "AudioHardwareCreateAggregateDevice failed");
                return NULL;
            }

            planck_tap_ctx_t *ctx = (planck_tap_ctx_t *)calloc(1, sizeof(planck_tap_ctx_t));
            if (!ctx) {
                AudioHardwareDestroyAggregateDevice(agg_id);
                AudioHardwareDestroyProcessTap(tap_id);
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
                return NULL;
            }
            pcm_queue_init(&ctx->q);
            ctx->tap_id = tap_id;
            ctx->agg_id = agg_id;

            st = AudioDeviceCreateIOProcID(agg_id, tap_io_proc, ctx, &ctx->io_proc);
            if (st != noErr) {
                pcm_queue_destroy(&ctx->q);
                free(ctx);
                AudioHardwareDestroyAggregateDevice(agg_id);
                AudioHardwareDestroyProcessTap(tap_id);
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                set_err(err_ptr, err_len, "AudioDeviceCreateIOProcID failed");
                return NULL;
            }
            st = AudioDeviceStart(agg_id, ctx->io_proc);
            if (st != noErr) {
                AudioDeviceDestroyIOProcID(agg_id, ctx->io_proc);
                pcm_queue_destroy(&ctx->q);
                free(ctx);
                AudioHardwareDestroyAggregateDevice(agg_id);
                AudioHardwareDestroyProcessTap(tap_id);
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                set_err(err_ptr, err_len, "AudioDeviceStart(tap) failed");
                return NULL;
            }
            ctx->running = true;
            return ctx;
        }
#endif
        if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
        set_err(err_ptr, err_len, "CoreAudio Process Tap requires macOS 14.2+");
        return NULL;
    }
}

int32_t planck_darwin_audio_tap_read(
    void *raw_ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint32_t timeout_ms, uint8_t *err_ptr, size_t err_len) {
    planck_tap_ctx_t *ctx = (planck_tap_ctx_t *)raw_ctx;
    if (!ctx) {
        set_err(err_ptr, err_len, "tap context closed");
        return PLANCK_DARWIN_ERR_CLOSED;
    }
    return pcm_queue_read(&ctx->q, pcm_ptr, pcm_len, pts_ns_out, timeout_ms);
}

void planck_darwin_audio_tap_stop(void *raw_ctx) {
    planck_tap_ctx_t *ctx = (planck_tap_ctx_t *)raw_ctx;
    if (!ctx) return;
    pcm_queue_stop(&ctx->q);
    if (ctx->running && ctx->agg_id != kAudioObjectUnknown && ctx->io_proc) {
        AudioDeviceStop(ctx->agg_id, ctx->io_proc);
        ctx->running = false;
    }
}

void planck_darwin_audio_tap_close(void *raw_ctx) {
    planck_tap_ctx_t *ctx = (planck_tap_ctx_t *)raw_ctx;
    if (!ctx) return;
    planck_darwin_audio_tap_stop(ctx);
    if (ctx->agg_id != kAudioObjectUnknown && ctx->io_proc) {
        AudioDeviceDestroyIOProcID(ctx->agg_id, ctx->io_proc);
    }
    if (ctx->agg_id != kAudioObjectUnknown) {
        AudioHardwareDestroyAggregateDevice(ctx->agg_id);
    }
#if PLANCK_HAS_PROCESS_TAP_SDK
    if (@available(macOS 14.2, *)) {
        if (ctx->tap_id != kAudioObjectUnknown) {
            AudioHardwareDestroyProcessTap(ctx->tap_id);
        }
    }
#endif
    pcm_queue_destroy(&ctx->q);
    free(ctx);
}

/* ---------- ScreenCaptureKit Audio Fallback ---------- */

@interface PlanckSCKAudioDelegate : NSObject <SCStreamOutput, SCStreamDelegate> {
@public
    planck_pcm_queue_t *queue;
    _Atomic uint64_t rejected;
}
@end

@implementation PlanckSCKAudioDelegate

- (void)stream:(SCStream *)stream
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
        ofType:(SCStreamOutputType)type {
    (void)stream;
    if (type != SCStreamOutputTypeAudio || !self->queue) return;
    if (!CMSampleBufferDataIsReady(sampleBuffer)) {
        atomic_fetch_add(&self->rejected, 1);
        return;
    }
    CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sampleBuffer);
    const AudioStreamBasicDescription *asbd = CMAudioFormatDescriptionGetStreamBasicDescription(fmt);
    if (!asbd || asbd->mFormatID != kAudioFormatLinearPCM ||
        (asbd->mFormatFlags & kAudioFormatFlagIsFloat) == 0 ||
        asbd->mBitsPerChannel != 32) {
        atomic_fetch_add(&self->rejected, 1);
        return;
    }

    size_t list_size = 0;
    CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(
        sampleBuffer, &list_size, NULL, 0, NULL, NULL, 0, NULL);
    if (list_size == 0) {
        atomic_fetch_add(&self->rejected, 1);
        return;
    }
    AudioBufferList *abl = (AudioBufferList *)malloc(list_size);
    if (!abl) return;
    CMBlockBufferRef block_buf = NULL;
    OSStatus st = CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(
        sampleBuffer, NULL, abl, list_size, NULL, NULL, 0, &block_buf);
    if (st == noErr && abl->mNumberBuffers > 0) {
        int64_t pts = now_mono_ns();
        int16_t scratch[4096];
        bool planar = (asbd->mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
        if (planar && abl->mNumberBuffers >= 2) {
            const float *f0 = (const float *)abl->mBuffers[0].mData;
            const float *f1 = (const float *)abl->mBuffers[1].mData;
            size_t frames = abl->mBuffers[0].mDataByteSize / sizeof(float);
            size_t frames1 = abl->mBuffers[1].mDataByteSize / sizeof(float);
            if (frames1 < frames) frames = frames1;
            size_t idx = 0;
            while (idx < frames) {
                size_t chunk = frames - idx;
                if (chunk > 2048) chunk = 2048;
                for (size_t i = 0; i < chunk; i++) {
                    scratch[i * 2] = float_to_i16(f0[idx + i]);
                    scratch[i * 2 + 1] = float_to_i16(f1[idx + i]);
                }
                pcm_queue_push(self->queue, scratch, chunk * 2, pts);
                idx += chunk;
            }
        } else {
            const float *f = (const float *)abl->mBuffers[0].mData;
            uint32_t ch = asbd->mChannelsPerFrame ? asbd->mChannelsPerFrame : 2;
            size_t frames = (abl->mBuffers[0].mDataByteSize / sizeof(float)) / ch;
            size_t idx = 0;
            while (idx < frames) {
                size_t chunk = frames - idx;
                if (chunk > 2048) chunk = 2048;
                for (size_t i = 0; i < chunk; i++) {
                    size_t base = (idx + i) * ch;
                    float l = f[base];
                    float r = ch >= 2 ? f[base + 1] : l;
                    scratch[i * 2] = float_to_i16(l);
                    scratch[i * 2 + 1] = float_to_i16(r);
                }
                pcm_queue_push(self->queue, scratch, chunk * 2, pts);
                idx += chunk;
            }
        }
    } else {
        atomic_fetch_add(&self->rejected, 1);
    }
    if (block_buf) CFRelease(block_buf);
    free(abl);
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream; (void)error;
    if (self->queue) pcm_queue_stop(self->queue);
}

@end

typedef struct {
    planck_pcm_queue_t q;
    void *stream_ref;
    void *delegate_ref;
    dispatch_queue_t dispatch_q;
} planck_sck_ctx_t;

void *planck_darwin_audio_sck_open(int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (@available(macOS 13.0, *)) {
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            __block SCShareableContent *content = nil;
            __block NSError *content_err = nil;
            [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent *c, NSError *e) {
                content = c;
                content_err = e;
                dispatch_semaphore_signal(sem);
            }];
            dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5LL * NSEC_PER_SEC));
            if (!content || content.displays.count == 0) {
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                set_err(err_ptr, err_len, content_err ? content_err.localizedDescription.UTF8String : "no shareable display");
                return NULL;
            }
            SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:content.displays[0] excludingWindows:@[]];
            SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
            cfg.capturesAudio = YES;
            cfg.sampleRate = 48000;
            cfg.channelCount = 2;
            cfg.excludesCurrentProcessAudio = YES;
            cfg.width = 16;
            cfg.height = 16;
            cfg.minimumFrameInterval = CMTimeMake(1, 1);

            planck_sck_ctx_t *ctx = (planck_sck_ctx_t *)calloc(1, sizeof(planck_sck_ctx_t));
            if (!ctx) {
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
                return NULL;
            }
            pcm_queue_init(&ctx->q);
            PlanckSCKAudioDelegate *del = [[PlanckSCKAudioDelegate alloc] init];
            del->queue = &ctx->q;
            atomic_store(&del->rejected, 0);

            SCStream *stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:del];
            dispatch_queue_t dq = dispatch_queue_create("gg.planck.sck.audio", DISPATCH_QUEUE_SERIAL);
            NSError *add_err = nil;
            if (![stream addStreamOutput:del type:SCStreamOutputTypeAudio sampleHandlerQueue:dq error:&add_err]) {
                pcm_queue_destroy(&ctx->q);
                free(ctx);
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                set_err(err_ptr, err_len, add_err ? add_err.localizedDescription.UTF8String : "SCStream addStreamOutput failed");
                return NULL;
            }
            __block NSError *start_err = nil;
            dispatch_semaphore_t start_sem = dispatch_semaphore_create(0);
            [stream startCaptureWithCompletionHandler:^(NSError *e) {
                start_err = e;
                dispatch_semaphore_signal(start_sem);
            }];
            dispatch_semaphore_wait(start_sem, dispatch_time(DISPATCH_TIME_NOW, 5LL * NSEC_PER_SEC));
            if (start_err) {
                pcm_queue_destroy(&ctx->q);
                free(ctx);
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                set_err(err_ptr, err_len, start_err.localizedDescription.UTF8String);
                return NULL;
            }
            ctx->stream_ref = (__bridge_retained void *)stream;
            ctx->delegate_ref = (__bridge_retained void *)del;
            ctx->dispatch_q = dq;
            return ctx;
        }
        if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
        set_err(err_ptr, err_len, "ScreenCaptureKit audio requires macOS 13.0+");
        return NULL;
    }
}

int32_t planck_darwin_audio_sck_read(
    void *raw_ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint64_t *rejected_out, uint32_t timeout_ms, uint8_t *err_ptr, size_t err_len) {
    planck_sck_ctx_t *ctx = (planck_sck_ctx_t *)raw_ctx;
    if (!ctx) {
        set_err(err_ptr, err_len, "sck audio context closed");
        return PLANCK_DARWIN_ERR_CLOSED;
    }
    if (rejected_out && ctx->delegate_ref) {
        PlanckSCKAudioDelegate *del = (__bridge PlanckSCKAudioDelegate *)ctx->delegate_ref;
        *rejected_out = atomic_load(&del->rejected);
    }
    return pcm_queue_read(&ctx->q, pcm_ptr, pcm_len, pts_ns_out, timeout_ms);
}

void planck_darwin_audio_sck_stop(void *raw_ctx) {
    @autoreleasepool {
        planck_sck_ctx_t *ctx = (planck_sck_ctx_t *)raw_ctx;
        if (!ctx) return;
        pcm_queue_stop(&ctx->q);
        if (@available(macOS 13.0, *)) {
            if (ctx->stream_ref) {
                SCStream *stream = (__bridge SCStream *)ctx->stream_ref;
                dispatch_semaphore_t sem = dispatch_semaphore_create(0);
                [stream stopCaptureWithCompletionHandler:^(NSError *e) {
                    (void)e;
                    dispatch_semaphore_signal(sem);
                }];
                dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 2LL * NSEC_PER_SEC));
            }
        }
    }
}

void planck_darwin_audio_sck_close(void *raw_ctx) {
    @autoreleasepool {
        planck_sck_ctx_t *ctx = (planck_sck_ctx_t *)raw_ctx;
        if (!ctx) return;
        planck_darwin_audio_sck_stop(ctx);
        if (ctx->stream_ref) {
            CFRelease(ctx->stream_ref);
            ctx->stream_ref = NULL;
        }
        if (ctx->delegate_ref) {
            PlanckSCKAudioDelegate *del = (__bridge_transfer PlanckSCKAudioDelegate *)ctx->delegate_ref;
            del->queue = NULL;
            ctx->delegate_ref = NULL;
        }
        pcm_queue_destroy(&ctx->q);
        free(ctx);
    }
}

/* ---------- AudioQueue Microphone Capture (48 kHz Mono i16) ---------- */

typedef struct {
    planck_pcm_queue_t q;
    AudioQueueRef aq;
    AudioQueueBufferRef bufs[3];
    bool running;
} planck_mic_ctx_t;

static void mic_input_cb(
    void *inUserData,
    AudioQueueRef inAQ,
    AudioQueueBufferRef inBuffer,
    const AudioTimeStamp *inStartTime,
    UInt32 inNumberPacketDescriptions,
    const AudioStreamPacketDescription *inPacketDescs) {
    (void)inStartTime; (void)inNumberPacketDescriptions; (void)inPacketDescs;
    planck_mic_ctx_t *ctx = (planck_mic_ctx_t *)inUserData;
    if (!ctx || !ctx->running) return;
    size_t samples = inBuffer->mAudioDataByteSize / sizeof(int16_t);
    if (samples > 0) {
        pcm_queue_push(&ctx->q, (const int16_t *)inBuffer->mAudioData, samples, now_mono_ns());
    }
    AudioQueueEnqueueBuffer(inAQ, inBuffer, 0, NULL);
}

void *planck_darwin_audio_mic_open(
    const uint8_t *uid_ptr, size_t uid_len,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        AudioStreamBasicDescription fmt;
        memset(&fmt, 0, sizeof(fmt));
        fmt.mSampleRate = 48000.0;
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
        fmt.mFramesPerPacket = 1;
        fmt.mChannelsPerFrame = 1;
        fmt.mBitsPerChannel = 16;
        fmt.mBytesPerPacket = 2;
        fmt.mBytesPerFrame = 2;

        planck_mic_ctx_t *ctx = (planck_mic_ctx_t *)calloc(1, sizeof(planck_mic_ctx_t));
        if (!ctx) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
            return NULL;
        }
        pcm_queue_init(&ctx->q);

        OSStatus st = AudioQueueNewInput(&fmt, mic_input_cb, ctx, NULL, NULL, 0, &ctx->aq);
        if (st != noErr || !ctx->aq) {
            pcm_queue_destroy(&ctx->q);
            free(ctx);
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            set_err(err_ptr, err_len, "AudioQueueNewInput failed");
            return NULL;
        }
        if (uid_ptr && uid_len > 0) {
            NSString *uid = [[NSString alloc] initWithBytes:uid_ptr length:uid_len encoding:NSUTF8StringEncoding];
            if (uid) {
                CFStringRef cf = (__bridge CFStringRef)uid;
                st = AudioQueueSetProperty(ctx->aq, kAudioQueueProperty_CurrentDevice, &cf, sizeof(cf));
                if (st != noErr) {
                    AudioQueueDispose(ctx->aq, true);
                    pcm_queue_destroy(&ctx->q);
                    free(ctx);
                    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOT_FOUND;
                    set_err(err_ptr, err_len, "AudioQueueSetProperty(CurrentDevice) failed");
                    return NULL;
                }
            }
        }
        UInt32 buf_bytes = 480 * sizeof(int16_t); /* 10 ms mono */
        for (int i = 0; i < 3; i++) {
            st = AudioQueueAllocateBuffer(ctx->aq, buf_bytes, &ctx->bufs[i]);
            if (st != noErr) {
                AudioQueueDispose(ctx->aq, true);
                pcm_queue_destroy(&ctx->q);
                free(ctx);
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
                return NULL;
            }
            AudioQueueEnqueueBuffer(ctx->aq, ctx->bufs[i], 0, NULL);
        }
        ctx->running = true;
        st = AudioQueueStart(ctx->aq, NULL);
        if (st != noErr) {
            ctx->running = false;
            AudioQueueDispose(ctx->aq, true);
            pcm_queue_destroy(&ctx->q);
            free(ctx);
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            set_err(err_ptr, err_len, "AudioQueueStart(mic) failed");
            return NULL;
        }
        return ctx;
    }
}

int32_t planck_darwin_audio_mic_read(
    void *raw_ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint32_t timeout_ms, uint8_t *err_ptr, size_t err_len) {
    planck_mic_ctx_t *ctx = (planck_mic_ctx_t *)raw_ctx;
    if (!ctx) {
        set_err(err_ptr, err_len, "mic context closed");
        return PLANCK_DARWIN_ERR_CLOSED;
    }
    return pcm_queue_read(&ctx->q, pcm_ptr, pcm_len, pts_ns_out, timeout_ms);
}

void planck_darwin_audio_mic_stop(void *raw_ctx) {
    planck_mic_ctx_t *ctx = (planck_mic_ctx_t *)raw_ctx;
    if (!ctx) return;
    ctx->running = false;
    pcm_queue_stop(&ctx->q);
    if (ctx->aq) AudioQueueStop(ctx->aq, true);
}

void planck_darwin_audio_mic_close(void *raw_ctx) {
    planck_mic_ctx_t *ctx = (planck_mic_ctx_t *)raw_ctx;
    if (!ctx) return;
    planck_darwin_audio_mic_stop(ctx);
    if (ctx->aq) AudioQueueDispose(ctx->aq, true);
    pcm_queue_destroy(&ctx->q);
    free(ctx);
}

/* ---------- AudioQueue Playback / Virtual Mic Sink ---------- */

typedef struct {
    pthread_mutex_t mu;
    AudioQueueRef aq;
    AudioQueueBufferRef bufs[3];
    int16_t *ring;
    size_t cap;
    size_t head;
    size_t tail;
    size_t count;
    uint64_t dropped;
    uint32_t channels;
    int64_t last_cb_ns;
    bool closed;
} planck_sink_ctx_t;

static void sink_output_cb(void *inUserData, AudioQueueRef inAQ, AudioQueueBufferRef inBuffer) {
    planck_sink_ctx_t *ctx = (planck_sink_ctx_t *)inUserData;
    if (!ctx || ctx->closed) return;
    size_t need = inBuffer->mAudioDataBytesCapacity / sizeof(int16_t);
    int16_t *dst = (int16_t *)inBuffer->mAudioData;

    pthread_mutex_lock(&ctx->mu);
    ctx->last_cb_ns = now_mono_ns();
    size_t avail = ctx->count < need ? ctx->count : need;
    if (avail > 0) {
        size_t first = ctx->cap - ctx->head;
        if (first > avail) first = avail;
        memcpy(dst, ctx->ring + ctx->head, first * sizeof(int16_t));
        if (avail > first) {
            memcpy(dst + first, ctx->ring, (avail - first) * sizeof(int16_t));
        }
        ctx->head = (ctx->head + avail) % ctx->cap;
        ctx->count -= avail;
    }
    if (avail < need) {
        memset(dst + avail, 0, (need - avail) * sizeof(int16_t));
    }
    pthread_mutex_unlock(&ctx->mu);

    inBuffer->mAudioDataByteSize = (UInt32)(need * sizeof(int16_t));
    AudioQueueEnqueueBuffer(inAQ, inBuffer, 0, NULL);
}

void *planck_darwin_audio_sink_open(
    const uint8_t *uid_ptr, size_t uid_len, uint32_t channels,
    uint32_t device_buf_ms, uint32_t max_queue_ms,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (channels != 1 && channels != 2) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_INVALID;
            set_err(err_ptr, err_len, "channels must be 1 or 2");
            return NULL;
        }
        if (device_buf_ms == 0) device_buf_ms = 20;
        if (max_queue_ms == 0) max_queue_ms = 60;

        planck_sink_ctx_t *ctx = (planck_sink_ctx_t *)calloc(1, sizeof(planck_sink_ctx_t));
        if (!ctx) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
            return NULL;
        }
        pthread_mutex_init(&ctx->mu, NULL);
        ctx->channels = channels;
        ctx->cap = (size_t)(48 * max_queue_ms * channels);
        ctx->ring = (int16_t *)calloc(ctx->cap, sizeof(int16_t));
        ctx->last_cb_ns = now_mono_ns();
        if (!ctx->ring) {
            pthread_mutex_destroy(&ctx->mu);
            free(ctx);
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
            return NULL;
        }

        AudioStreamBasicDescription fmt;
        memset(&fmt, 0, sizeof(fmt));
        fmt.mSampleRate = 48000.0;
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
        fmt.mFramesPerPacket = 1;
        fmt.mChannelsPerFrame = channels;
        fmt.mBitsPerChannel = 16;
        fmt.mBytesPerFrame = channels * 2;
        fmt.mBytesPerPacket = channels * 2;

        OSStatus st = AudioQueueNewOutput(&fmt, sink_output_cb, ctx, NULL, NULL, 0, &ctx->aq);
        if (st != noErr || !ctx->aq) {
            free(ctx->ring);
            pthread_mutex_destroy(&ctx->mu);
            free(ctx);
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            set_err(err_ptr, err_len, "AudioQueueNewOutput failed");
            return NULL;
        }
        if (uid_ptr && uid_len > 0) {
            NSString *uid = [[NSString alloc] initWithBytes:uid_ptr length:uid_len encoding:NSUTF8StringEncoding];
            if (uid) {
                CFStringRef cf = (__bridge CFStringRef)uid;
                st = AudioQueueSetProperty(ctx->aq, kAudioQueueProperty_CurrentDevice, &cf, sizeof(cf));
                if (st != noErr) {
                    AudioQueueDispose(ctx->aq, true);
                    free(ctx->ring);
                    pthread_mutex_destroy(&ctx->mu);
                    free(ctx);
                    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOT_FOUND;
                    set_err(err_ptr, err_len, "AudioQueueSetProperty(CurrentDevice) failed");
                    return NULL;
                }
            }
        }
        UInt32 chunk_ms = device_buf_ms / 2;
        if (chunk_ms < 5) chunk_ms = 5;
        UInt32 buf_bytes = (UInt32)(48 * chunk_ms * channels * sizeof(int16_t));
        for (int i = 0; i < 3; i++) {
            st = AudioQueueAllocateBuffer(ctx->aq, buf_bytes, &ctx->bufs[i]);
            if (st != noErr) {
                AudioQueueDispose(ctx->aq, true);
                free(ctx->ring);
                pthread_mutex_destroy(&ctx->mu);
                free(ctx);
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
                return NULL;
            }
            memset(ctx->bufs[i]->mAudioData, 0, buf_bytes);
            ctx->bufs[i]->mAudioDataByteSize = buf_bytes;
            AudioQueueEnqueueBuffer(ctx->aq, ctx->bufs[i], 0, NULL);
        }
        st = AudioQueueStart(ctx->aq, NULL);
        if (st != noErr) {
            AudioQueueDispose(ctx->aq, true);
            free(ctx->ring);
            pthread_mutex_destroy(&ctx->mu);
            free(ctx);
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            set_err(err_ptr, err_len, "AudioQueueStart(sink) failed");
            return NULL;
        }
        return ctx;
    }
}

int32_t planck_darwin_audio_sink_write(
    void *raw_ctx, const int16_t *pcm_ptr, size_t pcm_len,
    uint8_t *err_ptr, size_t err_len) {
    planck_sink_ctx_t *ctx = (planck_sink_ctx_t *)raw_ctx;
    if (!ctx || ctx->closed) {
        set_err(err_ptr, err_len, "audio sink closed");
        return PLANCK_DARWIN_ERR_CLOSED;
    }
    if (!pcm_ptr || pcm_len == 0) return PLANCK_DARWIN_OK;

    pthread_mutex_lock(&ctx->mu);
    int64_t age_ns = now_mono_ns() - ctx->last_cb_ns;
    if (age_ns > 500LL * 1000000LL) {
        pthread_mutex_unlock(&ctx->mu);
        set_err(err_ptr, err_len, "AudioQueue output stalled (>500ms without callback)");
        return PLANCK_DARWIN_ERR_STALLED;
    }
    size_t n = pcm_len;
    if (n > ctx->cap) {
        ctx->dropped += (n - ctx->cap);
        pcm_ptr += (n - ctx->cap);
        n = ctx->cap;
    }
    size_t free_space = ctx->cap - ctx->count;
    if (n > free_space) {
        size_t drop = n - free_space;
        ctx->head = (ctx->head + drop) % ctx->cap;
        ctx->count -= drop;
        ctx->dropped += drop;
    }
    size_t first = ctx->cap - ctx->tail;
    if (first > n) first = n;
    memcpy(ctx->ring + ctx->tail, pcm_ptr, first * sizeof(int16_t));
    if (n > first) {
        memcpy(ctx->ring, pcm_ptr + first, (n - first) * sizeof(int16_t));
    }
    ctx->tail = (ctx->tail + n) % ctx->cap;
    ctx->count += n;
    pthread_mutex_unlock(&ctx->mu);
    return PLANCK_DARWIN_OK;
}

int32_t planck_darwin_audio_sink_stats(
    void *raw_ctx, uint64_t *queued_samples_out, uint64_t *dropped_samples_out,
    uint32_t *stalled_out) {
    planck_sink_ctx_t *ctx = (planck_sink_ctx_t *)raw_ctx;
    if (!ctx) return PLANCK_DARWIN_ERR_CLOSED;
    pthread_mutex_lock(&ctx->mu);
    if (queued_samples_out) *queued_samples_out = (uint64_t)ctx->count;
    if (dropped_samples_out) *dropped_samples_out = ctx->dropped;
    if (stalled_out) {
        int64_t age_ns = now_mono_ns() - ctx->last_cb_ns;
        *stalled_out = age_ns > 500LL * 1000000LL ? 1u : 0u;
    }
    pthread_mutex_unlock(&ctx->mu);
    return PLANCK_DARWIN_OK;
}

void planck_darwin_audio_sink_close(void *raw_ctx) {
    planck_sink_ctx_t *ctx = (planck_sink_ctx_t *)raw_ctx;
    if (!ctx) return;
    ctx->closed = true;
    if (ctx->aq) {
        AudioQueueStop(ctx->aq, true);
        AudioQueueDispose(ctx->aq, true);
    }
    free(ctx->ring);
    pthread_mutex_destroy(&ctx->mu);
    free(ctx);
}

#endif /* __APPLE__ */
