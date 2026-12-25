// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

#define _POSIX_C_SOURCE 200809L

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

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

    DEVICE_TYPE_CUDA = 1,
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

    CUDA_MEM_HOST = 1,
    CUDA_MEM_DEVICE = 2,
    MEMCPY2D_SIZE = 128,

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

#define FOURCC_NV12 0x3231564eu
#define FOURCC_P010 0x30313050u
#define FOURCC_XRGB8888 0x34325258u
#define FOURCC_ARGB8888 0x34325241u
#define FOURCC_XBGR8888 0x34324258u
#define FOURCC_ABGR8888 0x34324241u
#define FOURCC_ABGR2101010 0x30334241u
#define FOURCC_XBGR2101010 0x30334258u

#define MODIFIER_LINEAR 0ULL
#define MODIFIER_INVALID 0x00ffffffffffffffULL

#define BUF_NV12 0x1u
#define BUF_YUV42010 0x10000u
#define BUF_ARGB 0x1000000u
#define BUF_ABGR 0x10000000u
#define BUF_ABGR10 0x20000000u

static uint32_t struct_version(uint32_t v) {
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
static const NvGuid GUID_HEVC_MAIN = {0xb514c39au, 0xb55bu, 0x40fau, {0x87, 0x8f, 0xf1, 0x25, 0x3b, 0x4d, 0xfd, 0xec}};
static const NvGuid GUID_HEVC_MAIN10 = {0xfa4d2b6cu, 0x3a5bu, 0x411au, {0x80, 0x18, 0x0a, 0x3f, 0x5e, 0x3c, 0x9b, 0xe5}};
static const NvGuid GUID_HEVC_FREXT = {0x51ec32b5u, 0x1b4cu, 0x453cu, {0x9c, 0xbd, 0xb6, 0x16, 0xbd, 0x62, 0x13, 0x41}};
static const NvGuid GUID_AV1_MAIN = {0x5f2a39f5u, 0xf14eu, 0x4f95u, {0x9a, 0x9e, 0xb7, 0x6d, 0x56, 0x8f, 0xcf, 0x97}};
static const NvGuid GUID_PRESET_P1 = {0xfc0a8d3eu, 0x45f8u, 0x4cf8u, {0x80, 0xc7, 0x29, 0x88, 0x71, 0x59, 0x0e, 0xbf}};

static bool guid_eq(NvGuid a, NvGuid b) {
    return memcmp(&a, &b, sizeof(NvGuid)) == 0;
}

static void put_u32(uint8_t *b, size_t off, uint32_t v) { memcpy(b + off, &v, 4); }
static void put_u64(uint8_t *b, size_t off, uint64_t v) { memcpy(b + off, &v, 8); }
static uint32_t get_u32(const uint8_t *b, size_t off) {
    uint32_t v = 0;
    memcpy(&v, b + off, 4);
    return v;
}
static uint64_t get_u64(const uint8_t *b, size_t off) {
    uint64_t v = 0;
    memcpy(&v, b + off, 8);
    return v;
}
static void put_guid(uint8_t *b, size_t off, NvGuid g) { memcpy(b + off, &g, sizeof(NvGuid)); }
static void set_bits(uint8_t *b, size_t off, uint32_t shift, uint32_t width, uint32_t v) {
    uint32_t w = get_u32(b, off);
    uint32_t mask = (((1u << width) - 1u) << shift);
    put_u32(b, off, (w & ~mask) | ((v << shift) & mask));
}

static void write_err(uint8_t *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf((char *)buf, cap, fmt, ap);
    va_end(ap);
    buf[cap - 1] = '\0';
}

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

// CUDA driver & NVENC entry-point typedefs.
typedef int32_t (*fn_cuInit)(uint32_t);
typedef int32_t (*fn_cuDeviceGetCount)(int32_t *);
typedef int32_t (*fn_cuDeviceGet)(int32_t *, int32_t);
typedef int32_t (*fn_cuDeviceGetName)(char *, int32_t, int32_t);
typedef int32_t (*fn_cuDeviceGetPCIBusId)(char *, int32_t, int32_t);
typedef int32_t (*fn_cuDeviceTotalMem_v2)(size_t *, int32_t);
typedef int32_t (*fn_cuCtxCreate_v2)(void **, uint32_t, int32_t);
typedef int32_t (*fn_cuCtxDestroy_v2)(void *);
typedef int32_t (*fn_cuCtxPushCurrent_v2)(void *);
typedef int32_t (*fn_cuCtxPopCurrent_v2)(void **);
typedef int32_t (*fn_cuMemAllocPitch_v2)(uint64_t *, size_t *, size_t, size_t, uint32_t);
typedef int32_t (*fn_cuMemFree_v2)(uint64_t);
typedef int32_t (*fn_cuMemcpy2D_v2)(const void *);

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
typedef uint32_t (*nv_reconfigure_t)(void *, void *);
typedef uint32_t (*nv_invalidate_refs_t)(void *, uint64_t);
typedef uint32_t (*nv_destroy_encoder_t)(void *);
typedef const char *(*nv_get_last_error_t)(void *);

typedef struct {
    bool ok;
    int32_t status_code;
    char err_msg[256];
    uint32_t max_major;
    uint32_t max_minor;

    fn_cuInit cuInit;
    fn_cuDeviceGetCount cuDeviceGetCount;
    fn_cuDeviceGet cuDeviceGet;
    fn_cuDeviceGetName cuDeviceGetName;
    fn_cuDeviceGetPCIBusId cuDeviceGetPCIBusId;
    fn_cuDeviceTotalMem_v2 cuDeviceTotalMem;
    fn_cuCtxCreate_v2 cuCtxCreate;
    fn_cuCtxDestroy_v2 cuCtxDestroy;
    fn_cuCtxPushCurrent_v2 cuCtxPush;
    fn_cuCtxPopCurrent_v2 cuCtxPop;
    fn_cuMemAllocPitch_v2 cuMemAllocPitch;
    fn_cuMemFree_v2 cuMemFree;
    fn_cuMemcpy2D_v2 cuMemcpy2D;

    fn_NvEncodeAPIGetMaxSupportedVersion getMax;
    fn_NvEncodeAPICreateInstance createInstance;

    uint8_t table[SIZE_FUNCTION_LIST];
} NvencLib;

static pthread_once_t g_nvenc_once = PTHREAD_ONCE_INIT;
static NvencLib g_lib;

static bool load_sym(void *h, const char *name, void *dst_fn_ptr) {
    void *sym = dlsym(h, name);
    if (!sym) {
        return false;
    }
    memcpy(dst_fn_ptr, &sym, sizeof(void *));
    return true;
}

static void table_fn(size_t off, void *dst_fn_ptr) {
    uint64_t raw = get_u64(g_lib.table, off);
    uintptr_t p = (uintptr_t)raw;
    memcpy(dst_fn_ptr, &p, sizeof(void *));
}

static void nvenc_load_once(void) {
    memset(&g_lib, 0, sizeof(g_lib));
    void *cuda = dlopen("libcuda.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!cuda) {
        g_lib.status_code = SHIM_NOT_AVAILABLE;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "no NVIDIA driver (libcuda.so.1: %s)", dlerror() ? dlerror() : "not found");
        return;
    }
    void *nv = dlopen("libnvidia-encode.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!nv) {
        g_lib.status_code = SHIM_NOT_AVAILABLE;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "no NVENC library (libnvidia-encode.so.1: %s)", dlerror() ? dlerror() : "not found");
        return;
    }
    if (!load_sym(nv, "NvEncodeAPIGetMaxSupportedVersion", &g_lib.getMax) ||
        !load_sym(nv, "NvEncodeAPICreateInstance", &g_lib.createInstance) ||
        !load_sym(cuda, "cuInit", &g_lib.cuInit) ||
        !load_sym(cuda, "cuDeviceGetCount", &g_lib.cuDeviceGetCount) ||
        !load_sym(cuda, "cuDeviceGet", &g_lib.cuDeviceGet) ||
        !load_sym(cuda, "cuDeviceGetName", &g_lib.cuDeviceGetName) ||
        !load_sym(cuda, "cuDeviceGetPCIBusId", &g_lib.cuDeviceGetPCIBusId) ||
        !load_sym(cuda, "cuDeviceTotalMem_v2", &g_lib.cuDeviceTotalMem) ||
        !load_sym(cuda, "cuCtxCreate_v2", &g_lib.cuCtxCreate) ||
        !load_sym(cuda, "cuCtxDestroy_v2", &g_lib.cuCtxDestroy) ||
        !load_sym(cuda, "cuCtxPushCurrent_v2", &g_lib.cuCtxPush) ||
        !load_sym(cuda, "cuCtxPopCurrent_v2", &g_lib.cuCtxPop) ||
        !load_sym(cuda, "cuMemAllocPitch_v2", &g_lib.cuMemAllocPitch) ||
        !load_sym(cuda, "cuMemFree_v2", &g_lib.cuMemFree) ||
        !load_sym(cuda, "cuMemcpy2D_v2", &g_lib.cuMemcpy2D)) {
        g_lib.status_code = SHIM_NOT_AVAILABLE;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "missing required CUDA/NVENC symbol");
        return;
    }
    int32_t cr = g_lib.cuInit(0);
    if (cr != 0) {
        g_lib.status_code = SHIM_NOT_AVAILABLE;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "cuInit failed: CUDA error %d", cr);
        return;
    }
    uint32_t max_ver = 0;
    uint32_t st = g_lib.getMax(&max_ver);
    if (st != STATUS_SUCCESS) {
        g_lib.status_code = SHIM_NOT_AVAILABLE;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "NvEncodeAPIGetMaxSupportedVersion status %u", st);
        return;
    }
    g_lib.max_major = max_ver >> 4;
    g_lib.max_minor = max_ver & 0xfu;
    if (g_lib.max_major < API_MAJOR || (g_lib.max_major == API_MAJOR && g_lib.max_minor < API_MINOR)) {
        g_lib.status_code = SHIM_UNSUPPORTED;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "driver supports NVENC API %u.%u, need %u.%u",
                 g_lib.max_major, g_lib.max_minor, (unsigned)API_MAJOR, (unsigned)API_MINOR);
        return;
    }
    put_u32(g_lib.table, 0, VER_FUNCTION_LIST);
    st = g_lib.createInstance(g_lib.table);
    if (st != STATUS_SUCCESS) {
        g_lib.status_code = SHIM_NOT_AVAILABLE;
        snprintf(g_lib.err_msg, sizeof(g_lib.err_msg), "NvEncodeAPICreateInstance status %u", st);
        return;
    }
    g_lib.ok = true;
    g_lib.status_code = SHIM_OK;
}

