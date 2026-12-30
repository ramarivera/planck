// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// One picture through an open encoder: input registration, submission, the
// bitstream as its slices finish, and reference invalidation.

#ifndef PLANCK_NVENC_PICTURE_H
#define PLANCK_NVENC_PICTURE_H

#include "nvenc_core.h"

static int32_t nv_register(
    NvSession *s, uint32_t type, uint64_t resource, uint32_t w, uint32_t h, uint32_t pitch, uint32_t format,
    void **out_reg, uint8_t *err_buf, size_t err_cap
) {
    uint8_t reg[SIZE_REGISTER];
    memset(reg, 0, sizeof(reg));
    put_u32(reg, 0, VER_REGISTER);
    put_u32(reg, REG_RESOURCE_TYPE, type);
    put_u32(reg, REG_WIDTH, w);
    put_u32(reg, REG_HEIGHT, h);
    if (type != RESOURCE_DIRECTX) {
        put_u32(reg, REG_PITCH, pitch);
    }
    put_u64(reg, REG_RESOURCE, resource);
    put_u32(reg, REG_BUFFER_FORMAT, format);
    put_u32(reg, REG_BUFFER_USAGE, USAGE_INPUT_IMAGE);
    nv_register_resource_t fn = NULL;
    table_fn(FN_REGISTER_RESOURCE, &fn);
    uint32_t st = fn(s->enc, reg);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "RegisterResource", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    *out_reg = (void *)(uintptr_t)get_u64(reg, REG_REGISTERED);
    return SHIM_OK;
}

static void nv_unregister(NvSession *s, void *reg) {
    nv_unregister_resource_t fn = NULL;
    table_fn(FN_UNREGISTER_RESOURCE, &fn);
    if (s->enc && reg && fn) fn(s->enc, reg);
}

// Hands one registered picture to the encoder and returns at once.
static int32_t nv_submit(
    NvSession *s, void *registered, uint32_t w, uint32_t h, uint32_t pitch, bool force_key,
    uint8_t *err_buf, size_t err_cap
) {
    nv_release(s, true);
    memset(s->mapp, 0, sizeof(s->mapp));
    put_u32(s->mapp, 0, VER_MAP_INPUT);
    put_u64(s->mapp, MAP_REGISTERED, (uint64_t)(uintptr_t)registered);
    nv_map_input_t fn_map = NULL;
    table_fn(FN_MAP_INPUT_RESOURCE, &fn_map);
    uint32_t st = fn_map(s->enc, s->mapp);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "MapInputResource", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    s->mapped = (void *)(uintptr_t)get_u64(s->mapp, MAP_MAPPED);

    uint8_t *p = s->pic;
    memset(p, 0, sizeof(s->pic));
    put_u32(p, 0, VER_PIC_PARAMS);
    put_u32(p, PIC_INPUT_WIDTH, w);
    put_u32(p, PIC_INPUT_HEIGHT, h);
    put_u32(p, PIC_INPUT_PITCH, pitch);
    if (force_key) {
        put_u32(p, PIC_FLAGS, PIC_FLAG_FORCE_IDR | PIC_FLAG_OUTPUT_SPSPPS);
    }
    put_u32(p, PIC_FRAME_IDX, s->frame_idx);
    put_u64(p, PIC_TIMESTAMP, (uint64_t)s->frame_idx);
    put_u64(p, PIC_INPUT_BUFFER, (uint64_t)(uintptr_t)s->mapped);
    put_u64(p, PIC_OUTPUT, (uint64_t)(uintptr_t)s->output_bs);
    put_u64(p, PIC_EVENT, (uint64_t)(uintptr_t)s->event);
    put_u32(p, PIC_BUFFER_FMT, get_u32(s->mapp, MAP_MAPPED_FORMAT));
    put_u32(p, PIC_STRUCT, PIC_STRUCT_FRAME);
    s->frame_idx++;

    memset(s->lockp, 0, sizeof(s->lockp));
    put_u32(s->lockp, 0, VER_LOCK_BITSTREAM);
    put_u64(s->lockp, LOCK_OUTPUT, (uint64_t)(uintptr_t)s->output_bs);
    put_u64(s->lockp, LOCK_SLICE_OFFSETS, (uint64_t)(uintptr_t)s->slice_offsets);
    if (s->sub_frame) {
        set_bits(s->lockp, LOCK_BITS, LOCK_BIT_DO_NOT_WAIT, 1, 1);
    }
    s->first_slice_ns = 0;
    s->polled_ns = 0;
    s->polls = 0;
    s->submitted_ns = now_ns();
    nv_encode_picture_t fn_enc = NULL;
    table_fn(FN_ENCODE_PICTURE, &fn_enc);
    st = fn_enc(s->enc, p);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "EncodePicture", st, err_buf, err_cap);
        nv_release(s, true);
        return SHIM_ERR;
    }
    return SHIM_OK;
}

