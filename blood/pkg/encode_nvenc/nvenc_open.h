// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Opening and configuring an encoder, and changing its bitrate.

#ifndef PLANCK_NVENC_OPEN_H
#define PLANCK_NVENC_OPEN_H

#include "nvenc_core.h"

// One pass from 0.1 bits a pixel a frame; the preset's passes below it.
static void nv_set_passes(NvSession *s, uint32_t kbps) {
    double px = (double)s->width * (double)s->height * (double)s->fps;
    bool single = px > 0.0 && (double)kbps * 1000.0 / px >= 0.1;
    put_u32(s->config + CFG_RC, RC_MULTI_PASS, single ? MULTI_PASS_DISABLED : s->preset_passes);
}

static void nv_set_rate(NvSession *s, uint32_t kbps) {
    uint8_t *rc = s->config + CFG_RC;
    uint32_t bitrate = kbps * 1000u;
    put_u32(rc, RC_AVG_BITRATE, bitrate);
    put_u32(rc, RC_MAX_BITRATE, bitrate);
    put_u32(rc, RC_VBV_SIZE, bitrate / s->fps);
    put_u32(rc, RC_VBV_INIT, bitrate / s->fps);
    nv_set_passes(s, kbps);
}

// BT.2020 with PQ, or BT.709, both in limited range. NVENC converts RGB by the matrix it is told here,
// and by BT.601 when it is told none, which no viewer expects.
static void nv_put_colour(uint8_t *vui, bool hdr10) {
    put_u32(vui, VUI_SIGNAL_TYPE_PRESENT, 1);
    put_u32(vui, VUI_VIDEO_FORMAT, VUI_VIDEO_FORMAT_UNSPEC);
    put_u32(vui, VUI_COLOUR_DESC_PRESENT, 1);
    put_u32(vui, VUI_COLOUR_PRIMARIES, hdr10 ? 9 : 1);
    put_u32(vui, VUI_TRANSFER, hdr10 ? 16 : 1);
    put_u32(vui, VUI_COLOUR_MATRIX, hdr10 ? 9 : 1);
}

