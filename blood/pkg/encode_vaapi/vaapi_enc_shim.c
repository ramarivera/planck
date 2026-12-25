// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

#define _POSIX_C_SOURCE 200809L

#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>
#include <va/va_enc_h264.h>
#include <va/va_enc_hevc.h>
#include <va/va_vpp.h>

enum {
    CODEC_H264 = 1,
    CODEC_HEVC = 2,
};

enum {
    PROBE_FLAG_HEVC_NV12 = 1u << 0,
    PROBE_FLAG_HEVC_P010 = 1u << 1,
    PROBE_FLAG_H264_NV12 = 1u << 2,
};

#define IMPORT_CACHE_CAP 16
#define MAX_VA_BUFS 256

typedef struct {
    uint64_t serial;
    int32_t fd0;
    VASurfaceID surf;
    bool used;
} ImportEntry;

typedef struct {
    int fd;
    VADisplay dpy;
    char vendor[256];

    uint32_t codec;
    uint32_t ten_bit;
    uint32_t rt_format;
    uint32_t yuv_fourcc;
    uint32_t coded_w;
    uint32_t coded_h;
    uint32_t vis_w;
    uint32_t vis_h;
    uint32_t h264_profile_idc;
    uint32_t packed;
    uint32_t low_delay_b;
    uint32_t rc_mode;

    VAConfigID config;
    VAContextID ctx;
    VASurfaceID input_surf;
    VASurfaceID recon_surf[2];
    VABufferID coded_buf;
    bool has_config;
    bool has_ctx;
    bool has_surfaces;
    bool has_coded;

    // VPP + RGB upload surface (created lazily on first RGB or DMA-BUF input).
    VAConfigID vpp_config;
    VAContextID vpp_ctx;
    bool has_vpp;
    VASurfaceID rgb_surf;
    uint32_t rgb_fourcc;
    bool has_rgb;

    // Fallback staging VAImage when vaDeriveImage is unsupported for a surface.
    VAImage upload_img;
    uint32_t upload_img_fourcc;
    uint32_t upload_img_w;
    uint32_t upload_img_h;
    bool has_upload_img;

    // Imported DMA-BUF surface cache keyed by (serial, fd0).
    ImportEntry imports[IMPORT_CACHE_CAP];

    // Reusable coded output staging buffer (avoids re-encoding or per-frame mallocs).
    uint8_t *coded_copy;
    size_t coded_copy_cap;
    size_t coded_copy_len;
} VaEncState;

static void set_err(uint8_t *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf((char *)buf, cap, fmt, ap);
    va_end(ap);
    if (n < 0) {
        buf[0] = '\0';
    }
}

static void set_va_err(uint8_t *buf, size_t cap, const char *what, VAStatus st) {
    const char *s = vaErrorStr(st);
    set_err(buf, cap, "vaapi: %s: %s (%d)", what, s ? s : "unknown", (int)st);
}

static int copy_path(const uint8_t *path, size_t len, char *out, size_t cap) {
    if (!path || len == 0 || len >= cap) {
        return -1;
    }
    for (size_t i = 0; i < len; i++) {
        if (path[i] == 0) {
            return -1;
        }
    }
    memcpy(out, path, len);
    out[len] = '\0';
    return 0;
}

static size_t copy_cstr(const char *src, uint8_t *dst, size_t cap) {
    if (!src || !dst || cap == 0) {
        return 0;
    }
    size_t n = strlen(src);
    if (n > cap) {
        n = cap;
    }
    memcpy(dst, src, n);
    return n;
}

static bool has_enc_entrypoint(VADisplay dpy, VAProfile profile, VAEntrypoint *out_ep) {
    int max_ep = vaMaxNumEntrypoints(dpy);
    if (max_ep <= 0 || max_ep > 64) {
        return false;
    }
    VAEntrypoint eps[64];
    int got = 0;
    if (vaQueryConfigEntrypoints(dpy, profile, eps, &got) != VA_STATUS_SUCCESS) {
        return false;
    }
    bool has_lp = false;
    bool has_std = false;
    for (int i = 0; i < got; i++) {
        if (eps[i] == VAEntrypointEncSliceLP) {
            has_lp = true;
        } else if (eps[i] == VAEntrypointEncSlice) {
            has_std = true;
        }
    }
    if (has_lp) {
        if (out_ep) {
            *out_ep = VAEntrypointEncSliceLP;
        }
        return true;
    }
    if (has_std) {
        if (out_ep) {
            *out_ep = VAEntrypointEncSlice;
        }
        return true;
    }
    return false;
}

static int open_va_display(const char *cpath, int *out_fd, VADisplay *out_dpy, uint8_t *err_buf, size_t err_cap) {
    int fd = open(cpath, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        set_err(err_buf, err_cap, "open %s: %s", cpath, strerror(errno));
        return -1;
    }
    VADisplay dpy = vaGetDisplayDRM(fd);
    if (!dpy) {
        close(fd);
        set_err(err_buf, err_cap, "vaGetDisplayDRM(%s) failed", cpath);
        return -1;
    }
    vaSetInfoCallback(dpy, NULL, NULL);
    int major = 0, minor = 0;
    VAStatus st = vaInitialize(dpy, &major, &minor);
    if (st != VA_STATUS_SUCCESS) {
        vaTerminate(dpy);
        close(fd);
        set_va_err(err_buf, err_cap, "vaInitialize", st);
        return -1;
    }
    *out_fd = fd;
    *out_dpy = dpy;
    return 0;
}

int32_t planck_va_enc_probe(
    const uint8_t *path,
    size_t path_len,
    uint32_t *out_flags,
    uint8_t *vendor_buf,
    size_t vendor_cap,
    size_t *vendor_len
) {
    if (out_flags) {
        *out_flags = 0;
    }
    if (vendor_len) {
        *vendor_len = 0;
    }
    char cpath[512];
    if (copy_path(path, path_len, cpath, sizeof(cpath)) != 0) {
        return -EINVAL;
    }
    int fd = -1;
    VADisplay dpy = NULL;
    if (open_va_display(cpath, &fd, &dpy, NULL, 0) != 0) {
        return -ENODEV;
    }
    uint32_t flags = 0;
    if (has_enc_entrypoint(dpy, VAProfileHEVCMain, NULL)) {
        flags |= PROBE_FLAG_HEVC_NV12;
    }
    if (has_enc_entrypoint(dpy, VAProfileHEVCMain10, NULL)) {
        flags |= PROBE_FLAG_HEVC_P010;
    }
    if (has_enc_entrypoint(dpy, VAProfileH264High, NULL) ||
        has_enc_entrypoint(dpy, VAProfileH264Main, NULL) ||
        has_enc_entrypoint(dpy, VAProfileH264ConstrainedBaseline, NULL)) {
        flags |= PROBE_FLAG_H264_NV12;
    }
    const char *v = vaQueryVendorString(dpy);
    if (vendor_len) {
        *vendor_len = copy_cstr(v ? v : "", vendor_buf, vendor_cap);
    }
    vaTerminate(dpy);
    close(fd);
    if (out_flags) {
        *out_flags = flags;
    }
    return 0;
}

static void destroy_state(VaEncState *st) {
    if (!st) {
        return;
    }
    if (st->dpy) {
        for (int i = 0; i < IMPORT_CACHE_CAP; i++) {
            if (st->imports[i].used) {
                vaDestroySurfaces(st->dpy, &st->imports[i].surf, 1);
                st->imports[i].used = false;
            }
        }
        if (st->has_upload_img) {
            vaDestroyImage(st->dpy, st->upload_img.image_id);
            st->has_upload_img = false;
        }
        if (st->has_vpp) {
            vaDestroyContext(st->dpy, st->vpp_ctx);
            vaDestroyConfig(st->dpy, st->vpp_config);
            st->has_vpp = false;
        }
        if (st->has_coded) {
            vaDestroyBuffer(st->dpy, st->coded_buf);
            st->has_coded = false;
        }
        if (st->has_ctx) {
            vaDestroyContext(st->dpy, st->ctx);
            st->has_ctx = false;
        }
        if (st->has_surfaces) {
            VASurfaceID surfs[3] = {st->input_surf, st->recon_surf[0], st->recon_surf[1]};
            vaDestroySurfaces(st->dpy, surfs, 3);
            st->has_surfaces = false;
        }
        if (st->has_rgb) {
            vaDestroySurfaces(st->dpy, &st->rgb_surf, 1);
            st->has_rgb = false;
        }
        if (st->has_config) {
            vaDestroyConfig(st->dpy, st->config);
            st->has_config = false;
        }
        vaTerminate(st->dpy);
        st->dpy = NULL;
    }
    if (st->fd >= 0) {
        close(st->fd);
        st->fd = -1;
    }
    free(st->coded_copy);
    st->coded_copy = NULL;
    free(st);
}

