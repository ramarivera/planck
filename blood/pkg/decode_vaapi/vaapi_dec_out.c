// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

#include "vaapi_dec_state.h"

// Names an exported surface for whoever caches what it made of one. Decoders
// come and go under one window, so no two may share a name.
static atomic_uint_fast64_t next_serial = 1;

void va_close_slot_fds(SurfaceSlot *sl) {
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

static void destroy_rgb(VaDecState *st) {
    if (!st->has_rgb) {
        return;
    }
    vaDestroyContext(st->dpy, st->rgb_ctx);
    for (int i = 0; i < MAX_RGB_SURFACES; i++) {
        va_close_slot_fds(&st->rgb[i]);
        vaDestroySurfaces(st->dpy, &st->rgb[i].id, 1);
    }
    vaDestroyConfig(st->dpy, st->rgb_config);
    st->has_rgb = false;
}

void va_destroy_outputs(VaDecState *st) {
    destroy_vpp(st);
    destroy_rgb(st);
}

// ============================================================================
// DMA-BUF Export + Host YUV (NV12/P010) & VPP BGRA Readback
// ============================================================================

static int export_slot(VaDecState *st, SurfaceSlot *sl, uint8_t *err_buf, size_t err_cap) {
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
        sl->serial = atomic_fetch_add(&next_serial, 1);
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
    return 0;
}

static void copy_layout(const SurfaceSlot *sl, uint32_t *out_fourcc, uint64_t *out_modifier, uint32_t *out_planes,
    int32_t *out_fds, uint32_t *out_offsets, uint32_t *out_pitches, uint64_t *out_serial) {
    if (out_fourcc) *out_fourcc = sl->drm_fourcc;
    if (out_modifier) *out_modifier = sl->modifier;
    if (out_planes) *out_planes = sl->planes;
    if (out_serial) *out_serial = sl->serial;
    for (int i = 0; i < 4; i++) {
        out_fds[i] = sl->fds[i];
        out_offsets[i] = sl->offsets[i];
        out_pitches[i] = sl->pitches[i];
    }
}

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
    if (export_slot(st, sl, err_buf, err_cap) != 0) {
        return -1;
    }
    copy_layout(sl, out_fourcc, out_modifier, out_planes, out_fds, out_offsets, out_pitches, out_serial);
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

// Converts a decoded BT.709 picture to full-range RGB on the GPU and waits for it.
static int run_vpp(VaDecState *st, VAContextID ctx, VASurfaceID src, VASurfaceID dst, uint32_t vis_w, uint32_t vis_h,
    uint8_t *err_buf, size_t err_cap) {
    VARectangle rect = { .x = 0, .y = 0, .width = (uint16_t)vis_w, .height = (uint16_t)vis_h };
    VAProcPipelineParameterBuffer pp;
    memset(&pp, 0, sizeof(pp));
    pp.surface = src;
    pp.surface_region = &rect;
    pp.surface_color_standard = VAProcColorStandardBT709;
    pp.output_region = &rect;
    pp.output_background_color = 0xff000000u;
    pp.output_color_standard = VAProcColorStandardBT709;
    pp.input_color_properties.color_range = VA_SOURCE_RANGE_REDUCED;
    pp.output_color_properties.color_range = VA_SOURCE_RANGE_FULL;

    VABufferID buf_id = VA_INVALID_ID;
    VAStatus vas = vaCreateBuffer(st->dpy, ctx, VAProcPipelineParameterBufferType, sizeof(pp), 1, &pp, &buf_id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateBuffer (VPP)", vas);
        return -1;
    }
    vas = vaBeginPicture(st->dpy, ctx, dst);
    if (vas != VA_STATUS_SUCCESS) {
        vaDestroyBuffer(st->dpy, buf_id);
        set_va_err(err_buf, err_cap, "vaBeginPicture (VPP)", vas);
        return -1;
    }
    vas = vaRenderPicture(st->dpy, ctx, &buf_id, 1);
    if (vas != VA_STATUS_SUCCESS) {
        vaEndPicture(st->dpy, ctx);
        vaDestroyBuffer(st->dpy, buf_id);
        set_va_err(err_buf, err_cap, "vaRenderPicture (VPP)", vas);
        return -1;
    }
    vas = vaEndPicture(st->dpy, ctx);
    vaDestroyBuffer(st->dpy, buf_id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaEndPicture (VPP)", vas);
        return -1;
    }
    vas = vaSyncSurface(st->dpy, dst);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaSyncSurface (VPP)", vas);
        return -1;
    }
    return 0;
}