static int32_t ensure_loaded(uint8_t *err_buf, size_t err_cap) {
    pthread_once(&g_nvenc_once, nvenc_load_once);
    if (!g_lib.ok) {
        write_err(err_buf, err_cap, "%s", g_lib.err_msg);
        return g_lib.status_code;
    }
    return SHIM_OK;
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

static void nv_err_str(void *enc, const char *what, uint32_t status, uint8_t *err_buf, size_t err_cap) {
    const char *detail = "";
    if (enc) {
        nv_get_last_error_t fn = NULL;
        table_fn(FN_GET_LAST_ERROR_STRING, &fn);
        if (fn) {
            const char *s = fn(enc);
            if (s) {
                detail = s;
            }
        }
    }
    write_err(err_buf, err_cap, "nvenc: %s status %u: %s", what, status, detail);
}

static int32_t open_nv_session(void *cuda_ctx, void **out_enc, uint8_t *err_buf, size_t err_cap) {
    uint8_t p[SIZE_OPEN_SESSION];
    memset(p, 0, sizeof(p));
    put_u32(p, 0, VER_OPEN_SESSION);
    put_u32(p, OS_DEVICE_TYPE, DEVICE_TYPE_CUDA);
    put_u64(p, OS_DEVICE, (uint64_t)(uintptr_t)cuda_ctx);
    put_u32(p, OS_API_VERSION, API_VERSION);
    nv_open_session_ex_t fn = NULL;
    table_fn(FN_OPEN_ENCODE_SESSION_EX, &fn);
    if (!fn) {
        write_err(err_buf, err_cap, "nvenc: missing OpenEncodeSessionEx");
        return SHIM_ERR;
    }
    uint32_t st = fn(p, out_enc);
    if (st != STATUS_SUCCESS) {
        write_err(err_buf, err_cap, "nvenc: OpenEncodeSessionEx status %u", st);
        return SHIM_ERR;
    }
    return SHIM_OK;
}

// Query caps vector (12 u32s):
// [0] codec_mask: bit0=H264, bit1=HEVC, bit2=AV1
// [1] h264_chroma_mask: bit0=NV12, bit1=P010, bit2=YUV444, bit3=YUV444P10
// [2] hevc_chroma_mask
// [3] av1_chroma_mask
// [4] max_width
// [5] max_height
// [6] intra_refresh (0/1)
// [7] sub_frame (0/1)
// [8] ref_invalidation (0/1)
// [9] engines
static void fill_caps_array(void *enc, NvGuid active_codec, bool has_active, uint32_t *out_caps, size_t out_len) {
    if (!out_caps || out_len < 10) {
        return;
    }
    memset(out_caps, 0, sizeof(uint32_t) * 10);
    nv_get_encode_guid_count_t fn_count = NULL;
    nv_get_encode_guids_t fn_guids = NULL;
    table_fn(FN_GET_ENCODE_GUID_COUNT, &fn_count);
    table_fn(FN_GET_ENCODE_GUIDS, &fn_guids);
    uint32_t count = 0;
    if (!fn_count || !fn_guids || fn_count(enc, &count) != STATUS_SUCCESS || count == 0) {
        return;
    }
    if (count > 32) {
        count = 32;
    }
    NvGuid guids[32];
    if (fn_guids(enc, guids, count, &count) != STATUS_SUCCESS) {
        return;
    }
    for (uint32_t i = 0; i < count; i++) {
        NvGuid g = guids[i];
        int slot = -1;
        bool is_h264 = false;
        if (guid_eq(g, GUID_H264)) {
            slot = 1;
            is_h264 = true;
            out_caps[0] |= 1u << 0;
        } else if (guid_eq(g, GUID_HEVC)) {
            slot = 2;
            out_caps[0] |= 1u << 1;
        } else if (guid_eq(g, GUID_AV1)) {
            slot = 3;
            out_caps[0] |= 1u << 2;
        } else {
            continue;
        }
        uint32_t cmask = 1u << 0; // NV12
        bool ten = nv_cap_value(enc, g, CAPS_SUPPORT_10BIT) != 0;
        bool full = nv_cap_value(enc, g, CAPS_SUPPORT_YUV444) != 0;
        if (ten) {
            cmask |= 1u << 1;
        }
        if (full) {
            cmask |= 1u << 2;
        }
        if (ten && full && !is_h264) {
            cmask |= 1u << 3;
        }
        out_caps[slot] = cmask;
        if (guid_eq(g, GUID_HEVC)) {
            out_caps[4] = (uint32_t)nv_cap_value(enc, g, CAPS_WIDTH_MAX);
            out_caps[5] = (uint32_t)nv_cap_value(enc, g, CAPS_HEIGHT_MAX);
            out_caps[6] = nv_cap_value(enc, g, CAPS_SUPPORT_INTRA_REFRESH) != 0 ? 1u : 0u;
            out_caps[7] = nv_cap_value(enc, g, CAPS_SUPPORT_SUBFRAME_READBACK) != 0 ? 1u : 0u;
            out_caps[9] = (uint32_t)nv_cap_value(enc, g, CAPS_NUM_ENCODER_ENGINES);
        }
    }
    NvGuid ref_codec = has_active ? active_codec : GUID_HEVC;
    out_caps[8] = nv_cap_value(enc, ref_codec, CAPS_SUPPORT_REF_PIC_INVALIDATION) != 0 ? 1u : 0u;
}

int32_t planck_nvenc_available(
    uint32_t *out_major,
    uint32_t *out_minor,
    uint32_t *out_dev_count,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (out_major) *out_major = 0;
    if (out_minor) *out_minor = 0;
    if (out_dev_count) *out_dev_count = 0;
    int32_t rc = ensure_loaded(err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    int32_t count = 0;
    int32_t cr = g_lib.cuDeviceGetCount(&count);
    if (cr != 0 || count <= 0) {
        write_err(err_buf, err_cap, "nvenc: no CUDA device (rc=%d count=%d)", cr, count);
        return SHIM_NOT_AVAILABLE;
    }
    if (out_major) *out_major = g_lib.max_major;
    if (out_minor) *out_minor = g_lib.max_minor;
    if (out_dev_count) *out_dev_count = (uint32_t)count;
    return SHIM_OK;
}

int32_t planck_nvenc_device_info(
    int32_t ordinal,
    uint8_t *name_buf,
    size_t name_cap,
    size_t *name_len,
    uint8_t *bus_buf,
    size_t bus_cap,
    size_t *bus_len,
    uint64_t *vram_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (name_len) *name_len = 0;
    if (bus_len) *bus_len = 0;
    if (vram_out) *vram_out = 0;
    int32_t rc = ensure_loaded(err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    int32_t dev = 0;
    int32_t cr = g_lib.cuDeviceGet(&dev, ordinal);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvenc: cuDeviceGet(%d): CUDA error %d", ordinal, cr);
        return SHIM_ERR;
    }
    char cname[256];
    memset(cname, 0, sizeof(cname));
    g_lib.cuDeviceGetName(cname, (int32_t)sizeof(cname), dev);
    char cbus[64];
    memset(cbus, 0, sizeof(cbus));
    g_lib.cuDeviceGetPCIBusId(cbus, (int32_t)sizeof(cbus), dev);
    size_t total_mem = 0;
    g_lib.cuDeviceTotalMem(&total_mem, dev);

    size_t nlen = strlen(cname);
    if (nlen > name_cap) nlen = name_cap;
    if (name_buf && nlen > 0) memcpy(name_buf, cname, nlen);
    if (name_len) *name_len = nlen;

    size_t blen = strlen(cbus);
    if (blen > bus_cap) blen = bus_cap;
    if (bus_buf && blen > 0) memcpy(bus_buf, cbus, blen);
    if (bus_len) *bus_len = blen;

    if (vram_out) *vram_out = (uint64_t)total_mem;
    return SHIM_OK;
}

int32_t planck_nvenc_probe(
    int32_t ordinal,
    uint32_t *out_caps_u32,
    size_t out_caps_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    int32_t rc = ensure_loaded(err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    int32_t dev = 0;
    int32_t cr = g_lib.cuDeviceGet(&dev, ordinal);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvenc: cuDeviceGet(%d): CUDA error %d", ordinal, cr);
        return SHIM_NOT_AVAILABLE;
    }
    void *ctx = NULL;
    cr = g_lib.cuCtxCreate(&ctx, 0, dev);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvenc: cuCtxCreate: CUDA error %d", cr);
        return SHIM_ERR;
    }
    void *popped = NULL;
    g_lib.cuCtxPop(&popped);

    void *enc = NULL;
    rc = open_nv_session(ctx, &enc, err_buf, err_cap);
    if (rc != SHIM_OK) {
        g_lib.cuCtxDestroy(ctx);
        return rc;
    }
    fill_caps_array(enc, GUID_HEVC, false, out_caps_u32, out_caps_len);
    nv_destroy_encoder_t fn_destroy = NULL;
    table_fn(FN_DESTROY_ENCODER, &fn_destroy);
    if (fn_destroy) fn_destroy(enc);
    g_lib.cuCtxDestroy(ctx);
    return SHIM_OK;
}

#define DMABUF_CACHE_CAP 16

typedef struct {
    bool used;
    uint64_t serial;
    int32_t fd;
    uint8_t *mem;
    size_t size;
} DmaMapEntry;

typedef struct {
    void *cuda_ctx;
    void *enc;
    NvGuid codec_guid;
    uint32_t codec_id;
    uint32_t chroma_id;
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t bitrate_kbps;
    uint32_t slices;
    bool sub_frame;
    bool ref_invalidation;
    uint32_t preset_passes;

    uint8_t initp[SIZE_INITIALIZE];
    uint8_t config[SIZE_CONFIG];
    uint8_t pic[SIZE_PIC_PARAMS];
    uint8_t lockp[SIZE_LOCK_BITSTREAM];
    uint8_t mapp[SIZE_MAP_INPUT];
    uint8_t copy2d[MEMCPY2D_SIZE];

    void *output_bs;
    uint64_t dev_ptr;
    size_t dev_pitch;
    uint32_t dev_rows;
    uint32_t reg_format;
    void *reg_ptr;
    uint32_t frame_idx;

    uint32_t *slice_offsets;
    uint32_t slice_cap;
    uint32_t last_num_slices;
    uint8_t *coded_buf;
    size_t coded_cap;
    size_t coded_len;
    uint64_t first_slice_ns;

    DmaMapEntry maps[DMABUF_CACHE_CAP];
} NvencSession;

static bool single_pass_rate(uint32_t w, uint32_t h, uint32_t fps, uint32_t kbps) {
    double px = (double)w * (double)h * (double)fps;
    return px > 0.0 && ((double)kbps * 1000.0 / px) >= 0.1;
}

static void apply_passes(NvencSession *s, uint32_t kbps) {
    uint32_t passes = single_pass_rate(s->width, s->height, s->fps, kbps) ? MULTI_PASS_DISABLED : s->preset_passes;
    put_u32(s->config + CFG_RC, RC_MULTI_PASS, passes);
}

static void destroy_session(NvencSession *s) {
    if (!s) {
        return;
    }
    for (int i = 0; i < DMABUF_CACHE_CAP; i++) {
        if (s->maps[i].used && s->maps[i].mem) {
            munmap(s->maps[i].mem, s->maps[i].size);
            s->maps[i].used = false;
        }
    }
    if (s->enc) {
        if (s->reg_ptr) {
            nv_unregister_resource_t fn_unreg = NULL;
            table_fn(FN_UNREGISTER_RESOURCE, &fn_unreg);
            if (fn_unreg) fn_unreg(s->enc, s->reg_ptr);
            s->reg_ptr = NULL;
        }
        if (s->output_bs) {
            nv_destroy_bitstream_t fn_dbs = NULL;
            table_fn(FN_DESTROY_BITSTREAM_BUFFER, &fn_dbs);
            if (fn_dbs) fn_dbs(s->enc, s->output_bs);
            s->output_bs = NULL;
        }
        nv_destroy_encoder_t fn_destroy = NULL;
        table_fn(FN_DESTROY_ENCODER, &fn_destroy);
        if (fn_destroy) fn_destroy(s->enc);
        s->enc = NULL;
    }
    if (s->cuda_ctx) {
        if (s->dev_ptr) {
            void *popped = NULL;
            g_lib.cuCtxPush(s->cuda_ctx);
            g_lib.cuMemFree(s->dev_ptr);
            g_lib.cuCtxPop(&popped);
            s->dev_ptr = 0;
        }
        g_lib.cuCtxDestroy(s->cuda_ctx);
        s->cuda_ctx = NULL;
    }
    free(s->slice_offsets);
    free(s->coded_buf);
    free(s);
}

// cfg_u32 layout (11 elements):
// [0] codec (1=H264, 2=HEVC, 3=AV1)
// [1] chroma (1=NV12, 2=P010, 3=YUV444, 4=YUV444P10)
// [2] source (1=BGRA8, 2=RGB10A2, 3=RGBA16F, 4=NV12, 5=P010)
// [3] width
// [4] height
// [5] fps
// [6] bitrate_kbps
// [7] intra_refresh_period
// [8] slices
// [9] flags: bit0=sub_frame, bit1=hdr10
// [10] split_mode (0=driver_auto, 2=two_forced, 15=disabled)
uint64_t planck_nvenc_open(
    int32_t ordinal,
    const uint32_t *cfg_u32,
    size_t cfg_len,
    uint32_t *out_caps_u32,
    size_t out_caps_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (!cfg_u32 || cfg_len < 11) {
        write_err(err_buf, err_cap, "nvenc: invalid config array");
        return 0;
    }
    int32_t rc = ensure_loaded(err_buf, err_cap);
    if (rc != SHIM_OK) {
        return 0;
    }

    uint32_t codec_id = cfg_u32[0];
    uint32_t chroma_id = cfg_u32[1];
    uint32_t source_id = cfg_u32[2];
    uint32_t width = cfg_u32[3];
    uint32_t height = cfg_u32[4];
    uint32_t fps = cfg_u32[5];
    uint32_t kbps = cfg_u32[6];
    uint32_t intra_period = cfg_u32[7];
    uint32_t slices = cfg_u32[8];
    uint32_t flags = cfg_u32[9];
    uint32_t split_mode = cfg_u32[10];
    bool sub_frame = (flags & 1u) != 0;
    bool hdr10 = (flags & 2u) != 0;

    NvGuid codec_guid;
    if (codec_id == CODEC_HEVC) {
        codec_guid = GUID_HEVC;
    } else if (codec_id == CODEC_AV1) {
        codec_guid = GUID_AV1;
    } else if (codec_id == CODEC_H264) {
        codec_guid = GUID_H264;
    } else {
        write_err(err_buf, err_cap, "nvenc: unsupported codec %u", codec_id);
        return 0;
    }

    int32_t dev = 0;
    int32_t cr = g_lib.cuDeviceGet(&dev, ordinal);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvenc: cuDeviceGet(%d): CUDA error %d", ordinal, cr);
        return 0;
    }
    void *ctx = NULL;
    cr = g_lib.cuCtxCreate(&ctx, 0, dev);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvenc: cuCtxCreate: CUDA error %d", cr);
        return 0;
    }
    void *popped = NULL;
    g_lib.cuCtxPop(&popped);

    NvencSession *s = (NvencSession *)calloc(1, sizeof(NvencSession));
    if (!s) {
        g_lib.cuCtxDestroy(ctx);
        write_err(err_buf, err_cap, "nvenc: out of memory");
        return 0;
    }
    s->cuda_ctx = ctx;
    s->codec_guid = codec_guid;
    s->codec_id = codec_id;
    s->chroma_id = chroma_id;
    s->width = width;
    s->height = height;
    s->fps = fps;
    s->bitrate_kbps = kbps;
    s->slices = slices > 1 ? slices : 1;
    s->sub_frame = sub_frame;

    if (open_nv_session(ctx, &s->enc, err_buf, err_cap) != SHIM_OK) {
        destroy_session(s);
        return 0;
    }

    uint32_t caps[10];
    fill_caps_array(s->enc, codec_guid, true, caps, 10);
    if (out_caps_u32 && out_caps_len >= 10) {
        memcpy(out_caps_u32, caps, sizeof(caps));
    }
    s->ref_invalidation = caps[8] != 0;

    uint32_t chroma_bit = 1u << (chroma_id - 1u);
    uint32_t codec_chroma_mask = (codec_id == CODEC_H264) ? caps[1] : (codec_id == CODEC_HEVC ? caps[2] : caps[3]);
    if ((codec_chroma_mask & chroma_bit) == 0) {
        write_err(err_buf, err_cap, "nvenc: unsupported codec/chroma combination");
        destroy_session(s);
        return 0;
    }
    if (sub_frame && caps[7] == 0) {
        write_err(err_buf, err_cap, "nvenc: sub-frame readback unsupported");
        destroy_session(s);
        return 0;
    }

    uint8_t preset[SIZE_PRESET_CONFIG];
    memset(preset, 0, sizeof(preset));
    put_u32(preset, 0, VER_PRESET_CONFIG);
    put_u32(preset, PC_PRESET_CFG, VER_CONFIG);
    nv_get_preset_config_ex_t fn_preset = NULL;
    table_fn(FN_GET_ENCODE_PRESET_CONFIG_EX, &fn_preset);
    uint32_t st = fn_preset(s->enc, codec_guid, GUID_PRESET_P1, TUNING_ULTRA_LOW_LATENCY, preset);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "GetEncodePresetConfigEx", st, err_buf, err_cap);
        destroy_session(s);
        return 0;
    }

    memcpy(s->config, preset + PC_PRESET_CFG, SIZE_CONFIG);
    put_u32(s->config, 0, VER_CONFIG);
    put_u32(s->config, CFG_GOP_LENGTH, INFINITE_GOP);
    put_u32(s->config, CFG_FRAME_INTERVAL_P, 1);

    uint32_t bitrate = kbps * 1000u;
    uint8_t *rc_ptr = s->config + CFG_RC;
    put_u32(rc_ptr, RC_VERSION, VER_RC_PARAMS);
    put_u32(rc_ptr, RC_MODE, RC_CBR);
    put_u32(rc_ptr, RC_AVG_BITRATE, bitrate);
    put_u32(rc_ptr, RC_MAX_BITRATE, bitrate);
    put_u32(rc_ptr, RC_VBV_SIZE, bitrate / fps);
    put_u32(rc_ptr, RC_VBV_INIT, bitrate / fps);
    s->preset_passes = get_u32(rc_ptr, RC_MULTI_PASS);
    apply_passes(s, kbps);

    bool ten_bit = (chroma_id == CHROMA_P010 || chroma_id == CHROMA_YUV444P10);
    bool full_chroma = (chroma_id == CHROMA_YUV444 || chroma_id == CHROMA_YUV444P10);
    uint32_t in_depth = (source_id == SRC_P010 || source_id == SRC_RGB10A2) ? BIT_DEPTH_10 : BIT_DEPTH_8;
    uint32_t out_depth = ten_bit ? BIT_DEPTH_10 : BIT_DEPTH_8;
    uint32_t chroma_idc = full_chroma ? 3u : 1u;

    uint8_t *cc = s->config + CFG_CODEC;
    if (codec_id == CODEC_HEVC) {
        NvGuid prof = full_chroma ? GUID_HEVC_FREXT : (ten_bit ? GUID_HEVC_MAIN10 : GUID_HEVC_MAIN);
        put_guid(s->config, CFG_PROFILE_GUID, prof);
        set_bits(cc, HEVC_BITS, HEVC_BIT_REPEAT_SPSPPS, 1, 1);
        set_bits(cc, HEVC_BITS, HEVC_BIT_CHROMA_FORMAT, 2, chroma_idc);
        put_u32(cc, HEVC_IDR_PERIOD, INFINITE_GOP);
        put_u32(cc, HEVC_INPUT_BIT_DEPTH, in_depth);
        put_u32(cc, HEVC_OUTPUT_BIT_DEPTH, out_depth);
        if (intra_period > 0) {
            set_bits(cc, HEVC_BITS, HEVC_BIT_INTRA_REFRESH, 1, 1);
            put_u32(cc, HEVC_INTRA_REFRESH_PERIOD, intra_period);
            put_u32(cc, HEVC_INTRA_REFRESH_CNT, intra_period / 2u > 0u ? intra_period / 2u : 1u);
        }
        if (slices > 1) {
            put_u32(cc, HEVC_SLICE_MODE, 3);
            put_u32(cc, HEVC_SLICE_MODE_DATA, slices);
        }
        if (s->ref_invalidation) {
            put_u32(cc, HEVC_MAX_REF_DPB, REF_DPB);
        }
        if (hdr10) {
            uint8_t *vui = cc + HEVC_VUI;
            put_u32(vui, VUI_SIGNAL_TYPE_PRESENT, 1);
            put_u32(vui, VUI_VIDEO_FORMAT, VUI_VIDEO_FORMAT_UNSPEC);
            put_u32(vui, VUI_COLOUR_DESC_PRESENT, 1);
            put_u32(vui, VUI_COLOUR_PRIMARIES, 9);
            put_u32(vui, VUI_TRANSFER, 16);
            put_u32(vui, VUI_COLOUR_MATRIX, 9);
        }
    } else if (codec_id == CODEC_AV1) {
        if (full_chroma) {
            write_err(err_buf, err_cap, "nvenc: AV1 4:4:4 needs high profile (unsupported)");
            destroy_session(s);
            return 0;
        }
        put_guid(s->config, CFG_PROFILE_GUID, GUID_AV1_MAIN);
        set_bits(cc, AV1_BITS, AV1_BIT_REPEAT_SEQ_HDR, 1, 1);
        set_bits(cc, AV1_BITS, AV1_BIT_CHROMA_FORMAT, 2, chroma_idc);
        put_u32(cc, AV1_IDR_PERIOD, INFINITE_GOP);
        put_u32(cc, AV1_INPUT_BIT_DEPTH, in_depth);
        put_u32(cc, AV1_OUTPUT_BIT_DEPTH, out_depth);
        if (intra_period > 0) {
            set_bits(cc, AV1_BITS, AV1_BIT_INTRA_REFRESH, 1, 1);
            put_u32(cc, AV1_INTRA_REFRESH_PERIOD, intra_period);
            put_u32(cc, AV1_INTRA_REFRESH_CNT, intra_period / 2u > 0u ? intra_period / 2u : 1u);
        }
        if (slices > 1) {
            put_u32(cc, AV1_NUM_TILE_ROWS, slices);
            put_u32(cc, AV1_NUM_TILE_COLUMNS, 1);
        }
        if (s->ref_invalidation) {
            put_u32(cc, AV1_MAX_REF_DPB, REF_DPB);
        }
        if (hdr10) {
            put_u32(cc, AV1_COLOR_PRIMARIES, 9);
            put_u32(cc, AV1_TRANSFER, 16);
            put_u32(cc, AV1_MATRIX, 9);
            put_u32(cc, AV1_COLOR_RANGE, 0);
        }
    } else {
        write_err(err_buf, err_cap, "nvenc: unsupported codec %u for session init", codec_id);
        destroy_session(s);
        return 0;
    }

    put_u32(s->initp, 0, VER_INITIALIZE);
    put_guid(s->initp, INIT_ENCODE_GUID, codec_guid);
    put_guid(s->initp, INIT_PRESET_GUID, GUID_PRESET_P1);
    put_u32(s->initp, INIT_WIDTH, width);
    put_u32(s->initp, INIT_HEIGHT, height);
    put_u32(s->initp, INIT_DAR_WIDTH, width);
    put_u32(s->initp, INIT_DAR_HEIGHT, height);
    put_u32(s->initp, INIT_FRAME_RATE_NUM, fps);
    put_u32(s->initp, INIT_FRAME_RATE_DEN, 1);
    put_u32(s->initp, INIT_PTD, 1);
    put_u32(s->initp, INIT_MAX_WIDTH, width);
    put_u32(s->initp, INIT_MAX_HEIGHT, height);
    put_u32(s->initp, INIT_TUNING_INFO, TUNING_ULTRA_LOW_LATENCY);
    put_u64(s->initp, INIT_ENCODE_CONFIG, (uint64_t)(uintptr_t)s->config);
    set_bits(s->initp, INIT_BITS, INIT_BIT_SPLIT_ENCODE, 4, split_mode);
    if (sub_frame) {
        set_bits(s->initp, INIT_BITS, INIT_BIT_REPORT_SLICE_OFFSETS, 1, 1);
        set_bits(s->initp, INIT_BITS, INIT_BIT_SUB_FRAME_WRITE, 1, 1);
    }

    nv_initialize_encoder_t fn_init = NULL;
    table_fn(FN_INITIALIZE_ENCODER, &fn_init);
    st = fn_init(s->enc, s->initp);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "InitializeEncoder", st, err_buf, err_cap);
        destroy_session(s);
        return 0;
    }

    uint8_t cb[SIZE_CREATE_BITSTREAM];
    memset(cb, 0, sizeof(cb));
    put_u32(cb, 0, VER_CREATE_BITSTREAM);
    nv_create_bitstream_t fn_cbs = NULL;
    table_fn(FN_CREATE_BITSTREAM_BUFFER, &fn_cbs);
    st = fn_cbs(s->enc, cb);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "CreateBitstreamBuffer", st, err_buf, err_cap);
        destroy_session(s);
        return 0;
    }
    s->output_bs = (void *)(uintptr_t)get_u64(cb, CB_BITSTREAM);
    s->slice_cap = s->slices;
    s->slice_offsets = (uint32_t *)calloc(s->slice_cap, sizeof(uint32_t));
    if (!s->slice_offsets) {
        destroy_session(s);
        write_err(err_buf, err_cap, "nvenc: out of memory");
        return 0;
    }
    return (uint64_t)(uintptr_t)s;
}