void planck_va_enc_close(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    destroy_state((VaEncState *)(uintptr_t)handle);
}

uint64_t planck_va_enc_open(
    const uint8_t *path,
    size_t path_len,
    uint32_t codec,
    uint32_t ten_bit,
    uint32_t vis_w,
    uint32_t vis_h,
    uint32_t *out_info,
    size_t out_info_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (!out_info || out_info_len < 9) {
        set_err(err_buf, err_cap, "internal: out_info buffer too small");
        return 0;
    }
    char cpath[512];
    if (copy_path(path, path_len, cpath, sizeof(cpath)) != 0) {
        set_err(err_buf, err_cap, "invalid render node path");
        return 0;
    }
    VaEncState *st = (VaEncState *)calloc(1, sizeof(VaEncState));
    if (!st) {
        set_err(err_buf, err_cap, "out of memory");
        return 0;
    }
    st->fd = -1;
    st->codec = codec;
    st->ten_bit = ten_bit;
    st->vis_w = vis_w;
    st->vis_h = vis_h;

    if (open_va_display(cpath, &st->fd, &st->dpy, err_buf, err_cap) != 0) {
        destroy_state(st);
        return 0;
    }
    const char *v = vaQueryVendorString(st->dpy);
    if (v) {
        snprintf(st->vendor, sizeof(st->vendor), "%s", v);
    }

    VAProfile profile = VAProfileNone;
    VAEntrypoint ep = VAEntrypointEncSlice;
    uint32_t rt = VA_RT_FORMAT_YUV420;
    uint32_t fourcc = VA_FOURCC_NV12;
    uint32_t h264_prof_idc = 0;

    if (codec == CODEC_HEVC) {
        if (ten_bit) {
            profile = VAProfileHEVCMain10;
            rt = VA_RT_FORMAT_YUV420_10;
            fourcc = VA_FOURCC_P010;
        } else {
            profile = VAProfileHEVCMain;
            rt = VA_RT_FORMAT_YUV420;
            fourcc = VA_FOURCC_NV12;
        }
        if (!has_enc_entrypoint(st->dpy, profile, &ep)) {
            set_err(err_buf, err_cap, "unsupported: HEVC %s encode on %s", ten_bit ? "P010" : "NV12", st->vendor);
            destroy_state(st);
            return 0;
        }
    } else if (codec == CODEC_H264) {
        if (ten_bit) {
            set_err(err_buf, err_cap, "unsupported: 10-bit H.264 encode on VA-API");
            destroy_state(st);
            return 0;
        }
        if (has_enc_entrypoint(st->dpy, VAProfileH264High, &ep)) {
            profile = VAProfileH264High;
            h264_prof_idc = 100;
        } else if (has_enc_entrypoint(st->dpy, VAProfileH264Main, &ep)) {
            profile = VAProfileH264Main;
            h264_prof_idc = 77;
        } else if (has_enc_entrypoint(st->dpy, VAProfileH264ConstrainedBaseline, &ep)) {
            profile = VAProfileH264ConstrainedBaseline;
            h264_prof_idc = 66;
        } else {
            set_err(err_buf, err_cap, "unsupported: H.264 encode on %s", st->vendor);
            destroy_state(st);
            return 0;
        }
    } else {
        set_err(err_buf, err_cap, "unsupported codec %u", codec);
        destroy_state(st);
        return 0;
    }

    VAConfigAttrib q[7];
    int nq = 5;
    q[0].type = VAConfigAttribRTFormat;
    q[1].type = VAConfigAttribRateControl;
    q[2].type = VAConfigAttribEncPackedHeaders;
    q[3].type = VAConfigAttribEncMaxSlices;
    q[4].type = VAConfigAttribPredictionDirection;
    if (codec == CODEC_HEVC) {
        q[5].type = VAConfigAttribEncHEVCFeatures;
        q[6].type = VAConfigAttribEncHEVCBlockSizes;
        nq = 7;
    }
    VAStatus vas = vaGetConfigAttributes(st->dpy, profile, ep, q, nq);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaGetConfigAttributes", vas);
        destroy_state(st);
        return 0;
    }

    if ((q[0].value & rt) == 0) {
        set_err(err_buf, err_cap, "unsupported render target format 0x%x", rt);
        destroy_state(st);
        return 0;
    }
    uint32_t rc = VA_RC_CBR;
    if ((q[1].value & VA_RC_CBR) == 0) {
        if ((q[1].value & VA_RC_VBR) != 0) {
            rc = VA_RC_VBR;
        } else {
            set_err(err_buf, err_cap, "unsupported: neither CBR nor VBR rate control");
            destroy_state(st);
            return 0;
        }
    }

    VAConfigAttrib cfg_attrs[3];
    int n_cfg_attrs = 0;
    cfg_attrs[n_cfg_attrs++] = (VAConfigAttrib){ .type = VAConfigAttribRTFormat, .value = rt };
    cfg_attrs[n_cfg_attrs++] = (VAConfigAttrib){ .type = VAConfigAttribRateControl, .value = rc };

    uint32_t packed = 0;
    if (q[2].value != VA_ATTRIB_NOT_SUPPORTED) {
        uint32_t req_mask = (codec == CODEC_H264)
            ? (VA_ENC_PACKED_HEADER_SEQUENCE | VA_ENC_PACKED_HEADER_PICTURE | VA_ENC_PACKED_HEADER_SLICE)
            : (VA_ENC_PACKED_HEADER_SEQUENCE | VA_ENC_PACKED_HEADER_SLICE);
        if ((q[2].value & req_mask) == req_mask) {
            packed = 1;
            cfg_attrs[n_cfg_attrs++] = (VAConfigAttrib){ .type = VAConfigAttribEncPackedHeaders, .value = req_mask };
        } else {
            cfg_attrs[n_cfg_attrs++] = (VAConfigAttrib){ .type = VAConfigAttribEncPackedHeaders, .value = 0 };
        }
    }

    uint32_t low_delay_b = 0;
    if (codec == CODEC_HEVC && q[4].value != VA_ATTRIB_NOT_SUPPORTED) {
        if ((q[4].value & VA_PREDICTION_DIRECTION_BI_NOT_EMPTY) != 0) {
            low_delay_b = 1;
        }
    }

    uint32_t hevc_features = VA_ATTRIB_NOT_SUPPORTED;
    uint32_t hevc_blocks = VA_ATTRIB_NOT_SUPPORTED;
    uint32_t align = 16;
    if (codec == CODEC_HEVC) {
        hevc_features = q[5].value;
        hevc_blocks = q[6].value;
        uint32_t min_cb = 4; // 16x16 default
        if (hevc_blocks != VA_ATTRIB_NOT_SUPPORTED) {
            VAConfigAttribValEncHEVCBlockSizes bs;
            bs.value = hevc_blocks;
            min_cb = bs.bits.log2_min_luma_coding_block_size_minus3 + 3;
        }
        align = 1u << min_cb;
    }

    uint32_t coded_w = (vis_w + align - 1u) & ~(align - 1u);
    uint32_t coded_h = (vis_h + align - 1u) & ~(align - 1u);

    vas = vaCreateConfig(st->dpy, profile, ep, cfg_attrs, n_cfg_attrs, &st->config);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateConfig", vas);
        destroy_state(st);
        return 0;
    }
    st->has_config = true;
    st->rt_format = rt;
    st->yuv_fourcc = fourcc;
    st->coded_w = coded_w;
    st->coded_h = coded_h;
    st->h264_profile_idc = h264_prof_idc;
    st->packed = packed;
    st->low_delay_b = low_delay_b;
    st->rc_mode = rc;

    VASurfaceAttrib sattr = {0};
    sattr.type = VASurfaceAttribPixelFormat;
    sattr.flags = VA_SURFACE_ATTRIB_SETTABLE;
    sattr.value.type = VAGenericValueTypeInteger;
    sattr.value.value.i = (int32_t)fourcc;

    VASurfaceID surfs[3] = {VA_INVALID_SURFACE, VA_INVALID_SURFACE, VA_INVALID_SURFACE};
    vas = vaCreateSurfaces(st->dpy, rt, coded_w, coded_h, surfs, 3, &sattr, 1);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateSurfaces", vas);
        destroy_state(st);
        return 0;
    }
    st->input_surf = surfs[0];
    st->recon_surf[0] = surfs[1];
    st->recon_surf[1] = surfs[2];
    st->has_surfaces = true;

    vas = vaCreateContext(st->dpy, st->config, (int)coded_w, (int)coded_h, VA_PROGRESSIVE, st->recon_surf, 2, &st->ctx);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateContext", vas);
        destroy_state(st);
        return 0;
    }
    st->has_ctx = true;

    size_t coded_size = (size_t)coded_w * (size_t)coded_h * (ten_bit ? 2u : 3u / 2u);
    if (coded_size < (size_t)coded_w * (size_t)coded_h * 2u) {
        coded_size = (size_t)coded_w * (size_t)coded_h * 2u;
    }
    if (coded_size < (2u << 20)) {
        coded_size = (2u << 20);
    }
    vas = vaCreateBuffer(st->dpy, st->ctx, VAEncCodedBufferType, (unsigned int)coded_size, 1, NULL, &st->coded_buf);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateBuffer (coded)", vas);
        destroy_state(st);
        return 0;
    }
    st->has_coded = true;

    out_info[0] = coded_w;
    out_info[1] = coded_h;
    out_info[2] = packed;
    out_info[3] = low_delay_b;
    out_info[4] = hevc_features;
    out_info[5] = hevc_blocks;
    out_info[6] = q[3].value; // max_slices (or VA_ATTRIB_NOT_SUPPORTED)
    out_info[7] = h264_prof_idc;
    out_info[8] = rc;

    return (uint64_t)(uintptr_t)st;
}

