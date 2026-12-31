// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

extern void planck_ios_audio_worker_entry(uint64_t worker);

// Reference-counted holder shared between PlanckAudio and AVAudioSession
// notification blocks so a concurrent notification callback can never write
// to freed memory during teardown.
@interface PlanckAudioNoticeState : NSObject {
@public
    atomic_bool needs_reopen;
}
@end

@implementation PlanckAudioNoticeState
- (instancetype)init {
    if ((self = [super init])) atomic_init(&needs_reopen, false);
    return self;
}
@end

// Six 10 ms buffers (60 ms ring). Blood primes PrimeCount buffers on its
// dedicated playout thread before starting playback so WAN jitter or brief
// OS scheduling hiccups never starve Audio Queue into clicks or static.
enum { BufferCount = 6, PrimeCount = 4, SamplesPerBuffer = 480 * 2 };
typedef struct {
    AudioQueueRef queue;
    AudioQueueBufferRef buffers[BufferCount];
    atomic_bool available[BufferCount];
    atomic_uint in_flight;
    unsigned primed;
    bool started;
    void *noticeState;
    void *interruptionObserver;
    void *routeObserver;
} PlanckAudio;

static void returned(void *context, AudioQueueRef queue, AudioQueueBufferRef buffer) {
    (void)queue;
    PlanckAudio *audio = context;
    atomic_bool *slot = buffer->mUserData;
    atomic_store_explicit(slot, true, memory_order_release);
    if (audio) {
        unsigned cur = atomic_load_explicit(&audio->in_flight, memory_order_relaxed);
        while (cur > 0 && !atomic_compare_exchange_weak_explicit(
                              &audio->in_flight, &cur, cur - 1,
                              memory_order_acq_rel, memory_order_relaxed)) {
        }
    }
}

void planck_mobile_audio_close(void *handle) {
    PlanckAudio *audio = handle;
    if (!audio) return;
    @autoreleasepool {
        NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
        if (audio->interruptionObserver) {
            id obs = (__bridge_transfer id)audio->interruptionObserver;
            [nc removeObserver:obs];
            audio->interruptionObserver = NULL;
        }
        if (audio->routeObserver) {
            id obs = (__bridge_transfer id)audio->routeObserver;
            [nc removeObserver:obs];
            audio->routeObserver = NULL;
        }
        if (audio->noticeState) {
            PlanckAudioNoticeState *state = (__bridge_transfer PlanckAudioNoticeState *)audio->noticeState;
            (void)state;
            audio->noticeState = NULL;
        }
    }
    if (audio->queue) {
        AudioQueueStop(audio->queue, true);
        AudioQueueDispose(audio->queue, true);
    }
    free(audio);
    @autoreleasepool {
        [[AVAudioSession sharedInstance] setActive:NO
                                      withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation
                                            error:nil];
    }
}

void *planck_mobile_audio_open(void) {
    @autoreleasepool {
        AVAudioSession *session = [AVAudioSession sharedInstance];
        if (![session setCategory:AVAudioSessionCategoryPlayback error:nil]) return NULL;
        // Match the 48 kHz / 10 ms Opus frame cadence. Audio Queue resamples if hardware differs.
        [session setPreferredSampleRate:48000 error:nil];
        [session setPreferredIOBufferDuration:0.010 error:nil];
        PlanckAudio *audio = calloc(1, sizeof(*audio));
        if (!audio) return NULL;
        atomic_init(&audio->in_flight, 0);
        PlanckAudioNoticeState *state = [PlanckAudioNoticeState new];
        audio->noticeState = (__bridge_retained void *)state;
        if (![session setActive:YES error:nil]) {
            planck_mobile_audio_close(audio);
            return NULL;
        }
        const AudioStreamBasicDescription format = {
            .mSampleRate = 48000,
            .mFormatID = kAudioFormatLinearPCM,
            .mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked,
            .mBytesPerPacket = 4,
            .mFramesPerPacket = 1,
            .mBytesPerFrame = 4,
            .mChannelsPerFrame = 2,
            .mBitsPerChannel = 16,
        };
        if (AudioQueueNewOutput(&format, returned, audio, NULL, NULL, 0, &audio->queue) != noErr) {
            planck_mobile_audio_close(audio);
            return NULL;
        }
        for (unsigned i = 0; i < BufferCount; ++i) {
            if (AudioQueueAllocateBuffer(audio->queue, SamplesPerBuffer * sizeof(int16_t),
                                         &audio->buffers[i]) != noErr) {
                planck_mobile_audio_close(audio);
                return NULL;
            }
            atomic_init(&audio->available[i], true);
            audio->buffers[i]->mUserData = &audio->available[i];
        }
        NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
        id intObs = [nc addObserverForName:AVAudioSessionInterruptionNotification
                                    object:session
                                     queue:nil
                                usingBlock:^(NSNotification *note) {
                                    NSUInteger type = [note.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue];
                                    if (type == AVAudioSessionInterruptionTypeBegan ||
                                        type == AVAudioSessionInterruptionTypeEnded) {
                                        atomic_store_explicit(&state->needs_reopen, true, memory_order_release);
                                    }
                                }];
        id routeObs = [nc addObserverForName:AVAudioSessionRouteChangeNotification
                                      object:session
                                       queue:nil
                                  usingBlock:^(NSNotification *note) {
                                      NSUInteger reason = [note.userInfo[AVAudioSessionRouteChangeReasonKey] unsignedIntegerValue];
                                      if (reason == AVAudioSessionRouteChangeReasonOldDeviceUnavailable ||
                                          reason == AVAudioSessionRouteChangeReasonNewDeviceAvailable ||
                                          reason == AVAudioSessionRouteChangeReasonCategoryChange) {
                                          atomic_store_explicit(&state->needs_reopen, true, memory_order_release);
                                      }
                                  }];
        audio->interruptionObserver = (__bridge_retained void *)intObs;
        audio->routeObserver = (__bridge_retained void *)routeObs;
        return audio;
    }
}

