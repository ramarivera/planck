// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Linux memfd + mmap (and portable POSIX unlinked-temp mmap / Windows heap)
// backing for `planck.decode.HostBufPool`, matching
// `pkg/decode/internal/hostbuf/hostbuf_linux.go`.

#if defined(__linux__)
#define _GNU_SOURCE
#elif !defined(_WIN32)
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <sys/syscall.h>
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#endif

#define FOURCC_NV12 0x3231564EU
#define FOURCC_P010 0x30313050U

typedef struct planck_hostbuf {
    uint8_t *mem;
    size_t size;
    int fd;
    uint32_t fourcc;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t chroma_offset;
    uint64_t serial;
} planck_hostbuf_t;

static atomic_uint_fast64_t g_hostbuf_serial = 0;

#if defined(__linux__)
static int create_memfd(const char *name) {
#ifdef SYS_memfd_create
    return (int)syscall(SYS_memfd_create, name, (unsigned int)MFD_CLOEXEC);
#else
    return memfd_create(name, MFD_CLOEXEC);
#endif
}
#elif !defined(_WIN32)
static int create_memfd(const char *name) {
    (void)name;
    char tmpl[] = "/tmp/planck-hb-XXXXXX";
    int fd = mkstemp(tmpl);
    if (fd >= 0) {
        (void)unlink(tmpl);
        (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    return fd;
}
#endif

static size_t bytes_per_sample(uint32_t fourcc) {
    return (fourcc == FOURCC_P010) ? 2u : 1u;
}

uint64_t planck_hostbuf_alloc(
    uint32_t fourcc,
    uint32_t width,
    uint32_t height,
    int32_t *out_fd,
    uint32_t *out_pitch,
    uint32_t *out_chroma_offset,
    uint64_t *out_serial
) {
    if ((fourcc != FOURCC_NV12 && fourcc != FOURCC_P010) || width == 0u || height == 0u) {
        return 0;
    }
    size_t bps = bytes_per_sample(fourcc);
    size_t row = (size_t)width * bps;
    size_t pitch = (row + 255u) & ~(size_t)255u;
    size_t ch = ((size_t)height + 1u) / 2u;
    size_t luma_bytes = pitch * (size_t)height;
    size_t size = pitch * ((size_t)height + ch);
    if (pitch > UINT32_MAX || luma_bytes > UINT32_MAX || size == 0u) {
        return 0;
    }

#if defined(_WIN32)
    int fd = -1;
    void *mem = calloc(1u, size);
    if (!mem) {
        return 0;
    }
#else
    int fd = create_memfd("planck-picture");
    if (fd < 0) {
        return 0;
    }
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return 0;
    }
    void *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        return 0;
    }
#endif

    planck_hostbuf_t *hb = (planck_hostbuf_t *)calloc(1u, sizeof(planck_hostbuf_t));
    if (!hb) {
#if defined(_WIN32)
        free(mem);
#else
        munmap(mem, size);
        close(fd);
#endif
        return 0;
    }
    hb->mem = (uint8_t *)mem;
    hb->size = size;
    hb->fd = fd;
    hb->fourcc = fourcc;
    hb->width = width;
    hb->height = height;
    hb->pitch = (uint32_t)pitch;
    hb->chroma_offset = (uint32_t)luma_bytes;
    hb->serial = (uint64_t)atomic_fetch_add_explicit(&g_hostbuf_serial, 1u, memory_order_relaxed) + 1u;

    if (out_fd) {
        *out_fd = (int32_t)fd;
    }
    if (out_pitch) {
        *out_pitch = hb->pitch;
    }
    if (out_chroma_offset) {
        *out_chroma_offset = hb->chroma_offset;
    }
    if (out_serial) {
        *out_serial = hb->serial;
    }
    return (uint64_t)(uintptr_t)hb;
}

void planck_hostbuf_free(uint64_t handle) {
    planck_hostbuf_t *hb = (planck_hostbuf_t *)(uintptr_t)handle;
    if (!hb) {
        return;
    }
    if (hb->mem && hb->size > 0u) {
#if defined(_WIN32)
        free(hb->mem);
#else
        munmap(hb->mem, hb->size);
#endif
    }
#if !defined(_WIN32)
    if (hb->fd >= 0) {
        close(hb->fd);
    }
#endif
    free(hb);
}

int32_t planck_hostbuf_cpu_ptrs(uint64_t handle, uint64_t *out_luma, uint64_t *out_chroma) {
    planck_hostbuf_t *hb = (planck_hostbuf_t *)(uintptr_t)handle;
    if (!hb || !hb->mem) {
        return -1;
    }
    if (out_luma) {
        *out_luma = (uint64_t)(uintptr_t)hb->mem;
    }
    if (out_chroma) {
        *out_chroma = (uint64_t)(uintptr_t)(hb->mem + hb->chroma_offset);
    }
    return 0;
}

int32_t planck_hostbuf_write(
    uint64_t handle,
    uint32_t plane,
    uint32_t row_stride,
    const uint8_t *src,
    size_t src_len
) {
    planck_hostbuf_t *hb = (planck_hostbuf_t *)(uintptr_t)handle;
    if (!hb || !hb->mem || !src || plane > 1u) {
        return -1;
    }
    size_t bps = bytes_per_sample(hb->fourcc);
    size_t rows = (plane == 0u) ? (size_t)hb->height : (((size_t)hb->height + 1u) / 2u);
    size_t copy_w = (plane == 0u)
        ? ((size_t)hb->width * bps)
        : ((((size_t)hb->width + 1u) / 2u) * 2u * bps);
    size_t stride = (row_stride > 0u) ? (size_t)row_stride : copy_w;
    if (stride < copy_w || copy_w > (size_t)hb->pitch) {
        return -2;
    }
    if (rows > 0u && ((rows - 1u) * stride + copy_w) > src_len) {
        return -3;
    }
    uint8_t *dst = (plane == 0u) ? hb->mem : (hb->mem + hb->chroma_offset);
    for (size_t y = 0u; y < rows; ++y) {
        memcpy(dst + y * (size_t)hb->pitch, src + y * stride, copy_w);
    }
    return 0;
}

int32_t planck_hostbuf_read_yuv(uint64_t handle, uint8_t *dst, size_t dst_len) {
    planck_hostbuf_t *hb = (planck_hostbuf_t *)(uintptr_t)handle;
    if (!hb || !hb->mem || !dst) {
        return -1;
    }
    size_t bps = bytes_per_sample(hb->fourcc);
    size_t row_y = (size_t)hb->width * bps;
    size_t row_c = (((size_t)hb->width + 1u) / 2u) * 2u * bps;
    size_t rows_c = ((size_t)hb->height + 1u) / 2u;
    size_t need = row_y * (size_t)hb->height + row_c * rows_c;
    if (dst_len < need) {
        return -2;
    }
    uint8_t *out_y = dst;
    for (size_t y = 0u; y < (size_t)hb->height; ++y) {
        memcpy(out_y + y * row_y, hb->mem + y * (size_t)hb->pitch, row_y);
    }
    uint8_t *out_c = dst + row_y * (size_t)hb->height;
    const uint8_t *src_c = hb->mem + hb->chroma_offset;
    for (size_t y = 0u; y < rows_c; ++y) {
        memcpy(out_c + y * row_c, src_c + y * (size_t)hb->pitch, row_c);
    }
    return 0;
}
