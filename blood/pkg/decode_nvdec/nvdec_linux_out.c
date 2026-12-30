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
