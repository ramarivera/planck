// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Linux NVENC: libcuda.so.1 and libnvidia-encode.so.1 loaded at run time.
// Pictures come from memory or a linear DMA-BUF and go up to one CUDA buffer
// (port of pkg/encode/nvenc/nvenc_linux.go).

#define _POSIX_C_SOURCE 200809L

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "nvenc_open.h"
#include "nvenc_picture.h"
#include "nvenc_no_d3d11.h"

enum {
    CUDA_MEM_HOST = 1,
    CUDA_MEM_DEVICE = 2,
    MEMCPY2D_SIZE = 128,
};

#define FOURCC_NV12 0x3231564eu
#define FOURCC_P010 0x30313050u
#define FOURCC_XRGB8888 0x34325258u
#define FOURCC_ARGB8888 0x34325241u
#define FOURCC_XBGR8888 0x34324258u
#define FOURCC_ABGR8888 0x34324241u
#define FOURCC_ABGR2101010 0x30334241u
#define FOURCC_XBGR2101010 0x30334258u

#define MODIFIER_LINEAR 0ULL
#define MODIFIER_INVALID 0x00ffffffffffffffULL

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void yield_thread(void) { sched_yield(); }

// Linux NVENC has no completion events: the bitstream lock waits.
static int32_t wait_picture(void *event) {
    (void)event;
    return SHIM_OK;
}

// CUDA driver entry points.
typedef int32_t (*fn_cuInit)(uint32_t);
typedef int32_t (*fn_cuDeviceGetCount)(int32_t *);
typedef int32_t (*fn_cuDeviceGet)(int32_t *, int32_t);
typedef int32_t (*fn_cuDeviceGetName)(char *, int32_t, int32_t);
typedef int32_t (*fn_cuDeviceGetPCIBusId)(char *, int32_t, int32_t);
typedef int32_t (*fn_cuDeviceTotalMem_v2)(size_t *, int32_t);
typedef int32_t (*fn_cuCtxCreate_v2)(void **, uint32_t, int32_t);
typedef int32_t (*fn_cuCtxDestroy_v2)(void *);
typedef int32_t (*fn_cuCtxPushCurrent_v2)(void *);
typedef int32_t (*fn_cuCtxPopCurrent_v2)(void **);
typedef int32_t (*fn_cuMemAllocPitch_v2)(uint64_t *, size_t *, size_t, size_t, uint32_t);
typedef int32_t (*fn_cuMemFree_v2)(uint64_t);
typedef int32_t (*fn_cuMemcpy2D_v2)(const void *);

typedef struct {
    int32_t status;
    char err_msg[256];
    fn_cuInit cuInit;
    fn_cuDeviceGetCount cuDeviceGetCount;
    fn_cuDeviceGet cuDeviceGet;
    fn_cuDeviceGetName cuDeviceGetName;
    fn_cuDeviceGetPCIBusId cuDeviceGetPCIBusId;
    fn_cuDeviceTotalMem_v2 cuDeviceTotalMem;
    fn_cuCtxCreate_v2 cuCtxCreate;
    fn_cuCtxDestroy_v2 cuCtxDestroy;
    fn_cuCtxPushCurrent_v2 cuCtxPush;
    fn_cuCtxPopCurrent_v2 cuCtxPop;
    fn_cuMemAllocPitch_v2 cuMemAllocPitch;
    fn_cuMemFree_v2 cuMemFree;
    fn_cuMemcpy2D_v2 cuMemcpy2D;
} CudaLib;

static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static CudaLib g_lib;

static bool load_sym(void *h, const char *name, void *dst_fn_ptr) {
    void *sym = dlsym(h, name);
    if (!sym) {
        return false;
    }
    memcpy(dst_fn_ptr, &sym, sizeof(void *));
    return true;
}

