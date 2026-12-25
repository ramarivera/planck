// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

// Structured return codes shared with `blood/pkg/decode_nvdec/nvdec.blood`.
enum {
    SHIM_OK = 0,
    SHIM_NO_FRAME = 1,
    SHIM_ERR = -1,
    SHIM_NOT_AVAILABLE = -2,
    SHIM_UNSUPPORTED = -3,
    SHIM_INVALID = -4,
    SHIM_POOL_EXHAUSTED = -5,
};

// FFmpeg nv-codec-headers 13.0 struct sizes and offsets (matching
// `pkg/decode/nvdec/nvdec_linux.go`).
enum {
    PARSER_PARAMS_SIZE = 136,
    PP_MAX_SURFACES = 4,
    PP_ERROR_THRESHOLD = 12,
    PP_MAX_DELAY = 16,
    PP_USER_DATA = 40,
    PP_SEQUENCE = 48,
    PP_DECODE = 56,
    PP_DISPLAY = 64,

    FMT_CODEC = 0,
    FMT_BIT_DEPTH = 13,
    FMT_MIN_SURFACES = 15,
    FMT_CODED_WIDTH = 16,
    FMT_CODED_HEIGHT = 20,
    FMT_DISPLAY_AREA = 24,
    FMT_CHROMA_FORMAT = 40,

    CREATE_INFO_SIZE = 176,
    CI_WIDTH = 0,
    CI_HEIGHT = 8,
    CI_NUM_SURFACES = 16,
    CI_CODEC = 24,
    CI_CHROMA = 28,
    CI_FLAGS = 32,
    CI_BIT_DEPTH = 40,
    CI_MAX_WIDTH = 56,
    CI_MAX_HEIGHT = 64,
    CI_DISPLAY_AREA = 80,
    CI_OUTPUT_FORMAT = 88,
    CI_TARGET_WIDTH = 96,
    CI_TARGET_HEIGHT = 104,
    CI_OUTPUT_SURFACES = 112,
    CI_LOCK = 120,

    PROC_PARAMS_SIZE = 264,
    MEMCPY2D_SIZE = 128,

    CUDA_VIDEO_CODEC_HEVC = 8,
    CUDA_VIDEO_CODEC_AV1 = 11,

    SURFACE_NV12 = 0,
    SURFACE_P016 = 1,

    CREATE_PREFER_CUVID = 4,

    PKT_TIMESTAMP = 2,
    PKT_END_OF_PICTURE = 8,

    MEM_TYPE_HOST = 1,
    MEM_TYPE_DEVICE = 2,

    CODEC_HEVC = 2,
    CODEC_AV1 = 3,

    MAX_HOSTBUF_PER_POOL = 8,
    MAX_POOLS = 8,
    MAX_SHOWN = 32,
};

#define FOURCC_NV12 0x3231564eu
#define FOURCC_P010 0x30313050u
#define MODIFIER_LINEAR 0ULL

static void put_u32(uint8_t *b, size_t off, uint32_t v) { memcpy(b + off, &v, 4); }
static void put_i32(uint8_t *b, size_t off, int32_t v) { memcpy(b + off, &v, 4); }
static void put_i16(uint8_t *b, size_t off, int16_t v) { memcpy(b + off, &v, 2); }
static void put_u64(uint8_t *b, size_t off, uint64_t v) { memcpy(b + off, &v, 8); }
static void put_i64(uint8_t *b, size_t off, int64_t v) { memcpy(b + off, &v, 8); }

static uint8_t get_u8(const uint8_t *b, size_t off) { return b[off]; }
static uint32_t get_u32(const uint8_t *b, size_t off) {
    uint32_t v = 0;
    memcpy(&v, b + off, 4);
    return v;
}
static int32_t get_i32(const uint8_t *b, size_t off) {
    int32_t v = 0;
    memcpy(&v, b + off, 4);
    return v;
}

static void write_err(uint8_t *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf((char *)buf, cap, fmt, ap);
    va_end(ap);
    buf[cap - 1] = '\0';
}

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int create_memfd(const char *name) {
#if defined(SYS_memfd_create)
    return (int)syscall(SYS_memfd_create, name, (unsigned int)MFD_CLOEXEC);
#else
    (void)name;
    errno = ENOSYS;
    return -1;
#endif
}