int32_t planck_va_enc_vendor(uint64_t handle, uint8_t *buf, size_t cap, size_t *out_len) {
    if (out_len) {
        *out_len = 0;
    }
    if (handle == 0) {
        return -EINVAL;
    }
    VaEncState *st = (VaEncState *)(uintptr_t)handle;
    if (out_len) {
        *out_len = copy_cstr(st->vendor, buf, cap);
    }
    return 0;
}

static int find_image_format(VADisplay dpy, uint32_t fourcc, VAImageFormat *out) {
    int max_fmt = vaMaxNumImageFormats(dpy);
    if (max_fmt <= 0 || max_fmt > 128) {
        return -1;
    }
    VAImageFormat fmts[128];
    int num = 0;
    if (vaQueryImageFormats(dpy, fmts, &num) != VA_STATUS_SUCCESS) {
        return -1;
    }
    for (int i = 0; i < num; i++) {
        if (fmts[i].fourcc == fourcc) {
            *out = fmts[i];
            return 0;
        }
    }
    return -1;
}

static int upload_planes_to_surface(
    VaEncState *st,
    VASurfaceID surf,
    uint32_t fourcc,
    uint32_t surf_w,
    uint32_t surf_h,
    int num_planes,
    const uint8_t *planes[2],
    const uint32_t src_pitches[2],
    const uint32_t row_bytes[2],
    const uint32_t rows[2],
    uint8_t *err_buf,
    size_t err_cap
) {
    VAImage img;
    memset(&img, 0, sizeof(img));
    bool derived = (vaDeriveImage(st->dpy, surf, &img) == VA_STATUS_SUCCESS);
    if (derived && img.format.fourcc != fourcc) {
        vaDestroyImage(st->dpy, img.image_id);
        derived = false;
    }
    if (!derived) {
        if (!st->has_upload_img || st->upload_img_fourcc != fourcc || st->upload_img_w != surf_w || st->upload_img_h != surf_h) {
            if (st->has_upload_img) {
                vaDestroyImage(st->dpy, st->upload_img.image_id);
                st->has_upload_img = false;
            }
            VAImageFormat fmt;
            if (find_image_format(st->dpy, fourcc, &fmt) != 0) {
                set_err(err_buf, err_cap, "vaapi: image format 0x%x not supported", fourcc);
                return -1;
            }
            VAStatus vas = vaCreateImage(st->dpy, &fmt, (int)surf_w, (int)surf_h, &st->upload_img);
            if (vas != VA_STATUS_SUCCESS) {
                set_va_err(err_buf, err_cap, "vaCreateImage", vas);
                return -1;
            }
            st->upload_img_fourcc = fourcc;
            st->upload_img_w = surf_w;
            st->upload_img_h = surf_h;
            st->has_upload_img = true;
        }
        img = st->upload_img;
    }

    void *mapped = NULL;
    VAStatus vas = vaMapBuffer(st->dpy, img.buf, &mapped);
    if (vas != VA_STATUS_SUCCESS) {
        if (derived) {
            vaDestroyImage(st->dpy, img.image_id);
        }
        set_va_err(err_buf, err_cap, "vaMapBuffer (upload)", vas);
        return -1;
    }

    uint8_t *base = (uint8_t *)mapped;
    for (int p = 0; p < num_planes && p < (int)img.num_planes; p++) {
        uint8_t *dst_plane = base + img.offsets[p];
        uint32_t dpitch = img.pitches[p];
        uint32_t spitch = src_pitches[p];
        uint32_t rbytes = row_bytes[p];
        uint32_t nrows = rows[p];
        const uint8_t *src_plane = planes[p];
        if (dpitch == spitch && dpitch == rbytes) {
            memcpy(dst_plane, src_plane, (size_t)rbytes * (size_t)nrows);
        } else {
            for (uint32_t y = 0; y < nrows; y++) {
                memcpy(dst_plane + (size_t)y * dpitch, src_plane + (size_t)y * spitch, rbytes);
            }
        }
    }

    vas = vaUnmapBuffer(st->dpy, img.buf);
    if (vas != VA_STATUS_SUCCESS) {
        if (derived) {
            vaDestroyImage(st->dpy, img.image_id);
        }
        set_va_err(err_buf, err_cap, "vaUnmapBuffer (upload)", vas);
        return -1;
    }

    if (!derived) {
        vas = vaPutImage(st->dpy, surf, img.image_id, 0, 0, surf_w, surf_h, 0, 0, surf_w, surf_h);
        if (vas != VA_STATUS_SUCCESS) {
            set_va_err(err_buf, err_cap, "vaPutImage", vas);
            return -1;
        }
    } else {
        vaDestroyImage(st->dpy, img.image_id);
    }
    return 0;
}

