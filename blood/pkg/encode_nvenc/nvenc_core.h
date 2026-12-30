// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// The part of an NVENC session that does not depend on where its pictures
// come from: capability queries, configuration, submission, the bitstream
// and its slices, bitrate changes and reference invalidation (port of
// pkg/encode/nvenc/nvenc.go). The including backend supplies the device and
// the registered input, and these three functions:
//
//   static uint64_t now_ns(void);          a monotonic clock
//   static void yield_thread(void);        give the core away for a moment
//   static int32_t wait_picture(void *);   wait for an async encoder's event
//
// A picture goes submit, then poll until its last lock. Each successful poll
// holds the bitstream lock, so the caller can copy what is new straight into
// its own buffer and hand finished slices on, before it calls release.

#ifndef PLANCK_NVENC_CORE_H
#define PLANCK_NVENC_CORE_H

#include "nvenc_abi.h"

// cfg_u32 layout shared with nvenc.blood.
enum {
    CFG_CODEC_ID = 0,
    CFG_CHROMA_ID,
    CFG_SOURCE_ID,
    CFG_WIDTH,
    CFG_HEIGHT,
    CFG_FPS,
    CFG_KBPS,
    CFG_INTRA_PERIOD,
    CFG_SLICES,
    CFG_FLAGS, // bit 0 sub-frame output, bit 1 HDR10
    CFG_SPLIT_MODE,
    CFG_LEN,
};

// Capability array shared with nvenc.blood: codec mask (bit 0 H.264, 1 HEVC,
// 2 AV1), a chroma mask for each codec (bit 0 NV12, 1 P010, 2 YUV444,
// 3 YUV444P10), then the rest one field each.
enum {
    CAP_CODECS = 0,
    CAP_H264_CHROMA,
    CAP_HEVC_CHROMA,
    CAP_AV1_CHROMA,
    CAP_MAX_WIDTH,
    CAP_MAX_HEIGHT,
    CAP_INTRA_REFRESH,
    CAP_SUB_FRAME,
    CAP_REF_INVALIDATION,
    CAP_ENGINES,
    CAP_LEN,
};

// Poll result shared with nvenc.blood.
enum {
    META_STATE = 0, // POLL_*
    META_SIZE,
    META_KEYFRAME,
    META_PTS,
    META_SLICES,
    META_FIRST_SLICE_NS,
    META_POLLS,
    META_WAITED_NS, // since the submission
    META_LEN,
};
enum {
    POLL_BUSY = 0,   // nothing to read; no lock held
    POLL_PARTIAL = 1, // lock held; the picture is still encoding
    POLL_FINISHED = 2, // lock held; the hardware is done
};

// Each non-blocking lock is a driver call, and a slice takes about 150 to
// 350 us at 1080p, so this gap delays one by at most a sixth of that.
#define POLL_GAP_NS 25000ULL

typedef struct {
    uint32_t max_major;
    uint32_t max_minor;
    uint8_t table[SIZE_FUNCTION_LIST];
} NvApi;

static NvApi g_api;

static void table_fn(size_t off, void *dst_fn_ptr) {
    uintptr_t p = (uintptr_t)get_u64(g_api.table, off);
    memcpy(dst_fn_ptr, &p, sizeof(void *));
}

// Fills the function table. msg says why it could not.
static int32_t nv_load_table(
    fn_NvEncodeAPIGetMaxSupportedVersion get_max,
    fn_NvEncodeAPICreateInstance create,
    char *msg,
    size_t msg_cap
) {
    uint32_t max_ver = 0;
    uint32_t st = get_max(&max_ver);
    if (st != STATUS_SUCCESS) {
        snprintf(msg, msg_cap, "NvEncodeAPIGetMaxSupportedVersion status %u", st);
        return SHIM_NOT_AVAILABLE;
    }
    g_api.max_major = max_ver >> 4;
    g_api.max_minor = max_ver & 0xfu;
    if (g_api.max_major < API_MAJOR || (g_api.max_major == API_MAJOR && g_api.max_minor < API_MINOR)) {
        snprintf(msg, msg_cap, "driver supports NVENC API %u.%u, need %u.%u",
                 g_api.max_major, g_api.max_minor, (unsigned)API_MAJOR, (unsigned)API_MINOR);
        return SHIM_UNSUPPORTED;
    }
    put_u32(g_api.table, 0, VER_FUNCTION_LIST);
    st = create(g_api.table);
    if (st != STATUS_SUCCESS) {
        snprintf(msg, msg_cap, "NvEncodeAPICreateInstance status %u", st);
        return SHIM_NOT_AVAILABLE;
    }
    return SHIM_OK;
}