typedef int32_t (*fn_cuInit)(uint32_t);
typedef int32_t (*fn_cuDeviceGetCount)(int32_t *);
typedef int32_t (*fn_cuDeviceGet)(int32_t *, int32_t);
typedef int32_t (*fn_cuCtxCreate_v2)(void **, uint32_t, int32_t);
typedef int32_t (*fn_cuCtxDestroy_v2)(void *);
typedef int32_t (*fn_cuCtxPushCurrent_v2)(void *);
typedef int32_t (*fn_cuCtxPopCurrent_v2)(void **);
typedef int32_t (*fn_cuMemcpy2D_v2)(const void *);

typedef int32_t (*fn_cuvidCreateVideoParser)(void **, void *);
typedef int32_t (*fn_cuvidParseVideoData)(void *, void *);
typedef int32_t (*fn_cuvidDestroyVideoParser)(void *);
typedef int32_t (*fn_cuvidCreateDecoder)(void **, void *);
typedef int32_t (*fn_cuvidDestroyDecoder)(void *);
typedef int32_t (*fn_cuvidDecodePicture)(void *, void *);
typedef int32_t (*fn_cuvidMapVideoFrame64)(void *, int32_t, uint64_t *, uint32_t *, void *);
typedef int32_t (*fn_cuvidUnmapVideoFrame64)(void *, uint64_t);
typedef int32_t (*fn_cuvidCtxLockCreate)(void **, void *);
typedef int32_t (*fn_cuvidCtxLockDestroy)(void *);

typedef struct {
    bool ok;
    int32_t status_code;
    char err_msg[256];

    fn_cuInit cuInit;
    fn_cuDeviceGetCount cuDeviceGetCount;
    fn_cuDeviceGet cuDeviceGet;
    fn_cuCtxCreate_v2 cuCtxCreate;
    fn_cuCtxDestroy_v2 cuCtxDestroy;
    fn_cuCtxPushCurrent_v2 cuCtxPush;
    fn_cuCtxPopCurrent_v2 cuCtxPop;
    fn_cuMemcpy2D_v2 cuMemcpy2D;

    fn_cuvidCreateVideoParser createParser;
    fn_cuvidParseVideoData parse;
    fn_cuvidDestroyVideoParser destroyParser;
    fn_cuvidCreateDecoder createDecoder;
    fn_cuvidDestroyDecoder destroyDecoder;
    fn_cuvidDecodePicture decodePicture;
    fn_cuvidMapVideoFrame64 mapFrame;
    fn_cuvidUnmapVideoFrame64 unmapFrame;
    fn_cuvidCtxLockCreate lockCreate;
    fn_cuvidCtxLockDestroy lockDestroy;
} NvdecLib;

static pthread_once_t g_nvdec_once = PTHREAD_ONCE_INIT;
static NvdecLib g_lib;
static atomic_uint_fast64_t g_serials = 1;

static bool load_sym(void *h, const char *name, void *dst_fn_ptr) {
    void *sym = dlsym(h, name);
    if (!sym) {
        return false;
    }
    memcpy(dst_fn_ptr, &sym, sizeof(void *));
    return true;
}

static void nvdec_load_once(void) {
    memset(&g_lib, 0, sizeof(g_lib));
    void *cuda = dlopen("libcuda.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!cuda) {
        g_lib.status_code = SHIM_NOT_AVAILABLE;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "no NVIDIA driver (libcuda.so.1: %s)", dlerror() ? dlerror() : "not found");
        return;
    }
    void *cuvid = dlopen("libnvcuvid.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!cuvid) {
        g_lib.status_code = SHIM_NOT_AVAILABLE;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "no NVDEC library (libnvcuvid.so.1: %s)", dlerror() ? dlerror() : "not found");
        return;
    }
    if (!load_sym(cuda, "cuInit", &g_lib.cuInit) ||
        !load_sym(cuda, "cuDeviceGetCount", &g_lib.cuDeviceGetCount) ||
        !load_sym(cuda, "cuDeviceGet", &g_lib.cuDeviceGet) ||
        !load_sym(cuda, "cuCtxCreate_v2", &g_lib.cuCtxCreate) ||
        !load_sym(cuda, "cuCtxDestroy_v2", &g_lib.cuCtxDestroy) ||
        !load_sym(cuda, "cuCtxPushCurrent_v2", &g_lib.cuCtxPush) ||
        !load_sym(cuda, "cuCtxPopCurrent_v2", &g_lib.cuCtxPop) ||
        !load_sym(cuda, "cuMemcpy2D_v2", &g_lib.cuMemcpy2D) ||
        !load_sym(cuvid, "cuvidCreateVideoParser", &g_lib.createParser) ||
        !load_sym(cuvid, "cuvidParseVideoData", &g_lib.parse) ||
        !load_sym(cuvid, "cuvidDestroyVideoParser", &g_lib.destroyParser) ||
        !load_sym(cuvid, "cuvidCreateDecoder", &g_lib.createDecoder) ||
        !load_sym(cuvid, "cuvidDestroyDecoder", &g_lib.destroyDecoder) ||
        !load_sym(cuvid, "cuvidDecodePicture", &g_lib.decodePicture) ||
        !load_sym(cuvid, "cuvidMapVideoFrame64", &g_lib.mapFrame) ||
        !load_sym(cuvid, "cuvidUnmapVideoFrame64", &g_lib.unmapFrame) ||
        !load_sym(cuvid, "cuvidCtxLockCreate", &g_lib.lockCreate) ||
        !load_sym(cuvid, "cuvidCtxLockDestroy", &g_lib.lockDestroy)) {
        g_lib.status_code = SHIM_NOT_AVAILABLE;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "missing required CUDA/NVDEC symbol");
        return;
    }
    int32_t cr = g_lib.cuInit(0);
    if (cr != 0) {
        g_lib.status_code = SHIM_NOT_AVAILABLE;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "cuInit failed: CUDA error %d", cr);
        return;
    }
    g_lib.ok = true;
    g_lib.status_code = SHIM_OK;
}