static int run_vpp(VaEncState *st, VASurfaceID src_surf, uint32_t w, uint32_t h, bool is_rgb, uint8_t *err_buf, size_t err_cap) {
    if (!st->has_vpp) {
        VAStatus vas = vaCreateConfig(st->dpy, VAProfileNone, VAEntrypointVideoProc, NULL, 0, &st->vpp_config);
        if (vas != VA_STATUS_SUCCESS) {
            set_va_err(err_buf, err_cap, "vaCreateConfig (VPP)", vas);
            return -1;
        }
        vas = vaCreateContext(st->dpy, st->vpp_config, (int)st->coded_w, (int)st->coded_h, VA_PROGRESSIVE, &st->input_surf, 1, &st->vpp_ctx);
        if (vas != VA_STATUS_SUCCESS) {
            vaDestroyConfig(st->dpy, st->vpp_config);
            set_va_err(err_buf, err_cap, "vaCreateContext (VPP)", vas);
            return -1;
        }
        st->has_vpp = true;
    }

    VARectangle in_rect = { .x = 0, .y = 0, .width = (uint16_t)w, .height = (uint16_t)h };
    VARectangle out_rect = { .x = 0, .y = 0, .width = (uint16_t)w, .height = (uint16_t)h };

    VAProcPipelineParameterBuffer pp;
    memset(&pp, 0, sizeof(pp));
    pp.surface = src_surf;
    pp.surface_region = &in_rect;
    pp.surface_color_standard = VAProcColorStandardBT709;
    pp.output_region = &out_rect;
    pp.output_background_color = 0xff000000u;
    pp.output_color_standard = VAProcColorStandardBT709;
    pp.input_color_properties.color_range = is_rgb ? VA_SOURCE_RANGE_FULL : VA_SOURCE_RANGE_REDUCED;
    pp.output_color_properties.color_range = VA_SOURCE_RANGE_REDUCED;

    VABufferID buf_id = VA_INVALID_ID;
    VAStatus vas = vaCreateBuffer(st->dpy, st->vpp_ctx, VAProcPipelineParameterBufferType, sizeof(pp), 1, &pp, &buf_id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateBuffer (VPP)", vas);
        return -1;
    }
    vas = vaBeginPicture(st->dpy, st->vpp_ctx, st->input_surf);
    if (vas != VA_STATUS_SUCCESS) {
        vaDestroyBuffer(st->dpy, buf_id);
        set_va_err(err_buf, err_cap, "vaBeginPicture (VPP)", vas);
        return -1;
    }
    vas = vaRenderPicture(st->dpy, st->vpp_ctx, &buf_id, 1);
    if (vas != VA_STATUS_SUCCESS) {
        vaEndPicture(st->dpy, st->vpp_ctx);
        vaDestroyBuffer(st->dpy, buf_id);
        set_va_err(err_buf, err_cap, "vaRenderPicture (VPP)", vas);
        return -1;
    }
    vas = vaEndPicture(st->dpy, st->vpp_ctx);
    vaDestroyBuffer(st->dpy, buf_id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaEndPicture (VPP)", vas);
        return -1;
    }
    return 0;
}

static int drm_to_va_fourcc(uint32_t drm_fourcc, uint32_t *out_fourcc, bool *out_rgb) {
    switch (drm_fourcc) {
        case DRM_FORMAT_XRGB8888:
            *out_fourcc = VA_FOURCC_BGRX;
            *out_rgb = true;
            return 0;
        case DRM_FORMAT_ARGB8888:
            *out_fourcc = VA_FOURCC_BGRA;
            *out_rgb = true;
            return 0;
        case DRM_FORMAT_XBGR8888:
            *out_fourcc = VA_FOURCC_RGBX;
            *out_rgb = true;
            return 0;
        case DRM_FORMAT_ABGR8888:
            *out_fourcc = VA_FOURCC_RGBA;
            *out_rgb = true;
            return 0;
        case DRM_FORMAT_NV12:
            *out_fourcc = VA_FOURCC_NV12;
            *out_rgb = false;
            return 0;
        case DRM_FORMAT_P010:
            *out_fourcc = VA_FOURCC_P010;
            *out_rgb = false;
            return 0;
        default:
            return -1;
    }
}

int32_t planck_va_enc_upload_bgra(
    uint64_t handle,
    uint32_t drm_fourcc,
    const uint8_t *data,
    size_t data_len,
    uint32_t stride,
    uint32_t w,
    uint32_t h,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !data) {
        set_err(err_buf, err_cap, "invalid encoder handle or null buffer");
        return -1;
    }
    VaEncState *st = (VaEncState *)(uintptr_t)handle;
    if (w > st->coded_w || h > st->coded_h) {
        set_err(err_buf, err_cap, "frame %ux%u exceeds encoder %ux%u", w, h, st->coded_w, st->coded_h);
        return -1;
    }
    if (stride < w * 4u || (size_t)stride * (size_t)h > data_len) {
        set_err(err_buf, err_cap, "BGRA buffer too small (%zu bytes for stride %u x %u)", data_len, stride, h);
        return -1;
    }
    uint32_t va_fourcc = 0;
    bool is_rgb = false;
    if (drm_to_va_fourcc(drm_fourcc, &va_fourcc, &is_rgb) != 0 || !is_rgb) {
        set_err(err_buf, err_cap, "unsupported RGB DRM fourcc 0x%x", drm_fourcc);
        return -1;
    }

    if (!st->has_rgb || st->rgb_fourcc != va_fourcc) {
        if (st->has_rgb) {
            vaDestroySurfaces(st->dpy, &st->rgb_surf, 1);
            st->has_rgb = false;
        }
        VASurfaceAttrib sattr = {0};
        sattr.type = VASurfaceAttribPixelFormat;
        sattr.flags = VA_SURFACE_ATTRIB_SETTABLE;
        sattr.value.type = VAGenericValueTypeInteger;
        sattr.value.value.i = (int32_t)va_fourcc;
        VAStatus vas = vaCreateSurfaces(st->dpy, VA_RT_FORMAT_RGB32, st->coded_w, st->coded_h, &st->rgb_surf, 1, &sattr, 1);
        if (vas != VA_STATUS_SUCCESS) {
            set_va_err(err_buf, err_cap, "vaCreateSurfaces (RGB)", vas);
            return -1;
        }
        st->rgb_fourcc = va_fourcc;
        st->has_rgb = true;
    }

    const uint8_t *planes[2] = { data, NULL };
    uint32_t pitches[2] = { stride, 0 };
    uint32_t rbytes[2] = { w * 4u, 0 };
    uint32_t rows[2] = { h, 0 };
    if (upload_planes_to_surface(st, st->rgb_surf, va_fourcc, st->coded_w, st->coded_h, 1, planes, pitches, rbytes, rows, err_buf, err_cap) != 0) {
        return -1;
    }
    return run_vpp(st, st->rgb_surf, w, h, true, err_buf, err_cap);
}

int32_t planck_va_enc_upload_yuv(
    uint64_t handle,
    uint32_t ten_bit,
    const uint8_t *y_data,
    size_t y_len,
    const uint8_t *uv_data,
    size_t uv_len,
    uint32_t y_stride,
    uint32_t uv_stride,
    uint32_t w,
    uint32_t h,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !y_data || !uv_data) {
        set_err(err_buf, err_cap, "invalid encoder handle or null YUV buffer");
        return -1;
    }
    VaEncState *st = (VaEncState *)(uintptr_t)handle;
    if ((ten_bit != 0) != (st->ten_bit != 0)) {
        set_err(err_buf, err_cap, "YUV bit depth mismatch with encoder");
        return -1;
    }
    if (w > st->coded_w || h > st->coded_h) {
        set_err(err_buf, err_cap, "frame %ux%u exceeds encoder %ux%u", w, h, st->coded_w, st->coded_h);
        return -1;
    }
    uint32_t bpp = ten_bit ? 2u : 1u;
    uint32_t row_bytes_y = w * bpp;
    uint32_t uv_rows = h / 2u;
    if (y_stride < row_bytes_y || (size_t)y_stride * (size_t)h > y_len ||
        uv_stride < row_bytes_y || (size_t)uv_stride * (size_t)uv_rows > uv_len) {
        set_err(err_buf, err_cap, "YUV plane buffers too small");
        return -1;
    }
    const uint8_t *planes[2] = { y_data, uv_data };
    uint32_t pitches[2] = { y_stride, uv_stride };
    uint32_t rbytes[2] = { row_bytes_y, row_bytes_y };
    uint32_t rows[2] = { h, uv_rows };
    return upload_planes_to_surface(st, st->input_surf, st->yuv_fourcc, st->coded_w, st->coded_h, 2, planes, pitches, rbytes, rows, err_buf, err_cap);
}

