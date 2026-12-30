// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// A stand-in for NVIDIA's libcuda and libnvcuvid: enough of both for
// nvdec_linux_shim.c, with pictures in plain memory instead of on a GPU.
// The struct offsets are nv-codec-headers' own, not the shim's.
// An access unit of the test's names its picture: 'F', width / 16, height / 8,
// bits above 8, Y, Cb, Cr. Any other takes its size from PLANCK_FAKE_NVDEC
// ("WxH") and its grey from a counter, so a real stream moves.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FAKE_SURFACES = 32 };
static struct {
    int hevc, hevc10, av1, av110; // what the GPU decodes
    int devices, contexts, decoders, mapped, pushes, copies, fail_create;
    uint8_t colour[FAKE_SURFACES][3];
    uint32_t width, height, depth, pitch, next;
    uint8_t *surface;
} nv = {.hevc = 1, .hevc10 = 1, .av1 = 1, .av110 = 1, .devices = 1};

typedef struct {
    void *user;
    int32_t (*sequence)(void *, void *), (*decode)(void *, void *), (*display)(void *, void *);
    uint32_t codec, width, height, depth;
} FakeParser;

#define AT(type, base, off) (*(type *)(void *)((uint8_t *)(base) + (off)))

int32_t cuInit(uint32_t f) { (void)f; return 0; }
int32_t cuDeviceGetCount(int32_t *n) { *n = nv.devices; return 0; }
int32_t cuDeviceGet(int32_t *d, int32_t i) { *d = i; return i < nv.devices ? 0 : 101; }
int32_t cuCtxCreate_v2(void **c, uint32_t f, int32_t d) { (void)f; (void)d; *c = &nv; nv.contexts++; nv.pushes++; return 0; }
int32_t cuCtxDestroy_v2(void *c) { (void)c; nv.contexts--; return 0; }
int32_t cuCtxPushCurrent_v2(void *c) { (void)c; nv.pushes++; return 0; }
int32_t cuCtxPopCurrent_v2(void **c) { *c = &nv; nv.pushes--; return 0; }
int32_t cuMemcpy2D_v2(const void *p) {
    const uint8_t *src = (const uint8_t *)(uintptr_t)AT(const uint64_t, p, 32);
    uint8_t *dst = (uint8_t *)(uintptr_t)AT(const uint64_t, p, 80);
    for (uint64_t y = 0; y < AT(const uint64_t, p, 120); y++) {
        memcpy(dst + y * AT(const uint64_t, p, 104), src + y * AT(const uint64_t, p, 48), AT(const uint64_t, p, 112));
    }
    nv.copies++;
    return 0;
}

int32_t cuvidGetDecoderCaps(void *p) {
    uint32_t codec = AT(uint32_t, p, 0), depth = AT(uint32_t, p, 8);
    if (AT(uint32_t, p, 4) != 1 || nv.contexts == 0) return 1;
    AT(uint8_t, p, 24) = (uint8_t)(codec == 8 ? (depth ? nv.hevc10 : nv.hevc) : codec == 11 ? (depth ? nv.av110 : nv.av1) : 0);
    return 0;
}
int32_t cuvidCtxLockCreate(void **l, void *c) { (void)c; *l = &nv; return 0; }
int32_t cuvidCtxLockDestroy(void *l) { (void)l; return 0; }

int32_t cuvidCreateVideoParser(void **out, void *p) {
    FakeParser *f = calloc(1, sizeof *f);
    if (!f) return 2;
    f->codec = AT(uint32_t, p, 0);
    f->user = AT(void *, p, 40);
    memcpy(&f->sequence, (uint8_t *)p + 48, sizeof f->sequence);
    memcpy(&f->decode, (uint8_t *)p + 56, sizeof f->decode);
    memcpy(&f->display, (uint8_t *)p + 64, sizeof f->display);
    *out = f;
    return 0;
}
int32_t cuvidDestroyVideoParser(void *p) { free(p); return 0; }