static int32_t ensure_loaded(uint8_t *err_buf, size_t err_cap) {
    pthread_once(&g_nvdec_once, nvdec_load_once);
    if (!g_lib.ok) {
        write_err(err_buf, err_cap, "%s", g_lib.err_msg);
        return g_lib.status_code;
    }
    return SHIM_OK;
}

typedef struct {
    bool allocated;
    bool busy;
    int fd;
    uint8_t *mem;
    size_t mem_size;
    uint32_t pitch;
    uint32_t chroma_off;
    uint64_t serial;
} HostSlot;

typedef struct {
    bool active;
    uint32_t fourcc;
    uint32_t width;
    uint32_t height;
    HostSlot slots[MAX_HOSTBUF_PER_POOL];
} HostPool;

typedef struct {
    void *ctx;
    void *lock;
    void *parser;
    void *dec;

    uint32_t width;
    uint32_t height;
    uint32_t coded_w;
    uint32_t coded_h;
    bool ten_bit;
    uint32_t surfaces;
    bool created;

    HostPool pools[MAX_POOLS];
    uint32_t num_pools;
    uint32_t active_pool;

    int32_t shown[MAX_SHOWN];
    uint32_t num_shown;
    bool has_cb_err;
    char cb_err[256];

    uint8_t packet[32];
    uint8_t proc[PROC_PARAMS_SIZE];
    uint8_t copy2d[MEMCPY2D_SIZE];
} NvdecSession;

static int32_t host_pool_get(HostPool *p, uint32_t *out_slot, uint8_t *err_buf, size_t err_cap) {
    for (uint32_t i = 0; i < MAX_HOSTBUF_PER_POOL; i++) {
        if (p->slots[i].allocated && !p->slots[i].busy) {
            p->slots[i].busy = true;
            *out_slot = i;
            return SHIM_OK;
        }
    }
    for (uint32_t i = 0; i < MAX_HOSTBUF_PER_POOL; i++) {
        if (!p->slots[i].allocated) {
            uint32_t bpp = (p->fourcc == FOURCC_P010) ? 2u : 1u;
            uint32_t pitch = (p->width * bpp + 255u) & ~255u;
            uint32_t ch = (p->height + 1u) / 2u;
            size_t total = (size_t)pitch * (size_t)(p->height + ch);
            int fd = create_memfd("planck-nvdec-picture");
            if (fd < 0) {
                write_err(err_buf, err_cap, "nvdec: memfd_create failed (errno=%d)", errno);
                return SHIM_ERR;
            }
            if (ftruncate(fd, (off_t)total) != 0) {
                int e = errno;
                close(fd);
                write_err(err_buf, err_cap, "nvdec: ftruncate failed (errno=%d)", e);
                return SHIM_ERR;
            }
            void *mem = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (mem == MAP_FAILED) {
                int e = errno;
                close(fd);
                write_err(err_buf, err_cap, "nvdec: mmap failed (errno=%d)", e);
                return SHIM_ERR;
            }
            p->slots[i].allocated = true;
            p->slots[i].busy = true;
            p->slots[i].fd = fd;
            p->slots[i].mem = (uint8_t *)mem;
            p->slots[i].mem_size = total;
            p->slots[i].pitch = pitch;
            p->slots[i].chroma_off = pitch * p->height;
            p->slots[i].serial = (uint64_t)atomic_fetch_add(&g_serials, 1);
            *out_slot = i;
            return SHIM_OK;
        }
    }
    write_err(err_buf, err_cap, "nvdec: hostbuf: every picture buffer is in use");
    return SHIM_POOL_EXHAUSTED;
}

