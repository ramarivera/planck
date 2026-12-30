/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Portable non-Apple C11 stubs for `darwin_desktop_shim` (NSPasteboard, IOKit Power, LinkInfo). */

#include "darwin_io_shim.h"
#include <string.h>

static void set_unsup(uint8_t *err_ptr, size_t err_len, const char *op) {
    if (!err_ptr || err_len == 0) return;
    const char *prefix = "macOS AppKit/IOKit/SystemConfiguration unavailable on this platform: ";
    size_t plen = strlen(prefix);
    size_t olen = op ? strlen(op) : 0;
    size_t pos = 0;
    for (size_t i = 0; i < plen && pos + 1 < err_len; i++) err_ptr[pos++] = (uint8_t)prefix[i];
    for (size_t i = 0; i < olen && pos + 1 < err_len; i++) err_ptr[pos++] = (uint8_t)op[i];
    err_ptr[pos] = 0;
}

void *planck_darwin_pb_open(
    const uint8_t *name_ptr, size_t name_len,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    (void)name_ptr; (void)name_len;
    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
    set_unsup(err_ptr, err_len, "pb_open");
    return NULL;
}

int32_t planck_darwin_pb_change_count(void *ctx, int64_t *count_out) {
    (void)ctx;
    if (count_out) *count_out = 0;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_pb_has_skip_type(void *ctx, uint32_t *skip_out) {
    (void)ctx;
    if (skip_out) *skip_out = 0;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_pb_read(
    void *ctx, uint32_t max_size, uint8_t *out_ptr, size_t out_len,
    size_t *size_out, uint8_t *format_out, uint32_t *has_item_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)max_size; (void)out_ptr; (void)out_len;
    if (size_out) *size_out = 0;
    if (format_out) *format_out = 0;
    if (has_item_out) *has_item_out = 0;
    set_unsup(err_ptr, err_len, "pb_read");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_pb_write(
    void *ctx, uint8_t format, const uint8_t *data_ptr, size_t data_len,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)format; (void)data_ptr; (void)data_len;
    set_unsup(err_ptr, err_len, "pb_write");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void planck_darwin_pb_close(void *ctx, uint32_t release_globally) {
    (void)ctx; (void)release_globally;
}

int32_t planck_darwin_power_keep_awake(
    const uint8_t *reason_ptr, size_t reason_len, uint32_t *assertion_id_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)reason_ptr; (void)reason_len;
    if (assertion_id_out) *assertion_id_out = 0;
    set_unsup(err_ptr, err_len, "power_keep_awake");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_power_release_awake(
    uint32_t assertion_id, uint8_t *err_ptr, size_t err_len) {
    (void)assertion_id;
    set_unsup(err_ptr, err_len, "power_release_awake");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_less_motion(void) { return 0; }

int32_t planck_darwin_power_lock_screen(uint8_t *err_ptr, size_t err_len) {
    set_unsup(err_ptr, err_len, "power_lock_screen");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_link_probe_iface(
    const uint8_t *name_ptr, size_t name_len, planck_darwin_link_info_t *info_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)name_ptr; (void)name_len;
    if (info_out) memset(info_out, 0, sizeof(*info_out));
    set_unsup(err_ptr, err_len, "link_probe_iface");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_link_list_ifaces(
    uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)out_ptr; (void)out_len;
    if (needed_out) *needed_out = 0;
    set_unsup(err_ptr, err_len, "link_list_ifaces");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}
