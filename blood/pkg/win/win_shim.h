// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Narrow C11 ABI header for `planck.win`, implemented by `win_windows_shim.c`
// on Windows (`_WIN32`) and by `win_stub.c` on non-Windows hosts.

#ifndef PLANCK_WIN_SHIM_H
#define PLANCK_WIN_SHIM_H

#include <stddef.h>
#include <stdint.h>

enum {
    PLANCK_WIN_OK = 0,
    PLANCK_WIN_ERR_INVALID_ARG = -1,
    PLANCK_WIN_ERR_ACCESS_DENIED = -2,
    PLANCK_WIN_ERR_NOT_FOUND = -3,
    PLANCK_WIN_ERR_TIMEOUT = -4,
    PLANCK_WIN_ERR_ACCESS_LOST = -5,
    PLANCK_WIN_ERR_UNSUPPORTED_OP = -6,
    PLANCK_WIN_ERR_OS = -7,
    PLANCK_WIN_ERR_UNSUPPORTED = -100,
};

// Platform probe.
int32_t planck_win_is_windows(void);

// COM lifetime.
int32_t planck_win_com_add_ref(uint64_t obj);
int32_t planck_win_com_release(uint64_t obj);

// DXGI factory, adapter, output, duplication.
int32_t planck_win_dxgi_create_factory(uint64_t *factory_out, uint32_t *hr_out);
int32_t planck_win_dxgi_enum_adapters1(uint64_t factory, uint32_t idx, uint64_t *adapter_out, uint32_t *hr_out);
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
);
int32_t planck_win_dxgi_enum_outputs(uint64_t adapter, uint32_t idx, uint64_t *output_out, uint32_t *hr_out);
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
);
int32_t planck_win_dxgi_output_desc1(
    uint64_t output,
    uint32_t *bits_per_color_out,
    uint32_t *color_space_out,
    float *min_lum_out,
    float *max_lum_out,
    float *max_ff_lum_out,
    uint32_t *hr_out
);
int32_t planck_win_dxgi_output_duplicate(
    uint64_t output,
    uint64_t device,
    const uint32_t *formats,
    size_t formats_len,
    uint64_t *dup_out,
    uint32_t *hr_out
);
int32_t planck_win_dxgi_dup_desc(
    uint64_t dup,
    uint32_t *width_out,
    uint32_t *height_out,
    uint32_t *refresh_num_out,
    uint32_t *refresh_den_out,
    uint32_t *format_out,
    uint32_t *rotation_out,
    int32_t *in_sysmem_out
);
int32_t planck_win_dxgi_dup_acquire_next_frame(
    uint64_t dup,
    uint32_t timeout_ms,
    int64_t *last_present_out,
    uint32_t *accum_frames_out,
    uint64_t *res_out,
    uint32_t *hr_out
);
int32_t planck_win_dxgi_dup_release_frame(uint64_t dup, uint32_t *hr_out);

// D3D11 device, texture, context, compute, HLSL.
int32_t planck_win_d3d11_create_device(
    uint64_t adapter,
    uint64_t *device_out,
    uint64_t *context_out,
    uint32_t *hr_out
);
int32_t planck_win_d3d11_immediate_context(uint64_t device, uint64_t *context_out);
int32_t planck_win_d3d11_raise_gpu_priority(uint64_t device, int32_t *priority_out);
int32_t planck_win_d3d11_check_format_support(uint64_t device, uint32_t format, uint32_t *support_out);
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
);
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
);
int32_t planck_win_d3d11_create_compute_shader(
    uint64_t device,
    const uint8_t *code,
    size_t code_len,
    uint64_t *cs_out,
    uint32_t *hr_out
);
int32_t planck_win_d3d11_create_constant_buffer(
    uint64_t device,
    uint32_t byte_width,
    uint64_t *buf_out,
    uint32_t *hr_out
);
int32_t planck_win_d3d11_create_srv(
    uint64_t device,
    uint64_t tex,
    uint32_t format,
    uint64_t *srv_out,
    uint32_t *hr_out
);
int32_t planck_win_d3d11_create_uav(
    uint64_t device,
    uint64_t tex,
    uint32_t format,
    uint64_t *uav_out,
    uint32_t *hr_out
);
int32_t planck_win_d3d11_update_subresource(
    uint64_t ctx,
    uint64_t dst,
    const uint8_t *src,
    size_t src_len
);
int32_t planck_win_d3d11_dispatch_cs(
    uint64_t ctx,
    uint64_t shader,
    uint64_t cb,
    uint64_t srv,
    uint64_t uav,
    uint32_t groups_x,
    uint32_t groups_y
);
int32_t planck_win_d3d11_flush(uint64_t ctx);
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
);

// Desktop / DPI / SDR white / MMCSS / EcoQoS / Animator.
int32_t planck_win_sdr_white_nits(const uint8_t *gdi_name, size_t gdi_len, double *nits_out, uint32_t *winerr_out);
int32_t planck_win_sync_thread_desktop(uint32_t *winerr_out);
int32_t planck_win_per_monitor_dpi(uint64_t *prev_ctx_out, uint32_t *winerr_out);
int32_t planck_win_restore_dpi(uint64_t prev_ctx);
int32_t planck_win_boost_thread(
    const uint8_t *task,
    size_t task_len,
    uint64_t *handle_out,
    int32_t *prev_prio_out,
    int32_t *used_mmcss_out,
    uint32_t *winerr_out
);
int32_t planck_win_revert_thread_boost(uint64_t handle, int32_t prev_prio, int32_t used_mmcss);
int32_t planck_win_disable_power_throttling(uint32_t *winerr_out);
int32_t planck_win_power_throttled(uint32_t *control_out, uint32_t *state_out, uint32_t *winerr_out);
int32_t planck_win_animator_start(int32_t x, int32_t y, int32_t size, uint64_t *handle_out, uint32_t *winerr_out);
int32_t planck_win_animator_stop(uint64_t handle);

// Windows Service (winsvc) native operations.
int32_t planck_win_svc_lock_dir_sddl(
    const uint8_t *dir,
    size_t dir_len,
    const uint8_t *sddl,
    size_t sddl_len,
    uint32_t *winerr_out
);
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
);
int32_t planck_win_svc_query(
    const uint8_t *name,
    size_t name_len,
    int32_t *installed_out,
    int32_t *running_out,
    uint32_t *winerr_out
);
int32_t planck_win_svc_is_service(int32_t *is_svc_out, uint32_t *winerr_out);
int32_t planck_win_svc_console_session(uint32_t *session_out, int32_t *has_session_out);

#endif // PLANCK_WIN_SHIM_H