static int32_t linux_format(uint32_t fourcc, uint32_t *out_nv_fmt, uint32_t *out_bpp, uint32_t *out_planes, uint32_t h, uint32_t *out_rows) {
    switch (fourcc) {
        case FOURCC_XRGB8888:
        case FOURCC_ARGB8888:
            *out_nv_fmt = BUF_ARGB; *out_bpp = 4; *out_planes = 1; *out_rows = h; return SHIM_OK;
        case FOURCC_XBGR8888:
        case FOURCC_ABGR8888:
            *out_nv_fmt = BUF_ABGR; *out_bpp = 4; *out_planes = 1; *out_rows = h; return SHIM_OK;
        case FOURCC_ABGR2101010:
        case FOURCC_XBGR2101010:
            *out_nv_fmt = BUF_ABGR10; *out_bpp = 4; *out_planes = 1; *out_rows = h; return SHIM_OK;
        case FOURCC_NV12:
            *out_nv_fmt = BUF_NV12; *out_bpp = 1; *out_planes = 2; *out_rows = h + h / 2u; return SHIM_OK;
        case FOURCC_P010:
            *out_nv_fmt = BUF_YUV42010; *out_bpp = 2; *out_planes = 2; *out_rows = h + h / 2u; return SHIM_OK;
        default:
            return SHIM_UNSUPPORTED;
    }
}