static void host_pool_close(HostPool *p) {
    if (!p->active) {
        return;
    }
    for (uint32_t i = 0; i < MAX_HOSTBUF_PER_POOL; i++) {
        if (p->slots[i].allocated) {
            if (p->slots[i].mem) {
                munmap(p->slots[i].mem, p->slots[i].mem_size);
            }
            if (p->slots[i].fd >= 0) {
                close(p->slots[i].fd);
            }
            memset(&p->slots[i], 0, sizeof(HostSlot));
        }
    }
    p->active = false;
}

static int on_sequence_cb(void *user, void *format_ptr) {
    NvdecSession *d = (NvdecSession *)user;
    const uint8_t *fmt = (const uint8_t *)format_ptr;
    if (!d || !fmt) {
        return 0;
    }
    uint32_t coded_w = get_u32(fmt, FMT_CODED_WIDTH);
    uint32_t coded_h = get_u32(fmt, FMT_CODED_HEIGHT);
    int32_t left = get_i32(fmt, FMT_DISPLAY_AREA);
    int32_t top = get_i32(fmt, FMT_DISPLAY_AREA + 4);
    int32_t right = get_i32(fmt, FMT_DISPLAY_AREA + 8);
    int32_t bottom = get_i32(fmt, FMT_DISPLAY_AREA + 12);
    uint8_t bit_depth = get_u8(fmt, FMT_BIT_DEPTH);
    bool ten_bit = bit_depth > 0;
    uint32_t width = (right > left) ? (uint32_t)(right - left) : coded_w;
    uint32_t height = (bottom > top) ? (uint32_t)(bottom - top) : coded_h;
    uint32_t surfaces = (uint32_t)get_u8(fmt, FMT_MIN_SURFACES) + 3u;

    if (d->created && coded_w == d->coded_w && coded_h == d->coded_h &&
        ten_bit == d->ten_bit && width == d->width && height == d->height) {
        return (int)d->surfaces;
    }
    if (d->dec) {
        g_lib.destroyDecoder(d->dec);
        d->dec = NULL;
        d->created = false;
    }

    uint8_t info[CREATE_INFO_SIZE];
    memset(info, 0, sizeof(info));
    put_u64(info, CI_WIDTH, coded_w);
    put_u64(info, CI_HEIGHT, coded_h);
    put_u64(info, CI_NUM_SURFACES, surfaces);
    put_u32(info, CI_CODEC, get_u32(fmt, FMT_CODEC));
    put_u32(info, CI_CHROMA, get_u32(fmt, FMT_CHROMA_FORMAT));
    put_u64(info, CI_FLAGS, CREATE_PREFER_CUVID);
    put_u64(info, CI_BIT_DEPTH, bit_depth);
    put_u64(info, CI_MAX_WIDTH, coded_w);
    put_u64(info, CI_MAX_HEIGHT, coded_h);
    put_i16(info, CI_DISPLAY_AREA, (int16_t)left);
    put_i16(info, CI_DISPLAY_AREA + 2, (int16_t)top);
    put_i16(info, CI_DISPLAY_AREA + 4, (int16_t)right);
    put_i16(info, CI_DISPLAY_AREA + 6, (int16_t)bottom);
    put_u32(info, CI_OUTPUT_FORMAT, ten_bit ? SURFACE_P016 : SURFACE_NV12);
    put_u64(info, CI_TARGET_WIDTH, width);
    put_u64(info, CI_TARGET_HEIGHT, height);
    put_u64(info, CI_OUTPUT_SURFACES, 2);
    put_u64(info, CI_LOCK, (uint64_t)(uintptr_t)d->lock);

    int32_t r = g_lib.createDecoder(&d->dec, info);
    if (r != 0) {
        d->has_cb_err = true;
        snprintf(d->cb_err, sizeof(d->cb_err), "nvdec: cuvidCreateDecoder %ux%u (10-bit %d): CUDA error %d",
                 coded_w, coded_h, ten_bit ? 1 : 0, r);
        return 0;
    }
    d->coded_w = coded_w;
    d->coded_h = coded_h;
    d->ten_bit = ten_bit;
    d->width = width;
    d->height = height;
    d->surfaces = surfaces;
    d->created = true;

    uint32_t fourcc = ten_bit ? FOURCC_P010 : FOURCC_NV12;
    if (d->num_pools == 0 ||
        d->pools[d->active_pool].fourcc != fourcc ||
        d->pools[d->active_pool].width != width ||
        d->pools[d->active_pool].height != height) {
        if (d->num_pools < MAX_POOLS) {
            uint32_t idx = d->num_pools++;
            memset(&d->pools[idx], 0, sizeof(HostPool));
            d->pools[idx].active = true;
            d->pools[idx].fourcc = fourcc;
            d->pools[idx].width = width;
            d->pools[idx].height = height;
            d->active_pool = idx;
        }
    }
    return (int)surfaces;
}

