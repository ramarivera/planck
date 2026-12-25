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
#include <va/va_dec_hevc.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>
#include <va/va_vpp.h>

enum {
    DEC_PROFILE_HEVC_MAIN = 1,
    DEC_PROFILE_HEVC_MAIN10 = 2,
    DEC_PROFILE_H264_CONSTRAINED_BASELINE = 3,
    DEC_PROFILE_H264_MAIN = 4,
    DEC_PROFILE_H264_HIGH = 5,
};

enum {
    DEC_PROBE_HEVC_MAIN = 1u << 0,
    DEC_PROBE_HEVC_MAIN10 = 1u << 1,
    DEC_PROBE_H264 = 1u << 2,
};

#define MAX_DEC_SURFACES 32
#define MAX_DEC_VA_BUFS 512

typedef struct {
    VASurfaceID id;
    bool exported;
    uint32_t drm_fourcc;
    uint64_t modifier;
    uint32_t planes;
    int32_t fds[4];
    uint32_t offsets[4];
    uint32_t pitches[4];
    uint64_t serial;
} SurfaceSlot;

typedef struct {
    int fd;
    VADisplay dpy;
    char vendor[256];

    VAConfigID config;
    VAContextID ctx;
    bool has_config;
    bool has_ctx;
    uint32_t active_profile;
    uint32_t coded_w;
    uint32_t coded_h;
    uint32_t ten_bit;
    uint32_t num_surfaces;
    SurfaceSlot surfaces[MAX_DEC_SURFACES];

    // Fallback staging VAImage for YUV readback when vaDeriveImage fails.
    VAImage yuv_img;
    bool has_yuv_img;

    // Lazy VPP + BGRA surface for readback_bgra().
    VAConfigID vpp_config;
    VAContextID vpp_ctx;
    VASurfaceID bgra_surf;
    uint32_t bgra_w;
    uint32_t bgra_h;
    bool has_vpp;
    VAImage bgra_img;
    bool has_bgra_img;

    uint64_t next_serial;
} VaDecState;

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
    set_err(buf, cap, "vaapi-dec: %s: %s (%d)", what, s ? s : "unknown", (int)st);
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

static bool has_vld(VADisplay dpy, VAProfile profile) {
    int max_ep = vaMaxNumEntrypoints(dpy);
    if (max_ep <= 0 || max_ep > 64) {
        return false;
    }
    VAEntrypoint eps[64];
    int got = 0;
    if (vaQueryConfigEntrypoints(dpy, profile, eps, &got) != VA_STATUS_SUCCESS) {
        return false;
    }
    for (int i = 0; i < got; i++) {
        if (eps[i] == VAEntrypointVLD) {
            return true;
        }
    }
    return false;
}

