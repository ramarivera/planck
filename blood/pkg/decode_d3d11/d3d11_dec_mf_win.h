// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Windows Media Foundation / COM GUIDs, vtable indices, and runtime DLL loader
// for `d3d11_dec_win_shim.c` (direct port of `pkg/decode/d3d11/mf_windows.go`).

#ifndef PLANCK_D3D11_DEC_MF_WIN_H
#define PLANCK_D3D11_DEC_MF_WIN_H

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

enum {
    VT_QI = 0,
    VT_RELEASE = 2,

    VT_ATTR_GET_UINT32 = 7,
    VT_ATTR_GET_UINT64 = 8,
    VT_ATTR_GET_GUID = 10,
    VT_ATTR_GET_ALLOC_STR = 13,
    VT_ATTR_GET_BLOB = 15,
    VT_ATTR_SET_UINT32 = 21,
    VT_ATTR_SET_UINT64 = 22,
    VT_ATTR_SET_GUID = 24,

    VT_ACTIVATE_OBJECT = 33,

    VT_MFT_GET_OUTPUT_STREAM_INFO = 7,
    VT_MFT_GET_ATTRIBUTES = 8,
    VT_MFT_GET_OUTPUT_STREAM_ATTRS = 10,
    VT_MFT_GET_OUTPUT_AVAIL_TYPE = 14,
    VT_MFT_SET_INPUT_TYPE = 15,
    VT_MFT_SET_OUTPUT_TYPE = 16,
    VT_MFT_GET_OUTPUT_CUR_TYPE = 18,
    VT_MFT_PROCESS_MESSAGE = 23,
    VT_MFT_PROCESS_INPUT = 24,
    VT_MFT_PROCESS_OUTPUT = 25,

    VT_SAMPLE_GET_TIME = 35,
    VT_SAMPLE_SET_TIME = 36,
    VT_SAMPLE_GET_BUFFER_BY_INDEX = 40,
    VT_SAMPLE_ADD_BUFFER = 42,

    VT_BUF_LOCK = 3,
    VT_BUF_UNLOCK = 4,
    VT_BUF_SET_CURRENT_LEN = 6,

    VT_DXGIBUF_GET_RESOURCE = 3,
    VT_DXGIBUF_GET_SUBRESOURCE_IDX = 4,

    VT_MGR_RESET_DEVICE = 7,
    VT_MT_SET_PROTECTED = 5,

    MF_API_VERSION = 0x20070u,
    MF_STARTUP_LITE = 1u,
    MFT_ENUM_SYNC_MFT = 1u,
    MFT_ENUM_SORT_FILTER = 0x40u,
    COINIT_MT = 0u,

    MSG_COMMAND_FLUSH = 0u,
    MSG_COMMAND_DRAIN = 1u,
    MSG_SET_D3D_MANAGER = 2u,
    MSG_BEGIN_STREAMING = 0x10000000u,
    MSG_START_OF_STREAM = 0x10000003u,

    INTERLACE_PROGRESSIVE = 2u,
    D3D11_BIND_DECODER_SRV = 0x208u,
    STREAM_PROVIDES_SAMPLES = 0x100u,

    FOURCC_HEVC = 0x43564548u,
    FOURCC_AV1 = 0x31305641u,
    FOURCC_NV12 = 0x3231564eu,
    FOURCC_P010 = 0x30313050u,
};

static const uint32_t HR_NEED_MORE_INPUT = 0xc00d6d72u;
static const uint32_t HR_STREAM_CHANGE = 0xc00d6d61u;
static const uint32_t HR_NOT_ACCEPTING = 0xc00d36b5u;
static const uint32_t HR_NO_MORE_TYPES = 0xc00d36b9u;
static const uint32_t HR_TYPE_NOT_SET = 0xc00d6d60u;
static const uint32_t HR_RPC_CHANGED_MODE = 0x80010106u;

typedef struct com_obj {
    void **vtbl;
} com_obj;

typedef struct mf_guid {
    uint32_t data1;
    uint16_t data2;
    uint16_t data3;
    uint8_t data4[8];
} mf_guid;