static void load_once(void) {
    memset(&g_lib, 0, sizeof(g_lib));
    g_lib.status = SHIM_NOT_AVAILABLE;
    void *cuda = dlopen("libcuda.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!cuda) {
        const char *why = dlerror();
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "no NVIDIA driver (libcuda.so.1: %s)", why ? why : "not found");
        return;
    }
    void *nv = dlopen("libnvidia-encode.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!nv) {
        const char *why = dlerror();
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "no NVENC library (libnvidia-encode.so.1: %s)", why ? why : "not found");
        return;
    }
    fn_NvEncodeAPIGetMaxSupportedVersion get_max = NULL;
    fn_NvEncodeAPICreateInstance create = NULL;
    if (!load_sym(nv, "NvEncodeAPIGetMaxSupportedVersion", &get_max) ||
        !load_sym(nv, "NvEncodeAPICreateInstance", &create) ||
        !load_sym(cuda, "cuInit", &g_lib.cuInit) ||
        !load_sym(cuda, "cuDeviceGetCount", &g_lib.cuDeviceGetCount) ||
        !load_sym(cuda, "cuDeviceGet", &g_lib.cuDeviceGet) ||
        !load_sym(cuda, "cuDeviceGetName", &g_lib.cuDeviceGetName) ||
        !load_sym(cuda, "cuDeviceGetPCIBusId", &g_lib.cuDeviceGetPCIBusId) ||
        !load_sym(cuda, "cuDeviceTotalMem_v2", &g_lib.cuDeviceTotalMem) ||
        !load_sym(cuda, "cuCtxCreate_v2", &g_lib.cuCtxCreate) ||
        !load_sym(cuda, "cuCtxDestroy_v2", &g_lib.cuCtxDestroy) ||
        !load_sym(cuda, "cuCtxPushCurrent_v2", &g_lib.cuCtxPush) ||
        !load_sym(cuda, "cuCtxPopCurrent_v2", &g_lib.cuCtxPop) ||
        !load_sym(cuda, "cuMemAllocPitch_v2", &g_lib.cuMemAllocPitch) ||
        !load_sym(cuda, "cuMemFree_v2", &g_lib.cuMemFree) ||
        !load_sym(cuda, "cuMemcpy2D_v2", &g_lib.cuMemcpy2D)) {
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "missing required CUDA/NVENC symbol");
        return;
    }
    int32_t cr = g_lib.cuInit(0);
    if (cr != 0) {
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "cuInit failed: CUDA error %d", cr);
        return;
    }
    g_lib.status = nv_load_table(get_max, create, g_lib.err_msg, sizeof(g_lib.err_msg));
}

static int32_t ensure_loaded(uint8_t *err_buf, size_t err_cap) {
    pthread_once(&g_once, load_once);
    if (g_lib.status != SHIM_OK) {
        write_err(err_buf, err_cap, "%s", g_lib.err_msg);
    }
    return g_lib.status;
}