static int open_display(const char *cpath, int *out_fd, VADisplay *out_dpy, uint8_t *err_buf, size_t err_cap) {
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

int32_t planck_va_dec_probe(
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
    if (open_display(cpath, &fd, &dpy, NULL, 0) != 0) {
        return -ENODEV;
    }
    uint32_t flags = 0;
    if (has_vld(dpy, VAProfileHEVCMain)) {
        flags |= DEC_PROBE_HEVC_MAIN;
    }
    if (has_vld(dpy, VAProfileHEVCMain10)) {
        flags |= DEC_PROBE_HEVC_MAIN10;
    }
    if (has_vld(dpy, VAProfileH264High) ||
        has_vld(dpy, VAProfileH264Main) ||
        has_vld(dpy, VAProfileH264ConstrainedBaseline)) {
        flags |= DEC_PROBE_H264;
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

static void close_slot_fds(SurfaceSlot *sl) {
    if (!sl->exported) {
        return;
    }
    for (uint32_t i = 0; i < sl->planes && i < 4; i++) {
        int32_t fd = sl->fds[i];
        if (fd <= 0) {
            continue;
        }
        bool dup = false;
        for (uint32_t j = 0; j < i; j++) {
            if (sl->fds[j] == fd) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            close(fd);
        }
    }
    for (int i = 0; i < 4; i++) {
        sl->fds[i] = -1;
        sl->offsets[i] = 0;
        sl->pitches[i] = 0;
    }
    sl->planes = 0;
    sl->exported = false;
}

static void destroy_vpp(VaDecState *st) {
    if (st->has_bgra_img) {
        vaDestroyImage(st->dpy, st->bgra_img.image_id);
        st->has_bgra_img = false;
    }
    if (st->has_vpp) {
        vaDestroyContext(st->dpy, st->vpp_ctx);
        vaDestroySurfaces(st->dpy, &st->bgra_surf, 1);
        vaDestroyConfig(st->dpy, st->vpp_config);
        st->has_vpp = false;
        st->bgra_w = 0;
        st->bgra_h = 0;
    }
}

static void destroy_context(VaDecState *st) {
    if (!st->dpy) {
        return;
    }
    if (st->has_ctx) {
        vaDestroyContext(st->dpy, st->ctx);
        st->has_ctx = false;
    }
    if (st->num_surfaces > 0) {
        VASurfaceID ids[MAX_DEC_SURFACES];
        for (uint32_t i = 0; i < st->num_surfaces; i++) {
            close_slot_fds(&st->surfaces[i]);
            ids[i] = st->surfaces[i].id;
        }
        vaDestroySurfaces(st->dpy, ids, (int)st->num_surfaces);
        st->num_surfaces = 0;
    }
    if (st->has_yuv_img) {
        vaDestroyImage(st->dpy, st->yuv_img.image_id);
        st->has_yuv_img = false;
    }
    if (st->has_config) {
        vaDestroyConfig(st->dpy, st->config);
        st->has_config = false;
    }
    st->active_profile = 0;
    st->coded_w = 0;
    st->coded_h = 0;
    st->ten_bit = 0;
}

void planck_va_dec_close(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    VaDecState *st = (VaDecState *)(uintptr_t)handle;
    if (st->dpy) {
        destroy_vpp(st);
        destroy_context(st);
        vaTerminate(st->dpy);
        st->dpy = NULL;
    }
    if (st->fd >= 0) {
        close(st->fd);
        st->fd = -1;
    }
    free(st);
}

uint64_t planck_va_dec_open(
    const uint8_t *path,
    size_t path_len,
    uint32_t *out_flags,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (out_flags) {
        *out_flags = 0;
    }
    char cpath[512];
    if (copy_path(path, path_len, cpath, sizeof(cpath)) != 0) {
        set_err(err_buf, err_cap, "invalid render node path");
        return 0;
    }
    VaDecState *st = (VaDecState *)calloc(1, sizeof(VaDecState));
    if (!st) {
        set_err(err_buf, err_cap, "out of memory");
        return 0;
    }
    st->fd = -1;
    st->next_serial = 1;
    if (open_display(cpath, &st->fd, &st->dpy, err_buf, err_cap) != 0) {
        free(st);
        return 0;
    }
    const char *v = vaQueryVendorString(st->dpy);
    if (v) {
        snprintf(st->vendor, sizeof(st->vendor), "%s", v);
    }
    uint32_t flags = 0;
    if (has_vld(st->dpy, VAProfileHEVCMain)) {
        flags |= DEC_PROBE_HEVC_MAIN;
    }
    if (has_vld(st->dpy, VAProfileHEVCMain10)) {
        flags |= DEC_PROBE_HEVC_MAIN10;
    }
    if (has_vld(st->dpy, VAProfileH264High) ||
        has_vld(st->dpy, VAProfileH264Main) ||
        has_vld(st->dpy, VAProfileH264ConstrainedBaseline)) {
        flags |= DEC_PROBE_H264;
    }
    if (out_flags) {
        *out_flags = flags;
    }
    return (uint64_t)(uintptr_t)st;
}

int32_t planck_va_dec_vendor(uint64_t handle, uint8_t *buf, size_t cap, size_t *out_len) {
    if (out_len) {
        *out_len = 0;
    }
    if (handle == 0) {
        return -EINVAL;
    }
    VaDecState *st = (VaDecState *)(uintptr_t)handle;
    if (out_len) {
        *out_len = copy_cstr(st->vendor, buf, cap);
    }
    return 0;
}

static VAProfile resolve_profile(VADisplay dpy, uint32_t profile_code) {
    switch (profile_code) {
        case DEC_PROFILE_HEVC_MAIN:
            return has_vld(dpy, VAProfileHEVCMain) ? VAProfileHEVCMain : VAProfileNone;
        case DEC_PROFILE_HEVC_MAIN10:
            return has_vld(dpy, VAProfileHEVCMain10) ? VAProfileHEVCMain10 : VAProfileNone;
        case DEC_PROFILE_H264_CONSTRAINED_BASELINE:
            if (has_vld(dpy, VAProfileH264ConstrainedBaseline)) return VAProfileH264ConstrainedBaseline;
            if (has_vld(dpy, VAProfileH264Main)) return VAProfileH264Main;
            if (has_vld(dpy, VAProfileH264High)) return VAProfileH264High;
            return VAProfileNone;
        case DEC_PROFILE_H264_MAIN:
            if (has_vld(dpy, VAProfileH264Main)) return VAProfileH264Main;
            if (has_vld(dpy, VAProfileH264High)) return VAProfileH264High;
            return VAProfileNone;
        case DEC_PROFILE_H264_HIGH:
            if (has_vld(dpy, VAProfileH264High)) return VAProfileH264High;
            return VAProfileNone;
        default:
            return VAProfileNone;
    }
}

int32_t planck_va_dec_configure(
    uint64_t handle,
    uint32_t profile_code,
    uint32_t coded_w,
    uint32_t coded_h,
    uint32_t ten_bit,
    uint32_t surface_count,
    uint32_t *out_surface_ids,
    size_t out_surface_ids_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || surface_count == 0 || surface_count > MAX_DEC_SURFACES || !out_surface_ids || out_surface_ids_len < surface_count) {
        set_err(err_buf, err_cap, "invalid decoder configure arguments");
        return -1;
    }
    VaDecState *st = (VaDecState *)(uintptr_t)handle;
    destroy_context(st);

    VAProfile prof = resolve_profile(st->dpy, profile_code);
    if (prof == VAProfileNone) {
        set_err(err_buf, err_cap, "unsupported decode profile %u on %s", profile_code, st->vendor);
        return -1;
    }

    uint32_t rt = ten_bit ? VA_RT_FORMAT_YUV420_10 : VA_RT_FORMAT_YUV420;
    uint32_t fourcc = ten_bit ? VA_FOURCC_P010 : VA_FOURCC_NV12;

    VAConfigAttrib attr = { .type = VAConfigAttribRTFormat, .value = rt };
    VAStatus vas = vaCreateConfig(st->dpy, prof, VAEntrypointVLD, &attr, 1, &st->config);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateConfig", vas);
        return -1;
    }
    st->has_config = true;

    VASurfaceAttrib sattr;
    memset(&sattr, 0, sizeof(sattr));
    sattr.type = VASurfaceAttribPixelFormat;
    sattr.flags = VA_SURFACE_ATTRIB_SETTABLE;
    sattr.value.type = VAGenericValueTypeInteger;
    sattr.value.value.i = (int32_t)fourcc;

    VASurfaceID ids[MAX_DEC_SURFACES];
    vas = vaCreateSurfaces(st->dpy, rt, coded_w, coded_h, ids, surface_count, &sattr, 1);
    if (vas != VA_STATUS_SUCCESS) {
        destroy_context(st);
        set_va_err(err_buf, err_cap, "vaCreateSurfaces", vas);
        return -1;
    }
    st->num_surfaces = surface_count;
    for (uint32_t i = 0; i < surface_count; i++) {
        memset(&st->surfaces[i], 0, sizeof(SurfaceSlot));
        st->surfaces[i].id = ids[i];
        for (int k = 0; k < 4; k++) {
            st->surfaces[i].fds[k] = -1;
        }
        out_surface_ids[i] = ids[i];
    }

    vas = vaCreateContext(st->dpy, st->config, (int)coded_w, (int)coded_h, VA_PROGRESSIVE, ids, (int)surface_count, &st->ctx);
    if (vas != VA_STATUS_SUCCESS) {
        destroy_context(st);
        set_va_err(err_buf, err_cap, "vaCreateContext", vas);
        return -1;
    }
    st->has_ctx = true;
    st->active_profile = profile_code;
    st->coded_w = coded_w;
    st->coded_h = coded_h;
    st->ten_bit = ten_bit;
    return 0;
}

static int add_buf(VaDecState *st, VABufferID *bufs, int *nbufs, VABufferType typ, const void *data, size_t size, uint8_t *err_buf, size_t err_cap) {
    if (*nbufs >= MAX_DEC_VA_BUFS) {
        set_err(err_buf, err_cap, "too many VA buffers");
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

// ============================================================================
// HEVC Decode Submission (real VAPictureParameterBufferHEVC /
// VASliceParameterBufferHEVC / VAIQMatrixBufferHEVC from <va/va_dec_hevc.h>)
// ============================================================================

// pic_i32 layout (length 76):
//   0: cur_slot
//   1: cur_poc
//   2..46 (15 * 3): ref[i] = (slot_or_neg1, poc, flags)
//   47: width, 48: height, 49: pic_fields_value
//   50: max_dec_pic_buffering_minus1, 51: bit_depth_luma, 52: bit_depth_chroma
//   53: pcm_bd_luma, 54: pcm_bd_chroma
//   55: min_cb_m3, 56: diff_cb, 57: min_tb_m2, 58: diff_tb
//   59: min_pcm_m3, 60: diff_pcm, 61: max_th_intra, 62: max_th_inter
//   63: init_qp_m26, 64: diff_cu_qp_delta_depth, 65: cb_qp_off, 66: cr_qp_off
//   67: log2_par_merge_m2, 68: num_tile_cols_m1, 69: num_tile_rows_m1
//   70: slice_parsing_fields_value, 71: log2_max_poc_lsb_m4
//   72: num_st_rps, 73: num_lt_sps, 74: num_ref_l0_def_m1, 75: num_ref_l1_def_m1
//   76: beta_off_div2, 77: tc_off_div2, 78: num_extra_slice_bits, 79: st_rps_bits
//   80: send_iq (0/1)
//
// tile_u16 layout: 19 col widths + 21 row heights = 40 entries
// iq_bytes layout (if send_iq != 0, 1000 bytes):
//   list4[6*16=96] + list8[6*64=384] + list16[6*64=384] + list32[2*64=128] + dc16[6] + dc32[2] = 1000 bytes
//
// Per-slice stride in slice_i32 = 224 entries:
//   0: nal_offset_in_blob, 1: nal_len, 2: data_byte_offset, 3: segment_address,
//   4: long_slice_flags_value, 5: collocated_ref_idx,
//   6: num_ref_l0_m1, 7: num_ref_l1_m1,
//   8: qp_delta, 9: cb_qp_off, 10: cr_qp_off, 11: beta_off, 12: tc_off,
//   13: luma_log2_weight_denom, 14: delta_chroma_log2_weight_denom,
//   15: five_minus_max_merge_cand, 16: num_entry_point_offsets, 17: epb_in_header
//   18..47 (30): ref_pic_list[0][0..14], ref_pic_list[1][0..14]
//   48..62 (15): delta_luma_weight_l0, 63..77 (15): luma_offset_l0
//   78..107 (30): delta_chroma_weight_l0[15][2], 108..137 (30): chroma_offset_l0[15][2]
//   138..152 (15): delta_luma_weight_l1, 153..167 (15): luma_offset_l1
//   168..197 (30): delta_chroma_weight_l1[15][2], 198..227 (30): chroma_offset_l1[15][2]
//   Total per slice = 228 i32s!

#define HEVC_SLICE_STRIDE 228

int32_t planck_va_dec_render_hevc(
    uint64_t handle,
    const int32_t *pic_i32,
    size_t pic_i32_len,
    const uint16_t *tile_u16,
    size_t tile_u16_len,
    const uint8_t *iq_bytes,
    size_t iq_bytes_len,
    const int32_t *slice_i32,
    size_t slice_i32_len,
    uint32_t num_slices,
    const uint8_t *slice_blob,
    size_t slice_blob_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !pic_i32 || pic_i32_len < 81 || !tile_u16 || tile_u16_len < 40 ||
        !slice_i32 || num_slices == 0 || slice_i32_len < (size_t)num_slices * HEVC_SLICE_STRIDE || !slice_blob) {
        set_err(err_buf, err_cap, "invalid HEVC render arguments");
        return -1;
    }
    VaDecState *st = (VaDecState *)(uintptr_t)handle;
    if (!st->has_ctx) {
        set_err(err_buf, err_cap, "decoder context not configured");
        return -1;
    }
    uint32_t cur_slot = (uint32_t)pic_i32[0];
    if (cur_slot >= st->num_surfaces) {
        set_err(err_buf, err_cap, "invalid cur_slot %u", cur_slot);
        return -1;
    }
    VASurfaceID cur_id = st->surfaces[cur_slot].id;

    VAPictureParameterBufferHEVC pp;
    memset(&pp, 0, sizeof(pp));
    pp.CurrPic.picture_id = cur_id;
    pp.CurrPic.pic_order_cnt = pic_i32[1];
    pp.CurrPic.flags = 0;

    for (int i = 0; i < 15; i++) {
        int32_t rslot = pic_i32[2 + i * 3];
        int32_t rpoc = pic_i32[2 + i * 3 + 1];
        uint32_t rflags = (uint32_t)pic_i32[2 + i * 3 + 2];
        if (rslot >= 0 && (uint32_t)rslot < st->num_surfaces) {
            pp.ReferenceFrames[i].picture_id = st->surfaces[rslot].id;
            pp.ReferenceFrames[i].pic_order_cnt = rpoc;
            pp.ReferenceFrames[i].flags = rflags;
        } else {
            pp.ReferenceFrames[i].picture_id = VA_INVALID_SURFACE;
            pp.ReferenceFrames[i].pic_order_cnt = 0;
            pp.ReferenceFrames[i].flags = VA_PICTURE_HEVC_INVALID;
        }
    }

    pp.pic_width_in_luma_samples = (uint16_t)pic_i32[47];
    pp.pic_height_in_luma_samples = (uint16_t)pic_i32[48];
    pp.pic_fields.value = (uint32_t)pic_i32[49];
    pp.sps_max_dec_pic_buffering_minus1 = (uint8_t)pic_i32[50];
    pp.bit_depth_luma_minus8 = (uint8_t)pic_i32[51];
    pp.bit_depth_chroma_minus8 = (uint8_t)pic_i32[52];
    pp.pcm_sample_bit_depth_luma_minus1 = (uint8_t)pic_i32[53];
    pp.pcm_sample_bit_depth_chroma_minus1 = (uint8_t)pic_i32[54];
    pp.log2_min_luma_coding_block_size_minus3 = (uint8_t)pic_i32[55];
    pp.log2_diff_max_min_luma_coding_block_size = (uint8_t)pic_i32[56];
    pp.log2_min_transform_block_size_minus2 = (uint8_t)pic_i32[57];
    pp.log2_diff_max_min_transform_block_size = (uint8_t)pic_i32[58];
    pp.log2_min_pcm_luma_coding_block_size_minus3 = (uint8_t)pic_i32[59];
    pp.log2_diff_max_min_pcm_luma_coding_block_size = (uint8_t)pic_i32[60];
    pp.max_transform_hierarchy_depth_intra = (uint8_t)pic_i32[61];
    pp.max_transform_hierarchy_depth_inter = (uint8_t)pic_i32[62];
    pp.init_qp_minus26 = (int8_t)pic_i32[63];
    pp.diff_cu_qp_delta_depth = (uint8_t)pic_i32[64];
    pp.pps_cb_qp_offset = (int8_t)pic_i32[65];
    pp.pps_cr_qp_offset = (int8_t)pic_i32[66];
    pp.log2_parallel_merge_level_minus2 = (uint8_t)pic_i32[67];
    pp.num_tile_columns_minus1 = (uint8_t)pic_i32[68];
    pp.num_tile_rows_minus1 = (uint8_t)pic_i32[69];
    for (int i = 0; i < 19; i++) {
        pp.column_width_minus1[i] = tile_u16[i];
    }
    for (int i = 0; i < 21; i++) {
        pp.row_height_minus1[i] = tile_u16[19 + i];
    }
    pp.slice_parsing_fields.value = (uint32_t)pic_i32[70];
    pp.log2_max_pic_order_cnt_lsb_minus4 = (uint8_t)pic_i32[71];
    pp.num_short_term_ref_pic_sets = (uint8_t)pic_i32[72];
    pp.num_long_term_ref_pic_sps = (uint8_t)pic_i32[73];
    pp.num_ref_idx_l0_default_active_minus1 = (uint8_t)pic_i32[74];
    pp.num_ref_idx_l1_default_active_minus1 = (uint8_t)pic_i32[75];
    pp.pps_beta_offset_div2 = (int8_t)pic_i32[76];
    pp.pps_tc_offset_div2 = (int8_t)pic_i32[77];
    pp.num_extra_slice_header_bits = (uint8_t)pic_i32[78];
    pp.st_rps_bits = (uint32_t)pic_i32[79];

    VABufferID all_bufs[MAX_DEC_VA_BUFS];
    int n_all = 0;
    VABufferID pic_bufs[2];
    int n_pic = 0;

    if (add_buf(st, all_bufs, &n_all, VAPictureParameterBufferType, &pp, sizeof(pp), err_buf, err_cap) != 0) {
        goto fail;
    }
    pic_bufs[n_pic++] = all_bufs[n_all - 1];

    if (pic_i32[80] != 0 && iq_bytes && iq_bytes_len >= 1000) {
        VAIQMatrixBufferHEVC iq;
        memset(&iq, 0, sizeof(iq));
        memcpy(iq.ScalingList4x4, iq_bytes, 96);
        memcpy(iq.ScalingList8x8, iq_bytes + 96, 384);
        memcpy(iq.ScalingList16x16, iq_bytes + 480, 384);
        memcpy(iq.ScalingList32x32, iq_bytes + 864, 128);
        memcpy(iq.ScalingListDC16x16, iq_bytes + 992, 6);
        memcpy(iq.ScalingListDC32x32, iq_bytes + 998, 2);
        if (add_buf(st, all_bufs, &n_all, VAIQMatrixBufferType, &iq, sizeof(iq), err_buf, err_cap) != 0) {
            goto fail;
        }
        pic_bufs[n_pic++] = all_bufs[n_all - 1];
    }

    VAStatus vas = vaBeginPicture(st->dpy, st->ctx, cur_id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaBeginPicture", vas);
        goto fail;
    }
    vas = vaRenderPicture(st->dpy, st->ctx, pic_bufs, n_pic);
    if (vas != VA_STATUS_SUCCESS) {
        vaEndPicture(st->dpy, st->ctx);
        set_va_err(err_buf, err_cap, "vaRenderPicture (HEVC pic)", vas);
        goto fail;
    }

    for (uint32_t s = 0; s < num_slices; s++) {
        const int32_t *si = slice_i32 + (size_t)s * HEVC_SLICE_STRIDE;
        uint32_t nal_off = (uint32_t)si[0];
        uint32_t nal_len = (uint32_t)si[1];
        if ((size_t)nal_off + (size_t)nal_len > slice_blob_len || nal_len == 0) {
            vaEndPicture(st->dpy, st->ctx);
            set_err(err_buf, err_cap, "HEVC slice %u out of bounds", s);
            goto fail;
        }
        VASliceParameterBufferHEVC sp;
        memset(&sp, 0, sizeof(sp));
        sp.slice_data_size = nal_len;
        sp.slice_data_offset = 0;
        sp.slice_data_flag = VA_SLICE_DATA_FLAG_ALL;
        sp.slice_data_byte_offset = (uint32_t)si[2];
        sp.slice_segment_address = (uint32_t)si[3];
        sp.LongSliceFlags.value = (uint32_t)si[4];
        sp.collocated_ref_idx = (uint8_t)si[5];
        sp.num_ref_idx_l0_active_minus1 = (uint8_t)si[6];
        sp.num_ref_idx_l1_active_minus1 = (uint8_t)si[7];
        sp.slice_qp_delta = (int8_t)si[8];
        sp.slice_cb_qp_offset = (int8_t)si[9];
        sp.slice_cr_qp_offset = (int8_t)si[10];
        sp.slice_beta_offset_div2 = (int8_t)si[11];
        sp.slice_tc_offset_div2 = (int8_t)si[12];
        sp.luma_log2_weight_denom = (uint8_t)si[13];
        sp.delta_chroma_log2_weight_denom = (int8_t)si[14];
        sp.five_minus_max_num_merge_cand = (uint8_t)si[15];
        sp.num_entry_point_offsets = (uint16_t)si[16];
        sp.slice_data_num_emu_prevn_bytes = (uint16_t)si[17];

        for (int k = 0; k < 15; k++) {
            sp.RefPicList[0][k] = (uint8_t)si[18 + k];
            sp.RefPicList[1][k] = (uint8_t)si[33 + k];
            sp.delta_luma_weight_l0[k] = (int8_t)si[48 + k];
            sp.luma_offset_l0[k] = (int8_t)si[63 + k];
            sp.delta_chroma_weight_l0[k][0] = (int8_t)si[78 + k * 2];
            sp.delta_chroma_weight_l0[k][1] = (int8_t)si[78 + k * 2 + 1];
            sp.ChromaOffsetL0[k][0] = (int8_t)si[108 + k * 2];
            sp.ChromaOffsetL0[k][1] = (int8_t)si[108 + k * 2 + 1];
            sp.delta_luma_weight_l1[k] = (int8_t)si[138 + k];
            sp.luma_offset_l1[k] = (int8_t)si[153 + k];
            sp.delta_chroma_weight_l1[k][0] = (int8_t)si[168 + k * 2];
            sp.delta_chroma_weight_l1[k][1] = (int8_t)si[168 + k * 2 + 1];
            sp.ChromaOffsetL1[k][0] = (int8_t)si[198 + k * 2];
            sp.ChromaOffsetL1[k][1] = (int8_t)si[198 + k * 2 + 1];
        }

        VABufferID sl_bufs[2];
        if (add_buf(st, all_bufs, &n_all, VASliceParameterBufferType, &sp, sizeof(sp), err_buf, err_cap) != 0) {
            vaEndPicture(st->dpy, st->ctx);
            goto fail;
        }
        sl_bufs[0] = all_bufs[n_all - 1];
        if (add_buf(st, all_bufs, &n_all, VASliceDataBufferType, slice_blob + nal_off, nal_len, err_buf, err_cap) != 0) {
            vaEndPicture(st->dpy, st->ctx);
            goto fail;
        }
        sl_bufs[1] = all_bufs[n_all - 1];

        vas = vaRenderPicture(st->dpy, st->ctx, sl_bufs, 2);
        if (vas != VA_STATUS_SUCCESS) {
            vaEndPicture(st->dpy, st->ctx);
            set_va_err(err_buf, err_cap, "vaRenderPicture (HEVC slice)", vas);
            goto fail;
        }
    }

    vas = vaEndPicture(st->dpy, st->ctx);
    for (int i = 0; i < n_all; i++) {
        vaDestroyBuffer(st->dpy, all_bufs[i]);
    }
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaEndPicture (HEVC)", vas);
        return -1;
    }
    vas = vaSyncSurface(st->dpy, cur_id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaSyncSurface (HEVC)", vas);
        return -1;
    }
    return 0;

fail:
    for (int i = 0; i < n_all; i++) {
        vaDestroyBuffer(st->dpy, all_bufs[i]);
    }
    return -1;
}

// ============================================================================
// H.264 Decode Submission (real VAPictureParameterBufferH264 /
// VASliceParameterBufferH264 / VAIQMatrixBufferH264 from <va/va.h>)
// ============================================================================

// pic_i32 layout (length 98):
//   0: cur_slot, 1: cur_frame_idx, 2: cur_flags, 3: cur_top_poc, 4: cur_bot_poc
//   5..84 (16 * 5): ref[i] = (slot_or_neg1, frame_idx, flags, top_poc, bot_poc)
//   85: width_in_mbs_minus1, 86: height_in_mbs_minus1
//   87: bit_depth_luma_m8, 88: bit_depth_chroma_m8, 89: num_ref_frames
//   90: seq_fields_value
//   91: pic_init_qp_m26, 92: pic_init_qs_m26, 93: chroma_qp_off, 94: second_chroma_qp_off
//   95: pic_fields_value, 96: frame_num
//
// iq_bytes (224 bytes): ScalingList4x4[6*16=96] + ScalingList8x8[2*64=128]
//
// Per-slice stride in slice_i32 = 340 + 384 = 724? Let's keep compact:
//   0: nal_off, 1: nal_len, 2: bit_offset, 3: first_mb_in_slice,
//   4: slice_type, 5: direct_spatial_mv_pred,
//   6: num_ref_l0_m1, 7: num_ref_l1_m1,
//   8: cabac_init_idc, 9: slice_qp_delta,
//   10: disable_deblocking_filter_idc, 11: alpha_c0_off, 12: beta_off,
//   13: luma_log2_weight_denom, 14: chroma_log2_weight_denom,
//   15: luma_weight_l0_flag, 16: chroma_weight_l0_flag,
//   17: luma_weight_l1_flag, 18: chroma_weight_l1_flag
//   19..178 (32 * 5): RefPicList0[32] = (slot_or_neg1, frame_idx, flags, top_poc, bot_poc)
//   179..338 (32 * 5): RefPicList1[32] = (slot_or_neg1, frame_idx, flags, top_poc, bot_poc)
//   339..370 (32): luma_weight_l0, 371..402 (32): luma_offset_l0
//   403..466 (64): chroma_weight_l0[32][2], 467..530 (64): chroma_offset_l0[32][2]
//   531..562 (32): luma_weight_l1, 563..594 (32): luma_offset_l1
//   595..658 (64): chroma_weight_l1[32][2], 659..722 (64): chroma_offset_l1[32][2]
//   Total per slice = 723 i32s.

#define H264_SLICE_STRIDE 723

static void fill_h264_pic(const VaDecState *st, VAPictureH264 *dst, const int32_t *src) {
    int32_t slot = src[0];
    if (slot >= 0 && (uint32_t)slot < st->num_surfaces) {
        dst->picture_id = st->surfaces[slot].id;
        dst->frame_idx = (uint32_t)src[1];
        dst->flags = (uint32_t)src[2];
        dst->TopFieldOrderCnt = src[3];
        dst->BottomFieldOrderCnt = src[4];
    } else {
        dst->picture_id = VA_INVALID_SURFACE;
        dst->frame_idx = 0;
        dst->flags = VA_PICTURE_H264_INVALID;
        dst->TopFieldOrderCnt = 0;
        dst->BottomFieldOrderCnt = 0;
    }
}

int32_t planck_va_dec_render_h264(
    uint64_t handle,
    const int32_t *pic_i32,
    size_t pic_i32_len,
    const uint8_t *iq_bytes,
    size_t iq_bytes_len,
    const int32_t *slice_i32,
    size_t slice_i32_len,
    uint32_t num_slices,
    const uint8_t *slice_blob,
    size_t slice_blob_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !pic_i32 || pic_i32_len < 97 || !iq_bytes || iq_bytes_len < 224 ||
        !slice_i32 || num_slices == 0 || slice_i32_len < (size_t)num_slices * H264_SLICE_STRIDE || !slice_blob) {
        set_err(err_buf, err_cap, "invalid H.264 render arguments");
        return -1;
    }
    VaDecState *st = (VaDecState *)(uintptr_t)handle;
    if (!st->has_ctx) {
        set_err(err_buf, err_cap, "decoder context not configured");
        return -1;
    }
    uint32_t cur_slot = (uint32_t)pic_i32[0];
    if (cur_slot >= st->num_surfaces) {
        set_err(err_buf, err_cap, "invalid cur_slot %u", cur_slot);
        return -1;
    }
    VASurfaceID cur_id = st->surfaces[cur_slot].id;

    VAPictureParameterBufferH264 pp;
    memset(&pp, 0, sizeof(pp));
    fill_h264_pic(st, &pp.CurrPic, &pic_i32[0]);
    for (int i = 0; i < 16; i++) {
        fill_h264_pic(st, &pp.ReferenceFrames[i], &pic_i32[5 + i * 5]);
    }
    pp.picture_width_in_mbs_minus1 = (uint16_t)pic_i32[85];
    pp.picture_height_in_mbs_minus1 = (uint16_t)pic_i32[86];
    pp.bit_depth_luma_minus8 = (uint8_t)pic_i32[87];
    pp.bit_depth_chroma_minus8 = (uint8_t)pic_i32[88];
    pp.num_ref_frames = (uint8_t)pic_i32[89];
    pp.seq_fields.value = (uint32_t)pic_i32[90];
    pp.pic_init_qp_minus26 = (int8_t)pic_i32[91];
    pp.pic_init_qs_minus26 = (int8_t)pic_i32[92];
    pp.chroma_qp_index_offset = (int8_t)pic_i32[93];
    pp.second_chroma_qp_index_offset = (int8_t)pic_i32[94];
    pp.pic_fields.value = (uint32_t)pic_i32[95];
    pp.frame_num = (uint16_t)pic_i32[96];

    VAIQMatrixBufferH264 iq;
    memset(&iq, 0, sizeof(iq));
    memcpy(iq.ScalingList4x4, iq_bytes, 96);
    memcpy(iq.ScalingList8x8, iq_bytes + 96, 128);

    VABufferID all_bufs[MAX_DEC_VA_BUFS];
    int n_all = 0;
    VABufferID pic_bufs[2];

    if (add_buf(st, all_bufs, &n_all, VAPictureParameterBufferType, &pp, sizeof(pp), err_buf, err_cap) != 0) {
        goto fail;
    }
    pic_bufs[0] = all_bufs[n_all - 1];
    if (add_buf(st, all_bufs, &n_all, VAIQMatrixBufferType, &iq, sizeof(iq), err_buf, err_cap) != 0) {
        goto fail;
    }
    pic_bufs[1] = all_bufs[n_all - 1];

    VAStatus vas = vaBeginPicture(st->dpy, st->ctx, cur_id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaBeginPicture (H.264)", vas);
        goto fail;
    }
    vas = vaRenderPicture(st->dpy, st->ctx, pic_bufs, 2);
    if (vas != VA_STATUS_SUCCESS) {
        vaEndPicture(st->dpy, st->ctx);
        set_va_err(err_buf, err_cap, "vaRenderPicture (H.264 pic)", vas);
        goto fail;
    }

    for (uint32_t s = 0; s < num_slices; s++) {
        const int32_t *si = slice_i32 + (size_t)s * H264_SLICE_STRIDE;
        uint32_t nal_off = (uint32_t)si[0];
        uint32_t nal_len = (uint32_t)si[1];
        if ((size_t)nal_off + (size_t)nal_len > slice_blob_len || nal_len == 0) {
            vaEndPicture(st->dpy, st->ctx);
            set_err(err_buf, err_cap, "H.264 slice %u out of bounds", s);
            goto fail;
        }
        VASliceParameterBufferH264 sp;
        memset(&sp, 0, sizeof(sp));
        sp.slice_data_size = nal_len;
        sp.slice_data_offset = 0;
        sp.slice_data_flag = VA_SLICE_DATA_FLAG_ALL;
        sp.slice_data_bit_offset = (uint16_t)si[2];
        sp.first_mb_in_slice = (uint16_t)si[3];
        sp.slice_type = (uint8_t)si[4];
        sp.direct_spatial_mv_pred_flag = (uint8_t)si[5];
        sp.num_ref_idx_l0_active_minus1 = (uint8_t)si[6];
        sp.num_ref_idx_l1_active_minus1 = (uint8_t)si[7];
        sp.cabac_init_idc = (uint8_t)si[8];
        sp.slice_qp_delta = (int8_t)si[9];
        sp.disable_deblocking_filter_idc = (uint8_t)si[10];
        sp.slice_alpha_c0_offset_div2 = (int8_t)si[11];
        sp.slice_beta_offset_div2 = (int8_t)si[12];
        sp.luma_log2_weight_denom = (uint8_t)si[13];
        sp.chroma_log2_weight_denom = (uint8_t)si[14];
        sp.luma_weight_l0_flag = (uint8_t)si[15];
        sp.chroma_weight_l0_flag = (uint8_t)si[16];
        sp.luma_weight_l1_flag = (uint8_t)si[17];
        sp.chroma_weight_l1_flag = (uint8_t)si[18];

        for (int k = 0; k < 32; k++) {
            fill_h264_pic(st, &sp.RefPicList0[k], &si[19 + k * 5]);
            fill_h264_pic(st, &sp.RefPicList1[k], &si[179 + k * 5]);
            sp.luma_weight_l0[k] = (int16_t)si[339 + k];
            sp.luma_offset_l0[k] = (int16_t)si[371 + k];
            sp.chroma_weight_l0[k][0] = (int16_t)si[403 + k * 2];
            sp.chroma_weight_l0[k][1] = (int16_t)si[403 + k * 2 + 1];
            sp.chroma_offset_l0[k][0] = (int16_t)si[467 + k * 2];
            sp.chroma_offset_l0[k][1] = (int16_t)si[467 + k * 2 + 1];
            sp.luma_weight_l1[k] = (int16_t)si[531 + k];
            sp.luma_offset_l1[k] = (int16_t)si[563 + k];
            sp.chroma_weight_l1[k][0] = (int16_t)si[595 + k * 2];
            sp.chroma_weight_l1[k][1] = (int16_t)si[595 + k * 2 + 1];
            sp.chroma_offset_l1[k][0] = (int16_t)si[659 + k * 2];
            sp.chroma_offset_l1[k][1] = (int16_t)si[659 + k * 2 + 1];
        }

        VABufferID sl_bufs[2];
        if (add_buf(st, all_bufs, &n_all, VASliceParameterBufferType, &sp, sizeof(sp), err_buf, err_cap) != 0) {
            vaEndPicture(st->dpy, st->ctx);
            goto fail;
        }
        sl_bufs[0] = all_bufs[n_all - 1];
        if (add_buf(st, all_bufs, &n_all, VASliceDataBufferType, slice_blob + nal_off, nal_len, err_buf, err_cap) != 0) {
            vaEndPicture(st->dpy, st->ctx);
            goto fail;
        }
        sl_bufs[1] = all_bufs[n_all - 1];

        vas = vaRenderPicture(st->dpy, st->ctx, sl_bufs, 2);
        if (vas != VA_STATUS_SUCCESS) {
            vaEndPicture(st->dpy, st->ctx);
            set_va_err(err_buf, err_cap, "vaRenderPicture (H.264 slice)", vas);
            goto fail;
        }
    }

    vas = vaEndPicture(st->dpy, st->ctx);
    for (int i = 0; i < n_all; i++) {
        vaDestroyBuffer(st->dpy, all_bufs[i]);
    }
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaEndPicture (H.264)", vas);
        return -1;
    }
    vas = vaSyncSurface(st->dpy, cur_id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaSyncSurface (H.264)", vas);
        return -1;
    }
    return 0;