typedef struct mft_output_data_buffer {
    uint32_t stream_id;
    uint32_t pad0;
    com_obj *sample;
    uint32_t status;
    uint32_t pad1;
    com_obj *events;
} mft_output_data_buffer;

static int guid_eq(const mf_guid *a, const mf_guid *b) {
    return memcmp(a, b, sizeof(mf_guid)) == 0;
}

static mf_guid video_fmt_guid(uint32_t fourcc) {
    mf_guid g = {fourcc, 0x0000u, 0x0010u, {0x80u, 0x00u, 0x00u, 0xaau, 0x00u, 0x38u, 0x9bu, 0x71u}};
    return g;
}

static const mf_guid GUID_CAT_VIDEO_DEC = {0xd6c02d4bu, 0x6833u, 0x45b4u, {0x97u, 0x1au, 0x05u, 0xa4u, 0xb0u, 0x4bu, 0xabu, 0x91u}};
static const mf_guid GUID_MT_VIDEO = {0x73646976u, 0x0000u, 0x0010u, {0x80u, 0x00u, 0x00u, 0xaau, 0x00u, 0x38u, 0x9bu, 0x71u}};
static const mf_guid GUID_MT_MAJOR_TYPE = {0x48eba18eu, 0xf8c9u, 0x4687u, {0xbfu, 0x11u, 0x0au, 0x74u, 0xc9u, 0xf9u, 0x6au, 0x8fu}};
static const mf_guid GUID_MT_SUBTYPE = {0xf7e34c9au, 0x42e8u, 0x4714u, {0xb7u, 0x4bu, 0xcbu, 0x29u, 0xd7u, 0x2cu, 0x35u, 0xe5u}};
static const mf_guid GUID_MT_FRAME_SIZE = {0x1652c33du, 0xd6b2u, 0x4012u, {0xb8u, 0x34u, 0x72u, 0x03u, 0x08u, 0x49u, 0xa3u, 0x7du}};
static const mf_guid GUID_MT_FRAME_RATE = {0xc459a2e8u, 0x3d2cu, 0x4e44u, {0xb1u, 0x32u, 0xfeu, 0xe5u, 0x15u, 0x6cu, 0x7bu, 0xb0u}};
static const mf_guid GUID_MT_INTERLACE = {0xe2724bb8u, 0xe676u, 0x4806u, {0xb4u, 0xb2u, 0xa8u, 0xd6u, 0xefu, 0xb4u, 0x4cu, 0xcdu}};
static const mf_guid GUID_MT_MIN_APERTURE = {0xd7388766u, 0x18feu, 0x48c6u, {0xa1u, 0x77u, 0xeeu, 0x89u, 0x48u, 0x67u, 0xc8u, 0xc4u}};
static const mf_guid GUID_ATTR_LOW_LATENCY = {0x9c27891au, 0xed7au, 0x40e1u, {0x88u, 0xe8u, 0xb2u, 0x27u, 0x27u, 0xa0u, 0x24u, 0xeeu}};
static const mf_guid GUID_ATTR_D3D11_AWARE = {0x206b4fc8u, 0xfcf9u, 0x4c51u, {0xafu, 0xe3u, 0x97u, 0x64u, 0x36u, 0x9eu, 0x33u, 0xa0u}};
static const mf_guid GUID_ATTR_BIND_FLAGS = {0xeacf97adu, 0x065cu, 0x4408u, {0xbeu, 0xe3u, 0xfdu, 0xcbu, 0xfdu, 0x12u, 0x8bu, 0xe2u}};
static const mf_guid GUID_ATTR_FRIENDLY_NAME = {0x314ffbaeu, 0x5b41u, 0x4c95u, {0x9cu, 0x19u, 0x4eu, 0x7du, 0x58u, 0x6fu, 0xacu, 0xe3u}};
static const mf_guid GUID_IID_TRANSFORM = {0xbf94c121u, 0x5b05u, 0x4e6fu, {0x80u, 0x00u, 0xbau, 0x59u, 0x89u, 0x61u, 0x41u, 0x4du}};
static const mf_guid GUID_IID_DXGI_BUFFER = {0xe7174cfau, 0x1c9eu, 0x48b1u, {0x88u, 0x66u, 0x62u, 0x62u, 0x26u, 0xbfu, 0xc2u, 0x58u}};
static const mf_guid GUID_IID_MULTITHREAD = {0x9b7e4e00u, 0x342cu, 0x4106u, {0xa1u, 0x9fu, 0x4fu, 0x27u, 0x04u, 0xf6u, 0x89u, 0xf0u}};
static const mf_guid GUID_IID_ID3D11_TEX2D = {0x6f15aaf2u, 0xd208u, 0x4e89u, {0x9au, 0xb4u, 0x48u, 0x95u, 0x35u, 0xd3u, 0x4fu, 0x9cu}};

