// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// The pictures NVDEC left in memory: shared as they are, read back or converted.
#define _GNU_SOURCE

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "nvdec_state.h"

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

void nvdec_say(uint8_t *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf((char *)buf, cap, fmt, ap);
    va_end(ap);
    buf[cap - 1] = '\0';
}

int nvdec_memfd(const char *name) {
#if defined(SYS_memfd_create)
    return (int)syscall(SYS_memfd_create, name, (unsigned int)MFD_CLOEXEC);
#else
    (void)name;
    errno = ENOSYS;
    return -1;
#endif
}

void nvdec_rgb_close(RgbSlot *s) {
    if (!s->mem) return;
    munmap(s->mem, (size_t)s->width * s->height * 4u);
    close(s->fd);
    *s = (RgbSlot){0};
}

HostSlot *nvdec_slot(NvdecSession *d, uint32_t pool_idx, uint32_t slot, HostPool **out_pool) {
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
    HostSlot *sl = nvdec_slot(d, pool_idx, slot, &p);
    if (!sl) {
        nvdec_say(err_buf, err_cap, "nvdec: invalid surface slot");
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
    HostSlot *sl = nvdec_slot(d, pool_idx, slot, &p);
    if (!sl || !dst) {
        nvdec_say(err_buf, err_cap, "nvdec: invalid surface slot");
        return SHIM_INVALID;
    }
    uint32_t bpp = (p->fourcc == FOURCC_P010) ? 2u : 1u;
    size_t row_y = (size_t)vis_w * bpp;
    size_t row_c = (size_t)((vis_w + 1u) / 2u) * 2u * bpp;
    size_t rows_c = (size_t)((vis_h + 1u) / 2u);
    size_t need = row_y * vis_h + row_c * rows_c;
    if (dst_len < need) {
        nvdec_say(err_buf, err_cap, "nvdec: yuv destination too small");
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

// One row of BT.709 video range to BGRA. P010 converts from its 8 high bits.
// Written so that the compiler runs it on eight pixels at a time.
__attribute__((always_inline)) static inline void bgra_row(
    uint8_t *restrict out, const uint8_t *restrict luma, const uint8_t *restrict chroma, uint32_t w, bool ten
) {
    int16_t cb[64], cr[64], y[64];
    for (uint32_t at = 0; at < w; at += 64) {
        uint32_t n = w - at < 64 ? w - at : 64;
        const uint8_t *l = luma + (size_t)at * (ten ? 2 : 1), *c = chroma + (size_t)at * (ten ? 2 : 1);
        for (uint32_t x = 0; x < 64 && x < n; x++) y[x] = (int16_t)((ten ? l[x * 2 + 1] : l[x]) - 16);
        for (uint32_t x = 0; x < 32 && x * 2 < n; x++) {
            cb[x * 2] = cb[x * 2 + 1] = (int16_t)((ten ? c[x * 4 + 1] : c[x * 2]) - 128);
            cr[x * 2] = cr[x * 2 + 1] = (int16_t)((ten ? c[x * 4 + 3] : c[x * 2 + 1]) - 128);
        }
        for (uint32_t x = 0; x < n; x++) {
            int32_t v = 298 * y[x] + 128;
            int32_t r = (v + 459 * cr[x]) >> 8, g = (v - 55 * cb[x] - 136 * cr[x]) >> 8, b = (v + 541 * cb[x]) >> 8;
            r = r < 0 ? 0 : r > 255 ? 255 : r;
            g = g < 0 ? 0 : g > 255 ? 255 : g;
            b = b < 0 ? 0 : b > 255 ? 255 : b;
            uint32_t px = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
            memcpy(out + ((size_t)at + x) * 4, &px, 4);
        }
    }
}

static void bgra_row_any(uint8_t *out, const uint8_t *luma, const uint8_t *chroma, uint32_t w, bool ten) {
    if (ten) bgra_row(out, luma, chroma, w, true); else bgra_row(out, luma, chroma, w, false);
}
#ifdef __x86_64__
__attribute__((target("avx2"))) static void bgra_row_avx2(uint8_t *out, const uint8_t *luma, const uint8_t *chroma, uint32_t w, bool ten) {
    if (ten) bgra_row(out, luma, chroma, w, true); else bgra_row(out, luma, chroma, w, false);
}
#endif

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
    HostSlot *sl = nvdec_slot(d, pool_idx, slot, &p);
    if (!sl || !dst) {
        nvdec_say(err_buf, err_cap, "nvdec: invalid surface slot");
        return SHIM_INVALID;
    }
    size_t need = (size_t)vis_w * (size_t)vis_h * 4u;
    if (dst_len < need) {
        nvdec_say(err_buf, err_cap, "nvdec: bgra destination too small");
        return SHIM_INVALID;
    }
    bool p010 = (p->fourcc == FOURCC_P010);
    const uint8_t *luma = sl->mem;
    const uint8_t *chroma = sl->mem + sl->chroma_off;
    void (*row)(uint8_t *, const uint8_t *, const uint8_t *, uint32_t, bool) = bgra_row_any;
#ifdef __x86_64__
    if (__builtin_cpu_supports("avx2")) row = bgra_row_avx2;
#endif
    for (uint32_t y = 0; y < vis_h; y++) {
        row(dst + (size_t)y * vis_w * 4u, luma + (size_t)y * sl->pitch, chroma + (size_t)(y >> 1) * sl->pitch, vis_w, p010);
    }
    return SHIM_OK;
}

// Converts a picture into one of MAX_RGB buffers, which nobody may be reading.
// The outputs are planck_nvdec_export_dmabuf's.
int32_t planck_nvdec_convert_rgb(
    uint64_t handle, uint32_t pool_idx, uint32_t slot, uint32_t target,
    int32_t *out_fd, uint32_t *out_pitch, uint64_t *out_serial, uint8_t *err_buf, size_t err_cap
) {
    NvdecSession *d = (NvdecSession *)(uintptr_t)handle;
    HostPool *p = NULL;
    if (!nvdec_slot(d, pool_idx, slot, &p) || target >= MAX_RGB) {
        nvdec_say(err_buf, err_cap, "nvdec: invalid surface slot");
        return SHIM_INVALID;
    }
    RgbSlot *s = &d->rgb[target];
    size_t size = (size_t)p->width * p->height * 4u;
    if (s->mem && (s->width != p->width || s->height != p->height)) nvdec_rgb_close(s);
    if (!s->mem) {
        int fd = nvdec_memfd("planck-nvdec-rgb");
        void *mem = fd >= 0 && ftruncate(fd, (off_t)size) == 0 ? mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
        if (mem == MAP_FAILED) {
            nvdec_say(err_buf, err_cap, "nvdec: no memory for a converted picture (errno=%d)", errno);
            if (fd >= 0) close(fd);
            return SHIM_ERR;
        }
        *s = (RgbSlot){.fd = fd, .mem = mem, .width = p->width, .height = p->height, .serial = atomic_fetch_add(&planck_nvdec_serials, 1)};
    }
    int32_t rc = planck_nvdec_readback_bgra(handle, pool_idx, slot, p->width, p->height, s->mem, size, err_buf, err_cap);
    if (rc != SHIM_OK) return rc;
    *out_fd = s->fd;
    *out_pitch = p->width * 4u;
    *out_serial = s->serial;
    return SHIM_OK;
}