fail:
    for (int i = 0; i < n_all; i++) {
        vaDestroyBuffer(st->dpy, all_bufs[i]);
    }
    return -1;
}

// ============================================================================
// DMA-BUF Export + Host YUV (NV12/P010) & VPP BGRA Readback
// ============================================================================

int32_t planck_va_dec_export_dmabuf(
    uint64_t handle,
    uint32_t slot,
    uint32_t *out_fourcc,
    uint64_t *out_modifier,
    uint32_t *out_planes,
    int32_t *out_fds,
    size_t out_fds_len,
    uint32_t *out_offsets,
    size_t out_offsets_len,
    uint32_t *out_pitches,
    size_t out_pitches_len,
    uint64_t *out_serial,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !out_fds || out_fds_len < 4 || !out_offsets || out_offsets_len < 4 || !out_pitches || out_pitches_len < 4) {
        set_err(err_buf, err_cap, "invalid export_dmabuf arguments");
        return -1;
    }
    VaDecState *st = (VaDecState *)(uintptr_t)handle;
    if (slot >= st->num_surfaces) {
        set_err(err_buf, err_cap, "invalid surface slot %u", slot);
        return -1;
    }
    SurfaceSlot *sl = &st->surfaces[slot];
    if (!sl->exported) {
        VADRMPRIMESurfaceDescriptor desc;
        memset(&desc, 0, sizeof(desc));
        VAStatus vas = vaExportSurfaceHandle(
            st->dpy,
            sl->id,
            VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
            VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_COMPOSED_LAYERS,
            &desc
        );
        if (vas != VA_STATUS_SUCCESS) {
            set_va_err(err_buf, err_cap, "vaExportSurfaceHandle", vas);
            return -1;
        }
        if (desc.num_layers != 1 || desc.layers[0].num_planes > 4) {
            for (uint32_t i = 0; i < desc.num_objects && i < 4; i++) {
                if (desc.objects[i].fd > 0) {
                    close(desc.objects[i].fd);
                }
            }
            set_err(err_buf, err_cap, "vaExportSurfaceHandle returned %u layers", desc.num_layers);
            return -1;
        }
        sl->drm_fourcc = desc.layers[0].drm_format;
        sl->modifier = desc.objects[0].drm_format_modifier;
        sl->planes = desc.layers[0].num_planes;
        sl->serial = st->next_serial++;
        for (uint32_t p = 0; p < 4; p++) {
            if (p < sl->planes) {
                uint32_t oi = desc.layers[0].object_index[p];
                sl->fds[p] = (oi < desc.num_objects) ? desc.objects[oi].fd : -1;
                sl->offsets[p] = desc.layers[0].offset[p];
                sl->pitches[p] = desc.layers[0].pitch[p];
            } else {
                sl->fds[p] = -1;
                sl->offsets[p] = 0;
                sl->pitches[p] = 0;
            }
        }
        sl->exported = true;
    }
    if (out_fourcc) *out_fourcc = sl->drm_fourcc;
    if (out_modifier) *out_modifier = sl->modifier;
    if (out_planes) *out_planes = sl->planes;
    if (out_serial) *out_serial = sl->serial;
    for (int i = 0; i < 4; i++) {
        out_fds[i] = sl->fds[i];
        out_offsets[i] = sl->offsets[i];
        out_pitches[i] = sl->pitches[i];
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

int32_t planck_va_dec_readback_yuv(
    uint64_t handle,
    uint32_t slot,
    uint32_t vis_w,
    uint32_t vis_h,
    uint8_t *dst,
    size_t dst_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !dst) {
        set_err(err_buf, err_cap, "invalid readback_yuv arguments");
        return -1;
    }
    VaDecState *st = (VaDecState *)(uintptr_t)handle;
    if (slot >= st->num_surfaces) {
        set_err(err_buf, err_cap, "invalid surface slot %u", slot);
        return -1;
    }
    uint32_t bpp = st->ten_bit ? 2u : 1u;
    size_t row_y = (size_t)vis_w * bpp;
    size_t row_c = (size_t)((vis_w + 1u) / 2u) * 2u * bpp;
    size_t rows_c = (size_t)((vis_h + 1u) / 2u);
    size_t need = row_y * (size_t)vis_h + row_c * rows_c;
    if (dst_len < need) {
        set_err(err_buf, err_cap, "readback_yuv buffer too small (%zu < %zu)", dst_len, need);
        return -1;
    }

    VASurfaceID surf = st->surfaces[slot].id;
    VAImage img;
    memset(&img, 0, sizeof(img));
    bool derived = (vaDeriveImage(st->dpy, surf, &img) == VA_STATUS_SUCCESS);
    if (!derived) {
        if (!st->has_yuv_img) {
            uint32_t fourcc = st->ten_bit ? VA_FOURCC_P010 : VA_FOURCC_NV12;
            VAImageFormat fmt;
            if (find_image_format(st->dpy, fourcc, &fmt) != 0) {
                memset(&fmt, 0, sizeof(fmt));
                fmt.fourcc = fourcc;
                fmt.byte_order = VA_LSB_FIRST;
                fmt.bits_per_pixel = st->ten_bit ? 24 : 12;
            }
            VAStatus vas = vaCreateImage(st->dpy, &fmt, (int)st->coded_w, (int)st->coded_h, &st->yuv_img);
            if (vas != VA_STATUS_SUCCESS) {
                set_va_err(err_buf, err_cap, "vaCreateImage (YUV readback)", vas);
                return -1;
            }
            st->has_yuv_img = true;
        }
        VAStatus vas = vaGetImage(st->dpy, surf, 0, 0, st->coded_w, st->coded_h, st->yuv_img.image_id);
        if (vas != VA_STATUS_SUCCESS) {
            set_va_err(err_buf, err_cap, "vaGetImage (YUV readback)", vas);
            return -1;
        }
        img = st->yuv_img;
    }

    void *mapped = NULL;
    VAStatus vas = vaMapBuffer(st->dpy, img.buf, &mapped);
    if (vas != VA_STATUS_SUCCESS) {
        if (derived) {
            vaDestroyImage(st->dpy, img.image_id);
        }
        set_va_err(err_buf, err_cap, "vaMapBuffer (YUV readback)", vas);
        return -1;
    }

    const uint8_t *src = (const uint8_t *)mapped;
    uint8_t *out_y = dst;
    uint8_t *out_c = dst + row_y * (size_t)vis_h;
    for (uint32_t r = 0; r < vis_h; r++) {
        memcpy(out_y + (size_t)r * row_y, src + img.offsets[0] + (size_t)r * img.pitches[0], row_y);
    }
    for (size_t r = 0; r < rows_c; r++) {
        memcpy(out_c + r * row_c, src + img.offsets[1] + r * img.pitches[1], row_c);
    }

    vaUnmapBuffer(st->dpy, img.buf);
    if (derived) {
        vaDestroyImage(st->dpy, img.image_id);
    }
    return 0;
}

