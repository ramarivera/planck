// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// NVENC API 13.1 as this package uses it: struct sizes and field offsets,
// versions, GUIDs and function signatures (nvEncodeAPI.h from FFmpeg's
// nv-codec-headers). Each struct is a zeroed byte buffer written at these
// offsets, so the build needs no NVIDIA SDK. Shared by the Linux (CUDA) and
// Windows (D3D11) backends.

#ifndef PLANCK_NVENC_ABI_H
#define PLANCK_NVENC_ABI_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Structured return codes shared with `blood/pkg/encode_nvenc/nvenc.blood`.
enum {
    SHIM_OK = 0,
    SHIM_ERR = -1,
    SHIM_NOT_AVAILABLE = -2,
    SHIM_UNSUPPORTED = -3,
    SHIM_INVALID_CONFIG = -4,
};

// NVENC API 13.1 constants and offsets (FFmpeg nv-codec-headers 13.1).
enum {
    API_MAJOR = 13,
    API_MINOR = 1,
    API_VERSION = API_MAJOR | (API_MINOR << 24),

    SIZE_FUNCTION_LIST = 2552,
    FN_GET_ENCODE_GUID_COUNT = 16,
    FN_GET_ENCODE_GUIDS = 40,
    FN_GET_ENCODE_CAPS = 64,
    FN_INITIALIZE_ENCODER = 96,
    FN_CREATE_BITSTREAM_BUFFER = 120,
    FN_DESTROY_BITSTREAM_BUFFER = 128,
    FN_ENCODE_PICTURE = 136,
    FN_LOCK_BITSTREAM = 144,
    FN_UNLOCK_BITSTREAM = 152,
    FN_REGISTER_ASYNC_EVENT = 192,
    FN_UNREGISTER_ASYNC_EVENT = 200,
    FN_MAP_INPUT_RESOURCE = 208,
    FN_UNMAP_INPUT_RESOURCE = 216,
    FN_DESTROY_ENCODER = 224,
    FN_INVALIDATE_REF_FRAMES = 232,
    FN_OPEN_ENCODE_SESSION_EX = 240,
    FN_REGISTER_RESOURCE = 248,
    FN_UNREGISTER_RESOURCE = 256,
    FN_RECONFIGURE_ENCODER = 264,
    FN_GET_LAST_ERROR_STRING = 304,
    FN_GET_ENCODE_PRESET_CONFIG_EX = 320,

    SIZE_OPEN_SESSION = 1552,
    OS_DEVICE_TYPE = 4,
    OS_DEVICE = 8,
    OS_API_VERSION = 24,

    SIZE_CAPS_PARAM = 256,
    CAPS_TO_QUERY = 4,

    SIZE_PRESET_CONFIG = 5128,
    PC_PRESET_CFG = 8,

    SIZE_CONFIG = 3584,
    CFG_PROFILE_GUID = 4,
    CFG_GOP_LENGTH = 20,
    CFG_FRAME_INTERVAL_P = 24,
    CFG_RC = 40,
    CFG_CODEC = 168,

    RC_VERSION = 0,
    RC_MODE = 4,
    RC_AVG_BITRATE = 20,
    RC_MAX_BITRATE = 24,
    RC_VBV_SIZE = 28,
    RC_VBV_INIT = 32,
    RC_MULTI_PASS = 100,
    MULTI_PASS_DISABLED = 0,

    // NV_ENC_CONFIG_H264. Its bit field is the first word.
    H264_BITS = 0,
    H264_IDR_PERIOD = 8,
    H264_INTRA_REFRESH_PERIOD = 52,
    H264_INTRA_REFRESH_CNT = 56,
    H264_MAX_REF_FRAMES = 60,
    H264_SLICE_MODE = 64,
    H264_SLICE_MODE_DATA = 68,
    H264_VUI = 72, // laid out as HEVC's
    H264_CHROMA_FORMAT = 192,
    H264_OUTPUT_BIT_DEPTH = 212,
    H264_INPUT_BIT_DEPTH = 216,
    H264_BIT_INTRA_REFRESH = 10,
    H264_BIT_REPEAT_SPSPPS = 12,