int32_t planck_va_enc_import_dmabuf(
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
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !fds || !offsets || !pitches || num_planes == 0 || num_planes > 4 ||
        fds_len < num_planes || offsets_len < num_planes || pitches_len < num_planes) {
        set_err(err_buf, err_cap, "invalid DMA-BUF descriptor");
        return -1;
    }
    VaEncState *st = (VaEncState *)(uintptr_t)handle;
    if (w > st->coded_w || h > st->coded_h) {
        set_err(err_buf, err_cap, "DMA-BUF %ux%u exceeds encoder %ux%u", w, h, st->coded_w, st->coded_h);
        return -1;
    }
    uint32_t va_fourcc = 0;
    bool is_rgb = false;
    if (drm_to_va_fourcc(drm_fourcc, &va_fourcc, &is_rgb) != 0) {
        set_err(err_buf, err_cap, "unsupported DMA-BUF fourcc 0x%x", drm_fourcc);
        return -1;
    }
    if (!is_rgb && va_fourcc != st->yuv_fourcc) {
        set_err(err_buf, err_cap, "DMA-BUF YUV fourcc 0x%x mismatches encoder 0x%x", va_fourcc, st->yuv_fourcc);
        return -1;
    }

    VASurfaceID imported = VA_INVALID_SURFACE;
    int free_slot = -1;
    for (int i = 0; i < IMPORT_CACHE_CAP; i++) {
        if (st->imports[i].used) {
            if (st->imports[i].serial == serial && st->imports[i].fd0 == fds[0]) {
                imported = st->imports[i].surf;
                break;
            }
        } else if (free_slot < 0) {
            free_slot = i;
        }
    }

    if (imported == VA_INVALID_SURFACE) {
        if (free_slot < 0) {
            for (int i = 0; i < IMPORT_CACHE_CAP; i++) {
                if (st->imports[i].used) {
                    vaDestroySurfaces(st->dpy, &st->imports[i].surf, 1);
                    st->imports[i].used = false;
                }
            }
            free_slot = 0;
        }
        VADRMPRIMESurfaceDescriptor desc;
        memset(&desc, 0, sizeof(desc));
        desc.fourcc = va_fourcc;
        desc.width = w;
        desc.height = h;
        desc.num_layers = 1;
        desc.layers[0].drm_format = drm_fourcc;
        desc.layers[0].num_planes = num_planes;

        for (uint32_t p = 0; p < num_planes; p++) {
            int obj = -1;
            for (uint32_t j = 0; j < desc.num_objects; j++) {
                if (desc.objects[j].fd == fds[p]) {
                    obj = (int)j;
                    break;
                }
            }
            if (obj < 0) {
                obj = (int)desc.num_objects;
                off_t sz = lseek(fds[p], 0, SEEK_END);
                desc.objects[obj].fd = fds[p];
                desc.objects[obj].size = (sz > 0) ? (uint32_t)sz : 0u;
                desc.objects[obj].drm_format_modifier = modifier;
                desc.num_objects++;
            }
            desc.layers[0].object_index[p] = (uint32_t)obj;
            desc.layers[0].offset[p] = offsets[p];
            desc.layers[0].pitch[p] = pitches[p];
        }

        VASurfaceAttrib attrs[2];
        memset(attrs, 0, sizeof(attrs));
        attrs[0].type = VASurfaceAttribMemoryType;
        attrs[0].flags = VA_SURFACE_ATTRIB_SETTABLE;
        attrs[0].value.type = VAGenericValueTypeInteger;
        attrs[0].value.value.i = VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2;
        attrs[1].type = VASurfaceAttribExternalBufferDescriptor;
        attrs[1].flags = VA_SURFACE_ATTRIB_SETTABLE;
        attrs[1].value.type = VAGenericValueTypePointer;
        attrs[1].value.value.p = &desc;

        uint32_t rt = is_rgb ? VA_RT_FORMAT_RGB32 : st->rt_format;
        VAStatus vas = vaCreateSurfaces(st->dpy, rt, w, h, &imported, 1, attrs, 2);
        if (vas != VA_STATUS_SUCCESS) {
            set_va_err(err_buf, err_cap, "vaCreateSurfaces (DMA-BUF)", vas);
            return -1;
        }
        st->imports[free_slot].serial = serial;
        st->imports[free_slot].fd0 = fds[0];
        st->imports[free_slot].surf = imported;
        st->imports[free_slot].used = true;
    }

    return run_vpp(st, imported, w, h, is_rgb, err_buf, err_cap);
}

static int add_va_buf(VaEncState *st, VABufferID *bufs, int *nbufs, VABufferType typ, const void *data, size_t size, uint8_t *err_buf, size_t err_cap) {
    if (*nbufs >= MAX_VA_BUFS) {
        set_err(err_buf, err_cap, "too many VA buffers for picture");
        return -1;
    }
    VABufferID id = VA_INVALID_ID;
    VAStatus vas = vaCreateBuffer(st->dpy, st->ctx, typ, (unsigned int)size, 1, (void *)data, &id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateBuffer", vas);
        return -1;
    }
    bufs[(*nbufs)++] = id;
    return 0;
}

static int add_misc_rc_buffers(
    VaEncState *st,
    VABufferID *bufs,
    int *nbufs,
    uint32_t bitrate_bps,
    uint32_t fps,
    bool reset_rc,
    uint8_t *err_buf,
    size_t err_cap
) {
    // Rate control
    {
        uint8_t raw[sizeof(VAEncMiscParameterBuffer) + sizeof(VAEncMiscParameterRateControl)];
        memset(raw, 0, sizeof(raw));
        VAEncMiscParameterBuffer *m = (VAEncMiscParameterBuffer *)raw;
        m->type = VAEncMiscParameterTypeRateControl;
        VAEncMiscParameterRateControl rc;
        memset(&rc, 0, sizeof(rc));
        rc.bits_per_second = bitrate_bps;
        rc.target_percentage = 100;
        rc.window_size = 1000;
        rc.rc_flags.bits.disable_frame_skip = 1;
        rc.rc_flags.bits.disable_bit_stuffing = 1;
        rc.rc_flags.bits.reset = reset_rc ? 1u : 0u;
        memcpy(m->data, &rc, sizeof(rc));
        if (add_va_buf(st, bufs, nbufs, VAEncMiscParameterBufferType, raw, sizeof(raw), err_buf, err_cap) != 0) {
            return -1;
        }
    }
    // Frame rate
    {
        uint8_t raw[sizeof(VAEncMiscParameterBuffer) + sizeof(VAEncMiscParameterFrameRate)];
        memset(raw, 0, sizeof(raw));
        VAEncMiscParameterBuffer *m = (VAEncMiscParameterBuffer *)raw;
        m->type = VAEncMiscParameterTypeFrameRate;
        VAEncMiscParameterFrameRate fr;
        memset(&fr, 0, sizeof(fr));
        fr.framerate = fps;
        memcpy(m->data, &fr, sizeof(fr));
        if (add_va_buf(st, bufs, nbufs, VAEncMiscParameterBufferType, raw, sizeof(raw), err_buf, err_cap) != 0) {
            return -1;
        }
    }
    // HRD / VBV (1 frame buffer for low-latency streaming)
    {
        uint8_t raw[sizeof(VAEncMiscParameterBuffer) + sizeof(VAEncMiscParameterHRD)];
        memset(raw, 0, sizeof(raw));
        VAEncMiscParameterBuffer *m = (VAEncMiscParameterBuffer *)raw;
        m->type = VAEncMiscParameterTypeHRD;
        VAEncMiscParameterHRD hrd;
        memset(&hrd, 0, sizeof(hrd));
        uint32_t vbv = bitrate_bps / (fps > 0 ? fps : 60u);
        if (vbv < 8192u) {
            vbv = 8192u;
        }
        hrd.initial_buffer_fullness = vbv;
        hrd.buffer_size = vbv;
        memcpy(m->data, &hrd, sizeof(hrd));
        if (add_va_buf(st, bufs, nbufs, VAEncMiscParameterBufferType, raw, sizeof(raw), err_buf, err_cap) != 0) {
            return -1;
        }
    }
    return 0;
}

static int add_packed_header(
    VaEncState *st,
    VABufferID *bufs,
    int *nbufs,
    uint32_t packed_type,
    uint32_t bit_length,
    uint8_t has_emulation_bytes,
    const uint8_t *data,
    size_t data_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    VAEncPackedHeaderParameterBuffer ph;
    memset(&ph, 0, sizeof(ph));
    ph.type = packed_type;
    ph.bit_length = bit_length;
    ph.has_emulation_bytes = has_emulation_bytes;
    if (add_va_buf(st, bufs, nbufs, VAEncPackedHeaderParameterBufferType, &ph, sizeof(ph), err_buf, err_cap) != 0) {
        return -1;
    }
    return add_va_buf(st, bufs, nbufs, VAEncPackedHeaderDataBufferType, data, data_len, err_buf, err_cap);
}

