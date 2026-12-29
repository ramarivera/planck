/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
// Included by darwin_audio_shim.m after the shared PCM queue definitions.
#pragma once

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
                if (obj == kAudioObjectUnknown) {
                    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                    set_err(err_ptr, err_len, "Cannot exclude requested audio process");
                    return NULL;
                }
                [excluded addObject:@(obj)];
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
            if (st != noErr || asbd.mSampleRate != 48000.0 || asbd.mFormatID != kAudioFormatLinearPCM ||
                (asbd.mFormatFlags & kAudioFormatFlagIsFloat) == 0 ||
                asbd.mBitsPerChannel != 32) {
                AudioHardwareDestroyProcessTap(tap_id);
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_FORMAT;
                set_err(err_ptr, err_len, "process tap requires 48 kHz 32-bit float LPCM");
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
    if (!asbd || asbd->mSampleRate != 48000.0 || asbd->mFormatID != kAudioFormatLinearPCM ||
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