// Writes the codec's own part of the configuration.
static int32_t nv_codec_config(NvSession *s, const uint32_t *cfg, uint8_t *err_buf, size_t err_cap) {
    bool ten_bit = s->chroma_id == CHROMA_P010 || s->chroma_id == CHROMA_YUV444P10;
    bool full = s->chroma_id == CHROMA_YUV444 || s->chroma_id == CHROMA_YUV444P10;
    bool hdr10 = (cfg[CFG_FLAGS] & 2u) != 0;
    uint32_t source = cfg[CFG_SOURCE_ID];
    uint32_t in_depth = source == SRC_P010 || source == SRC_RGB10A2 ? BIT_DEPTH_10 : BIT_DEPTH_8;
    uint32_t out_depth = ten_bit ? BIT_DEPTH_10 : BIT_DEPTH_8;
    uint32_t chroma_idc = full ? 3u : 1u;
    uint32_t slices = cfg[CFG_SLICES];
    uint32_t period = cfg[CFG_INTRA_PERIOD];
    uint32_t sweep = period / 2u > 0u ? period / 2u : 1u;
    uint8_t *c = s->config;
    uint8_t *cc = c + CFG_CODEC;

    switch (s->codec_id) {
    case CODEC_HEVC:
        put_guid(c, CFG_PROFILE_GUID, full ? GUID_HEVC_FREXT : ten_bit ? GUID_HEVC_MAIN10 : GUID_HEVC_MAIN);
        set_bits(cc, HEVC_BITS, HEVC_BIT_REPEAT_SPSPPS, 1, 1);
        set_bits(cc, HEVC_BITS, HEVC_BIT_CHROMA_FORMAT, 2, chroma_idc);
        put_u32(cc, HEVC_IDR_PERIOD, INFINITE_GOP);
        put_u32(cc, HEVC_INPUT_BIT_DEPTH, in_depth);
        put_u32(cc, HEVC_OUTPUT_BIT_DEPTH, out_depth);
        if (period > 0) {
            set_bits(cc, HEVC_BITS, HEVC_BIT_INTRA_REFRESH, 1, 1);
            put_u32(cc, HEVC_INTRA_REFRESH_PERIOD, period);
            put_u32(cc, HEVC_INTRA_REFRESH_CNT, sweep);
        }
        if (slices > 1) {
            put_u32(cc, HEVC_SLICE_MODE, 3);
            put_u32(cc, HEVC_SLICE_MODE_DATA, slices);
        }
        if (s->ref_invalidation) {
            put_u32(cc, HEVC_MAX_REF_DPB, REF_DPB);
        }
        nv_put_colour(cc + HEVC_VUI, hdr10);
        return SHIM_OK;
    case CODEC_AV1:
        if (full) {
            write_err(err_buf, err_cap, "nvenc: AV1 4:4:4 needs the high profile, which is unsupported");
            return SHIM_UNSUPPORTED;
        }
        put_guid(c, CFG_PROFILE_GUID, GUID_AV1_MAIN);
        set_bits(cc, AV1_BITS, AV1_BIT_REPEAT_SEQ_HDR, 1, 1);
        set_bits(cc, AV1_BITS, AV1_BIT_CHROMA_FORMAT, 2, chroma_idc);
        put_u32(cc, AV1_IDR_PERIOD, INFINITE_GOP);
        put_u32(cc, AV1_INPUT_BIT_DEPTH, in_depth);
        put_u32(cc, AV1_OUTPUT_BIT_DEPTH, out_depth);
        if (period > 0) {
            set_bits(cc, AV1_BITS, AV1_BIT_INTRA_REFRESH, 1, 1);
            put_u32(cc, AV1_INTRA_REFRESH_PERIOD, period);
            put_u32(cc, AV1_INTRA_REFRESH_CNT, sweep);
        }
        if (slices > 1) {
            put_u32(cc, AV1_NUM_TILE_ROWS, slices);
            put_u32(cc, AV1_NUM_TILE_COLUMNS, 1);
        }
        if (s->ref_invalidation) {
            put_u32(cc, AV1_MAX_REF_DPB, REF_DPB);
        }
        put_u32(cc, AV1_COLOR_PRIMARIES, hdr10 ? 9 : 1);
        put_u32(cc, AV1_TRANSFER, hdr10 ? 16 : 1);
        put_u32(cc, AV1_MATRIX, hdr10 ? 9 : 1);
        put_u32(cc, AV1_COLOR_RANGE, 0);
        return SHIM_OK;
    case CODEC_H264:
        // At 4:4:4 an RTX 4090 codes H.264 at twice the CBR target.
        if (ten_bit || full) {
            write_err(err_buf, err_cap, "nvenc: H.264 beyond 8-bit 4:2:0 is unsupported");
            return SHIM_UNSUPPORTED;
        }
        put_guid(c, CFG_PROFILE_GUID, GUID_H264_HIGH);
        set_bits(cc, H264_BITS, H264_BIT_REPEAT_SPSPPS, 1, 1);
        put_u32(cc, H264_IDR_PERIOD, INFINITE_GOP);
        put_u32(cc, H264_CHROMA_FORMAT, chroma_idc);
        nv_put_colour(cc + H264_VUI, false);
        put_u32(cc, H264_INPUT_BIT_DEPTH, in_depth);
        put_u32(cc, H264_OUTPUT_BIT_DEPTH, out_depth);
        if (period > 0) {
            set_bits(cc, H264_BITS, H264_BIT_INTRA_REFRESH, 1, 1);
            put_u32(cc, H264_INTRA_REFRESH_PERIOD, period);
            put_u32(cc, H264_INTRA_REFRESH_CNT, sweep);
        }
        if (slices > 1) {
            put_u32(cc, H264_SLICE_MODE, 3);
            put_u32(cc, H264_SLICE_MODE_DATA, slices);
        }
        if (s->ref_invalidation) {
            put_u32(cc, H264_MAX_REF_FRAMES, REF_DPB);
        }
        return SHIM_OK;
    default:
        write_err(err_buf, err_cap, "nvenc: unsupported codec %u", s->codec_id);
        return SHIM_UNSUPPORTED;
    }
}