typedef uint32_t (WINAPI *pfn_co_init_ex)(void *, uint32_t);
typedef void (WINAPI *pfn_co_task_mem_free)(void *);
typedef uint32_t (WINAPI *pfn_mf_startup)(uint32_t, uint32_t);
typedef uint32_t (WINAPI *pfn_mft_enum_ex)(const mf_guid *, uint32_t, const mf_guid *, const mf_guid *, com_obj ***, uint32_t *);
typedef uint32_t (WINAPI *pfn_mf_create_dxgi_mgr)(uint32_t *, com_obj **);
typedef uint32_t (WINAPI *pfn_mf_create_sample)(com_obj **);
typedef uint32_t (WINAPI *pfn_mf_create_mem_buf)(uint32_t, com_obj **);
typedef uint32_t (WINAPI *pfn_mf_create_media_type)(com_obj **);

typedef struct mf_api {
    int started;
    HMODULE mfplat;
    HMODULE ole32;
    pfn_co_init_ex co_init_ex;
    pfn_co_task_mem_free co_task_mem_free;
    pfn_mf_startup mf_startup;
    pfn_mft_enum_ex mft_enum_ex;
    pfn_mf_create_dxgi_mgr mf_create_dxgi_mgr;
    pfn_mf_create_sample mf_create_sample;
    pfn_mf_create_mem_buf mf_create_mem_buf;
    pfn_mf_create_media_type mf_create_media_type;
} mf_api;

static mf_api g_mf;
static INIT_ONCE g_mf_once = INIT_ONCE_STATIC_INIT;

static int hr_failed(uint32_t hr) {
    return (hr & 0x80000000u) != 0u;
}

static void write_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0 || !msg) return;
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1;
    memcpy(buf, msg, n);
    buf[n] = '\0';
}

static void write_hr_err(uint8_t *buf, size_t cap, const char *what, uint32_t hr) {
    if (!buf || cap == 0) return;
    (void)snprintf((char *)buf, cap, "d3d11: %s: HRESULT 0x%08x", what, hr);
}

static void com_release(com_obj **o) {
    if (o && *o) {
        typedef uint32_t (WINAPI *pfn_rel)(com_obj *);
        (void)((pfn_rel)(*o)->vtbl[VT_RELEASE])(*o);
        *o = NULL;
    }
}

static uint64_t qpc_now_ns(void) {
    LARGE_INTEGER freq, cnt;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return 0;
    QueryPerformanceCounter(&cnt);
    uint64_t c = (uint64_t)cnt.QuadPart;
    uint64_t f = (uint64_t)freq.QuadPart;
    return (c / f) * 1000000000ULL + ((c % f) * 1000000000ULL) / f;
}

typedef struct mf_init_ctx {
    uint32_t *hr_out;
    uint8_t *err_buf;
    size_t err_len;
} mf_init_ctx;

