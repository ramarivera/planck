// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Source image upload, import and VPP. Included by vaapi_enc_shim.c.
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