// Opens and configures the encoder on device. event makes it asynchronous,
// except for sub-frame output, whose polling NVENC allows in synchronous mode
// only. On an error the caller runs nv_stop.
static int32_t nv_start(
    NvSession *s, uint32_t device_type, void *device, void *event,
    const uint32_t *cfg, size_t cfg_len, uint32_t *out_caps, size_t out_caps_len,
    uint8_t *err_buf, size_t err_cap
) {
    if (!cfg || cfg_len < CFG_LEN || cfg[CFG_FPS] == 0 || cfg[CFG_KBPS] == 0 || cfg[CFG_CHROMA_ID] < CHROMA_NV12) {
        write_err(err_buf, err_cap, "nvenc: invalid config array");
        return SHIM_INVALID_CONFIG;
    }
    s->codec_id = cfg[CFG_CODEC_ID];
    s->chroma_id = cfg[CFG_CHROMA_ID];
    s->width = cfg[CFG_WIDTH];
    s->height = cfg[CFG_HEIGHT];
    s->fps = cfg[CFG_FPS];
    s->slices = cfg[CFG_SLICES] > 1 ? cfg[CFG_SLICES] : 1;
    s->sub_frame = (cfg[CFG_FLAGS] & 1u) != 0;
    switch (s->codec_id) {
    case CODEC_HEVC: s->codec_guid = GUID_HEVC; break;
    case CODEC_AV1: s->codec_guid = GUID_AV1; break;
    case CODEC_H264: s->codec_guid = GUID_H264; break;
    default:
        write_err(err_buf, err_cap, "nvenc: unsupported codec %u", s->codec_id);
        return SHIM_UNSUPPORTED;
    }
    int32_t rc = nv_open_session(device_type, device, &s->enc, err_buf, err_cap);
    if (rc != SHIM_OK) {
        s->enc = NULL;
        return rc;
    }
    uint32_t caps[CAP_LEN];
    nv_query_caps(s->enc, s->codec_guid, caps);
    if (out_caps && out_caps_len >= CAP_LEN) {
        memcpy(out_caps, caps, sizeof(caps));
    }
    s->ref_invalidation = caps[CAP_REF_INVALIDATION] != 0;
    uint32_t chromas = caps[CAP_H264_CHROMA + (s->codec_id - CODEC_H264)];
    if ((chromas & (1u << (s->chroma_id - CHROMA_NV12))) == 0) {
        write_err(err_buf, err_cap, "nvenc: this GPU has unsupported codec %u with chroma %u", s->codec_id, s->chroma_id);
        return SHIM_UNSUPPORTED;
    }
    // The capability is HEVC's. An early lock of an AV1 picture fails.
    if (s->sub_frame && (caps[CAP_SUB_FRAME] == 0 || s->codec_id == CODEC_AV1)) {
        write_err(err_buf, err_cap, "nvenc: sub-frame readback is unsupported");
        return SHIM_UNSUPPORTED;
    }

    uint8_t *preset = (uint8_t *)calloc(1, SIZE_PRESET_CONFIG);
    s->slice_offsets = (uint32_t *)calloc(s->slices, sizeof(uint32_t));
    if (!preset || !s->slice_offsets) {
        free(preset);
        write_err(err_buf, err_cap, "nvenc: out of memory");
        return SHIM_ERR;
    }
    put_u32(preset, 0, VER_PRESET_CONFIG);
    put_u32(preset, PC_PRESET_CFG, VER_CONFIG);
    nv_get_preset_config_ex_t fn_preset = NULL;
    table_fn(FN_GET_ENCODE_PRESET_CONFIG_EX, &fn_preset);
    uint32_t st = fn_preset(s->enc, s->codec_guid, GUID_PRESET_P1, TUNING_ULTRA_LOW_LATENCY, preset);
    if (st == STATUS_SUCCESS) {
        memcpy(s->config, preset + PC_PRESET_CFG, SIZE_CONFIG);
    }
    free(preset);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "GetEncodePresetConfigEx", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    put_u32(s->config, 0, VER_CONFIG);
    put_u32(s->config, CFG_GOP_LENGTH, INFINITE_GOP);
    put_u32(s->config, CFG_FRAME_INTERVAL_P, 1);
    put_u32(s->config + CFG_RC, RC_VERSION, VER_RC_PARAMS);
    put_u32(s->config + CFG_RC, RC_MODE, RC_CBR);
    s->preset_passes = get_u32(s->config + CFG_RC, RC_MULTI_PASS);
    nv_set_rate(s, cfg[CFG_KBPS]);
    rc = nv_codec_config(s, cfg, err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }

    uint8_t *p = s->initp;
    put_u32(p, 0, VER_INITIALIZE);
    put_guid(p, INIT_ENCODE_GUID, s->codec_guid);
    put_guid(p, INIT_PRESET_GUID, GUID_PRESET_P1);
    put_u32(p, INIT_WIDTH, s->width);
    put_u32(p, INIT_HEIGHT, s->height);
    put_u32(p, INIT_DAR_WIDTH, s->width);
    put_u32(p, INIT_DAR_HEIGHT, s->height);
    put_u32(p, INIT_FRAME_RATE_NUM, s->fps);
    put_u32(p, INIT_FRAME_RATE_DEN, 1);
    put_u32(p, INIT_PTD, 1);
    put_u32(p, INIT_MAX_WIDTH, s->width);
    put_u32(p, INIT_MAX_HEIGHT, s->height);
    put_u32(p, INIT_TUNING_INFO, TUNING_ULTRA_LOW_LATENCY);
    put_u64(p, INIT_ENCODE_CONFIG, (uint64_t)(uintptr_t)s->config);
    set_bits(p, INIT_BITS, INIT_BIT_SPLIT_ENCODE, 4, cfg[CFG_SPLIT_MODE]);
    if (s->sub_frame) {
        set_bits(p, INIT_BITS, INIT_BIT_REPORT_SLICE_OFFSETS, 1, 1);
        set_bits(p, INIT_BITS, INIT_BIT_SUB_FRAME_WRITE, 1, 1);
    } else {
        s->event = event;
    }
    if (s->event) {
        put_u32(p, INIT_ENCODE_ASYNC, 1);
    }
    nv_initialize_encoder_t fn_init = NULL;
    table_fn(FN_INITIALIZE_ENCODER, &fn_init);
    st = fn_init(s->enc, p);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "InitializeEncoder", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    if (s->event) {
        nv_event(s, FN_REGISTER_ASYNC_EVENT);
        if (!s->event_registered) {
            write_err(err_buf, err_cap, "nvenc: RegisterAsyncEvent failed");
            return SHIM_ERR;
        }
    }

    uint8_t cb[SIZE_CREATE_BITSTREAM];
    memset(cb, 0, sizeof(cb));
    put_u32(cb, 0, VER_CREATE_BITSTREAM);
    nv_create_bitstream_t fn_cbs = NULL;
    table_fn(FN_CREATE_BITSTREAM_BUFFER, &fn_cbs);
    st = fn_cbs(s->enc, cb);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "CreateBitstreamBuffer", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    s->output_bs = (void *)(uintptr_t)get_u64(cb, CB_BITSTREAM);
    return SHIM_OK;
}

int32_t planck_nvenc_set_bitrate(uint64_t handle, uint32_t kbps, uint8_t *err_buf, size_t err_cap) {
    NvSession *s = session_of(handle, err_buf, err_cap);
    if (!s) {
        return SHIM_ERR;
    }
    if (kbps == 0) {
        write_err(err_buf, err_cap, "nvenc: bitrate must be positive");
        return SHIM_INVALID_CONFIG;
    }
    nv_set_rate(s, kbps);
    uint8_t reconf[SIZE_RECONFIGURE];
    memset(reconf, 0, sizeof(reconf));
    put_u32(reconf, 0, VER_RECONFIGURE);
    memcpy(reconf + RECONF_INIT, s->initp, SIZE_INITIALIZE);
    nv_reconfigure_t fn = NULL;
    table_fn(FN_RECONFIGURE_ENCODER, &fn);
    uint32_t st = fn(s->enc, reconf);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "ReconfigureEncoder", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    return SHIM_OK;
}

#endif