static int32_t ensure_device_buf(
    NvencSession *s,
    uint32_t nv_fmt,
    uint32_t row_bytes,
    uint32_t total_rows,
    uint32_t w,
    uint32_t h,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (s->reg_ptr && s->reg_format == nv_fmt && s->dev_rows == total_rows) {
        return SHIM_OK;
    }
    if (s->reg_ptr) {
        nv_unregister_resource_t fn_unreg = NULL;
        table_fn(FN_UNREGISTER_RESOURCE, &fn_unreg);
        if (fn_unreg) fn_unreg(s->enc, s->reg_ptr);
        s->reg_ptr = NULL;
    }
    void *popped = NULL;
    g_lib.cuCtxPush(s->cuda_ctx);
    if (s->dev_ptr) {
        g_lib.cuMemFree(s->dev_ptr);
        s->dev_ptr = 0;
    }
    int32_t cr = g_lib.cuMemAllocPitch(&s->dev_ptr, &s->dev_pitch, row_bytes, total_rows, 16);
    g_lib.cuCtxPop(&popped);
    if (cr != 0) {
        write_err(err_buf, err_cap, "nvenc: cuMemAllocPitch: CUDA error %d", cr);
        return SHIM_ERR;
    }
    s->dev_rows = total_rows;

    uint8_t reg[SIZE_REGISTER];
    memset(reg, 0, sizeof(reg));
    put_u32(reg, 0, VER_REGISTER);
    put_u32(reg, REG_RESOURCE_TYPE, RESOURCE_CUDA_DEVICE_PTR);
    put_u32(reg, REG_WIDTH, w);
    put_u32(reg, REG_HEIGHT, h);
    put_u32(reg, REG_PITCH, (uint32_t)s->dev_pitch);
    put_u64(reg, REG_RESOURCE, s->dev_ptr);
    put_u32(reg, REG_BUFFER_FORMAT, nv_fmt);
    put_u32(reg, REG_BUFFER_USAGE, USAGE_INPUT_IMAGE);

    nv_register_resource_t fn_reg = NULL;
    table_fn(FN_REGISTER_RESOURCE, &fn_reg);
    uint32_t st = fn_reg(s->enc, reg);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "RegisterResource", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    s->reg_ptr = (void *)(uintptr_t)get_u64(reg, REG_REGISTERED);
    s->reg_format = nv_fmt;
    return SHIM_OK;
}

