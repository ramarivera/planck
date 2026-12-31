// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

// Three 10 ms buffers. Blood fills them on the session thread and starts
// playback with a full queue. The audio callback only returns a buffer.
enum { BufferCount = 3, SamplesPerBuffer = 480 * 2 };
typedef struct {
    AudioQueueRef queue;
    AudioQueueBufferRef buffers[BufferCount];
    atomic_bool available[BufferCount];
    unsigned primed;
} PlanckAudio;

static void returned(void *context, AudioQueueRef queue, AudioQueueBufferRef buffer) {
    (void)context;
    (void)queue;
    atomic_bool *slot = buffer->mUserData;
    atomic_store_explicit(slot, true, memory_order_release);
}

void planck_mobile_audio_close(void *handle) {
    PlanckAudio *audio = handle;
    if (!audio) return;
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
        // A route may have a different native rate. Audio Queue converts it.
        [session setPreferredSampleRate:48000 error:nil];
        [session setPreferredIOBufferDuration:0.005 error:nil];
        PlanckAudio *audio = calloc(1, sizeof(*audio));
        if (!audio) return NULL;
        if (![session setActive:YES error:nil]) {
            free(audio);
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
        if (AudioQueueNewOutput(&format, returned, NULL, NULL, NULL, 0, &audio->queue) != noErr) {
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
        return audio;
    }
}

uint32_t planck_mobile_audio_available(void *handle) {
    PlanckAudio *audio = handle;
    uint32_t count = 0;
    for (unsigned i = 0; i < BufferCount; ++i) {
        if (atomic_load_explicit(&audio->available[i], memory_order_acquire)) ++count;
    }
    return count;
}

int32_t planck_mobile_audio_write(void *handle, const int16_t *pcm, size_t count) {
    PlanckAudio *audio = handle;
    if (!pcm || count != SamplesPerBuffer) return -1;
    for (unsigned i = 0; i < BufferCount; ++i) {
        if (!atomic_load_explicit(&audio->available[i], memory_order_acquire)) continue;
        atomic_store_explicit(&audio->available[i], false, memory_order_relaxed);
        AudioQueueBufferRef buffer = audio->buffers[i];
        buffer->mAudioDataByteSize = SamplesPerBuffer * sizeof(int16_t);
        memcpy(buffer->mAudioData, pcm, buffer->mAudioDataByteSize);
        OSStatus status = AudioQueueEnqueueBuffer(audio->queue, buffer, 0, NULL);
        if (status != noErr) return status;
        if (audio->primed < BufferCount && ++audio->primed == BufferCount) {
            return AudioQueueStart(audio->queue, NULL);
        }
        return noErr;
    }
    return -1;
}
