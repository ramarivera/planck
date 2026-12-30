// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable non-Linux stub for `planck.decode_vaapi`.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static void va_dec_set_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0) return;
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1u;
    memcpy(buf, msg, n);
    buf[n] = 0;
}

int32_t planck_va_dec_probe(
    const uint8_t *path, size_t path_len,
    uint32_t *out_flags,
    uint8_t *vendor_buf, size_t vendor_cap,
    size_t *vendor_len
) {
    (void)path; (void)path_len; (void)vendor_buf; (void)vendor_cap;
    if (out_flags) *out_flags = 0u;
    if (vendor_len) *vendor_len = 0u;
    return -3;
}

uint64_t planck_va_dec_open(
    const uint8_t *path, size_t path_len,
    uint32_t *out_flags,
    uint8_t *err_buf, size_t err_cap
) {
    (void)path; (void)path_len;
    if (out_flags) *out_flags = 0u;
    va_dec_set_err(err_buf, err_cap, "vaapi decoder is Linux-only");
    return 0u;
}

int32_t planck_va_dec_vendor(uint64_t handle, uint8_t *buf, size_t cap, size_t *out_len) {
    (void)handle; (void)buf; (void)cap;
    if (out_len) *out_len = 0u;
    return -3;
}

int32_t planck_va_dec_configure(
    uint64_t handle, uint32_t profile_code, uint32_t coded_w, uint32_t coded_h,
    uint32_t ten_bit, uint32_t surface_count,
    uint32_t *out_surface_ids, size_t out_surface_ids_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)profile_code; (void)coded_w; (void)coded_h; (void)ten_bit;
    (void)surface_count; (void)out_surface_ids; (void)out_surface_ids_len;
    va_dec_set_err(err_buf, err_cap, "vaapi decoder is Linux-only");
    return -3;
}

int32_t planck_va_dec_render_hevc(
    uint64_t handle,
    const int32_t *pic_i32, size_t pic_i32_len,
    const uint16_t *tile_u16, size_t tile_u16_len,
    const uint8_t *iq_bytes, size_t iq_bytes_len,
    const int32_t *slice_i32, size_t slice_i32_len,
    uint32_t num_slices,
    const uint8_t *slice_blob, size_t slice_blob_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)pic_i32; (void)pic_i32_len; (void)tile_u16; (void)tile_u16_len;
    (void)iq_bytes; (void)iq_bytes_len; (void)slice_i32; (void)slice_i32_len;
    (void)num_slices; (void)slice_blob; (void)slice_blob_len;
    va_dec_set_err(err_buf, err_cap, "vaapi decoder is Linux-only");
    return -3;
}

int32_t planck_va_dec_render_h264(
    uint64_t handle,
    const int32_t *pic_i32, size_t pic_i32_len,
    const uint8_t *iq_bytes, size_t iq_bytes_len,
    const int32_t *slice_i32, size_t slice_i32_len,
    uint32_t num_slices,
    const uint8_t *slice_blob, size_t slice_blob_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)pic_i32; (void)pic_i32_len; (void)iq_bytes; (void)iq_bytes_len;
    (void)slice_i32; (void)slice_i32_len; (void)num_slices; (void)slice_blob; (void)slice_blob_len;
    va_dec_set_err(err_buf, err_cap, "vaapi decoder is Linux-only");
    return -3;
}

int32_t planck_va_dec_export_dmabuf(
    uint64_t handle, uint32_t slot,
    uint32_t *out_fourcc, uint64_t *out_modifier, uint32_t *out_planes,
    int32_t *out_fds, size_t out_fds_len,
    uint32_t *out_offsets, size_t out_offsets_len,
    uint32_t *out_pitches, size_t out_pitches_len,
    uint64_t *out_serial,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)slot; (void)out_fds; (void)out_fds_len;
    (void)out_offsets; (void)out_offsets_len; (void)out_pitches; (void)out_pitches_len;
    if (out_fourcc) *out_fourcc = 0u;
    if (out_modifier) *out_modifier = 0u;
    if (out_planes) *out_planes = 0u;
    if (out_serial) *out_serial = 0u;
    va_dec_set_err(err_buf, err_cap, "vaapi decoder is Linux-only");
    return -3;
}

int32_t planck_va_dec_convert_rgb(
    uint64_t handle, uint32_t slot, uint32_t target, uint32_t vis_w, uint32_t vis_h,
    uint32_t *out_fourcc, uint64_t *out_modifier, uint32_t *out_planes,
    int32_t *out_fds, size_t out_fds_len,
    uint32_t *out_offsets, size_t out_offsets_len,
    uint32_t *out_pitches, size_t out_pitches_len,
    uint64_t *out_serial, uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)slot; (void)target; (void)vis_w; (void)vis_h; (void)out_fourcc; (void)out_modifier;
    (void)out_planes; (void)out_fds; (void)out_fds_len; (void)out_offsets; (void)out_offsets_len;
    (void)out_pitches; (void)out_pitches_len; (void)out_serial;
    va_dec_set_err(err_buf, err_cap, "vaapi decoder is Linux-only");
    return -3;
}

int32_t planck_va_dec_readback_yuv(
    uint64_t handle, uint32_t slot, uint32_t vis_w, uint32_t vis_h,
    uint8_t *dst, size_t dst_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)slot; (void)vis_w; (void)vis_h; (void)dst; (void)dst_len;
    va_dec_set_err(err_buf, err_cap, "vaapi decoder is Linux-only");
    return -3;
}

int32_t planck_va_dec_readback_bgra(
    uint64_t handle, uint32_t slot, uint32_t vis_w, uint32_t vis_h,
    uint8_t *dst, size_t dst_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)slot; (void)vis_w; (void)vis_h; (void)dst; (void)dst_len;
    va_dec_set_err(err_buf, err_cap, "vaapi decoder is Linux-only");
    return -3;
}

void planck_va_dec_close(uint64_t handle) {
    (void)handle;
}

// The picture under a Wayland window.
uint64_t planck_wayvideo_open(uint64_t window, uint8_t *why, size_t cap) {
    (void)window;
    va_dec_set_err(why, cap, "Wayland is Linux-only");
    return 0;
}
void planck_wayvideo_close(uint64_t handle) { (void)handle; }
int32_t planck_wayvideo_takes(uint64_t handle, uint32_t fourcc, uint64_t modifier) {
    (void)handle; (void)fourcc; (void)modifier;
    return 0;
}
int32_t planck_wayvideo_present(uint64_t handle, uint32_t fourcc, uint64_t modifier, uint32_t w, uint32_t h,
    uint32_t planes, const int32_t *fds, size_t fd_count, const uint32_t *offsets, size_t offset_count,
    const uint32_t *pitches, size_t pitch_count, uint64_t serial, int64_t tag) {
    (void)handle; (void)fourcc; (void)modifier; (void)w; (void)h; (void)planes; (void)fds; (void)fd_count;
    (void)offsets; (void)offset_count; (void)pitches; (void)pitch_count; (void)serial; (void)tag;
    return 1;
}
int32_t planck_wayvideo_poll(uint64_t handle, int64_t *tag, int64_t *submitted, int64_t *presented, int64_t *refresh) {
    (void)handle; (void)tag; (void)submitted; (void)presented; (void)refresh;
    return 0;
}
int32_t planck_wayvideo_busy(uint64_t handle, uint64_t serial) { (void)handle; (void)serial; return 0; }
void planck_wayvideo_forget(uint64_t handle) { (void)handle; }
void planck_wayvideo_read(uint64_t handle) { (void)handle; }
void planck_wayvideo_join(uint64_t handle, int32_t on) { (void)handle; (void)on; }
