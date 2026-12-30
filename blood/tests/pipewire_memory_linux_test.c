// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Pictures that a Wayland desktop shares in plain memory, without a desktop or PipeWire server. From the
// repository root: cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=thread -pthread
//   $(pkg-config --cflags libpipewire-0.3 dbus-1) -o "$OUT" blood/tests/pipewire_memory_linux_test.c
//   $(pkg-config --libs libpipewire-0.3 dbus-1) && "$OUT"
#include "../pkg/capture_linux/pipewire_portal_shim.c"
#undef NDEBUG
#include <assert.h>
#include <stdatomic.h>

enum { W = 6, H = 4, PITCH = 32, SKIP = 16 };
static uint8_t mem[SKIP + PITCH * H];
static struct spa_chunk chunk;
static struct spa_data data;
static struct spa_buffer spa = { .n_datas = 1, .datas = &data };
static struct pw_buffer buf = { .buffer = &spa }, other = { .buffer = &spa };
static atomic_int removed;

static void picture(void) {
    chunk = (struct spa_chunk){ .offset = SKIP, .stride = PITCH, .size = PITCH * H };
    data = (struct spa_data){ .type = SPA_DATA_MemFd, .fd = 0, .maxsize = sizeof(mem), .data = mem, .chunk = &chunk };
}

// What the PipeWire thread and planck_pw_stream_next do with a new picture.
static int hand_over(planck_pw_stream *s) {
    pw_frame_slot f;
    if (!pw_describe_buffer(s, &buf, &f)) return 0;
    s->held = f.pw;
    s->held_frame = f;
    return 1;
}

static void *remover(void *arg) {
    pw_on_remove_buffer(arg, &buf);
    atomic_store(&removed, 1);
    return NULL;
}

static void nap(long ms) { nanosleep(&(struct timespec){ 0, ms * 1000000L }, NULL); }

int main(void) {
    planck_pw_stream *s = calloc(1, sizeof(*s));
    pthread_mutex_init(&s->mu, NULL);
    pthread_cond_init(&s->cv, NULL);
    s->fmt_fourcc = spa_to_drm_fourcc(SPA_VIDEO_FORMAT_RGBx);
    s->fmt_width = W;
    s->fmt_height = H;
    uint8_t *raw = (uint8_t *)s;
    size_t size = 0;

    // Rows can be padded and start late. The colour order comes with the picture.
    picture();
    assert(!planck_pw_stream_pixels(raw, W, H, PITCH, &size));
    assert(hand_over(s) && s->held_frame.memory && s->held_frame.fds[0] == -1);
    assert(s->held_frame.fourcc == 0x34324258u && s->held_frame.offsets[0] == 0u); // XB24
    assert(planck_pw_stream_pixels(raw, W, H, PITCH, &size) == mem + SKIP && size == PITCH * H);
    // Another layout than the held picture's is refused.
    assert(!planck_pw_stream_pixels(raw, W, H + 1, PITCH, &size));
    assert(!planck_pw_stream_pixels(raw, W, H, PITCH + 4, &size));
    planck_pw_stream_release(raw);
    assert(!planck_pw_stream_pixels(raw, W, H, PITCH, &size) && s->release_n == 1);

    // A picture that would be read past its memory is dropped.
    data.maxsize = sizeof(mem) - 1; assert(!hand_over(s)); picture();
    chunk.offset = sizeof(mem) + 1; assert(!hand_over(s)); picture();
    chunk.stride = -PITCH; assert(!hand_over(s)); picture();
    chunk.flags = SPA_CHUNK_FLAG_CORRUPTED; assert(!hand_over(s)); picture();
    data.data = NULL; assert(!hand_over(s)); picture();

    // A size change takes the memory away, but not while a picture is read from it.
    assert(hand_over(s));
    s->release_q[s->release_n++] = &other;
    s->has_pending = 1;
    s->pending.pw = &buf;
    pthread_t t;
    pthread_create(&t, NULL, remover, s);
    nap(50);
    assert(!atomic_load(&removed));
    assert(planck_pw_stream_pixels(raw, W, H, PITCH, &size) == mem + SKIP);
    planck_pw_stream_release(raw);
    pthread_join(t, NULL);
    // Nothing gives the removed buffer back later.
    assert(!s->has_pending && s->release_n == 1 && s->release_q[0] == &other);

    // Closing with a picture still held ends the stream's thread all the same.
    assert(hand_over(s));
    atomic_store(&removed, 0);
    s->pw_fd = -1;
    s->thread_started = 1;
    pthread_create(&s->thread, NULL, remover, s);
    nap(20);
    planck_pw_stream_close(raw);
    assert(atomic_load(&removed));
    puts("ok: pictures in plain memory");
    return 0;
}