// Looks once at the picture submitted last. Without sub-frame output it
// waits for the whole picture; with it, it never waits longer than the gap
// between two looks.
int32_t planck_nvenc_poll(uint64_t handle, uint64_t *meta, size_t meta_len, uint8_t *err_buf, size_t err_cap) {
    NvSession *s = session_of(handle, err_buf, err_cap);
    if (!s) {
        return SHIM_ERR;
    }
    if (!s->mapped || s->locked || !meta || meta_len < META_LEN) {
        write_err(err_buf, err_cap, "nvenc: poll without a submitted picture");
        return SHIM_INVALID_CONFIG;
    }
    memset(meta, 0, sizeof(uint64_t) * META_LEN);
    if (s->sub_frame) {
        while (s->polled_ns != 0 && now_ns() - s->polled_ns < POLL_GAP_NS) {
            yield_thread();
        }
        s->polled_ns = now_ns();
    } else if (s->event && wait_picture(s->event) != SHIM_OK) {
        nv_release(s, true);
        write_err(err_buf, err_cap, "nvenc: frame not done in 2 s");
        return SHIM_ERR;
    }
    nv_lock_bitstream_t fn = NULL;
    table_fn(FN_LOCK_BITSTREAM, &fn);
    uint32_t st = fn(s->enc, s->lockp);
    s->polls++;
    meta[META_POLLS] = s->polls;
    meta[META_WAITED_NS] = now_ns() - s->submitted_ns;
    if (s->sub_frame && (st == STATUS_LOCK_BUSY || st == STATUS_ENCODER_BUSY)) {
        meta[META_STATE] = POLL_BUSY;
        return SHIM_OK;
    }
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "LockBitstream", st, err_buf, err_cap);
        nv_release(s, true);
        return SHIM_ERR;
    }
    s->locked = true;
    uint32_t n = get_u32(s->lockp, LOCK_NUM_SLICES);
    if (n > s->slices) {
        n = s->slices;
    }
    if (s->sub_frame && n > 0 && s->first_slice_ns == 0) {
        s->first_slice_ns = now_ns() - s->submitted_ns;
    }
    uint32_t type = get_u32(s->lockp, LOCK_PICTURE_TYPE);
    bool finished = !s->sub_frame || get_u32(s->lockp, LOCK_HW_STATUS) == 2u;
    meta[META_STATE] = finished ? POLL_FINISHED : POLL_PARTIAL;
    meta[META_SIZE] = get_u32(s->lockp, LOCK_SIZE);
    meta[META_KEYFRAME] = type == PIC_TYPE_IDR || type == PIC_TYPE_I ? 1u : 0u;
    meta[META_PTS] = get_u64(s->lockp, LOCK_TIMESTAMP);
    meta[META_SLICES] = n;
    meta[META_FIRST_SLICE_NS] = s->first_slice_ns;
    return SHIM_OK;
}

// Copies the locked bitstream from offset on, and the slice offsets.
int32_t planck_nvenc_read(
    uint64_t handle, uint64_t offset, uint8_t *dst, size_t dst_len, uint32_t *offsets, size_t offsets_len
) {
    NvSession *s = session_of(handle, NULL, 0);
    if (!s || !s->locked) {
        return SHIM_ERR;
    }
    uint64_t size = get_u32(s->lockp, LOCK_SIZE);
    const uint8_t *data = (const uint8_t *)(uintptr_t)get_u64(s->lockp, LOCK_PTR);
    if (offset > size || dst_len > size - offset || (dst_len > 0 && (!data || !dst))) {
        return SHIM_INVALID_CONFIG;
    }
    if (dst_len > 0) {
        memcpy(dst, data + offset, dst_len);
    }
    size_t n = offsets_len < s->slices ? offsets_len : s->slices;
    if (offsets && n > 0) {
        memcpy(offsets, s->slice_offsets, n * sizeof(uint32_t));
    }
    return SHIM_OK;
}

// Drops the lock of the last poll; last says the picture is done with.
void planck_nvenc_release(uint64_t handle, uint32_t last) {
    NvSession *s = session_of(handle, NULL, 0);
    if (s) {
        nv_release(s, last != 0);
    }
}

int32_t planck_nvenc_invalidate_refs(uint64_t handle, int64_t pts, uint8_t *err_buf, size_t err_cap) {
    NvSession *s = session_of(handle, err_buf, err_cap);
    if (!s) {
        return SHIM_ERR;
    }
    if (!s->ref_invalidation) {
        write_err(err_buf, err_cap, "nvenc: reference invalidation unsupported");
        return SHIM_UNSUPPORTED;
    }
    nv_invalidate_refs_t fn = NULL;
    table_fn(FN_INVALIDATE_REF_FRAMES, &fn);
    uint32_t st = fn(s->enc, (uint64_t)pts);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "InvalidateRefFrames", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    return SHIM_OK;
}

#endif