// The first member of every backend's session, so a handle is both.
typedef struct {
    void *enc;
    NvGuid codec_guid;
    uint32_t codec_id;
    uint32_t chroma_id;
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t slices;
    bool sub_frame;
    bool ref_invalidation;
    uint32_t preset_passes;

    uint8_t initp[SIZE_INITIALIZE];
    uint8_t config[SIZE_CONFIG];
    uint8_t pic[SIZE_PIC_PARAMS];
    uint8_t lockp[SIZE_LOCK_BITSTREAM];
    uint8_t mapp[SIZE_MAP_INPUT];

    void *output_bs;
    // event completes an asynchronous encoder's picture; NULL when the
    // encoder is synchronous and nvEncLockBitstream waits instead.
    void *event;
    bool event_registered;
    uint32_t *slice_offsets;
    uint32_t frame_idx;

    void *mapped;
    bool locked;
    uint64_t submitted_ns;
    uint64_t polled_ns;
    uint64_t first_slice_ns;
    uint64_t polls;
} NvSession;

static uint64_t now_ns(void);
static void yield_thread(void);
static int32_t wait_picture(void *event);

static void nv_err_str(void *enc, const char *what, uint32_t status, uint8_t *err_buf, size_t err_cap) {
    const char *detail = "";
    nv_get_last_error_t fn = NULL;
    table_fn(FN_GET_LAST_ERROR_STRING, &fn);
    if (enc && fn) {
        const char *s = fn(enc);
        if (s) {
            detail = s;
        }
    }
    write_err(err_buf, err_cap, "nvenc: %s status %u: %s", what, status, detail);
}

static int32_t nv_cap_value(void *enc, NvGuid codec, uint32_t which) {
    uint8_t p[SIZE_CAPS_PARAM];
    memset(p, 0, sizeof(p));
    put_u32(p, 0, VER_CAPS_PARAM);
    put_u32(p, CAPS_TO_QUERY, which);
    int32_t val = 0;
    nv_get_encode_caps_t fn = NULL;
    table_fn(FN_GET_ENCODE_CAPS, &fn);
    if (!fn || fn(enc, codec, p, &val) != STATUS_SUCCESS) {
        return 0;
    }
    return val;
}

static int32_t nv_open_session(uint32_t device_type, void *device, void **out_enc, uint8_t *err_buf, size_t err_cap) {
    uint8_t p[SIZE_OPEN_SESSION];
    memset(p, 0, sizeof(p));
    put_u32(p, 0, VER_OPEN_SESSION);
    put_u32(p, OS_DEVICE_TYPE, device_type);
    put_u64(p, OS_DEVICE, (uint64_t)(uintptr_t)device);
    put_u32(p, OS_API_VERSION, API_VERSION);
    nv_open_session_ex_t fn = NULL;
    table_fn(FN_OPEN_ENCODE_SESSION_EX, &fn);
    if (!fn) {
        write_err(err_buf, err_cap, "nvenc: missing OpenEncodeSessionEx");
        return SHIM_ERR;
    }
    *out_enc = NULL;
    uint32_t st = fn(p, out_enc);
    if (st != STATUS_SUCCESS) {
        write_err(err_buf, err_cap, "nvenc: OpenEncodeSessionEx status %u", st);
        return SHIM_ERR;
    }
    return SHIM_OK;
}

static void nv_destroy(void *enc) {
    nv_destroy_encoder_t fn = NULL;
    table_fn(FN_DESTROY_ENCODER, &fn);
    if (enc && fn) fn(enc);
}