static int finish_and_read_coded(
    VaEncState *st,
    VABufferID *bufs,
    int nbufs,
    size_t *out_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    VAStatus vas = vaBeginPicture(st->dpy, st->ctx, st->input_surf);
    if (vas != VA_STATUS_SUCCESS) {
        for (int i = 0; i < nbufs; i++) {
            vaDestroyBuffer(st->dpy, bufs[i]);
        }
        set_va_err(err_buf, err_cap, "vaBeginPicture", vas);
        return -1;
    }
    vas = vaRenderPicture(st->dpy, st->ctx, bufs, nbufs);
    if (vas != VA_STATUS_SUCCESS) {
        vaEndPicture(st->dpy, st->ctx);
        for (int i = 0; i < nbufs; i++) {
            vaDestroyBuffer(st->dpy, bufs[i]);
        }
        set_va_err(err_buf, err_cap, "vaRenderPicture", vas);
        return -1;
    }
    vas = vaEndPicture(st->dpy, st->ctx);
    for (int i = 0; i < nbufs; i++) {
        vaDestroyBuffer(st->dpy, bufs[i]);
    }
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaEndPicture", vas);
        return -1;
    }
    vas = vaSyncSurface(st->dpy, st->input_surf);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaSyncSurface", vas);
        return -1;
    }

    VACodedBufferSegment *seg = NULL;
    vas = vaMapBuffer(st->dpy, st->coded_buf, (void **)&seg);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaMapBuffer (coded)", vas);
        return -1;
    }
    size_t total = 0;
    for (VACodedBufferSegment *s = seg; s != NULL; s = (VACodedBufferSegment *)s->next) {
        if (s->size > 0 && s->buf != NULL) {
            total += s->size;
        }
    }
    if (total > st->coded_copy_cap) {
        size_t new_cap = total + (total / 4u);
        if (new_cap < 65536u) {
            new_cap = 65536u;
        }
        uint8_t *nb = (uint8_t *)realloc(st->coded_copy, new_cap);
        if (!nb) {
            vaUnmapBuffer(st->dpy, st->coded_buf);
            set_err(err_buf, err_cap, "out of memory growing coded output buffer");
            return -1;
        }
        st->coded_copy = nb;
        st->coded_copy_cap = new_cap;
    }
    size_t pos = 0;
    for (VACodedBufferSegment *s = seg; s != NULL; s = (VACodedBufferSegment *)s->next) {
        if (s->size > 0 && s->buf != NULL) {
            memcpy(st->coded_copy + pos, s->buf, s->size);
            pos += s->size;
        }
    }
    st->coded_copy_len = pos;
    vas = vaUnmapBuffer(st->dpy, st->coded_buf);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaUnmapBuffer (coded)", vas);
        return -1;
    }
    if (out_len) {
        *out_len = pos;
    }
    return 0;
}

int32_t planck_va_enc_copy_coded(uint64_t handle, uint8_t *dst, size_t dst_len) {
    if (handle == 0 || !dst) {
        return -EINVAL;
    }
    VaEncState *st = (VaEncState *)(uintptr_t)handle;
    if (dst_len < st->coded_copy_len) {
        return -ENOSPC;
    }
    if (st->coded_copy_len > 0) {
        memcpy(dst, st->coded_copy, st->coded_copy_len);
    }
    return 0;
}