static int on_decode_cb(void *user, void *pic) {
    NvdecSession *d = (NvdecSession *)user;
    if (!d || !d->dec) {
        return 0;
    }
    int32_t r = g_lib.decodePicture(d->dec, pic);
    if (r != 0) {
        d->has_cb_err = true;
        snprintf(d->cb_err, sizeof(d->cb_err), "nvdec: cuvidDecodePicture: CUDA error %d", r);
        return 0;
    }
    return 1;
}

static int on_display_cb(void *user, void *disp_info) {
    NvdecSession *d = (NvdecSession *)user;
    if (!d) {
        return 0;
    }
    if (disp_info && d->num_shown < MAX_SHOWN) {
        d->shown[d->num_shown++] = get_i32((const uint8_t *)disp_info, 0);
    }
    return 1;
}

static void destroy_session(NvdecSession *d) {
    if (!d) {
        return;
    }
    if (d->parser) {
        g_lib.destroyParser(d->parser);
        d->parser = NULL;
    }
    if (d->dec) {
        void *popped = NULL;
        g_lib.cuCtxPush(d->ctx);
        g_lib.destroyDecoder(d->dec);
        g_lib.cuCtxPop(&popped);
        d->dec = NULL;
    }
    if (d->lock) {
        g_lib.lockDestroy(d->lock);
        d->lock = NULL;
    }
    if (d->ctx) {
        g_lib.cuCtxDestroy(d->ctx);
        d->ctx = NULL;
    }
    for (uint32_t i = 0; i < d->num_pools; i++) {
        host_pool_close(&d->pools[i]);
    }
    free(d);
}

int32_t planck_nvdec_available(
    uint32_t *out_dev_count,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (out_dev_count) *out_dev_count = 0;
    int32_t rc = ensure_loaded(err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    int32_t count = 0;
    int32_t cr = g_lib.cuDeviceGetCount(&count);
    if (cr != 0 || count <= 0) {
        write_err(err_buf, err_cap, "nvdec: no CUDA device");
        return SHIM_NOT_AVAILABLE;
    }
    if (out_dev_count) *out_dev_count = (uint32_t)count;
    return SHIM_OK;
}

uint64_t planck_nvdec_open(
    uint32_t codec,
    uint8_t *err_buf,
    size_t err_cap
) {
    uint32_t cu_codec = 0;
    if (codec == CODEC_HEVC) {
        cu_codec = CUDA_VIDEO_CODEC_HEVC;
    } else if (codec == CODEC_AV1) {
        cu_codec = CUDA_VIDEO_CODEC_AV1;
    } else {
        write_err(err_buf, err_cap, "nvdec: unsupported codec %u", codec);
        return 0;
    }
    uint32_t dev_count = 0;
    if (planck_nvdec_available(&dev_count, err_buf, err_cap) != SHIM_OK) {
        return 0;
    }

    int32_t dev = 0;
    int32_t cr = g_lib.cuDeviceGet(&dev, 0);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvdec: cuDeviceGet: CUDA error %d", cr);
        return 0;
    }
    NvdecSession *d = (NvdecSession *)calloc(1, sizeof(NvdecSession));
    if (!d) {
        write_err(err_buf, err_cap, "nvdec: out of memory");
        return 0;
    }
    cr = g_lib.cuCtxCreate(&d->ctx, 0, dev);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvdec: cuCtxCreate: CUDA error %d", cr);
        free(d);
        return 0;
    }
    void *popped = NULL;
    g_lib.cuCtxPop(&popped);

    cr = g_lib.lockCreate(&d->lock, d->ctx);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvdec: cuvidCtxLockCreate: CUDA error %d", cr);
        destroy_session(d);
        return 0;
    }

    uint8_t params[PARSER_PARAMS_SIZE];
    memset(params, 0, sizeof(params));
    put_u32(params, 0, cu_codec);
    put_u32(params, PP_MAX_SURFACES, 1);
    put_u32(params, PP_ERROR_THRESHOLD, 100);
    put_u32(params, PP_MAX_DELAY, 0);
    put_u64(params, PP_USER_DATA, (uint64_t)(uintptr_t)d);
    void *seq_p = NULL, *dec_p = NULL, *disp_p = NULL;
    int (*seq_fn)(void *, void *) = on_sequence_cb;
    int (*dec_fn)(void *, void *) = on_decode_cb;
    int (*disp_fn)(void *, void *) = on_display_cb;
    memcpy(&seq_p, &seq_fn, sizeof(void *));
    memcpy(&dec_p, &dec_fn, sizeof(void *));
    memcpy(&disp_p, &disp_fn, sizeof(void *));
    put_u64(params, PP_SEQUENCE, (uint64_t)(uintptr_t)seq_p);
    put_u64(params, PP_DECODE, (uint64_t)(uintptr_t)dec_p);
    put_u64(params, PP_DISPLAY, (uint64_t)(uintptr_t)disp_p);

    cr = g_lib.createParser(&d->parser, params);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvdec: cuvidCreateVideoParser: CUDA error %d", cr);
        destroy_session(d);
        return 0;
    }
    return (uint64_t)(uintptr_t)d;
}