int32_t planck_nvenc_available(
    uint32_t *out_major,
    uint32_t *out_minor,
    uint32_t *out_dev_count,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (out_major) *out_major = 0;
    if (out_minor) *out_minor = 0;
    if (out_dev_count) *out_dev_count = 0;
    int32_t rc = ensure_loaded(err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    int32_t count = 0;
    int32_t cr = g_lib.cuDeviceGetCount(&count);
    if (cr != 0 || count <= 0) {
        write_err(err_buf, err_cap, "nvenc: no CUDA device (rc=%d count=%d)", cr, count);
        return SHIM_NOT_AVAILABLE;
    }
    if (out_major) *out_major = g_api.max_major;
    if (out_minor) *out_minor = g_api.max_minor;
    if (out_dev_count) *out_dev_count = (uint32_t)count;
    return SHIM_OK;
}

int32_t planck_nvenc_device_info(
    int32_t ordinal,
    uint8_t *name_buf,
    size_t name_cap,
    size_t *name_len,
    uint8_t *bus_buf,
    size_t bus_cap,
    size_t *bus_len,
    uint64_t *vram_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (name_len) *name_len = 0;
    if (bus_len) *bus_len = 0;
    if (vram_out) *vram_out = 0;
    int32_t rc = ensure_loaded(err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    int32_t dev = 0;
    int32_t cr = g_lib.cuDeviceGet(&dev, ordinal);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvenc: cuDeviceGet(%d): CUDA error %d", ordinal, cr);
        return SHIM_ERR;
    }
    char cname[256];
    memset(cname, 0, sizeof(cname));
    g_lib.cuDeviceGetName(cname, (int32_t)sizeof(cname), dev);
    char cbus[64];
    memset(cbus, 0, sizeof(cbus));
    g_lib.cuDeviceGetPCIBusId(cbus, (int32_t)sizeof(cbus), dev);
    size_t total_mem = 0;
    g_lib.cuDeviceTotalMem(&total_mem, dev);

    size_t nlen = strlen(cname);
    if (nlen > name_cap) nlen = name_cap;
    if (name_buf && nlen > 0) memcpy(name_buf, cname, nlen);
    if (name_len) *name_len = nlen;

    size_t blen = strlen(cbus);
    if (blen > bus_cap) blen = bus_cap;
    if (bus_buf && blen > 0) memcpy(bus_buf, cbus, blen);
    if (bus_len) *bus_len = blen;

    if (vram_out) *vram_out = (uint64_t)total_mem;
    return SHIM_OK;
}

// A CUDA context on device ordinal, not current on any thread.
static int32_t open_context(int32_t ordinal, void **ctx, uint8_t *err_buf, size_t err_cap) {
    int32_t rc = ensure_loaded(err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    int32_t dev = 0;
    int32_t cr = g_lib.cuDeviceGet(&dev, ordinal);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvenc: cuDeviceGet(%d): CUDA error %d", ordinal, cr);
        return SHIM_NOT_AVAILABLE;
    }
    cr = g_lib.cuCtxCreate(ctx, 0, dev);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvenc: cuCtxCreate: CUDA error %d", cr);
        return SHIM_ERR;
    }
    void *popped = NULL;
    g_lib.cuCtxPop(&popped);
    return SHIM_OK;
}