static BOOL CALLBACK mf_init_once_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)ctx;
    mf_init_ctx *ic = (mf_init_ctx *)param;
    HMODULE ole32 = LoadLibraryW(L"ole32.dll");
    HMODULE mfplat = LoadLibraryW(L"mfplat.dll");
    if (!ole32 || !mfplat) {
        write_err(ic->err_buf, ic->err_len, "d3d11: failed to load mfplat.dll or ole32.dll");
        return FALSE;
    }

    pfn_co_init_ex co_init_ex = (pfn_co_init_ex)(void *)GetProcAddress(ole32, "CoInitializeEx");
    pfn_co_task_mem_free co_task_mem_free = (pfn_co_task_mem_free)(void *)GetProcAddress(ole32, "CoTaskMemFree");
    pfn_mf_startup mf_startup = (pfn_mf_startup)(void *)GetProcAddress(mfplat, "MFStartup");
    pfn_mft_enum_ex mft_enum_ex = (pfn_mft_enum_ex)(void *)GetProcAddress(mfplat, "MFTEnumEx");
    pfn_mf_create_dxgi_mgr mf_create_dxgi_mgr = (pfn_mf_create_dxgi_mgr)(void *)GetProcAddress(mfplat, "MFCreateDXGIDeviceManager");
    pfn_mf_create_sample mf_create_sample = (pfn_mf_create_sample)(void *)GetProcAddress(mfplat, "MFCreateSample");
    pfn_mf_create_mem_buf mf_create_mem_buf = (pfn_mf_create_mem_buf)(void *)GetProcAddress(mfplat, "MFCreateMemoryBuffer");
    pfn_mf_create_media_type mf_create_media_type = (pfn_mf_create_media_type)(void *)GetProcAddress(mfplat, "MFCreateMediaType");

    if (!co_init_ex || !co_task_mem_free || !mf_startup || !mft_enum_ex ||
        !mf_create_dxgi_mgr || !mf_create_sample || !mf_create_mem_buf ||
        !mf_create_media_type) {
        write_err(ic->err_buf, ic->err_len, "d3d11: mfplat.dll or ole32.dll missing required Media Foundation exports");
        return FALSE;
    }

    uint32_t hr = co_init_ex(NULL, COINIT_MT);
    if (hr_failed(hr) && hr != HR_RPC_CHANGED_MODE) {
        if (ic->hr_out) *ic->hr_out = hr;
        write_hr_err(ic->err_buf, ic->err_len, "CoInitializeEx", hr);
        return FALSE;
    }
    hr = mf_startup(MF_API_VERSION, MF_STARTUP_LITE);
    if (hr_failed(hr)) {
        if (ic->hr_out) *ic->hr_out = hr;
        write_hr_err(ic->err_buf, ic->err_len, "MFStartup", hr);
        return FALSE;
    }

    g_mf.ole32 = ole32;
    g_mf.mfplat = mfplat;
    g_mf.co_init_ex = co_init_ex;
    g_mf.co_task_mem_free = co_task_mem_free;
    g_mf.mf_startup = mf_startup;
    g_mf.mft_enum_ex = mft_enum_ex;
    g_mf.mf_create_dxgi_mgr = mf_create_dxgi_mgr;
    g_mf.mf_create_sample = mf_create_sample;
    g_mf.mf_create_mem_buf = mf_create_mem_buf;
    g_mf.mf_create_media_type = mf_create_media_type;
    g_mf.started = 1;
    return TRUE;
}

static int32_t ensure_mf_started(uint32_t *hr_out, uint8_t *err_buf, size_t err_len) {
    mf_init_ctx ic = {hr_out, err_buf, err_len};
    if (!InitOnceExecuteOnce(&g_mf_once, mf_init_once_cb, &ic, NULL)) {
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    return PLANCK_D3D11_DEC_OK;
}

static void attr_get_utf8(com_obj *attrs, const mf_guid *key, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return;
    dst[0] = '\0';
    wchar_t *wptr = NULL;
    uint32_t wlen = 0;
    typedef uint32_t (WINAPI *pfn_get_str)(com_obj *, const mf_guid *, wchar_t **, uint32_t *);
    if (hr_failed(((pfn_get_str)attrs->vtbl[VT_ATTR_GET_ALLOC_STR])(attrs, key, &wptr, &wlen)) || !wptr) {
        return;
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, wptr, (int)wlen, dst, (int)(dst_cap - 1), NULL, NULL);
    if (n >= 0 && (size_t)n < dst_cap) dst[n] = '\0';
    else dst[dst_cap - 1] = '\0';
    g_mf.co_task_mem_free(wptr);
}

#endif
#endif