static int32_t copy_plane_d2h(NvdecSession *d, uint64_t src_dev, uint64_t src_pitch, uint8_t *dst, uint32_t dst_pitch, uint32_t width_bytes, uint32_t rows, uint8_t *err_buf, size_t err_cap) {
    memset(d->copy2d, 0, sizeof(d->copy2d));
    put_u32(d->copy2d, 16, MEM_TYPE_DEVICE);
    put_u64(d->copy2d, 32, src_dev);
    put_u64(d->copy2d, 48, src_pitch);
    put_u32(d->copy2d, 72, MEM_TYPE_HOST);
    put_u64(d->copy2d, 80, (uint64_t)(uintptr_t)dst);
    put_u64(d->copy2d, 104, (uint64_t)dst_pitch);
    put_u64(d->copy2d, 112, (uint64_t)width_bytes);
    put_u64(d->copy2d, 120, (uint64_t)rows);
    int32_t r = g_lib.cuMemcpy2D(d->copy2d);
    if (r != 0) {
        write_err(err_buf, err_cap, "nvdec: cuMemcpy2D: CUDA error %d", r);
        return SHIM_ERR;
    }
    return SHIM_OK;
}

// out_frame_meta (7 u64s):
// [0] surface_id (serial)
// [1] pool_idx
// [2] slot
// [3] ten_bit (0=NV12, 1=P010)
// [4] width
// [5] height
// [6] latency_ns
int32_t planck_nvdec_decode(
    uint64_t handle,
    const uint8_t *au,
    size_t au_len,
    int64_t pts,
    uint64_t *out_frame_meta,
    size_t meta_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    NvdecSession *d = (NvdecSession *)(uintptr_t)handle;
    if (!d || !d->parser) {
        write_err(err_buf, err_cap, "nvdec: decoder is closed");
        return SHIM_ERR;
    }
    if (!au || au_len == 0) {
        return SHIM_NO_FRAME;
    }
    uint64_t start_ns = now_ns();
    void *popped = NULL;
    g_lib.cuCtxPush(d->ctx);

    d->num_shown = 0;
    d->has_cb_err = false;
    memset(d->packet, 0, sizeof(d->packet));
    put_u64(d->packet, 0, PKT_END_OF_PICTURE | PKT_TIMESTAMP);
    put_u64(d->packet, 8, (uint64_t)au_len);
    put_u64(d->packet, 16, (uint64_t)(uintptr_t)au);
    put_i64(d->packet, 24, pts);

    int32_t r = g_lib.parse(d->parser, d->packet);
    if (d->has_cb_err) {
        g_lib.cuCtxPop(&popped);
        write_err(err_buf, err_cap, "%s", d->cb_err);
        return SHIM_ERR;
    }
    if (r != 0) {
        g_lib.cuCtxPop(&popped);
        write_err(err_buf, err_cap, "nvdec: cuvidParseVideoData: CUDA error %d", r);
        return SHIM_ERR;
    }
    if (d->num_shown == 0) {
        g_lib.cuCtxPop(&popped);
        return SHIM_NO_FRAME;
    }

    int32_t pic_idx = d->shown[d->num_shown - 1];
    HostPool *pool = &d->pools[d->active_pool];
    uint32_t slot_idx = 0;
    int32_t prc = host_pool_get(pool, &slot_idx, err_buf, err_cap);
    if (prc != SHIM_OK) {
        g_lib.cuCtxPop(&popped);
        return prc;
    }

    memset(d->proc, 0, sizeof(d->proc));
    put_i32(d->proc, 0, 1); // progressive_frame
    uint64_t dev_ptr = 0;
    uint32_t pitch = 0;
    r = g_lib.mapFrame(d->dec, pic_idx, &dev_ptr, &pitch, d->proc);
    if (r != 0) {
        pool->slots[slot_idx].busy = false;
        g_lib.cuCtxPop(&popped);
        write_err(err_buf, err_cap, "nvdec: cuvidMapVideoFrame64: CUDA error %d", r);
        return SHIM_ERR;
    }

    HostSlot *sl = &pool->slots[slot_idx];
    uint32_t bytes = d->ten_bit ? 2u : 1u;
    int32_t crc = copy_plane_d2h(d, dev_ptr, pitch, sl->mem, sl->pitch, d->width * bytes, d->height, err_buf, err_cap);
    if (crc == SHIM_OK) {
        crc = copy_plane_d2h(
            d,
            dev_ptr + (uint64_t)pitch * (uint64_t)d->height,
            pitch,
            sl->mem + sl->chroma_off,
            sl->pitch,
            ((d->width + 1u) / 2u) * 2u * bytes,
            (d->height + 1u) / 2u,
            err_buf,
            err_cap
        );
    }
    g_lib.unmapFrame(d->dec, dev_ptr);
    g_lib.cuCtxPop(&popped);

    if (crc != SHIM_OK) {
        sl->busy = false;
        return crc;
    }

    if (out_frame_meta && meta_len >= 7) {
        out_frame_meta[0] = sl->serial;
        out_frame_meta[1] = (uint64_t)d->active_pool;
        out_frame_meta[2] = (uint64_t)slot_idx;
        out_frame_meta[3] = d->ten_bit ? 1ULL : 0ULL;
        out_frame_meta[4] = (uint64_t)d->width;
        out_frame_meta[5] = (uint64_t)d->height;
        out_frame_meta[6] = now_ns() - start_ns;
    }
    return SHIM_OK;
}