int32_t planck_nvenc_probe(int32_t ordinal, uint32_t *caps, size_t caps_len, uint8_t *err_buf, size_t err_cap) {
    void *ctx = NULL;
    int32_t rc = open_context(ordinal, &ctx, err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    rc = nv_probe(DEVICE_TYPE_CUDA, ctx, caps, caps_len, err_buf, err_cap);
    g_lib.cuCtxDestroy(ctx);
    return rc;
}

#define DMABUF_CACHE_CAP 16

typedef struct {
    bool used;
    uint64_t serial;
    int32_t fd;
    uint8_t *mem;
    size_t size;
} DmaMapEntry;

typedef struct {
    NvSession nv;
    void *cuda_ctx;
    uint8_t copy2d[MEMCPY2D_SIZE];
    uint64_t dev_ptr;
    size_t dev_pitch;
    uint32_t dev_rows;
    uint32_t reg_format;
    void *reg_ptr;
    DmaMapEntry maps[DMABUF_CACHE_CAP];
} CudaSession;

void planck_nvenc_close(uint64_t handle) {
    CudaSession *s = (CudaSession *)(uintptr_t)handle;
    if (!s) {
        return;
    }
    for (int i = 0; i < DMABUF_CACHE_CAP; i++) {
        if (s->maps[i].used && s->maps[i].mem) {
            munmap(s->maps[i].mem, s->maps[i].size);
        }
    }
    nv_release(&s->nv, true);
    nv_unregister(&s->nv, s->reg_ptr);
    nv_stop(&s->nv);
    if (s->dev_ptr) {
        void *popped = NULL;
        g_lib.cuCtxPush(s->cuda_ctx);
        g_lib.cuMemFree(s->dev_ptr);
        g_lib.cuCtxPop(&popped);
    }
    g_lib.cuCtxDestroy(s->cuda_ctx);
    free(s);
}

int32_t planck_nvenc_open(
    int32_t ordinal,
    const uint32_t *cfg, size_t cfg_len,
    uint32_t *out_caps, size_t out_caps_len,
    uint64_t *out_handle,
    uint8_t *err_buf, size_t err_cap
) {
    *out_handle = 0;
    void *ctx = NULL;
    int32_t rc = open_context(ordinal, &ctx, err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    CudaSession *s = (CudaSession *)calloc(1, sizeof(CudaSession));
    if (!s) {
        g_lib.cuCtxDestroy(ctx);
        write_err(err_buf, err_cap, "nvenc: out of memory");
        return SHIM_ERR;
    }
    s->cuda_ctx = ctx;
    rc = nv_start(&s->nv, DEVICE_TYPE_CUDA, ctx, NULL, cfg, cfg_len, out_caps, out_caps_len, err_buf, err_cap);
    if (rc != SHIM_OK) {
        planck_nvenc_close((uint64_t)(uintptr_t)s);
        return rc;
    }
    *out_handle = (uint64_t)(uintptr_t)s;
    return SHIM_OK;
}

static int32_t linux_format(uint32_t fourcc, uint32_t *out_nv_fmt, uint32_t *out_bpp, uint32_t *out_planes, uint32_t h, uint32_t *out_rows) {
    switch (fourcc) {
        case FOURCC_XRGB8888:
        case FOURCC_ARGB8888:
            *out_nv_fmt = BUF_ARGB; *out_bpp = 4; *out_planes = 1; *out_rows = h; return SHIM_OK;
        case FOURCC_XBGR8888:
        case FOURCC_ABGR8888:
            *out_nv_fmt = BUF_ABGR; *out_bpp = 4; *out_planes = 1; *out_rows = h; return SHIM_OK;
        case FOURCC_ABGR2101010:
        case FOURCC_XBGR2101010:
            *out_nv_fmt = BUF_ABGR10; *out_bpp = 4; *out_planes = 1; *out_rows = h; return SHIM_OK;
        case FOURCC_NV12:
            *out_nv_fmt = BUF_NV12; *out_bpp = 1; *out_planes = 2; *out_rows = h + h / 2u; return SHIM_OK;
        case FOURCC_P010:
            *out_nv_fmt = BUF_YUV42010; *out_bpp = 2; *out_planes = 2; *out_rows = h + h / 2u; return SHIM_OK;
        default:
            return SHIM_UNSUPPORTED;
    }
}

static int32_t ensure_device_buf(
    CudaSession *s, uint32_t nv_fmt, uint32_t row_bytes, uint32_t rows, uint32_t w, uint32_t h,
    uint8_t *err_buf, size_t err_cap
) {
    if (s->reg_ptr && s->reg_format == nv_fmt && s->dev_rows == rows) {
        return SHIM_OK;
    }
    nv_release(&s->nv, true);
    nv_unregister(&s->nv, s->reg_ptr);
    s->reg_ptr = NULL;
    void *popped = NULL;
    g_lib.cuCtxPush(s->cuda_ctx);
    if (s->dev_ptr) {
        g_lib.cuMemFree(s->dev_ptr);
        s->dev_ptr = 0;
    }
    int32_t cr = g_lib.cuMemAllocPitch(&s->dev_ptr, &s->dev_pitch, row_bytes, rows, 16);
    g_lib.cuCtxPop(&popped);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvenc: cuMemAllocPitch: CUDA error %d", cr);
        return SHIM_ERR;
    }
    s->dev_rows = rows;
    s->reg_format = nv_fmt;
    return nv_register(&s->nv, RESOURCE_CUDA_DEVICE_PTR, s->dev_ptr, w, h, (uint32_t)s->dev_pitch, nv_fmt,
                       &s->reg_ptr, err_buf, err_cap);
}

static int32_t upload_and_submit(
    CudaSession *s, uint32_t drm_fourcc,
    const uint8_t *plane0, uint32_t pitch0, const uint8_t *plane1, uint32_t pitch1,
    uint32_t w, uint32_t h, uint32_t force_key,
    uint8_t *err_buf, size_t err_cap
) {
    uint32_t nv_fmt = 0, bpp = 0, nplanes = 0, rows = 0;
    if (linux_format(drm_fourcc, &nv_fmt, &bpp, &nplanes, h, &rows) != SHIM_OK) {
        write_err(err_buf, err_cap, "nvenc: unsupported DRM format 0x%x", drm_fourcc);
        return SHIM_UNSUPPORTED;
    }
    uint32_t row_bytes = w * bpp;
    int32_t rc = ensure_device_buf(s, nv_fmt, row_bytes, rows, w, h, err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }

    const uint8_t *planes[2] = {plane0, plane1};
    uint32_t pitches[2] = {pitch0, pitch1};
    uint32_t heights[2] = {h, h / 2u};
    void *popped = NULL;
    uint32_t dst_row = 0;
    g_lib.cuCtxPush(s->cuda_ctx);
    for (uint32_t i = 0; i < nplanes; i++) {
        if (!planes[i]) {
            g_lib.cuCtxPop(&popped);
            write_err(err_buf, err_cap, "nvenc: missing plane %u", i);
            return SHIM_INVALID_CONFIG;
        }
        memset(s->copy2d, 0, sizeof(s->copy2d));
        put_u32(s->copy2d, 16, CUDA_MEM_HOST);
        put_u64(s->copy2d, 24, (uint64_t)(uintptr_t)planes[i]);
        put_u64(s->copy2d, 48, (uint64_t)pitches[i]);
        put_u64(s->copy2d, 64, (uint64_t)dst_row);
        put_u32(s->copy2d, 72, CUDA_MEM_DEVICE);
        put_u64(s->copy2d, 88, s->dev_ptr);
        put_u64(s->copy2d, 104, (uint64_t)s->dev_pitch);
        put_u64(s->copy2d, 112, (uint64_t)row_bytes);
        put_u64(s->copy2d, 120, (uint64_t)heights[i]);
        int32_t cr = g_lib.cuMemcpy2D(s->copy2d);
        if (cr != 0) {
            g_lib.cuCtxPop(&popped);
            write_err(err_buf, err_cap, "nvenc: cuMemcpy2D: CUDA error %d", cr);
            return SHIM_ERR;
        }
        dst_row += heights[i];
    }
    g_lib.cuCtxPop(&popped);
    return nv_submit(&s->nv, s->reg_ptr, w, h, (uint32_t)s->dev_pitch, force_key != 0, err_buf, err_cap);
}

int32_t planck_nvenc_submit_host(
    uint64_t handle, uint32_t drm_fourcc,
    const uint8_t *plane0, size_t plane0_len, uint32_t pitch0,
    const uint8_t *plane1, size_t plane1_len, uint32_t pitch1,
    uint32_t w, uint32_t h, uint32_t force_key,
    uint8_t *err_buf, size_t err_cap
) {
    CudaSession *s = (CudaSession *)session_of(handle, err_buf, err_cap);
    if (!s) {
        return SHIM_ERR;
    }
    uint32_t fmt = 0, bpp = 0, nplanes = 0, rows = 0;
    if (linux_format(drm_fourcc, &fmt, &bpp, &nplanes, h, &rows) != SHIM_OK) {
        write_err(err_buf, err_cap, "nvenc: unsupported DRM format 0x%x", drm_fourcc);
        return SHIM_UNSUPPORTED;
    }
    if (pitch0 / bpp < w || (uint64_t)pitch0 * h > plane0_len ||
        (nplanes > 1 && (pitch1 / bpp < w || (uint64_t)pitch1 * (h / 2u) > plane1_len))) {
        write_err(err_buf, err_cap, "nvenc: the picture is smaller than its size says");
        return SHIM_INVALID_CONFIG;
    }
    return upload_and_submit(s, drm_fourcc, plane0, pitch0, plane1, pitch1, w, h, force_key, err_buf, err_cap);
}

// Packed pixels that another library owns until the call returns.
int32_t planck_nvenc_submit_pixels(
    uint64_t handle, uint32_t drm_fourcc, const uint8_t *pixels, size_t size, uint32_t pitch,
    uint32_t w, uint32_t h, uint32_t force_key,
    uint8_t *err_buf, size_t err_cap
) {
    CudaSession *s = (CudaSession *)session_of(handle, err_buf, err_cap);
    if (!s) {
        return SHIM_ERR;
    }
    if (!pixels || (uint64_t)pitch * h > size || pitch / 4u < w) {
        write_err(err_buf, err_cap, "nvenc: the frame is smaller than its size says");
        return SHIM_INVALID_CONFIG;
    }
    return upload_and_submit(s, drm_fourcc, pixels, pitch, NULL, 0, w, h, force_key, err_buf, err_cap);
}

int32_t planck_nvenc_submit_dmabuf(
    uint64_t handle,
    uint32_t drm_fourcc,
    uint64_t modifier,
    uint32_t w,
    uint32_t h,
    uint32_t num_planes,
    const int32_t *fds,
    size_t fds_len,
    const uint32_t *offsets,
    size_t offsets_len,
    const uint32_t *pitches,
    size_t pitches_len,
    uint64_t serial,
    uint32_t force_key,
    uint8_t *err_buf,
    size_t err_cap
) {
    CudaSession *s = (CudaSession *)session_of(handle, err_buf, err_cap);
    if (!s) {
        return SHIM_ERR;
    }
    if (num_planes == 0 || !fds || fds_len < 1 || fds[0] <= 0 || !offsets || offsets_len < 1 || !pitches || pitches_len < 1) {
        write_err(err_buf, err_cap, "nvenc: frame has neither memory nor DMA-BUF planes");
        return SHIM_INVALID_CONFIG;
    }
    if (modifier != MODIFIER_LINEAR && modifier != MODIFIER_INVALID) {
        write_err(err_buf, err_cap, "nvenc: tiled DMA-BUF (modifier 0x%llx) needs a GPU import", (unsigned long long)modifier);
        return SHIM_UNSUPPORTED;
    }

    DmaMapEntry *slot = NULL;
    for (int i = 0; i < DMABUF_CACHE_CAP; i++) {
        if (s->maps[i].used && s->maps[i].serial == serial) {
            slot = &s->maps[i];
            break;
        }
    }
    if (!slot) {
        for (int i = 0; i < DMABUF_CACHE_CAP; i++) {
            if (!s->maps[i].used) {
                slot = &s->maps[i];
                break;
            }
        }
        if (!slot) {
            slot = &s->maps[0];
            if (slot->mem) {
                munmap(slot->mem, slot->size);
            }
            memset(slot, 0, sizeof(*slot));
        }
    }
    if (!slot->used || slot->fd != fds[0]) {
        if (slot->used && slot->mem) {
            munmap(slot->mem, slot->size);
        }
        off_t sz = lseek(fds[0], 0, SEEK_END);
        if (sz <= 0) {
            write_err(err_buf, err_cap, "nvenc: DMA-BUF size error (errno=%d)", errno);
            return SHIM_ERR;
        }
        void *mem = mmap(NULL, (size_t)sz, PROT_READ, MAP_SHARED, fds[0], 0);
        if (mem == MAP_FAILED) {
            write_err(err_buf, err_cap, "nvenc: mmap DMA-BUF failed (errno=%d)", errno);
            return SHIM_ERR;
        }
        slot->used = true;
        slot->serial = serial;
        slot->fd = fds[0];
        slot->mem = (uint8_t *)mem;
        slot->size = (size_t)sz;
    }

    const uint8_t *p0 = slot->mem + offsets[0];
    const uint8_t *p1 = (num_planes > 1 && offsets_len > 1) ? (slot->mem + offsets[1]) : NULL;
    uint32_t pitch0 = pitches[0];
    uint32_t pitch1 = (num_planes > 1 && pitches_len > 1) ? pitches[1] : 0;
    return upload_and_submit(s, drm_fourcc, p0, pitch0, p1, pitch1, w, h, force_key, err_buf, err_cap);
}