    HEVC_BITS = 16,
    HEVC_IDR_PERIOD = 20,
    HEVC_INTRA_REFRESH_PERIOD = 24,
    HEVC_INTRA_REFRESH_CNT = 28,
    HEVC_MAX_REF_DPB = 32,
    HEVC_SLICE_MODE = 52,
    HEVC_SLICE_MODE_DATA = 56,
    HEVC_VUI = 64,
    VUI_SIGNAL_TYPE_PRESENT = 8,
    VUI_VIDEO_FORMAT = 12,
    VUI_COLOUR_DESC_PRESENT = 20,
    VUI_COLOUR_PRIMARIES = 24,
    VUI_TRANSFER = 28,
    VUI_COLOUR_MATRIX = 32,
    VUI_VIDEO_FORMAT_UNSPEC = 5,
    HEVC_OUTPUT_BIT_DEPTH = 200,
    HEVC_INPUT_BIT_DEPTH = 204,
    HEVC_BIT_REPEAT_SPSPPS = 7,
    HEVC_BIT_INTRA_REFRESH = 8,
    HEVC_BIT_CHROMA_FORMAT = 9,

    AV1_BITS = 16,
    AV1_IDR_PERIOD = 20,
    AV1_INTRA_REFRESH_PERIOD = 24,
    AV1_INTRA_REFRESH_CNT = 28,
    AV1_MAX_REF_DPB = 32,
    AV1_NUM_TILE_COLUMNS = 36,
    AV1_NUM_TILE_ROWS = 40,
    AV1_COLOR_PRIMARIES = 68,
    AV1_TRANSFER = 72,
    AV1_MATRIX = 76,
    AV1_COLOR_RANGE = 80,
    AV1_OUTPUT_BIT_DEPTH = 112,
    AV1_INPUT_BIT_DEPTH = 116,
    AV1_BIT_REPEAT_SEQ_HDR = 5,
    AV1_BIT_INTRA_REFRESH = 6,
    AV1_BIT_CHROMA_FORMAT = 7,

    SIZE_INITIALIZE = 1800,
    INIT_ENCODE_GUID = 4,
    INIT_PRESET_GUID = 20,
    INIT_WIDTH = 36,
    INIT_HEIGHT = 40,
    INIT_DAR_WIDTH = 44,
    INIT_DAR_HEIGHT = 48,
    INIT_FRAME_RATE_NUM = 52,
    INIT_FRAME_RATE_DEN = 56,
    INIT_ENCODE_ASYNC = 60,
    INIT_PTD = 64,
    INIT_BITS = 68,
    INIT_ENCODE_CONFIG = 88,
    INIT_MAX_WIDTH = 96,
    INIT_MAX_HEIGHT = 100,
    INIT_TUNING_INFO = 136,
    INIT_BIT_REPORT_SLICE_OFFSETS = 0,
    INIT_BIT_SUB_FRAME_WRITE = 1,
    INIT_BIT_SPLIT_ENCODE = 5,

    SIZE_REGISTER = 1536,
    REG_RESOURCE_TYPE = 4,
    REG_WIDTH = 8,
    REG_HEIGHT = 12,
    REG_PITCH = 16,
    REG_RESOURCE = 24,
    REG_REGISTERED = 32,
    REG_BUFFER_FORMAT = 40,
    REG_BUFFER_USAGE = 44,

    SIZE_MAP_INPUT = 1544,
    MAP_REGISTERED = 16,
    MAP_MAPPED = 24,
    MAP_MAPPED_FORMAT = 32,

    SIZE_CREATE_BITSTREAM = 776,
    CB_BITSTREAM = 16,

    SIZE_EVENT_PARAMS = 1544,
    EV_EVENT = 8,

    SIZE_PIC_PARAMS = 3360,
    PIC_INPUT_WIDTH = 4,
    PIC_INPUT_HEIGHT = 8,
    PIC_INPUT_PITCH = 12,
    PIC_FLAGS = 16,
    PIC_FRAME_IDX = 20,
    PIC_TIMESTAMP = 24,
    PIC_INPUT_BUFFER = 40,
    PIC_OUTPUT = 48,
    PIC_EVENT = 56,
    PIC_BUFFER_FMT = 64,
    PIC_STRUCT = 68,

    SIZE_LOCK_BITSTREAM = 1544,
    LOCK_BITS = 4,
    LOCK_OUTPUT = 8,
    LOCK_SLICE_OFFSETS = 16,
    LOCK_HW_STATUS = 28,
    LOCK_NUM_SLICES = 32,
    LOCK_SIZE = 36,
    LOCK_TIMESTAMP = 40,
    LOCK_PTR = 56,
    LOCK_PICTURE_TYPE = 64,
    LOCK_BIT_DO_NOT_WAIT = 0,