static int32_t upload_and_encode(
    NvencSession *s,
    uint32_t drm_fourcc,
    const uint8_t *plane0,
    uint32_t pitch0,
    const uint8_t *plane1,
    uint32_t pitch1,
    uint32_t w,
    uint32_t h,
    uint32_t force_key,
    uint64_t *out_meta,
    size_t meta_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    uint32_t nv_fmt = 0, bpp = 0, nplanes = 0, total_rows = 0;
    if (linux_format(drm_fourcc, &nv_fmt, &bpp, &nplanes, h, &total_rows) != SHIM_OK) {
        write_err(err_buf, err_cap, "nvenc: unsupported DRM format 0x%x", drm_fourcc);
        return SHIM_UNSUPPORTED;
    }
    uint32_t row_bytes = w * bpp;
    int32_t rc = ensure_device_buf(s, nv_fmt, row_bytes, total_rows, w, h, err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }

    const uint8_t *planes[2] = {plane0, plane1};
    uint32_t pitches[2] = {pitch0, pitch1};
    uint32_t heights[2] = {h, h / 2u};
    void *popped = NULL;
    g_lib.cuCtxPush(s->cuda_ctx);
    uint32_t dst_row = 0;
    for (uint32_t i = 0; i < nplanes; i++) {
        if (!planes[i]) {
            g_lib.cuCtxPop(&popped);
            write_err(err_buf, err_cap, "nvenc: missing plane %u", i);
            return SHIM_INVALID_CONFIG;
        }
        memset(s->copy2d, 0, sizeof(s->copy2d));
        put_u32(s->copy2d, 16, CUDA_MEM_HOST);
        put_u64(s->copy2d, 24, (uint64_t)(uintptr_t)planes[i]);
        put_u64(s->copy2d, 48, (uint64_t)pitches[i]);
        put_u64(s->copy2d, 64, (uint64_t)dst_row);
        put_u32(s->copy2d, 72, CUDA_MEM_DEVICE);
        put_u64(s->copy2d, 88, s->dev_ptr);
        put_u64(s->copy2d, 104, (uint64_t)s->dev_pitch);
        put_u64(s->copy2d, 112, (uint64_t)row_bytes);
        put_u64(s->copy2d, 120, (uint64_t)heights[i]);
        int32_t cr = g_lib.cuMemcpy2D(s->copy2d);
        if (cr != 0) {
            g_lib.cuCtxPop(&popped);
            write_err(err_buf, err_cap, "nvenc: cuMemcpy2D: CUDA error %d", cr);
            return SHIM_ERR;
        }
        dst_row += heights[i];
    }
    g_lib.cuCtxPop(&popped);

    memset(s->mapp, 0, sizeof(s->mapp));
    put_u32(s->mapp, 0, VER_MAP_INPUT);
    put_u64(s->mapp, MAP_REGISTERED, (uint64_t)(uintptr_t)s->reg_ptr);
    nv_map_input_t fn_map = NULL;
    nv_unmap_input_t fn_unmap = NULL;
    nv_encode_picture_t fn_enc = NULL;
    nv_lock_bitstream_t fn_lock = NULL;
    nv_unlock_bitstream_t fn_unlock = NULL;
    table_fn(FN_MAP_INPUT_RESOURCE, &fn_map);
    table_fn(FN_UNMAP_INPUT_RESOURCE, &fn_unmap);
    table_fn(FN_ENCODE_PICTURE, &fn_enc);
    table_fn(FN_LOCK_BITSTREAM, &fn_lock);
    table_fn(FN_UNLOCK_BITSTREAM, &fn_unlock);

    uint32_t st = fn_map(s->enc, s->mapp);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "MapInputResource", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    void *mapped = (void *)(uintptr_t)get_u64(s->mapp, MAP_MAPPED);
    uint32_t mapped_fmt = get_u32(s->mapp, MAP_MAPPED_FORMAT);

    memset(s->pic, 0, sizeof(s->pic));
    put_u32(s->pic, 0, VER_PIC_PARAMS);
    put_u32(s->pic, PIC_INPUT_WIDTH, w);
    put_u32(s->pic, PIC_INPUT_HEIGHT, h);
    put_u32(s->pic, PIC_INPUT_PITCH, (uint32_t)s->dev_pitch);
    if (force_key) {
        put_u32(s->pic, PIC_FLAGS, PIC_FLAG_FORCE_IDR | PIC_FLAG_OUTPUT_SPSPPS);
    }
    put_u32(s->pic, PIC_FRAME_IDX, s->frame_idx);
    put_u64(s->pic, PIC_TIMESTAMP, (uint64_t)s->frame_idx);
    put_u64(s->pic, PIC_INPUT_BUFFER, (uint64_t)(uintptr_t)mapped);
    put_u64(s->pic, PIC_OUTPUT, (uint64_t)(uintptr_t)s->output_bs);
    put_u32(s->pic, PIC_BUFFER_FMT, mapped_fmt);
    put_u32(s->pic, PIC_STRUCT, PIC_STRUCT_FRAME);
    s->frame_idx++;

    uint64_t submitted = now_ns();
    st = fn_enc(s->enc, s->pic);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "EncodePicture", st, err_buf, err_cap);
        fn_unmap(s->enc, mapped);
        return SHIM_ERR;
    }

    memset(s->lockp, 0, sizeof(s->lockp));
    put_u32(s->lockp, 0, VER_LOCK_BITSTREAM);
    put_u64(s->lockp, LOCK_OUTPUT, (uint64_t)(uintptr_t)s->output_bs);
    put_u64(s->lockp, LOCK_SLICE_OFFSETS, (uint64_t)(uintptr_t)s->slice_offsets);
    s->first_slice_ns = 0;

    if (s->sub_frame) {
        set_bits(s->lockp, LOCK_BITS, LOCK_BIT_DO_NOT_WAIT, 1, 1);
        for (;;) {
            uint64_t polled = now_ns();
            st = fn_lock(s->enc, s->lockp);
            if (st == STATUS_LOCK_BUSY || st == STATUS_ENCODER_BUSY) {
                while (now_ns() - polled < 25000ULL) {
                    sched_yield();
                }
                continue;
            }
            if (st != STATUS_SUCCESS) {
                nv_err_str(s->enc, "LockBitstream", st, err_buf, err_cap);
                fn_unmap(s->enc, mapped);
                return SHIM_ERR;
            }
            uint32_t nslices = get_u32(s->lockp, LOCK_NUM_SLICES);
            if (nslices > 0 && s->first_slice_ns == 0) {
                s->first_slice_ns = now_ns() - submitted;
            }
            uint32_t hw_status = get_u32(s->lockp, LOCK_HW_STATUS);
            if (hw_status == 2u || nslices >= s->slices) {
                break;
            }
            fn_unlock(s->enc, s->output_bs);
            while (now_ns() - polled < 25000ULL) {
                sched_yield();
            }
        }
    } else {
        st = fn_lock(s->enc, s->lockp);
        if (st != STATUS_SUCCESS) {
            nv_err_str(s->enc, "LockBitstream", st, err_buf, err_cap);
            fn_unmap(s->enc, mapped);
            return SHIM_ERR;
        }
    }

    uint32_t size = get_u32(s->lockp, LOCK_SIZE);
    const uint8_t *bs_ptr = (const uint8_t *)(uintptr_t)get_u64(s->lockp, LOCK_PTR);
    uint32_t pic_type = get_u32(s->lockp, LOCK_PICTURE_TYPE);
    uint64_t pts = get_u64(s->lockp, LOCK_TIMESTAMP);
    uint32_t num_slices = get_u32(s->lockp, LOCK_NUM_SLICES);
    if (num_slices > s->slice_cap) {
        num_slices = s->slice_cap;
    }

    if (size > s->coded_cap) {
        uint8_t *nbuf = (uint8_t *)realloc(s->coded_buf, size);
        if (!nbuf) {
            fn_unlock(s->enc, s->output_bs);
            fn_unmap(s->enc, mapped);
            write_err(err_buf, err_cap, "nvenc: out of memory resizing coded buffer");
            return SHIM_ERR;
        }
        s->coded_buf = nbuf;
        s->coded_cap = size;
    }
    if (size > 0 && bs_ptr) {
        memcpy(s->coded_buf, bs_ptr, size);
    }
    s->coded_len = size;
    s->last_num_slices = num_slices;

    fn_unlock(s->enc, s->output_bs);
    fn_unmap(s->enc, mapped);

    if (out_meta && meta_len >= 5) {
        out_meta[0] = (uint64_t)size;
        out_meta[1] = (pic_type == PIC_TYPE_IDR || pic_type == PIC_TYPE_I) ? 1ULL : 0ULL;
        out_meta[2] = pts;
        out_meta[3] = (uint64_t)num_slices;
        out_meta[4] = s->first_slice_ns;
    }
    return SHIM_OK;
}