static int make_rgb(VaDecState *st, uint32_t w, uint32_t h, uint8_t *err_buf, size_t err_cap) {
    destroy_rgb(st);
    VAStatus vas = vaCreateConfig(st->dpy, VAProfileNone, VAEntrypointVideoProc, NULL, 0, &st->rgb_config);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateConfig (RGB)", vas);
        return -1;
    }
    VASurfaceAttrib attr = {
        .type = VASurfaceAttribPixelFormat,
        .flags = VA_SURFACE_ATTRIB_SETTABLE,
        .value = { .type = VAGenericValueTypeInteger, .value.i = (int32_t)VA_FOURCC_BGRA },
    };
    VASurfaceID ids[MAX_RGB_SURFACES];
    vas = vaCreateSurfaces(st->dpy, VA_RT_FORMAT_RGB32, w, h, ids, MAX_RGB_SURFACES, &attr, 1);
    if (vas != VA_STATUS_SUCCESS) {
        vaDestroyConfig(st->dpy, st->rgb_config);
        set_va_err(err_buf, err_cap, "vaCreateSurfaces (RGB)", vas);
        return -1;
    }
    vas = vaCreateContext(st->dpy, st->rgb_config, (int)w, (int)h, VA_PROGRESSIVE, ids, MAX_RGB_SURFACES, &st->rgb_ctx);
    if (vas != VA_STATUS_SUCCESS) {
        vaDestroySurfaces(st->dpy, ids, MAX_RGB_SURFACES);
        vaDestroyConfig(st->dpy, st->rgb_config);
        set_va_err(err_buf, err_cap, "vaCreateContext (RGB)", vas);
        return -1;
    }
    for (int i = 0; i < MAX_RGB_SURFACES; i++) {
        st->rgb[i] = (SurfaceSlot){ .id = ids[i], .fds = { -1, -1, -1, -1 } };
    }
    st->rgb_w = w;
    st->rgb_h = h;
    st->has_rgb = true;
    return 0;
}

// Converts a picture into RGB surface `target` and names its DMA-BUF. The
// caller picks a target nobody reads any more.
int32_t planck_va_dec_convert_rgb(
    uint64_t handle, uint32_t slot, uint32_t target, uint32_t vis_w, uint32_t vis_h,
    uint32_t *out_fourcc, uint64_t *out_modifier, uint32_t *out_planes,
    int32_t *out_fds, size_t out_fds_len,
    uint32_t *out_offsets, size_t out_offsets_len,
    uint32_t *out_pitches, size_t out_pitches_len,
    uint64_t *out_serial, uint8_t *err_buf, size_t err_cap
) {
    VaDecState *st = (VaDecState *)(uintptr_t)handle;
    if (!st || slot >= st->num_surfaces || target >= MAX_RGB_SURFACES || !vis_w || !vis_h ||
        out_fds_len < 4 || out_offsets_len < 4 || out_pitches_len < 4) {
        set_err(err_buf, err_cap, "invalid convert_rgb arguments");
        return -1;
    }
    if ((!st->has_rgb || st->rgb_w != vis_w || st->rgb_h != vis_h) && make_rgb(st, vis_w, vis_h, err_buf, err_cap) != 0) {
        return -1;
    }
    SurfaceSlot *sl = &st->rgb[target];
    if (run_vpp(st, st->rgb_ctx, st->surfaces[slot].id, sl->id, vis_w, vis_h, err_buf, err_cap) != 0 ||
        export_slot(st, sl, err_buf, err_cap) != 0) {
        return -1;
    }
    copy_layout(sl, out_fourcc, out_modifier, out_planes, out_fds, out_offsets, out_pitches, out_serial);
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

    if (run_vpp(st, st->vpp_ctx, st->surfaces[slot].id, st->bgra_surf, vis_w, vis_h, err_buf, err_cap) != 0) {
        return -1;
    }
    VAStatus vas;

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
