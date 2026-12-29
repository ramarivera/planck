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

    // Reusable staging for packets exceeding the submitted writable slice.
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

#include "vaapi_enc_input.h"
#include "vaapi_enc_submit.h"
