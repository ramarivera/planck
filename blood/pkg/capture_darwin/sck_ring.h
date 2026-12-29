// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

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

// Caller holds the ring mutex, or owns the last reference at teardown.
// Compact in FIFO order, including when the oldest slot is at the end.
static void retain_current_video(planck_sck_ring_t *r, uint32_t width,
                                 uint32_t height, uint32_t format) {
    size_t kept = 0;
    for (size_t i = 0; i < r->vcount; i++) {
        planck_sck_video_slot_t slot = r->vring[(r->vhead + i) % VIDEO_RING_CAP];
        if (width && slot.width == width && slot.height == height && slot.pixel_format == format) {
            r->vring[(r->vhead + kept++) % VIDEO_RING_CAP] = slot;
        } else {
            CFRelease(slot.pixel_buffer);
            r->stat_dropped++;
        }
    }
    r->vcount = kept;
}
