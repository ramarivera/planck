// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.

// Direct3D 11 exists on Windows only. Nothing opens here.

#include <stddef.h>
#include <stdint.h>

int32_t planck_pyro_open(
    uint64_t device, const uint8_t *bands, size_t bands_len, const uint32_t *sizes, size_t sizes_len,
    uint64_t *handle, uint32_t *hr_out
) {
    (void)device; (void)bands; (void)bands_len; (void)sizes; (void)sizes_len;
    *handle = 0;
    *hr_out = 0;
    return -100;
}

int32_t planck_pyro_shader(uint64_t handle, uint32_t which, const uint8_t *code, size_t code_len, uint32_t *hr_out) {
    (void)handle; (void)which; (void)code; (void)code_len;
    *hr_out = 0;
    return -100;
}

int32_t planck_pyro_encode(
    uint64_t handle, uint64_t texture, const uint8_t *params, size_t params_len,
    const uint32_t *passes, size_t passes_len, uint32_t groups_x, uint32_t groups_y, uint32_t header_bytes,
    uint8_t *payload, size_t payload_cap, uint32_t *words, uint32_t *hr_out
) {
    (void)handle; (void)texture; (void)params; (void)params_len; (void)passes; (void)passes_len;
    (void)groups_x; (void)groups_y; (void)header_bytes; (void)payload; (void)payload_cap;
    *words = 0;
    *hr_out = 0;
    return -100;
}

void planck_pyro_close(uint64_t handle) { (void)handle; }