int32_t planck_nvenc_encode_host(
    uint64_t handle,
    uint32_t drm_fourcc,
    const uint8_t *plane0,
    size_t plane0_len,
    uint32_t pitch0,
    const uint8_t *plane1,
    size_t plane1_len,
    uint32_t pitch1,
    uint32_t w,
    uint32_t h,
    uint32_t force_key,
    uint64_t *out_meta,
    size_t out_meta_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    (void)plane0_len;
    (void)plane1_len;
    NvencSession *s = (NvencSession *)(uintptr_t)handle;
    if (!s || !s->enc) {
        write_err(err_buf, err_cap, "nvenc: encoder is closed");
        return SHIM_ERR;
    }
    return upload_and_encode(s, drm_fourcc, plane0, pitch0, plane1, pitch1, w, h, force_key, out_meta, out_meta_len, err_buf, err_cap);
}

int32_t planck_nvenc_encode_dmabuf(
    uint64_t handle,
    uint32_t drm_fourcc,
    uint64_t modifier,
    uint32_t w,
    uint32_t h,
    uint32_t num_planes,
    const int32_t *fds,
    size_t fds_len,
    const uint32_t *offsets,
    size_t offsets_len,
    const uint32_t *pitches,
    size_t pitches_len,
    uint64_t serial,
    uint32_t force_key,
    uint64_t *out_meta,
    size_t out_meta_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    NvencSession *s = (NvencSession *)(uintptr_t)handle;
    if (!s || !s->enc) {
        write_err(err_buf, err_cap, "nvenc: encoder is closed");
        return SHIM_ERR;
    }
    if (num_planes == 0 || !fds || fds_len < 1 || fds[0] <= 0 || !offsets || offsets_len < 1 || !pitches || pitches_len < 1) {
        write_err(err_buf, err_cap, "nvenc: frame has neither memory nor DMA-BUF planes");
        return SHIM_INVALID_CONFIG;
    }
    if (modifier != MODIFIER_LINEAR && modifier != MODIFIER_INVALID) {
        write_err(err_buf, err_cap, "nvenc: tiled DMA-BUF (modifier 0x%llx) needs a GPU import", (unsigned long long)modifier);
        return SHIM_UNSUPPORTED;
    }

    DmaMapEntry *slot = NULL;
    for (int i = 0; i < DMABUF_CACHE_CAP; i++) {
        if (s->maps[i].used && s->maps[i].serial == serial) {
            slot = &s->maps[i];
            break;
        }
    }
    if (!slot) {
        for (int i = 0; i < DMABUF_CACHE_CAP; i++) {
            if (!s->maps[i].used) {
                slot = &s->maps[i];
                break;
            }
        }
        if (!slot) {
            slot = &s->maps[0];
            if (slot->mem) {
                munmap(slot->mem, slot->size);
            }
            memset(slot, 0, sizeof(*slot));
        }
    }
    if (!slot->used || slot->fd != fds[0]) {
        if (slot->used && slot->mem) {
            munmap(slot->mem, slot->size);
        }
        off_t sz = lseek(fds[0], 0, SEEK_END);
        if (sz <= 0) {
            write_err(err_buf, err_cap, "nvenc: DMA-BUF size error (errno=%d)", errno);
            return SHIM_ERR;
        }
        void *mem = mmap(NULL, (size_t)sz, PROT_READ, MAP_SHARED, fds[0], 0);
        if (mem == MAP_FAILED) {
            write_err(err_buf, err_cap, "nvenc: mmap DMA-BUF failed (errno=%d)", errno);
            return SHIM_ERR;
        }
        slot->used = true;
        slot->serial = serial;
        slot->fd = fds[0];
        slot->mem = (uint8_t *)mem;
        slot->size = (size_t)sz;
    }

    const uint8_t *p0 = slot->mem + offsets[0];
    const uint8_t *p1 = (num_planes > 1 && offsets_len > 1) ? (slot->mem + offsets[1]) : NULL;
    uint32_t pitch0 = pitches[0];
    uint32_t pitch1 = (num_planes > 1 && pitches_len > 1) ? pitches[1] : 0;
    return upload_and_encode(s, drm_fourcc, p0, pitch0, p1, pitch1, w, h, force_key, out_meta, out_meta_len, err_buf, err_cap);
}