static HostSlot *lookup_slot(NvdecSession *d, uint32_t pool_idx, uint32_t slot, HostPool **out_pool) {
    if (!d || pool_idx >= d->num_pools || slot >= MAX_HOSTBUF_PER_POOL) {
        return NULL;
    }
    HostPool *p = &d->pools[pool_idx];
    if (!p->active || !p->slots[slot].allocated) {
        return NULL;
    }
    if (out_pool) *out_pool = p;
    return &p->slots[slot];
}

int32_t planck_nvdec_export_dmabuf(
    uint64_t handle,
    uint32_t pool_idx,
    uint32_t slot,
    uint32_t *out_fourcc,
    uint64_t *out_modifier,
    uint32_t *out_planes,
    int32_t *out_fds,
    size_t fds_len,
    uint32_t *out_offsets,
    size_t offsets_len,
    uint32_t *out_pitches,
    size_t pitches_len,
    uint64_t *out_serial,
    uint8_t *err_buf,
    size_t err_cap
) {
    NvdecSession *d = (NvdecSession *)(uintptr_t)handle;
    HostPool *p = NULL;
    HostSlot *sl = lookup_slot(d, pool_idx, slot, &p);
    if (!sl) {
        write_err(err_buf, err_cap, "nvdec: invalid surface slot");
        return SHIM_INVALID;
    }
    if (out_fourcc) *out_fourcc = p->fourcc;
    if (out_modifier) *out_modifier = MODIFIER_LINEAR;
    if (out_planes) *out_planes = 2u;
    if (out_fds && fds_len >= 4) {
        out_fds[0] = sl->fd;
        out_fds[1] = sl->fd;
        out_fds[2] = -1;
        out_fds[3] = -1;
    }
    if (out_offsets && offsets_len >= 4) {
        out_offsets[0] = 0u;
        out_offsets[1] = sl->chroma_off;
        out_offsets[2] = 0u;
        out_offsets[3] = 0u;
    }
    if (out_pitches && pitches_len >= 4) {
        out_pitches[0] = sl->pitch;
        out_pitches[1] = sl->pitch;
        out_pitches[2] = 0u;
        out_pitches[3] = 0u;
    }
    if (out_serial) *out_serial = sl->serial;
    return SHIM_OK;
}

