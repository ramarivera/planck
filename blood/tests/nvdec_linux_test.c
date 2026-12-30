// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/build-blood-gui-linux.sh --test-nvdec. Runs the NVDEC shim on a fake
// NVIDIA driver (nvidia_fake.h). No GPU is touched.
#define _GNU_SOURCE
#include <dlfcn.h>
#include "nvidia_fake.h"
#undef NDEBUG
#include <assert.h>
#include <sys/wait.h>

static int missing_caps;
#define FAKE(f) \
    if (!strcmp(name, #f)) { \
        void (*at)(void) = (void (*)(void))f; \
        memcpy(&found, &at, sizeof found); \
    }
static void *fake_open(const char *name, int flags) { (void)flags; return strstr(name, "cuda") || strstr(name, "nvcuvid") ? &nv : NULL; }
static void *fake_sym(void *lib, const char *name) {
    assert(lib == &nv);
    if (missing_caps && !strcmp(name, "cuvidGetDecoderCaps")) return NULL;
    void *found = NULL;
    FAKE(cuInit)
    FAKE(cuDeviceGetCount)
    FAKE(cuDeviceGet)
    FAKE(cuCtxCreate_v2)
    FAKE(cuCtxDestroy_v2)
    FAKE(cuCtxPushCurrent_v2)
    FAKE(cuCtxPopCurrent_v2)
    FAKE(cuMemcpy2D_v2)
    FAKE(cuvidGetDecoderCaps)
    FAKE(cuvidCtxLockCreate)
    FAKE(cuvidCtxLockDestroy)
    FAKE(cuvidCreateVideoParser)
    FAKE(cuvidDestroyVideoParser)
    FAKE(cuvidParseVideoData)
    FAKE(cuvidCreateDecoder)
    FAKE(cuvidDestroyDecoder)
    FAKE(cuvidDecodePicture)
    FAKE(cuvidMapVideoFrame64)
    FAKE(cuvidUnmapVideoFrame64)
    return found;
}
#define dlopen fake_open
#define dlsym fake_sym
#include "../pkg/decode_nvdec/nvdec_linux_shim.c"
#include "../pkg/decode_nvdec/nvdec_linux_out.c"
#undef dlopen
#undef dlsym

static uint8_t why[256];
static uint64_t m[7];
static int32_t decode(uint64_t d, uint32_t w, uint32_t h, uint32_t depth, uint8_t y, uint8_t cb, uint8_t cr) {
    const uint8_t au[7] = {'F', (uint8_t)(w / 16), (uint8_t)(h / 8), (uint8_t)depth, y, cb, cr};
    return planck_nvdec_decode(d, au, sizeof au, 5, m, 7, why, sizeof why);
}

// Both row converters against the formula, pixel by pixel: every luma, a spread
// of chroma, an odd width and a tail shorter than a step.
static int32_t part(int32_t v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static void test_colours(void) {
    enum { W = 301 };
    uint8_t luma[W * 2], chroma[(W + 1) * 2], out[W * 4 + 4];
    for (int run = 0; run < 64; run++) {
        const bool ten = run % 2;
        for (int x = 0; x < W; x++) luma[ten ? x * 2 + 1 : x] = (uint8_t)(x + run * 7);
        for (int x = 0; x < W + 1; x++) chroma[ten ? x * 2 + 1 : x] = (uint8_t)(x * 5 + run * 13);
        for (int k = 0; k < 2; k++) {
            memset(out, 7, sizeof out);
            if (!k) bgra_row_any(out, luma, chroma, W, ten);
#ifdef __x86_64__
            else if (__builtin_cpu_supports("avx2")) bgra_row_avx2(out, luma, chroma, W, ten);
#endif
            else break;
            for (int x = 0; x < W; x++) {
                int c = x & ~1;
                int32_t y = luma[ten ? x * 2 + 1 : x] - 16, u = chroma[ten ? c * 2 + 1 : c] - 128, v = chroma[ten ? c * 2 + 3 : c + 1] - 128;
                assert(out[x * 4] == part((298 * y + 541 * u + 128) >> 8) && out[x * 4 + 3] == 255);
                assert(out[x * 4 + 1] == part((298 * y - 55 * u - 136 * v + 128) >> 8));
                assert(out[x * 4 + 2] == part((298 * y + 459 * v + 128) >> 8));
            }
            assert(out[W * 4] == 7);
        }
    }
}

static void test_pictures(void) {
    assert(planck_nvdec_caps() == 0xf && nv.contexts == 0);
    uint64_t d = planck_nvdec_open(CODEC_HEVC, why, sizeof why);
    assert(d);
    // Red, 10 bits, and a height that is not whole macroblocks.
    int pushes = nv.pushes;
    assert(decode(d, 320, 184, 2, 63, 102, 240) == SHIM_OK);
    assert(m[3] == 1 && m[4] == 320 && m[5] == 184 && nv.mapped == 0 && nv.pushes == pushes);
    uint32_t fourcc, planes, offsets[4], pitches[4];
    uint64_t modifier, serial;
    int32_t fds[4];
    assert(planck_nvdec_export_dmabuf(d, (uint32_t)m[1], (uint32_t)m[2], &fourcc, &modifier, &planes, fds, 4, offsets, 4, pitches, 4, &serial, why, sizeof why) == SHIM_OK);
    assert(fourcc == FOURCC_P010 && planes == 2 && fds[0] == fds[1] && pitches[1] == pitches[0] && offsets[1] == pitches[0] * 184);
    uint8_t px[4];
    assert(pread(fds[0], px, 2, pitches[0] * 183 + 319 * 2) == 2 && px[1] == 63);
    assert(pread(fds[0], px, 4, offsets[1] + pitches[1] * 91 + 318 * 2) == 4 && px[1] == 102 && px[3] == 240);

    // The same picture as RGB, for a compositor that reads no YUV from memory.
    int32_t rgb = -1;
    uint32_t pitch = 0;
    uint64_t first = 0, again = 0, other = 0;
    assert(planck_nvdec_convert_rgb(d, (uint32_t)m[1], (uint32_t)m[2], 3, &rgb, &pitch, &first, why, sizeof why) == SHIM_OK);
    assert(pitch == 1280 && first != serial && pread(rgb, px, 4, pitch * 183 + 319 * 4) == 4);
    assert(px[0] <= 2 && px[1] <= 2 && px[2] >= 253 && px[3] == 255);
    planck_nvdec_release(d, (uint32_t)m[1], (uint32_t)m[2]);

    // The next one of this size goes into the same buffer. One of another size gets a new name.
    assert(decode(d, 320, 184, 2, 16, 128, 128) == SHIM_OK);
    assert(planck_nvdec_convert_rgb(d, (uint32_t)m[1], (uint32_t)m[2], 3, &rgb, &pitch, &again, why, sizeof why) == SHIM_OK && again == first);
    assert(pread(rgb, px, 4, 0) == 4 && px[2] == 0);
    planck_nvdec_release(d, (uint32_t)m[1], (uint32_t)m[2]);
    assert(decode(d, 640, 360, 0, 235, 128, 128) == SHIM_OK && m[3] == 0 && nv.decoders == 1);
    assert(planck_nvdec_convert_rgb(d, (uint32_t)m[1], (uint32_t)m[2], 3, &rgb, &pitch, &other, why, sizeof why) == SHIM_OK);
    assert(other != first && pitch == 2560 && pread(rgb, px, 4, pitch * 359 + 639 * 4) == 4 && px[0] == 255 && px[2] == 255);
    assert(planck_nvdec_convert_rgb(d, (uint32_t)m[1], (uint32_t)m[2], MAX_RGB, &rgb, &pitch, &other, why, sizeof why) == SHIM_INVALID);
    planck_nvdec_release(d, (uint32_t)m[1], (uint32_t)m[2]);

    // A window dragged through many sizes: old buffers make way, each picture whole.
    for (uint32_t i = 1; i <= 40; i++) {
        uint32_t w = 160 + i * 16, h = 80 + i * 8;
        assert(decode(d, w, h, 0, 90, 128, 128) == SHIM_OK && m[4] == w && m[5] == h);
        HostPool *p = &((NvdecSession *)(uintptr_t)d)->pools[m[1]];
        assert(p->width == w && p->height == h);
        planck_nvdec_release(d, (uint32_t)m[1], (uint32_t)m[2]);
    }
    // Pictures nobody gave back are refused more, never written over.
    for (uint32_t i = 0; i < MAX_POOLS; i++) assert(decode(d, 320 + i * 16, 80, 0, 90, 128, 128) == SHIM_OK);
    assert(decode(d, 960, 80, 0, 90, 128, 128) == SHIM_ERR && strstr((char *)why, "still in use"));
    planck_nvdec_close(d);
    assert(nv.contexts == 0 && nv.decoders == 0);
}

// Each driver is asked once a process, so each kind gets its own.
static void test_driver(const char *name, int hevc10, int av1, int devices, int old, uint32_t want) {
    pid_t p = fork();
    assert(p >= 0);
    if (!p) {
        nv.hevc10 = hevc10; nv.av1 = nv.av110 = av1; nv.devices = devices; missing_caps = old;
        uint32_t got = planck_nvdec_caps();
        if (got != want) fprintf(stderr, "%s: %x, want %x\n", name, got, want);
        _exit(got != want || nv.contexts != 0);
    }
    int st = 0;
    assert(waitpid(p, &st, 0) == p && WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

int main(void) {
    alarm(20);
    test_driver("everything", 1, 1, 1, 0, 0xf);
    test_driver("no AV1", 1, 0, 1, 0, 0x3);
    test_driver("8-bit HEVC only", 0, 0, 1, 0, 0x1);
    test_driver("no GPU", 1, 1, 0, 0, 0);
    test_driver("a driver that can't be asked", 1, 1, 1, 1, 0);
    test_colours();
    test_pictures();
    puts("ok: nvdec");
    return 0;
}
