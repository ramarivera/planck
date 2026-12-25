// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable C11 non-Darwin stub for `planck.apple`.
// Allows Linux and Windows builds and tests to link cleanly while reporting
// PLANCK_APPLE_ERR_UNSUPPORTED (-100) for all Darwin-only operations.

#include <stddef.h>
#include <stdint.h>

enum {
    PLANCK_APPLE_ERR_UNSUPPORTED = -100,
};

int32_t planck_apple_is_darwin(void) {
    return 0;
}

int32_t planck_apple_is_main_thread(void) {
    return 0;
}

int32_t planck_apple_mach_timebase(uint32_t *numer_out, uint32_t *denom_out) {
    if (numer_out) *numer_out = 0;
    if (denom_out) *denom_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_mach_absolute_time(uint64_t *ticks_out) {
    if (ticks_out) *ticks_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_mach_now_ns(int64_t *ns_out) {
    if (ns_out) *ns_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_set_thread_qos(uint32_t qos_class, int32_t rel_priority, int32_t *err_code_out) {
    (void)qos_class;
    (void)rel_priority;
    if (err_code_out) *err_code_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_current_thread_qos(uint32_t *qos_class_out) {
    if (qos_class_out) *qos_class_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_dispatch_main_sync_noop(void) {
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_animator_start(
    double x,
    double y,
    double size,
    double hz,
    uint64_t *handle_out
) {
    (void)x;
    (void)y;
    (void)size;
    (void)hz;
    if (handle_out) *handle_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_animator_run_loop(uint64_t handle) {
    (void)handle;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_animator_stop(uint64_t handle) {
    (void)handle;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_animator_destroy(uint64_t handle) {
    (void)handle;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_cf_retain(uint64_t cf_ref, uint64_t *retained_out) {
    (void)cf_ref;
    if (retained_out) *retained_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_cf_release(uint64_t cf_ref) {
    (void)cf_ref;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_cf_retain_count(uint64_t cf_ref, int64_t *count_out) {
    (void)cf_ref;
    if (count_out) *count_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_cf_dict_create(uint64_t *dict_out) {
    if (dict_out) *dict_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_cf_dict_set_int64(uint64_t dict_raw, const uint8_t *key, size_t key_len, int64_t value) {
    (void)dict_raw;
    (void)key;
    (void)key_len;
    (void)value;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_cf_dict_get_int64(
    uint64_t dict_raw,
    const uint8_t *key,
    size_t key_len,
    int32_t *found_out,
    int64_t *value_out
) {
    (void)dict_raw;
    (void)key;
    (void)key_len;
    if (found_out) *found_out = 0;
    if (value_out) *value_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_cf_dict_set_bool(uint64_t dict_raw, const uint8_t *key, size_t key_len, int32_t value) {
    (void)dict_raw;
    (void)key;
    (void)key_len;
    (void)value;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_cf_dict_set_string(
    uint64_t dict_raw,
    const uint8_t *key,
    size_t key_len,
    const uint8_t *val,
    size_t val_len
) {
    (void)dict_raw;
    (void)key;
    (void)key_len;
    (void)val;
    (void)val_len;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}

int32_t planck_apple_iosurface_info(
    uint64_t surface_raw,
    uint32_t *id_out,
    uint32_t *width_out,
    uint32_t *height_out,
    uint32_t *pixel_format_out
) {
    (void)surface_raw;
    if (id_out) *id_out = 0;
    if (width_out) *width_out = 0;
    if (height_out) *height_out = 0;
    if (pixel_format_out) *pixel_format_out = 0;
    return PLANCK_APPLE_ERR_UNSUPPORTED;
}