int32_t planck_nvdec_readback_yuv(
    uint64_t handle,
    uint32_t pool_idx,
    uint32_t slot,
    uint32_t vis_w,
    uint32_t vis_h,
    uint8_t *dst,
    size_t dst_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    NvdecSession *d = (NvdecSession *)(uintptr_t)handle;
    HostPool *p = NULL;
    HostSlot *sl = lookup_slot(d, pool_idx, slot, &p);
    if (!sl || !dst) {
        write_err(err_buf, err_cap, "nvdec: invalid surface slot");
        return SHIM_INVALID;
    }
    uint32_t bpp = (p->fourcc == FOURCC_P010) ? 2u : 1u;
    size_t row_y = (size_t)vis_w * bpp;
    size_t row_c = (size_t)((vis_w + 1u) / 2u) * 2u * bpp;
    size_t rows_c = (size_t)((vis_h + 1u) / 2u);
    size_t need = row_y * vis_h + row_c * rows_c;
    if (dst_len < need) {
        write_err(err_buf, err_cap, "nvdec: yuv destination too small");
        return SHIM_INVALID;
    }
    for (uint32_t y = 0; y < vis_h; y++) {
        memcpy(dst + (size_t)y * row_y, sl->mem + (size_t)y * sl->pitch, row_y);
    }
    uint8_t *dst_c = dst + row_y * vis_h;
    const uint8_t *src_c = sl->mem + sl->chroma_off;
    for (size_t y = 0; y < rows_c; y++) {
        memcpy(dst_c + y * row_c, src_c + y * sl->pitch, row_c);
    }
    return SHIM_OK;
}

static uint8_t clamp_u8(int32_t v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

int32_t planck_nvdec_readback_bgra(
    uint64_t handle,
    uint32_t pool_idx,
    uint32_t slot,
    uint32_t vis_w,
    uint32_t vis_h,
    uint8_t *dst,
    size_t dst_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    NvdecSession *d = (NvdecSession *)(uintptr_t)handle;
    HostPool *p = NULL;
    HostSlot *sl = lookup_slot(d, pool_idx, slot, &p);
    if (!sl || !dst) {
        write_err(err_buf, err_cap, "nvdec: invalid surface slot");
        return SHIM_INVALID;
    }
    size_t need = (size_t)vis_w * (size_t)vis_h * 4u;
    if (dst_len < need) {
        write_err(err_buf, err_cap, "nvdec: bgra destination too small");
        return SHIM_INVALID;
    }
    bool p010 = (p->fourcc == FOURCC_P010);
    const uint8_t *luma = sl->mem;
    const uint8_t *chroma = sl->mem + sl->chroma_off;
    for (uint32_t y = 0; y < vis_h; y++) {
        const uint8_t *yrow = luma + (size_t)y * sl->pitch;
        const uint8_t *crow = chroma + (size_t)(y >> 1) * sl->pitch;
        uint8_t *out = dst + (size_t)y * (size_t)vis_w * 4u;
        for (uint32_t x = 0; x < vis_w; x++) {
            int32_t Y, U, V;
            if (p010) {
                uint16_t y16 = 0, u16 = 0, v16 = 0;
                memcpy(&y16, yrow + (size_t)x * 2u, 2);
                memcpy(&u16, crow + (size_t)(x & ~1u) * 2u, 2);
                memcpy(&v16, crow + (size_t)(x & ~1u) * 2u + 2u, 2);
                Y = (int32_t)(y16 >> 8);
                U = (int32_t)(u16 >> 8);
                V = (int32_t)(v16 >> 8);
            } else {
                Y = (int32_t)yrow[x];
                U = (int32_t)crow[x & ~1u];
                V = (int32_t)crow[(x & ~1u) + 1u];
            }
            // BT.709 limited-range YUV -> RGB
            int32_t c = Y - 16;
            int32_t d_u = U - 128;
            int32_t e_v = V - 128;
            int32_t r = (298 * c + 459 * e_v + 128) >> 8;
            int32_t g = (298 * c - 55 * d_u - 136 * e_v + 128) >> 8;
            int32_t b = (298 * c + 541 * d_u + 128) >> 8;
            out[(size_t)x * 4u + 0u] = clamp_u8(b);
            out[(size_t)x * 4u + 1u] = clamp_u8(g);
            out[(size_t)x * 4u + 2u] = clamp_u8(r);
            out[(size_t)x * 4u + 3u] = 255u;
        }
    }
    return SHIM_OK;
}

int32_t planck_nvdec_release(uint64_t handle, uint32_t pool_idx, uint32_t slot) {
    NvdecSession *d = (NvdecSession *)(uintptr_t)handle;
    HostSlot *sl = lookup_slot(d, pool_idx, slot, NULL);
    if (!sl) {
        return SHIM_INVALID;
    }
    sl->busy = false;
    return SHIM_OK;
}

void planck_nvdec_close(uint64_t handle) {
    NvdecSession *d = (NvdecSession *)(uintptr_t)handle;
    destroy_session(d);
}