static void nv_query_caps(void *enc, NvGuid ref_codec, uint32_t *caps) {
    memset(caps, 0, sizeof(uint32_t) * CAP_LEN);
    nv_get_encode_guid_count_t fn_count = NULL;
    nv_get_encode_guids_t fn_guids = NULL;
    table_fn(FN_GET_ENCODE_GUID_COUNT, &fn_count);
    table_fn(FN_GET_ENCODE_GUIDS, &fn_guids);
    uint32_t count = 0;
    if (!fn_count || !fn_guids || fn_count(enc, &count) != STATUS_SUCCESS || count == 0) {
        return;
    }
    NvGuid guids[32];
    if (count > 32) {
        count = 32;
    }
    if (fn_guids(enc, guids, count, &count) != STATUS_SUCCESS) {
        return;
    }
    for (uint32_t i = 0; i < count; i++) {
        NvGuid g = guids[i];
        int slot;
        if (guid_eq(g, GUID_H264)) {
            slot = CAP_H264_CHROMA;
        } else if (guid_eq(g, GUID_HEVC)) {
            slot = CAP_HEVC_CHROMA;
        } else if (guid_eq(g, GUID_AV1)) {
            slot = CAP_AV1_CHROMA;
        } else {
            continue;
        }
        caps[CAP_CODECS] |= 1u << (slot - CAP_H264_CHROMA);
        bool ten = nv_cap_value(enc, g, CAPS_SUPPORT_10BIT) != 0;
        bool full = nv_cap_value(enc, g, CAPS_SUPPORT_YUV444) != 0;
        caps[slot] = 1u | (ten ? 2u : 0u) | (full ? 4u : 0u) | (ten && full && slot != CAP_H264_CHROMA ? 8u : 0u);
        if (slot == CAP_HEVC_CHROMA) {
            caps[CAP_MAX_WIDTH] = (uint32_t)nv_cap_value(enc, g, CAPS_WIDTH_MAX);
            caps[CAP_MAX_HEIGHT] = (uint32_t)nv_cap_value(enc, g, CAPS_HEIGHT_MAX);
            caps[CAP_INTRA_REFRESH] = nv_cap_value(enc, g, CAPS_SUPPORT_INTRA_REFRESH) != 0 ? 1u : 0u;
            caps[CAP_SUB_FRAME] = nv_cap_value(enc, g, CAPS_SUPPORT_SUBFRAME_READBACK) != 0 ? 1u : 0u;
            caps[CAP_ENGINES] = (uint32_t)nv_cap_value(enc, g, CAPS_NUM_ENCODER_ENGINES);
        }
    }
    caps[CAP_REF_INVALIDATION] = nv_cap_value(enc, ref_codec, CAPS_SUPPORT_REF_PIC_INVALIDATION) != 0 ? 1u : 0u;
}

// Opens a session only to ask what it offers.
static int32_t nv_probe(uint32_t device_type, void *device, uint32_t *caps, size_t caps_len, uint8_t *err_buf, size_t err_cap) {
    if (!caps || caps_len < CAP_LEN) {
        write_err(err_buf, err_cap, "nvenc: invalid capability array");
        return SHIM_INVALID_CONFIG;
    }
    void *enc = NULL;
    int32_t rc = nv_open_session(device_type, device, &enc, err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    nv_query_caps(enc, GUID_HEVC, caps);
    nv_destroy(enc);
    return SHIM_OK;
}

static void nv_release(NvSession *s, bool last) {
    if (s->locked) {
        nv_unlock_bitstream_t fn = NULL;
        table_fn(FN_UNLOCK_BITSTREAM, &fn);
        fn(s->enc, s->output_bs);
        s->locked = false;
    }
    if (last && s->mapped) {
        nv_unmap_input_t fn = NULL;
        table_fn(FN_UNMAP_INPUT_RESOURCE, &fn);
        fn(s->enc, s->mapped);
        s->mapped = NULL;
    }
}

static void nv_event(NvSession *s, size_t fn_off) {
    uint8_t ev[SIZE_EVENT_PARAMS];
    memset(ev, 0, sizeof(ev));
    put_u32(ev, 0, VER_EVENT_PARAMS);
    put_u64(ev, EV_EVENT, (uint64_t)(uintptr_t)s->event);
    nv_async_event_t fn = NULL;
    table_fn(fn_off, &fn);
    uint32_t st = fn(s->enc, ev);
    s->event_registered = fn_off == FN_REGISTER_ASYNC_EVENT && st == STATUS_SUCCESS;
}

// Ends the encoder; the backend unregisters its input before this.
static void nv_stop(NvSession *s) {
    if (s->enc) {
        nv_release(s, true);
        if (s->output_bs) {
            nv_destroy_bitstream_t fn = NULL;
            table_fn(FN_DESTROY_BITSTREAM_BUFFER, &fn);
            if (fn) fn(s->enc, s->output_bs);
            s->output_bs = NULL;
        }
        if (s->event_registered) {
            nv_event(s, FN_UNREGISTER_ASYNC_EVENT);
        }
        nv_destroy(s->enc);
        s->enc = NULL;
    }
    free(s->slice_offsets);
    s->slice_offsets = NULL;
}

static NvSession *session_of(uint64_t handle, uint8_t *err_buf, size_t err_cap) {
    NvSession *s = (NvSession *)(uintptr_t)handle;
    if (!s || !s->enc) {
        write_err(err_buf, err_cap, "nvenc: encoder is closed");
        return NULL;
    }
    return s;
}

#endif