int32_t planck_va_dec_readback_bgra(
    uint64_t handle,
    uint32_t slot,
    uint32_t vis_w,
    uint32_t vis_h,
    uint8_t *dst,
    size_t dst_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !dst) {
        set_err(err_buf, err_cap, "invalid readback_bgra arguments");
        return -1;
    }
    VaDecState *st = (VaDecState *)(uintptr_t)handle;
    if (slot >= st->num_surfaces) {
        set_err(err_buf, err_cap, "invalid surface slot %u", slot);
        return -1;
    }
    size_t row_bytes = (size_t)vis_w * 4u;
    size_t need = row_bytes * (size_t)vis_h;
    if (dst_len < need) {
        set_err(err_buf, err_cap, "readback_bgra buffer too small (%zu < %zu)", dst_len, need);
        return -1;
    }

    if (!st->has_vpp || st->bgra_w != vis_w || st->bgra_h != vis_h) {
        destroy_vpp(st);
        VAStatus vas = vaCreateConfig(st->dpy, VAProfileNone, VAEntrypointVideoProc, NULL, 0, &st->vpp_config);
        if (vas != VA_STATUS_SUCCESS) {
            set_va_err(err_buf, err_cap, "vaCreateConfig (VPP readback)", vas);
            return -1;
        }
        VASurfaceAttrib sattr;
        memset(&sattr, 0, sizeof(sattr));
        sattr.type = VASurfaceAttribPixelFormat;
        sattr.flags = VA_SURFACE_ATTRIB_SETTABLE;
        sattr.value.type = VAGenericValueTypeInteger;
        sattr.value.value.i = (int32_t)VA_FOURCC_BGRA;
        vas = vaCreateSurfaces(st->dpy, VA_RT_FORMAT_RGB32, vis_w, vis_h, &st->bgra_surf, 1, &sattr, 1);
        if (vas != VA_STATUS_SUCCESS) {
            vaDestroyConfig(st->dpy, st->vpp_config);
            set_va_err(err_buf, err_cap, "vaCreateSurfaces (VPP BGRA)", vas);
            return -1;
        }
        vas = vaCreateContext(st->dpy, st->vpp_config, (int)vis_w, (int)vis_h, VA_PROGRESSIVE, &st->bgra_surf, 1, &st->vpp_ctx);
        if (vas != VA_STATUS_SUCCESS) {
            vaDestroySurfaces(st->dpy, &st->bgra_surf, 1);
            vaDestroyConfig(st->dpy, st->vpp_config);
            set_va_err(err_buf, err_cap, "vaCreateContext (VPP readback)", vas);
            return -1;
        }
        st->bgra_w = vis_w;
        st->bgra_h = vis_h;
        st->has_vpp = true;
    }

    VARectangle rect = { .x = 0, .y = 0, .width = (uint16_t)vis_w, .height = (uint16_t)vis_h };
    VAProcPipelineParameterBuffer pp;
    memset(&pp, 0, sizeof(pp));
    pp.surface = st->surfaces[slot].id;
    pp.surface_region = &rect;
    pp.surface_color_standard = VAProcColorStandardBT709;
    pp.output_region = &rect;
    pp.output_background_color = 0xff000000u;
    pp.output_color_standard = VAProcColorStandardBT709;
    pp.input_color_properties.color_range = VA_SOURCE_RANGE_REDUCED;
    pp.output_color_properties.color_range = VA_SOURCE_RANGE_FULL;

    VABufferID buf_id = VA_INVALID_ID;
    VAStatus vas = vaCreateBuffer(st->dpy, st->vpp_ctx, VAProcPipelineParameterBufferType, sizeof(pp), 1, &pp, &buf_id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateBuffer (VPP readback)", vas);
        return -1;
    }
    vas = vaBeginPicture(st->dpy, st->vpp_ctx, st->bgra_surf);
    if (vas != VA_STATUS_SUCCESS) {
        vaDestroyBuffer(st->dpy, buf_id);
        set_va_err(err_buf, err_cap, "vaBeginPicture (VPP readback)", vas);
        return -1;
    }
    vas = vaRenderPicture(st->dpy, st->vpp_ctx, &buf_id, 1);
    if (vas != VA_STATUS_SUCCESS) {
        vaEndPicture(st->dpy, st->vpp_ctx);
        vaDestroyBuffer(st->dpy, buf_id);
        set_va_err(err_buf, err_cap, "vaRenderPicture (VPP readback)", vas);
        return -1;
    }
    vas = vaEndPicture(st->dpy, st->vpp_ctx);
    vaDestroyBuffer(st->dpy, buf_id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaEndPicture (VPP readback)", vas);
        return -1;
    }
    vas = vaSyncSurface(st->dpy, st->bgra_surf);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaSyncSurface (VPP readback)", vas);
        return -1;
    }

    VAImage img;
    memset(&img, 0, sizeof(img));
    bool derived = (vaDeriveImage(st->dpy, st->bgra_surf, &img) == VA_STATUS_SUCCESS);
    if (!derived) {
        if (!st->has_bgra_img) {
            VAImageFormat fmt;
            if (find_image_format(st->dpy, VA_FOURCC_BGRA, &fmt) != 0) {
                set_err(err_buf, err_cap, "vaapi-dec: BGRA image format not supported");
                return -1;
            }
            vas = vaCreateImage(st->dpy, &fmt, (int)vis_w, (int)vis_h, &st->bgra_img);
            if (vas != VA_STATUS_SUCCESS) {
                set_va_err(err_buf, err_cap, "vaCreateImage (BGRA readback)", vas);
                return -1;
            }
            st->has_bgra_img = true;
        }
        vas = vaGetImage(st->dpy, st->bgra_surf, 0, 0, vis_w, vis_h, st->bgra_img.image_id);
        if (vas != VA_STATUS_SUCCESS) {
            set_va_err(err_buf, err_cap, "vaGetImage (BGRA readback)", vas);
            return -1;
        }
        img = st->bgra_img;
    }

    void *mapped = NULL;
    vas = vaMapBuffer(st->dpy, img.buf, &mapped);
    if (vas != VA_STATUS_SUCCESS) {
        if (derived) {
            vaDestroyImage(st->dpy, img.image_id);
        }
        set_va_err(err_buf, err_cap, "vaMapBuffer (BGRA readback)", vas);
        return -1;
    }
    const uint8_t *src = (const uint8_t *)mapped;
    for (uint32_t r = 0; r < vis_h; r++) {
        memcpy(dst + (size_t)r * row_bytes, src + img.offsets[0] + (size_t)r * img.pitches[0], row_bytes);
    }
    vaUnmapBuffer(st->dpy, img.buf);
    if (derived) {
        vaDestroyImage(st->dpy, img.image_id);
    }
    return 0;
}
