// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable C11 non-Windows stub for `planck.win`.
// Compiles cleanly under `-std=c11 -Wall -Wextra -Werror` on Linux and macOS,
// returning `PLANCK_WIN_ERR_UNSUPPORTED (-100)` for Windows-only OS calls.

#include "win_shim.h"

int32_t planck_win_is_windows(void) {
    return 0;
}

int32_t planck_win_com_add_ref(uint64_t obj) {
    (void)obj;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_com_release(uint64_t obj) {
    (void)obj;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dxgi_create_factory(uint64_t *factory_out, uint32_t *hr_out) {
    if (factory_out) *factory_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dxgi_enum_adapters1(uint64_t factory, uint32_t idx, uint64_t *adapter_out, uint32_t *hr_out) {
    (void)factory;
    (void)idx;
    if (adapter_out) *adapter_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dxgi_adapter_info(
    uint64_t adapter,
    uint64_t *luid_out,
    uint32_t *vendor_id_out,
    uint32_t *device_id_out,
    uint64_t *vram_bytes_out,
    uint32_t *flags_out,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint32_t *hr_out
) {
    (void)adapter;
    (void)name_out;
    (void)name_cap;
    if (luid_out) *luid_out = 0;
    if (vendor_id_out) *vendor_id_out = 0;
    if (device_id_out) *device_id_out = 0;
    if (vram_bytes_out) *vram_bytes_out = 0;
    if (flags_out) *flags_out = 0;
    if (name_len_out) *name_len_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dxgi_enum_outputs(uint64_t adapter, uint32_t idx, uint64_t *output_out, uint32_t *hr_out) {
    (void)adapter;
    (void)idx;
    if (output_out) *output_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dxgi_output_desc(
    uint64_t output,
    int32_t *left_out,
    int32_t *top_out,
    int32_t *right_out,
    int32_t *bottom_out,
    int32_t *attached_out,
    uint32_t *rotation_out,
    uint64_t *monitor_out,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint32_t *hr_out
) {
    (void)output;
    (void)name_out;
    (void)name_cap;
    if (left_out) *left_out = 0;
    if (top_out) *top_out = 0;
    if (right_out) *right_out = 0;
    if (bottom_out) *bottom_out = 0;
    if (attached_out) *attached_out = 0;
    if (rotation_out) *rotation_out = 0;
    if (monitor_out) *monitor_out = 0;
    if (name_len_out) *name_len_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dxgi_output_desc1(
    uint64_t output,
    uint32_t *bits_per_color_out,
    uint32_t *color_space_out,
    float *min_lum_out,
    float *max_lum_out,
    float *max_ff_lum_out,
    uint32_t *hr_out
) {
    (void)output;
    if (bits_per_color_out) *bits_per_color_out = 0;
    if (color_space_out) *color_space_out = 0;
    if (min_lum_out) *min_lum_out = 0.0f;
    if (max_lum_out) *max_lum_out = 0.0f;
    if (max_ff_lum_out) *max_ff_lum_out = 0.0f;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dxgi_output_duplicate(
    uint64_t output,
    uint64_t device,
    const uint32_t *formats,
    size_t formats_len,
    uint64_t *dup_out,
    uint32_t *hr_out
) {
    (void)output;
    (void)device;
    (void)formats;
    (void)formats_len;
    if (dup_out) *dup_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dxgi_dup_desc(
    uint64_t dup,
    uint32_t *width_out,
    uint32_t *height_out,
    uint32_t *refresh_num_out,
    uint32_t *refresh_den_out,
    uint32_t *format_out,
    uint32_t *rotation_out,
    int32_t *in_sysmem_out
) {
    (void)dup;
    if (width_out) *width_out = 0;
    if (height_out) *height_out = 0;
    if (refresh_num_out) *refresh_num_out = 0;
    if (refresh_den_out) *refresh_den_out = 0;
    if (format_out) *format_out = 0;
    if (rotation_out) *rotation_out = 0;
    if (in_sysmem_out) *in_sysmem_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dxgi_dup_acquire_next_frame(
    uint64_t dup,
    uint32_t timeout_ms,
    int64_t *last_present_out,
    uint32_t *accum_frames_out,
    uint64_t *res_out,
    uint32_t *hr_out
) {
    (void)dup;
    (void)timeout_ms;
    if (last_present_out) *last_present_out = 0;
    if (accum_frames_out) *accum_frames_out = 0;
    if (res_out) *res_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dxgi_dup_release_frame(uint64_t dup, uint32_t *hr_out) {
    (void)dup;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_create_device(
    uint64_t adapter,
    uint64_t *device_out,
    uint64_t *context_out,
    uint32_t *hr_out
) {
    (void)adapter;
    if (device_out) *device_out = 0;
    if (context_out) *context_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_immediate_context(uint64_t device, uint64_t *context_out) {
    (void)device;
    if (context_out) *context_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_raise_gpu_priority(uint64_t device, int32_t *priority_out) {
    (void)device;
    if (priority_out) *priority_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_check_format_support(uint64_t device, uint32_t format, uint32_t *support_out) {
    (void)device;
    (void)format;
    if (support_out) *support_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_create_texture2d(
    uint64_t device,
    uint32_t width,
    uint32_t height,
    uint32_t format,
    uint32_t usage,
    uint32_t bind_flags,
    uint32_t cpu_access,
    uint32_t misc_flags,
    uint64_t *tex_out,
    uint32_t *hr_out
) {
    (void)device;
    (void)width;
    (void)height;
    (void)format;
    (void)usage;
    (void)bind_flags;
    (void)cpu_access;
    (void)misc_flags;
    if (tex_out) *tex_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_create_texture2d_init(
    uint64_t device,
    uint32_t width,
    uint32_t height,
    uint32_t format,
    uint32_t usage,
    uint32_t bind_flags,
    uint32_t cpu_access,
    uint32_t misc_flags,
    const uint8_t *init_data,
    size_t init_len,
    uint32_t row_pitch,
    uint64_t *tex_out,
    uint32_t *hr_out
) {
    (void)device;
    (void)width;
    (void)height;
    (void)format;
    (void)usage;
    (void)bind_flags;
    (void)cpu_access;
    (void)misc_flags;
    (void)init_data;
    (void)init_len;
    (void)row_pitch;
    if (tex_out) *tex_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_create_compute_shader(
    uint64_t device,
    const uint8_t *code,
    size_t code_len,
    uint64_t *cs_out,
    uint32_t *hr_out
) {
    (void)device;
    (void)code;
    (void)code_len;
    if (cs_out) *cs_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_create_constant_buffer(
    uint64_t device,
    uint32_t byte_width,
    uint64_t *buf_out,
    uint32_t *hr_out
) {
    (void)device;
    (void)byte_width;
    if (buf_out) *buf_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_create_srv(
    uint64_t device,
    uint64_t tex,
    uint32_t format,
    uint64_t *srv_out,
    uint32_t *hr_out
) {
    (void)device;
    (void)tex;
    (void)format;
    if (srv_out) *srv_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_create_uav(
    uint64_t device,
    uint64_t tex,
    uint32_t format,
    uint64_t *uav_out,
    uint32_t *hr_out
) {
    (void)device;
    (void)tex;
    (void)format;
    if (uav_out) *uav_out = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_update_subresource(
    uint64_t ctx,
    uint64_t dst,
    const uint8_t *src,
    size_t src_len
) {
    (void)ctx;
    (void)dst;
    (void)src;
    (void)src_len;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_dispatch_cs(
    uint64_t ctx,
    uint64_t shader,
    uint64_t cb,
    uint64_t srv,
    uint64_t uav,
    uint32_t groups_x,
    uint32_t groups_y
) {
    (void)ctx;
    (void)shader;
    (void)cb;
    (void)srv;
    (void)uav;
    (void)groups_x;
    (void)groups_y;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_d3d11_flush(uint64_t ctx) {
    (void)ctx;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_compile_hlsl(
    const uint8_t *name,
    size_t name_len,
    const uint8_t *src,
    size_t src_len,
    const uint8_t *entry,
    size_t entry_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint32_t *hr_out
) {
    (void)name;
    (void)name_len;
    (void)src;
    (void)src_len;
    (void)entry;
    (void)entry_len;
    (void)out_buf;
    (void)out_cap;
    if (out_len) *out_len = 0;
    if (hr_out) *hr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_sdr_white_nits(const uint8_t *gdi_name, size_t gdi_len, double *nits_out, uint32_t *winerr_out) {
    (void)gdi_name;
    (void)gdi_len;
    if (nits_out) *nits_out = 80.0;
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_sync_thread_desktop(uint32_t *winerr_out) {
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_per_monitor_dpi(uint64_t *prev_ctx_out, uint32_t *winerr_out) {
    if (prev_ctx_out) *prev_ctx_out = 0;
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_restore_dpi(uint64_t prev_ctx) {
    (void)prev_ctx;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_boost_thread(
    const uint8_t *task,
    size_t task_len,
    uint64_t *handle_out,
    int32_t *prev_prio_out,
    int32_t *used_mmcss_out,
    uint32_t *winerr_out
) {
    (void)task;
    (void)task_len;
    if (handle_out) *handle_out = 0;
    if (prev_prio_out) *prev_prio_out = 0;
    if (used_mmcss_out) *used_mmcss_out = 0;
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_revert_thread_boost(uint64_t handle, int32_t prev_prio, int32_t used_mmcss) {
    (void)handle;
    (void)prev_prio;
    (void)used_mmcss;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_disable_power_throttling(uint32_t *winerr_out) {
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_power_throttled(uint32_t *control_out, uint32_t *state_out, uint32_t *winerr_out) {
    if (control_out) *control_out = 0;
    if (state_out) *state_out = 0;
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_animator_start(int32_t x, int32_t y, int32_t size, uint64_t *handle_out, uint32_t *winerr_out) {
    (void)x;
    (void)y;
    (void)size;
    if (handle_out) *handle_out = 0;
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_animator_stop(uint64_t handle) {
    (void)handle;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_lock_dir_sddl(
    const uint8_t *dir,
    size_t dir_len,
    const uint8_t *sddl,
    size_t sddl_len,
    uint32_t *winerr_out
) {
    (void)dir;
    (void)dir_len;
    (void)sddl;
    (void)sddl_len;
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_prepare_programdata(
    const uint8_t *sddl,
    size_t sddl_len,
    const uint8_t *parent,
    size_t parent_len,
    const uint8_t *child,
    size_t child_len,
    uint8_t *dir_out,
    size_t dir_cap,
    size_t *dir_len_out,
    uint32_t *winerr_out
) {
    (void)sddl;
    (void)sddl_len;
    (void)parent;
    (void)parent_len;
    (void)child;
    (void)child_len;
    (void)dir_out;
    (void)dir_cap;
    if (dir_len_out) *dir_len_out = 0;
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_query(
    const uint8_t *name,
    size_t name_len,
    int32_t *installed_out,
    int32_t *running_out,
    uint32_t *winerr_out
) {
    (void)name;
    (void)name_len;
    if (installed_out) *installed_out = 0;
    if (running_out) *running_out = 0;
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_is_service(int32_t *is_svc_out, uint32_t *winerr_out) {
    if (is_svc_out) *is_svc_out = 0;
    if (winerr_out) *winerr_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_console_session(uint32_t *session_out, int32_t *has_session_out) {
    if (session_out) *session_out = 0xffffffffu;
    if (has_session_out) *has_session_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}