uint32_t planck_mobile_audio_available(void *handle) {
    PlanckAudio *audio = handle;
    if (!audio) return 0;
    PlanckAudioNoticeState *state = (__bridge PlanckAudioNoticeState *)audio->noticeState;
    if (state && atomic_load_explicit(&state->needs_reopen, memory_order_acquire)) return 1;
    uint32_t count = 0;
    for (unsigned i = 0; i < BufferCount; ++i) {
        if (atomic_load_explicit(&audio->available[i], memory_order_acquire)) ++count;
    }
    return count;
}

int32_t planck_mobile_audio_write(void *handle, const int16_t *pcm, size_t count) {
    PlanckAudio *audio = handle;
    if (!audio || !pcm || count != SamplesPerBuffer) return -1;
    PlanckAudioNoticeState *state = (__bridge PlanckAudioNoticeState *)audio->noticeState;
    if (state && atomic_load_explicit(&state->needs_reopen, memory_order_acquire)) return -2;

    // If the hardware queue drained completely, pause cleanly and re-prime
    // PrimeCount frames before restarting so playout resumes without clicks.
    if (audio->started && atomic_load_explicit(&audio->in_flight, memory_order_acquire) == 0) {
        AudioQueuePause(audio->queue);
        audio->started = false;
        audio->primed = 0;
    }

    for (unsigned i = 0; i < BufferCount; ++i) {
        if (!atomic_load_explicit(&audio->available[i], memory_order_acquire)) continue;
        atomic_store_explicit(&audio->available[i], false, memory_order_relaxed);
        AudioQueueBufferRef buffer = audio->buffers[i];
        buffer->mAudioDataByteSize = SamplesPerBuffer * sizeof(int16_t);
        memcpy(buffer->mAudioData, pcm, buffer->mAudioDataByteSize);
        atomic_fetch_add_explicit(&audio->in_flight, 1, memory_order_acq_rel);
        OSStatus status = AudioQueueEnqueueBuffer(audio->queue, buffer, 0, NULL);
        if (status != noErr) {
            atomic_fetch_sub_explicit(&audio->in_flight, 1, memory_order_acq_rel);
            atomic_store_explicit(&audio->available[i], true, memory_order_release);
            return status;
        }
        if (!audio->started && ++audio->primed >= PrimeCount) {
            status = AudioQueueStart(audio->queue, NULL);
            if (status == noErr) audio->started = true;
            return status;
        }
        return noErr;
    }
    return -1;
}

static void *planck_audio_thread_main(void *arg) {
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    planck_ios_audio_worker_entry((uint64_t)(uintptr_t)arg);
    return NULL;
}

uint64_t planck_ios_audio_spawn(uint64_t worker) {
    pthread_t *thread = calloc(1, sizeof(*thread));
    if (!thread) return 0;
    if (pthread_create(thread, NULL, planck_audio_thread_main, (void *)(uintptr_t)worker) != 0) {
        free(thread);
        return 0;
    }
    return (uint64_t)(uintptr_t)thread;
}

void planck_ios_audio_join(uint64_t handle) {
    pthread_t *thread = (pthread_t *)(uintptr_t)handle;
    if (!thread) return;
    pthread_join(*thread, NULL);
    free(thread);
}