    SIZE_RECONFIGURE = 1816,
    RECONF_INIT = 8,

    DEVICE_TYPE_DIRECTX = 0,
    DEVICE_TYPE_CUDA = 1,
    RESOURCE_DIRECTX = 0,
    RESOURCE_CUDA_DEVICE_PTR = 1,
    USAGE_INPUT_IMAGE = 0,
    RC_CBR = 2,
    TUNING_ULTRA_LOW_LATENCY = 3,
    PIC_STRUCT_FRAME = 1,
    PIC_FLAG_FORCE_IDR = 2,
    PIC_FLAG_OUTPUT_SPSPPS = 4,
    PIC_TYPE_I = 2,
    PIC_TYPE_IDR = 3,
    BIT_DEPTH_8 = 8,
    BIT_DEPTH_10 = 10,
    REF_DPB = 5,

    STATUS_SUCCESS = 0,
    STATUS_LOCK_BUSY = 13,
    STATUS_ENCODER_BUSY = 18,

    CAPS_WIDTH_MAX = 16,
    CAPS_HEIGHT_MAX = 17,
    CAPS_SUPPORT_SUBFRAME_READBACK = 23,
    CAPS_SUPPORT_INTRA_REFRESH = 25,
    CAPS_SUPPORT_REF_PIC_INVALIDATION = 28,
    CAPS_SUPPORT_YUV444 = 33,
    CAPS_SUPPORT_10BIT = 39,
    CAPS_NUM_ENCODER_ENGINES = 49,

    CODEC_H264 = 1,
    CODEC_HEVC = 2,
    CODEC_AV1 = 3,

    CHROMA_NV12 = 1,
    CHROMA_P010 = 2,
    CHROMA_YUV444 = 3,
    CHROMA_YUV444P10 = 4,

    SRC_BGRA8 = 1,
    SRC_RGB10A2 = 2,
    SRC_RGBA16F = 3,
    SRC_NV12 = 4,
    SRC_P010 = 5,
};

#define INFINITE_GOP 0xffffffffu

#define BUF_NV12 0x1u
#define BUF_YUV42010 0x10000u
#define BUF_ARGB 0x1000000u
#define BUF_ABGR 0x10000000u
#define BUF_ABGR10 0x20000000u

static inline uint32_t struct_version(uint32_t v) {
    return (uint32_t)API_VERSION | (v << 16) | (0x7u << 28);
}

#define VER_FUNCTION_LIST (struct_version(2))
#define VER_OPEN_SESSION (struct_version(1))
#define VER_CAPS_PARAM (struct_version(1))
#define VER_PRESET_CONFIG (struct_version(5) | (1u << 31))
#define VER_CONFIG (struct_version(9) | (1u << 31))
#define VER_RC_PARAMS (struct_version(1))
#define VER_INITIALIZE (struct_version(7) | (1u << 31))
#define VER_REGISTER (struct_version(5))
#define VER_MAP_INPUT (struct_version(4))
#define VER_EVENT_PARAMS (struct_version(2))
#define VER_CREATE_BITSTREAM (struct_version(1))
#define VER_PIC_PARAMS (struct_version(7) | (1u << 31))
#define VER_LOCK_BITSTREAM (struct_version(2) | (1u << 31))
#define VER_RECONFIGURE (struct_version(2) | (1u << 31))

typedef struct {
    uint32_t data1;
    uint16_t data2;
    uint16_t data3;
    uint8_t data4[8];
} NvGuid;