int32_t cuvidParseVideoData(void *parser, void *packet) {
    FakeParser *f = parser;
    const uint8_t *au = AT(const uint8_t *, packet, 16);
    uint32_t w = 0, h = 0, depth = 0, i = nv.next++ % FAKE_SURFACES;
    uint8_t colour[3] = {(uint8_t)(40 + nv.next * 3 % 160), 128, 128};
    if (AT(uint64_t, packet, 8) >= 7 && au[0] == 'F') {
        w = au[1] * 16u; h = au[2] * 8u; depth = au[3];
        memcpy(colour, au + 4, 3);
    } else {
        const char *size = getenv("PLANCK_FAKE_NVDEC");
        if (!size || sscanf(size, "%ux%u", &w, &h) != 2) return 0;
    }
    if (w != f->width || h != f->height || depth != f->depth) {
        uint8_t fmt[256] = {0};
        uint32_t coded = (h + 15) & ~15u;
        AT(uint32_t, fmt, 0) = f->codec;
        AT(uint8_t, fmt, 13) = (uint8_t)depth;
        AT(uint8_t, fmt, 15) = 4;
        AT(uint32_t, fmt, 16) = w;
        AT(uint32_t, fmt, 20) = coded;
        AT(int32_t, fmt, 32) = (int32_t)w;
        AT(int32_t, fmt, 36) = (int32_t)h;
        AT(uint32_t, fmt, 40) = 1;
        if (f->sequence(f->user, fmt) == 0) return 0;
        f->width = w; f->height = h; f->depth = depth;
    }
    memcpy(nv.colour[i], colour, 3);
    if (!f->decode(f->user, &i)) return 0;
    int32_t shown[8] = {(int32_t)i};
    f->display(f->user, shown);
    return 0;
}

int32_t cuvidCreateDecoder(void **out, void *info) {
    if (nv.fail_create) return 801;
    nv.width = (uint32_t)AT(uint64_t, info, 96);
    nv.height = (uint32_t)AT(uint64_t, info, 104);
    nv.depth = AT(uint32_t, info, 88) ? 2 : 1;
    nv.pitch = (nv.width * nv.depth + 511) & ~511u; // not the shim's own
    free(nv.surface);
    nv.surface = malloc((size_t)nv.pitch * (nv.height + (nv.height + 1) / 2));
    if (!nv.surface) return 2;
    nv.decoders++;
    *out = &nv;
    return 0;
}
int32_t cuvidDestroyDecoder(void *d) { (void)d; nv.decoders--; return 0; }
int32_t cuvidDecodePicture(void *d, void *pic) { (void)d; (void)pic; return 0; }

static void fake_fill(uint8_t *row, uint8_t a, uint8_t b) {
    for (uint32_t x = 0; x < (nv.width + 1) / 2 * 2; x++) {
        uint8_t v = x % 2 ? b : a;
        if (nv.depth == 2) { row[x * 2] = 0; row[x * 2 + 1] = v; } else row[x] = v;
    }
}
int32_t cuvidMapVideoFrame64(void *d, int32_t i, uint64_t *ptr, uint32_t *pitch, void *proc) {
    (void)d;
    if (!AT(int32_t, proc, 0) || nv.mapped) return 1;
    const uint8_t *c = nv.colour[i];
    for (uint32_t y = 0; y < nv.height; y++) fake_fill(nv.surface + (size_t)y * nv.pitch, c[0], c[0]);
    for (uint32_t y = 0; y < (nv.height + 1) / 2; y++) fake_fill(nv.surface + (size_t)(nv.height + y) * nv.pitch, c[1], c[2]);
    nv.mapped++;
    *ptr = (uint64_t)(uintptr_t)nv.surface;
    *pitch = nv.pitch;
    return 0;
}
int32_t cuvidUnmapVideoFrame64(void *d, uint64_t p) { (void)d; (void)p; nv.mapped--; return 0; }