int32_t planck_nvenc_copy_coded(
    uint64_t handle,
    uint8_t *dst,
    size_t dst_len,
    uint32_t *out_slice_offsets,
    size_t out_slice_cap,
    uint32_t *out_num_slices
) {
    NvencSession *s = (NvencSession *)(uintptr_t)handle;
    if (!s || dst_len < s->coded_len) {
        return SHIM_ERR;
    }
    if (s->coded_len > 0 && dst && s->coded_buf) {
        memcpy(dst, s->coded_buf, s->coded_len);
    }
    uint32_t ns = s->last_num_slices;
    if (ns > out_slice_cap) {
        ns = (uint32_t)out_slice_cap;
    }
    if (out_slice_offsets && ns > 0) {
        memcpy(out_slice_offsets, s->slice_offsets, sizeof(uint32_t) * ns);
    }
    if (out_num_slices) {
        *out_num_slices = ns;
    }
    return SHIM_OK;
}

int32_t planck_nvenc_set_bitrate(
    uint64_t handle,
    uint32_t kbps,
    uint8_t *err_buf,
    size_t err_cap
) {
    NvencSession *s = (NvencSession *)(uintptr_t)handle;
    if (!s || !s->enc) {
        write_err(err_buf, err_cap, "nvenc: encoder is closed");
        return SHIM_ERR;
    }
    if (kbps == 0) {
        write_err(err_buf, err_cap, "nvenc: bitrate must be positive");
        return SHIM_INVALID_CONFIG;
    }
    uint32_t bitrate = kbps * 1000u;
    uint8_t *rc_ptr = s->config + CFG_RC;
    put_u32(rc_ptr, RC_AVG_BITRATE, bitrate);
    put_u32(rc_ptr, RC_MAX_BITRATE, bitrate);
    put_u32(rc_ptr, RC_VBV_SIZE, bitrate / s->fps);
    put_u32(rc_ptr, RC_VBV_INIT, bitrate / s->fps);
    apply_passes(s, kbps);

    uint8_t reconf[SIZE_RECONFIGURE];
    memset(reconf, 0, sizeof(reconf));
    put_u32(reconf, 0, VER_RECONFIGURE);
    memcpy(reconf + RECONF_INIT, s->initp, SIZE_INITIALIZE);
    nv_reconfigure_t fn_reconf = NULL;
    table_fn(FN_RECONFIGURE_ENCODER, &fn_reconf);
    uint32_t st = fn_reconf(s->enc, reconf);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "ReconfigureEncoder", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    s->bitrate_kbps = kbps;
    return SHIM_OK;
}

int32_t planck_nvenc_invalidate_refs(
    uint64_t handle,
    int64_t pts,
    uint8_t *err_buf,
    size_t err_cap
) {
    NvencSession *s = (NvencSession *)(uintptr_t)handle;
    if (!s || !s->enc) {
        write_err(err_buf, err_cap, "nvenc: encoder is closed");
        return SHIM_ERR;
    }
    if (!s->ref_invalidation) {
        write_err(err_buf, err_cap, "nvenc: reference invalidation unsupported");
        return SHIM_UNSUPPORTED;
    }
    nv_invalidate_refs_t fn_inv = NULL;
    table_fn(FN_INVALIDATE_REF_FRAMES, &fn_inv);
    uint32_t st = fn_inv(s->enc, (uint64_t)pts);
    if (st != STATUS_SUCCESS) {
        nv_err_str(s->enc, "InvalidateRefFrames", st, err_buf, err_cap);
        return SHIM_ERR;
    }
    return SHIM_OK;
}

void planck_nvenc_close(uint64_t handle) {
    NvencSession *s = (NvencSession *)(uintptr_t)handle;
    destroy_session(s);
}