static const NvGuid GUID_HEVC = {0x790cdc88u, 0x4522u, 0x4d7bu, {0x94, 0x25, 0xbd, 0xa9, 0x97, 0x5f, 0x76, 0x03}};
static const NvGuid GUID_AV1 = {0x0a352289u, 0x0aa7u, 0x4759u, {0x86, 0x2d, 0x5d, 0x15, 0xcd, 0x16, 0xd2, 0x54}};
static const NvGuid GUID_H264 = {0x6bc82762u, 0x4e63u, 0x4ca4u, {0xaa, 0x85, 0x1e, 0x50, 0xf3, 0x21, 0xf6, 0xbf}};
static const NvGuid GUID_H264_HIGH = {0xe7cbc309u, 0x4f7au, 0x4b89u, {0xaf, 0x2a, 0xd5, 0x37, 0xc9, 0x2b, 0xe3, 0x10}};
static const NvGuid GUID_HEVC_MAIN = {0xb514c39au, 0xb55bu, 0x40fau, {0x87, 0x8f, 0xf1, 0x25, 0x3b, 0x4d, 0xfd, 0xec}};
static const NvGuid GUID_HEVC_MAIN10 = {0xfa4d2b6cu, 0x3a5bu, 0x411au, {0x80, 0x18, 0x0a, 0x3f, 0x5e, 0x3c, 0x9b, 0xe5}};
static const NvGuid GUID_HEVC_FREXT = {0x51ec32b5u, 0x1b4cu, 0x453cu, {0x9c, 0xbd, 0xb6, 0x16, 0xbd, 0x62, 0x13, 0x41}};
static const NvGuid GUID_AV1_MAIN = {0x5f2a39f5u, 0xf14eu, 0x4f95u, {0x9a, 0x9e, 0xb7, 0x6d, 0x56, 0x8f, 0xcf, 0x97}};
static const NvGuid GUID_PRESET_P1 = {0xfc0a8d3eu, 0x45f8u, 0x4cf8u, {0x80, 0xc7, 0x29, 0x88, 0x71, 0x59, 0x0e, 0xbf}};

static inline bool guid_eq(NvGuid a, NvGuid b) {
    return memcmp(&a, &b, sizeof(NvGuid)) == 0;
}

static inline void put_u32(uint8_t *b, size_t off, uint32_t v) { memcpy(b + off, &v, 4); }
static inline void put_u64(uint8_t *b, size_t off, uint64_t v) { memcpy(b + off, &v, 8); }
static inline uint32_t get_u32(const uint8_t *b, size_t off) {
    uint32_t v = 0;
    memcpy(&v, b + off, 4);
    return v;
}
static inline uint64_t get_u64(const uint8_t *b, size_t off) {
    uint64_t v = 0;
    memcpy(&v, b + off, 8);
    return v;
}
static inline void put_guid(uint8_t *b, size_t off, NvGuid g) { memcpy(b + off, &g, sizeof(NvGuid)); }
static inline void set_bits(uint8_t *b, size_t off, uint32_t shift, uint32_t width, uint32_t v) {
    uint32_t w = get_u32(b, off);
    uint32_t mask = (((1u << width) - 1u) << shift);
    put_u32(b, off, (w & ~mask) | ((v << shift) & mask));
}

static inline void write_err(uint8_t *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf((char *)buf, cap, fmt, ap);
    va_end(ap);
    buf[cap - 1] = '\0';
}

typedef uint32_t (*fn_NvEncodeAPIGetMaxSupportedVersion)(uint32_t *);
typedef uint32_t (*fn_NvEncodeAPICreateInstance)(void *);

// NVENC function-table entry signatures.
typedef uint32_t (*nv_open_session_ex_t)(void *, void **);
typedef uint32_t (*nv_get_encode_guid_count_t)(void *, uint32_t *);
typedef uint32_t (*nv_get_encode_guids_t)(void *, NvGuid *, uint32_t, uint32_t *);
typedef uint32_t (*nv_get_encode_caps_t)(void *, NvGuid, void *, int32_t *);
typedef uint32_t (*nv_get_preset_config_ex_t)(void *, NvGuid, NvGuid, uint32_t, void *);
typedef uint32_t (*nv_initialize_encoder_t)(void *, void *);
typedef uint32_t (*nv_create_bitstream_t)(void *, void *);
typedef uint32_t (*nv_destroy_bitstream_t)(void *, void *);
typedef uint32_t (*nv_register_resource_t)(void *, void *);
typedef uint32_t (*nv_unregister_resource_t)(void *, void *);
typedef uint32_t (*nv_map_input_t)(void *, void *);
typedef uint32_t (*nv_unmap_input_t)(void *, void *);
typedef uint32_t (*nv_encode_picture_t)(void *, void *);
typedef uint32_t (*nv_lock_bitstream_t)(void *, void *);
typedef uint32_t (*nv_unlock_bitstream_t)(void *, void *);
typedef uint32_t (*nv_async_event_t)(void *, void *);
typedef uint32_t (*nv_reconfigure_t)(void *, void *);
typedef uint32_t (*nv_invalidate_refs_t)(void *, uint64_t);
typedef uint32_t (*nv_destroy_encoder_t)(void *);
typedef const char *(*nv_get_last_error_t)(void *);

#endif