// params[0..23] for HEVC submit:
//  0: key (0/1), 1: send_rc (0/1), 2: have_ref (0/1), 3: cur_idx (0/1),
//  4: poc, 5: fps, 6: bitrate_bps, 7: profile_idc, 8: level_idc,
//  9: bit_depth_minus8, 10: log2_min_cb_minus3, 11: log2_diff_max_min_cb,
//  12: log2_min_tb_minus2, 13: log2_diff_max_min_tb, 14: max_th_inter,
//  15: max_th_intra, 16: init_qp_minus26 (bitcast i32), 17: five_minus_max_merge_cand,
//  18: feature_flags (bit0: strong_intra, bit1: amp, bit2: sao, bit3: temporal_mvp,
//                     bit4: sign_hiding, bit5: cip, bit6: tskip, bit7: cu_qp_delta,
//                     bit8: loop_filter_across_slices),
//  19: coding_type (1=I,2=P,3=B), 20: slice_type (2=I,1=P,0=B)
int32_t planck_va_enc_submit_hevc(
    uint64_t handle,
    const uint32_t *params,
    size_t params_len,
    const uint32_t *slice_starts,
    size_t slice_starts_len,
    const uint8_t *packed_ps,
    size_t packed_ps_len,
    const uint8_t *packed_slices,
    size_t packed_slices_len,
    const uint32_t *packed_slice_offsets,
    size_t packed_slice_offsets_len,
    const uint32_t *packed_slice_lens,
    size_t packed_slice_lens_len,
    size_t *out_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !params || params_len < 21 || !slice_starts || slice_starts_len < 2) {
        set_err(err_buf, err_cap, "invalid HEVC submit arguments");
        return -1;
    }
    VaEncState *st = (VaEncState *)(uintptr_t)handle;
    bool key = params[0] != 0;
    bool send_rc = params[1] != 0;
    bool have_ref = params[2] != 0;
    uint32_t cur_idx = params[3] & 1u;
    uint32_t poc = params[4];
    uint32_t fps = params[5];
    uint32_t bitrate_bps = params[6];
    uint32_t profile_idc = params[7];
    uint32_t level_idc = params[8];
    uint32_t depth = params[9];
    uint32_t min_cb_m3 = params[10];
    uint32_t diff_cb = params[11];
    uint32_t min_tb_m2 = params[12];
    uint32_t diff_tb = params[13];
    uint32_t th_inter = params[14];
    uint32_t th_intra = params[15];
    int32_t init_qp_m26 = (int32_t)params[16];
    uint32_t five_minus_merge = params[17];
    uint32_t ff = params[18];
    uint32_t coding_type = params[19];
    uint32_t slice_type = params[20];

    bool strong_intra = (ff & (1u << 0)) != 0;
    bool amp = (ff & (1u << 1)) != 0;
    bool sao = (ff & (1u << 2)) != 0;
    bool temporal_mvp = (ff & (1u << 3)) != 0;
    bool sign_hiding = (ff & (1u << 4)) != 0;
    bool cip = (ff & (1u << 5)) != 0;
    bool tskip = (ff & (1u << 6)) != 0;
    bool cu_qp_delta = (ff & (1u << 7)) != 0;
    bool loop_filter = (ff & (1u << 8)) != 0;

    VABufferID bufs[MAX_VA_BUFS];
    int nbufs = 0;

    if (key) {
        VAEncSequenceParameterBufferHEVC seq;
        memset(&seq, 0, sizeof(seq));
        seq.general_profile_idc = (uint8_t)profile_idc;
        seq.general_level_idc = (uint8_t)level_idc;
        seq.general_tier_flag = 0;
        seq.intra_period = fps * 10u;
        seq.intra_idr_period = fps * 10u;
        seq.ip_period = 1;
        seq.bits_per_second = bitrate_bps;
        seq.pic_width_in_luma_samples = (uint16_t)st->coded_w;
        seq.pic_height_in_luma_samples = (uint16_t)st->coded_h;
        seq.seq_fields.bits.chroma_format_idc = 1;
        seq.seq_fields.bits.bit_depth_luma_minus8 = depth;
        seq.seq_fields.bits.bit_depth_chroma_minus8 = depth;
        seq.seq_fields.bits.strong_intra_smoothing_enabled_flag = strong_intra ? 1u : 0u;
        seq.seq_fields.bits.amp_enabled_flag = amp ? 1u : 0u;
        seq.seq_fields.bits.sample_adaptive_offset_enabled_flag = sao ? 1u : 0u;
        seq.seq_fields.bits.sps_temporal_mvp_enabled_flag = temporal_mvp ? 1u : 0u;
        seq.seq_fields.bits.low_delay_seq = 1;
        seq.log2_min_luma_coding_block_size_minus3 = (uint8_t)min_cb_m3;
        seq.log2_diff_max_min_luma_coding_block_size = (uint8_t)diff_cb;
        seq.log2_min_transform_block_size_minus2 = (uint8_t)min_tb_m2;
        seq.log2_diff_max_min_transform_block_size = (uint8_t)diff_tb;
        seq.max_transform_hierarchy_depth_inter = (uint8_t)th_inter;
        seq.max_transform_hierarchy_depth_intra = (uint8_t)th_intra;
        if (add_va_buf(st, bufs, &nbufs, VAEncSequenceParameterBufferType, &seq, sizeof(seq), err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    if (key || send_rc) {
        if (add_misc_rc_buffers(st, bufs, &nbufs, bitrate_bps, fps, send_rc && have_ref, err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    VASurfaceID cur_surf = st->recon_surf[cur_idx];
    VASurfaceID ref_surf = st->recon_surf[1u - cur_idx];

    VAEncPictureParameterBufferHEVC pic;
    memset(&pic, 0, sizeof(pic));
    pic.decoded_curr_pic.picture_id = cur_surf;
    pic.decoded_curr_pic.pic_order_cnt = (int32_t)poc;
    pic.decoded_curr_pic.flags = 0;
    for (int i = 0; i < 15; i++) {
        pic.reference_frames[i].picture_id = VA_INVALID_SURFACE;
        pic.reference_frames[i].pic_order_cnt = 0;
        pic.reference_frames[i].flags = VA_PICTURE_HEVC_INVALID;
    }
    if (!key) {
        pic.reference_frames[0].picture_id = ref_surf;
        pic.reference_frames[0].pic_order_cnt = (int32_t)(poc - 1u);
        pic.reference_frames[0].flags = 0;
    }
    pic.coded_buf = st->coded_buf;
    pic.collocated_ref_pic_index = (temporal_mvp && !key) ? 0u : 0xffu;
    pic.pic_init_qp = (uint8_t)(26 + init_qp_m26);
    pic.num_ref_idx_l0_default_active_minus1 = 0;
    pic.nal_unit_type = key ? 19u /* IDR_W_RADL */ : 1u /* TRAIL_R */;
    pic.pic_fields.bits.idr_pic_flag = key ? 1u : 0u;
    pic.pic_fields.bits.coding_type = coding_type;
    pic.pic_fields.bits.reference_pic_flag = 1;
    pic.pic_fields.bits.sign_data_hiding_enabled_flag = sign_hiding ? 1u : 0u;
    pic.pic_fields.bits.constrained_intra_pred_flag = cip ? 1u : 0u;
    pic.pic_fields.bits.transform_skip_enabled_flag = tskip ? 1u : 0u;
    pic.pic_fields.bits.cu_qp_delta_enabled_flag = cu_qp_delta ? 1u : 0u;
    pic.pic_fields.bits.pps_loop_filter_across_slices_enabled_flag = loop_filter ? 1u : 0u;
    if (add_va_buf(st, bufs, &nbufs, VAEncPictureParameterBufferType, &pic, sizeof(pic), err_buf, err_cap) != 0) {
        goto fail;
    }

    if (st->packed && key && packed_ps && packed_ps_len > 0) {
        if (add_packed_header(st, bufs, &nbufs, VAEncPackedHeaderSequence, (uint32_t)(packed_ps_len * 8u), 1, packed_ps, packed_ps_len, err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    size_t num_slices = slice_starts_len - 1u;
    for (size_t i = 0; i < num_slices; i++) {
        if (st->packed && packed_slices && i < packed_slice_offsets_len && i < packed_slice_lens_len) {
            uint32_t off = packed_slice_offsets[i];
            uint32_t len = packed_slice_lens[i];
            if ((size_t)off + (size_t)len <= packed_slices_len && len > 0) {
                if (add_packed_header(st, bufs, &nbufs, VAEncPackedHeaderSlice, len * 8u, 1, packed_slices + off, len, err_buf, err_cap) != 0) {
                    goto fail;
                }
            }
        }
        VAEncSliceParameterBufferHEVC sl;
        memset(&sl, 0, sizeof(sl));
        sl.slice_segment_address = slice_starts[i];
        sl.num_ctu_in_slice = slice_starts[i + 1u] - slice_starts[i];
        sl.slice_type = (uint8_t)slice_type;
        for (int k = 0; k < 15; k++) {
            sl.ref_pic_list0[k].picture_id = VA_INVALID_SURFACE;
            sl.ref_pic_list0[k].flags = VA_PICTURE_HEVC_INVALID;
            sl.ref_pic_list1[k].picture_id = VA_INVALID_SURFACE;
            sl.ref_pic_list1[k].flags = VA_PICTURE_HEVC_INVALID;
        }
        if (!key) {
            sl.ref_pic_list0[0].picture_id = ref_surf;
            sl.ref_pic_list0[0].pic_order_cnt = (int32_t)(poc - 1u);
            sl.ref_pic_list0[0].flags = 0;
            if (st->low_delay_b) {
                sl.ref_pic_list1[0].picture_id = ref_surf;
                sl.ref_pic_list1[0].pic_order_cnt = (int32_t)(poc - 1u);
                sl.ref_pic_list1[0].flags = 0;
            }
        }
        sl.max_num_merge_cand = (uint8_t)(5u - five_minus_merge);
        sl.slice_fields.bits.last_slice_of_pic_flag = (i == num_slices - 1u) ? 1u : 0u;
        sl.slice_fields.bits.slice_temporal_mvp_enabled_flag = (temporal_mvp && !key) ? 1u : 0u;
        sl.slice_fields.bits.slice_sao_luma_flag = sao ? 1u : 0u;
        sl.slice_fields.bits.slice_sao_chroma_flag = sao ? 1u : 0u;
        sl.slice_fields.bits.slice_loop_filter_across_slices_enabled_flag = loop_filter ? 1u : 0u;
        sl.slice_fields.bits.collocated_from_l0_flag = (st->low_delay_b && !key) ? 1u : 0u;
        if (add_va_buf(st, bufs, &nbufs, VAEncSliceParameterBufferType, &sl, sizeof(sl), err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    return finish_and_read_coded(st, bufs, nbufs, out_len, err_buf, err_cap);

fail:
    for (int i = 0; i < nbufs; i++) {
        vaDestroyBuffer(st->dpy, bufs[i]);
    }
    return -1;
}

// params[0..10] for H.264 submit:
//  0: key (0/1), 1: send_rc (0/1), 2: have_ref (0/1), 3: cur_idx (0/1),
//  4: frame_num, 5: ref_frame_num, 6: poc, 7: ref_poc, 8: idr_pic_id,
//  9: fps, 10: bitrate_bps, 11: level_idc
int32_t planck_va_enc_submit_h264(
    uint64_t handle,
    const uint32_t *params,
    size_t params_len,
    const uint32_t *slice_starts,
    size_t slice_starts_len,
    const uint8_t *packed_sps,
    size_t packed_sps_len,
    const uint8_t *packed_pps,
    size_t packed_pps_len,
    const uint8_t *packed_slices,
    size_t packed_slices_len,
    const uint32_t *packed_slice_offsets,
    size_t packed_slice_offsets_len,
    const uint32_t *packed_slice_byte_lens,
    size_t packed_slice_byte_lens_len,
    const uint32_t *packed_slice_bit_lens,
    size_t packed_slice_bit_lens_len,
    size_t *out_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !params || params_len < 12 || !slice_starts || slice_starts_len < 2) {
        set_err(err_buf, err_cap, "invalid H.264 submit arguments");
        return -1;
    }
    VaEncState *st = (VaEncState *)(uintptr_t)handle;
    bool key = params[0] != 0;
    bool send_rc = params[1] != 0;
    bool have_ref = params[2] != 0;
    uint32_t cur_idx = params[3] & 1u;
    uint32_t frame_num = params[4];
    uint32_t ref_frame_num = params[5];
    uint32_t poc = params[6];
    uint32_t ref_poc = params[7];
    uint32_t idr_pic_id = params[8];
    uint32_t fps = params[9];
    uint32_t bitrate_bps = params[10];
    uint32_t level_idc = params[11];

    VABufferID bufs[MAX_VA_BUFS];
    int nbufs = 0;

    if (key) {
        VAEncSequenceParameterBufferH264 seq;
        memset(&seq, 0, sizeof(seq));
        seq.seq_parameter_set_id = 0;
        seq.level_idc = (uint8_t)level_idc;
        seq.intra_period = fps * 10u;
        seq.intra_idr_period = fps * 10u;
        seq.ip_period = 1;
        seq.bits_per_second = bitrate_bps;
        seq.max_num_ref_frames = 1;
        seq.picture_width_in_mbs = (uint16_t)(st->coded_w / 16u);
        seq.picture_height_in_mbs = (uint16_t)(st->coded_h / 16u);
        seq.seq_fields.bits.chroma_format_idc = 1;
        seq.seq_fields.bits.frame_mbs_only_flag = 1;
        seq.seq_fields.bits.direct_8x8_inference_flag = 1;
        seq.seq_fields.bits.log2_max_frame_num_minus4 = 4;
        seq.seq_fields.bits.pic_order_cnt_type = 0;
        seq.seq_fields.bits.log2_max_pic_order_cnt_lsb_minus4 = 4;
        if (st->coded_w != st->vis_w || st->coded_h != st->vis_h) {
            seq.frame_cropping_flag = 1;
            seq.frame_crop_left_offset = 0;
            seq.frame_crop_right_offset = (st->coded_w - st->vis_w) / 2u;
            seq.frame_crop_top_offset = 0;
            seq.frame_crop_bottom_offset = (st->coded_h - st->vis_h) / 2u;
        }
        seq.vui_parameters_present_flag = 1;
        seq.vui_fields.bits.timing_info_present_flag = 1;
        seq.vui_fields.bits.fixed_frame_rate_flag = 1;
        seq.vui_fields.bits.bitstream_restriction_flag = 1;
        seq.vui_fields.bits.motion_vectors_over_pic_boundaries_flag = 1;
        seq.vui_fields.bits.log2_max_mv_length_horizontal = 15;
        seq.vui_fields.bits.log2_max_mv_length_vertical = 15;
        seq.num_units_in_tick = 1;
        seq.time_scale = fps * 2u;
        if (add_va_buf(st, bufs, &nbufs, VAEncSequenceParameterBufferType, &seq, sizeof(seq), err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    if (key || send_rc) {
        if (add_misc_rc_buffers(st, bufs, &nbufs, bitrate_bps, fps, send_rc && have_ref, err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    VASurfaceID cur_surf = st->recon_surf[cur_idx];
    VASurfaceID ref_surf = st->recon_surf[1u - cur_idx];

    VAEncPictureParameterBufferH264 pic;
    memset(&pic, 0, sizeof(pic));
    pic.CurrPic.picture_id = cur_surf;
    pic.CurrPic.frame_idx = frame_num;
    pic.CurrPic.flags = 0;
    pic.CurrPic.TopFieldOrderCnt = (int32_t)(poc * 2u);
    pic.CurrPic.BottomFieldOrderCnt = (int32_t)(poc * 2u);
    for (int i = 0; i < 16; i++) {
        pic.ReferenceFrames[i].picture_id = VA_INVALID_SURFACE;
        pic.ReferenceFrames[i].flags = VA_PICTURE_H264_INVALID;
    }
    if (!key) {
        pic.ReferenceFrames[0].picture_id = ref_surf;
        pic.ReferenceFrames[0].frame_idx = ref_frame_num;
        pic.ReferenceFrames[0].flags = VA_PICTURE_H264_SHORT_TERM_REFERENCE;
        pic.ReferenceFrames[0].TopFieldOrderCnt = (int32_t)(ref_poc * 2u);
        pic.ReferenceFrames[0].BottomFieldOrderCnt = (int32_t)(ref_poc * 2u);
    }
    pic.coded_buf = st->coded_buf;
    pic.pic_parameter_set_id = 0;
    pic.seq_parameter_set_id = 0;
    pic.frame_num = (uint16_t)frame_num;
    pic.pic_init_qp = 26;
    pic.num_ref_idx_l0_active_minus1 = 0;
    pic.num_ref_idx_l1_active_minus1 = 0;
    pic.pic_fields.bits.idr_pic_flag = key ? 1u : 0u;
    pic.pic_fields.bits.reference_pic_flag = 1;
    pic.pic_fields.bits.entropy_coding_mode_flag = (st->h264_profile_idc >= 77u) ? 1u : 0u;
    pic.pic_fields.bits.transform_8x8_mode_flag = (st->h264_profile_idc == 100u) ? 1u : 0u;
    pic.pic_fields.bits.deblocking_filter_control_present_flag = 1;
    if (add_va_buf(st, bufs, &nbufs, VAEncPictureParameterBufferType, &pic, sizeof(pic), err_buf, err_cap) != 0) {
        goto fail;
    }

    if (st->packed && key) {
        if (packed_sps && packed_sps_len > 0) {
            if (add_packed_header(st, bufs, &nbufs, VAEncPackedHeaderH264_SPS, (uint32_t)(packed_sps_len * 8u), 1, packed_sps, packed_sps_len, err_buf, err_cap) != 0) {
                goto fail;
            }
        }
        if (packed_pps && packed_pps_len > 0) {
            if (add_packed_header(st, bufs, &nbufs, VAEncPackedHeaderH264_PPS, (uint32_t)(packed_pps_len * 8u), 1, packed_pps, packed_pps_len, err_buf, err_cap) != 0) {
                goto fail;
            }
        }
    }

    size_t num_slices = slice_starts_len - 1u;
    for (size_t i = 0; i < num_slices; i++) {
        if (st->packed && packed_slices &&
            i < packed_slice_offsets_len && i < packed_slice_byte_lens_len && i < packed_slice_bit_lens_len) {
            uint32_t off = packed_slice_offsets[i];
            uint32_t blen = packed_slice_byte_lens[i];
            uint32_t bitlen = packed_slice_bit_lens[i];
            if ((size_t)off + (size_t)blen <= packed_slices_len && blen > 0 && bitlen > 0) {
                if (add_packed_header(st, bufs, &nbufs, VAEncPackedHeaderH264_Slice, bitlen, 0, packed_slices + off, blen, err_buf, err_cap) != 0) {
                    goto fail;
                }
            }
        }
        VAEncSliceParameterBufferH264 sl;
        memset(&sl, 0, sizeof(sl));
        sl.macroblock_address = slice_starts[i];
        sl.num_macroblocks = slice_starts[i + 1u] - slice_starts[i];
        sl.macroblock_info = VA_INVALID_ID;
        sl.slice_type = key ? 2u : 0u; // 2=I, 0=P
        sl.pic_parameter_set_id = 0;
        sl.idr_pic_id = (uint16_t)idr_pic_id;
        sl.pic_order_cnt_lsb = (uint16_t)((poc * 2u) & 0xffu);
        sl.num_ref_idx_active_override_flag = 0;
        sl.num_ref_idx_l0_active_minus1 = 0;
        sl.num_ref_idx_l1_active_minus1 = 0;
        for (int k = 0; k < 32; k++) {
            sl.RefPicList0[k].picture_id = VA_INVALID_SURFACE;
            sl.RefPicList0[k].flags = VA_PICTURE_H264_INVALID;
            sl.RefPicList1[k].picture_id = VA_INVALID_SURFACE;
            sl.RefPicList1[k].flags = VA_PICTURE_H264_INVALID;
        }
        if (!key) {
            sl.RefPicList0[0] = pic.ReferenceFrames[0];
        }
        sl.cabac_init_idc = 0;
        sl.slice_qp_delta = 0;
        sl.disable_deblocking_filter_idc = 0;
        if (add_va_buf(st, bufs, &nbufs, VAEncSliceParameterBufferType, &sl, sizeof(sl), err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    return finish_and_read_coded(st, bufs, nbufs, out_len, err_buf, err_cap);

fail:
    for (int i = 0; i < nbufs; i++) {
        vaDestroyBuffer(st->dpy, bufs[i]);
    }
    return -1;
}
