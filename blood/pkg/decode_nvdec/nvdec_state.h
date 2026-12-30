// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// What the decoding and the output half of the NVDEC shim share.
#ifndef PLANCK_NVDEC_STATE_H
#define PLANCK_NVDEC_STATE_H
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Structured return codes shared with `blood/pkg/decode_nvdec/nvdec.blood`.
enum {
    SHIM_OK = 0,
    SHIM_NO_FRAME = 1,
    SHIM_ERR = -1,
    SHIM_NOT_AVAILABLE = -2,
    SHIM_UNSUPPORTED = -3,
    SHIM_INVALID = -4,
    SHIM_POOL_EXHAUSTED = -5,
};

// FFmpeg nv-codec-headers 13.0 struct sizes and offsets (matching
// `pkg/decode/nvdec/nvdec_linux.go`).
enum {
    PARSER_PARAMS_SIZE = 136,
    PP_MAX_SURFACES = 4,
    PP_ERROR_THRESHOLD = 12,
    PP_MAX_DELAY = 16,
    PP_USER_DATA = 40,
    PP_SEQUENCE = 48,
    PP_DECODE = 56,
    PP_DISPLAY = 64,

    FMT_CODEC = 0,
    FMT_BIT_DEPTH = 13,
    FMT_MIN_SURFACES = 15,
    FMT_CODED_WIDTH = 16,
    FMT_CODED_HEIGHT = 20,
    FMT_DISPLAY_AREA = 24,
    FMT_CHROMA_FORMAT = 40,

    CREATE_INFO_SIZE = 176,
    CI_WIDTH = 0,
    CI_HEIGHT = 8,
    CI_NUM_SURFACES = 16,
    CI_CODEC = 24,
    CI_CHROMA = 28,
    CI_FLAGS = 32,
    CI_BIT_DEPTH = 40,
    CI_MAX_WIDTH = 56,
    CI_MAX_HEIGHT = 64,
    CI_DISPLAY_AREA = 80,
    CI_OUTPUT_FORMAT = 88,
    CI_TARGET_WIDTH = 96,
    CI_TARGET_HEIGHT = 104,
    CI_OUTPUT_SURFACES = 112,
    CI_LOCK = 120,

    PROC_PARAMS_SIZE = 264,
    MEMCPY2D_SIZE = 128,

    CUDA_VIDEO_CODEC_HEVC = 8,
    CUDA_VIDEO_CODEC_AV1 = 11,

    SURFACE_NV12 = 0,
    SURFACE_P016 = 1,

    CREATE_PREFER_CUVID = 4,

    PKT_TIMESTAMP = 2,
    PKT_END_OF_PICTURE = 8,

    MEM_TYPE_HOST = 1,
    MEM_TYPE_DEVICE = 2,

    CODEC_HEVC = 2,
    CODEC_AV1 = 3,

    MAX_HOSTBUF_PER_POOL = 8,
    MAX_POOLS = 8,
    MAX_SHOWN = 32,
    MAX_RGB = 8,

    // CUVIDDECODECAPS of nv-codec-headers' dynlink_cuviddec.h.
    CAPS_SIZE = 88,
    CAPS_CODEC = 0,
    CAPS_CHROMA = 4,
    CAPS_BIT_DEPTH = 8,
    CAPS_SUPPORTED = 24,
    CHROMA_420 = 1,
};

#define FOURCC_NV12 0x3231564eu
#define FOURCC_P010 0x30313050u
#define FOURCC_XRGB 0x34325258u
#define MODIFIER_LINEAR 0ULL

typedef struct {
    bool allocated;
    bool busy;
    int fd;
    uint8_t *mem;
    size_t mem_size;
    uint32_t pitch;
    uint32_t chroma_off;
    uint64_t serial;
} HostSlot;

typedef struct {
    bool active;
    uint32_t fourcc;
    uint32_t width;
    uint32_t height;
    HostSlot slots[MAX_HOSTBUF_PER_POOL];
} HostPool;

// A picture converted for a compositor that reads no YUV from memory.
typedef struct {
    int fd;
    uint8_t *mem;
    uint32_t width;
    uint32_t height;
    uint64_t serial;
} RgbSlot;

typedef struct {
    void *ctx;
    void *lock;
    void *parser;
    void *dec;

    uint32_t width;
    uint32_t height;
    uint32_t coded_w;
    uint32_t coded_h;
    bool ten_bit;
    uint32_t surfaces;
    bool created;

    HostPool pools[MAX_POOLS];
    uint32_t num_pools;
    uint32_t active_pool;
    RgbSlot rgb[MAX_RGB];

    int32_t shown[MAX_SHOWN];
    uint32_t num_shown;
    bool has_cb_err;
    char cb_err[256];

    // The driver reads these as its own structs.
    _Alignas(16) uint8_t packet[32];
    _Alignas(16) uint8_t proc[PROC_PARAMS_SIZE];
    _Alignas(16) uint8_t copy2d[MEMCPY2D_SIZE];
} NvdecSession;

extern atomic_uint_fast64_t planck_nvdec_serials;

// nvdec_linux_out.c
__attribute__((format(printf, 3, 4))) void nvdec_say(uint8_t *buf, size_t cap, const char *fmt, ...);
int nvdec_memfd(const char *name);
void nvdec_rgb_close(RgbSlot *s);
HostSlot *nvdec_slot(NvdecSession *d, uint32_t pool_idx, uint32_t slot, HostPool **out_pool);
#endif
