// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Windows C11 runtime-loaded shim for Media Foundation / Direct3D 11 (DXVA)
// hardware HEVC & AV1 decoding via LoadLibraryW / GetProcAddress against
// mfplat.dll, ole32.dll, d3d11.dll, and dxgi.dll (zero compile-time SDK lib).
// Direct port of pkg/decode/d3d11/mf_windows.go and d3d11_windows.go.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    PLANCK_D3D11_DEC_OK = 0,
    PLANCK_D3D11_DEC_ERR_INVALID_ARG = -1,
    PLANCK_D3D11_DEC_ERR_UNSUPPORTED = -2,
    PLANCK_D3D11_DEC_ERR_NO_FRAME = -3,
    PLANCK_D3D11_DEC_ERR_NOT_ACCEPTING = -4,
    PLANCK_D3D11_DEC_ERR_CLOSED = -5,
    PLANCK_D3D11_DEC_ERR_MF = -6,
    PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM = -100,
};

#ifdef _WIN32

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

    HR_NEED_MORE_INPUT = 0xc00d6d72u,
    HR_STREAM_CHANGE = 0xc00d6d61u,
    HR_NOT_ACCEPTING = 0xc00d36b5u,
    HR_NO_MORE_TYPES = 0xc00d36b9u,
    HR_TYPE_NOT_SET = 0xc00d6d60u,
    HR_RPC_CHANGED_MODE = 0x80010106u,
};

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
    HMODULE d3d11;
    HMODULE dxgi;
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
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart == 0) return 0;
    QueryPerformanceCounter(&cnt);
    return (uint64_t)(((double)cnt.QuadPart * 1e9) / (double)freq.QuadPart);
}

static int32_t ensure_mf_started(uint32_t *hr_out, uint8_t *err_buf, size_t err_len) {
    if (g_mf.started) return PLANCK_D3D11_DEC_OK;

    g_mf.ole32 = LoadLibraryW(L"ole32.dll");
    g_mf.mfplat = LoadLibraryW(L"mfplat.dll");
    g_mf.d3d11 = LoadLibraryW(L"d3d11.dll");
    g_mf.dxgi = LoadLibraryW(L"dxgi.dll");
    if (!g_mf.ole32 || !g_mf.mfplat) {
        write_err(err_buf, err_len, "d3d11: failed to load mfplat.dll or ole32.dll");
        return PLANCK_D3D11_DEC_ERR_MF;
    }

    g_mf.co_init_ex = (pfn_co_init_ex)(void *)GetProcAddress(g_mf.ole32, "CoInitializeEx");
    g_mf.co_task_mem_free = (pfn_co_task_mem_free)(void *)GetProcAddress(g_mf.ole32, "CoTaskMemFree");
    g_mf.mf_startup = (pfn_mf_startup)(void *)GetProcAddress(g_mf.mfplat, "MFStartup");
    g_mf.mft_enum_ex = (pfn_mft_enum_ex)(void *)GetProcAddress(g_mf.mfplat, "MFTEnumEx");
    g_mf.mf_create_dxgi_mgr = (pfn_mf_create_dxgi_mgr)(void *)GetProcAddress(g_mf.mfplat, "MFCreateDXGIDeviceManager");
    g_mf.mf_create_sample = (pfn_mf_create_sample)(void *)GetProcAddress(g_mf.mfplat, "MFCreateSample");
    g_mf.mf_create_mem_buf = (pfn_mf_create_mem_buf)(void *)GetProcAddress(g_mf.mfplat, "MFCreateMemoryBuffer");
    g_mf.mf_create_media_type = (pfn_mf_create_media_type)(void *)GetProcAddress(g_mf.mfplat, "MFCreateMediaType");

    if (!g_mf.co_init_ex || !g_mf.co_task_mem_free || !g_mf.mf_startup || !g_mf.mft_enum_ex ||
        !g_mf.mf_create_dxgi_mgr || !g_mf.mf_create_sample || !g_mf.mf_create_mem_buf ||
        !g_mf.mf_create_media_type) {
        write_err(err_buf, err_len, "d3d11: mfplat.dll or ole32.dll missing required Media Foundation exports");
        return PLANCK_D3D11_DEC_ERR_MF;
    }

    uint32_t hr = g_mf.co_init_ex(NULL, COINIT_MT);
    if (hr_failed(hr) && hr != HR_RPC_CHANGED_MODE) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "CoInitializeEx", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    hr = g_mf.mf_startup(MF_API_VERSION, MF_STARTUP_LITE);
    if (hr_failed(hr)) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "MFStartup", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    g_mf.started = 1;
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

typedef struct d3d11_dec_state {
    com_obj *mft;
    com_obj *manager;
    uint32_t format_fourcc;
    uint32_t width;
    uint32_t height;
    uint32_t max_wait_ms;
} d3d11_dec_state;

static int32_t dec_read_size(d3d11_dec_state *d, uint32_t *hr_out, uint8_t *err_buf, size_t err_len) {
    com_obj *mt = NULL;
    typedef uint32_t (WINAPI *pfn_get_cur)(com_obj *, uint32_t, com_obj **);
    uint32_t hr = ((pfn_get_cur)d->mft->vtbl[VT_MFT_GET_OUTPUT_CUR_TYPE])(d->mft, 0u, &mt);
    if (hr_failed(hr) || !mt) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "GetOutputCurrentType", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }

    uint64_t fs = 0;
    typedef uint32_t (WINAPI *pfn_get_u64)(com_obj *, const mf_guid *, uint64_t *);
    if (!hr_failed(((pfn_get_u64)mt->vtbl[VT_ATTR_GET_UINT64])(mt, &GUID_MT_FRAME_SIZE, &fs))) {
        d->width = (uint32_t)(fs >> 32);
        d->height = (uint32_t)(fs & 0xffffffffu);
    }

    int32_t area[4] = {0, 0, 0, 0};
    uint32_t blob_len = 0;
    typedef uint32_t (WINAPI *pfn_get_blob)(com_obj *, const mf_guid *, uint8_t *, uint32_t, uint32_t *);
    if (!hr_failed(((pfn_get_blob)mt->vtbl[VT_ATTR_GET_BLOB])(
            mt, &GUID_MT_MIN_APERTURE, (uint8_t *)area, 16u, &blob_len)) &&
        blob_len == 16u && area[2] > 0 && area[3] > 0) {
        d->width = (uint32_t)area[2];
        d->height = (uint32_t)area[3];
    }

    com_release(&mt);
    return PLANCK_D3D11_DEC_OK;
}

static int32_t dec_choose_output(d3d11_dec_state *d, uint32_t *hr_out, uint8_t *err_buf, size_t err_len) {
    mf_guid g_nv12 = video_fmt_guid(FOURCC_NV12);
    mf_guid g_p010 = video_fmt_guid(FOURCC_P010);
    typedef uint32_t (WINAPI *pfn_get_avail)(com_obj *, uint32_t, uint32_t, com_obj **);
    typedef uint32_t (WINAPI *pfn_get_guid)(com_obj *, const mf_guid *, mf_guid *);
    typedef uint32_t (WINAPI *pfn_set_out)(com_obj *, uint32_t, com_obj *, uint32_t);
    typedef uint32_t (WINAPI *pfn_get_info)(com_obj *, uint32_t, uint32_t *);

    for (uint32_t i = 0;; i++) {
        com_obj *t = NULL;
        uint32_t hr = ((pfn_get_avail)d->mft->vtbl[VT_MFT_GET_OUTPUT_AVAIL_TYPE])(d->mft, 0u, i, &t);
        if (hr == HR_NO_MORE_TYPES) {
            if (hr_out) *hr_out = hr;
            write_err(err_buf, err_len, "d3d11: no NV12 or P010 output");
            return PLANCK_D3D11_DEC_ERR_UNSUPPORTED;
        }
        if (hr_failed(hr) || !t) {
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "GetOutputAvailableType", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }

        mf_guid sub;
        memset(&sub, 0, sizeof(sub));
        (void)((pfn_get_guid)t->vtbl[VT_ATTR_GET_GUID])(t, &GUID_MT_SUBTYPE, &sub);
        if (!guid_eq(&sub, &g_nv12) && !guid_eq(&sub, &g_p010)) {
            com_release(&t);
            continue;
        }

        hr = ((pfn_set_out)d->mft->vtbl[VT_MFT_SET_OUTPUT_TYPE])(d->mft, 0u, t, 0u);
        com_release(&t);
        if (hr_failed(hr)) {
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "SetOutputType", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }

        uint32_t info[3] = {0, 0, 0};
        (void)((pfn_get_info)d->mft->vtbl[VT_MFT_GET_OUTPUT_STREAM_INFO])(d->mft, 0u, info);
        if ((info[0] & STREAM_PROVIDES_SAMPLES) == 0u) {
            write_err(err_buf, err_len, "d3d11: transform does not provide GPU output samples");
            return PLANCK_D3D11_DEC_ERR_UNSUPPORTED;
        }

        d->format_fourcc = guid_eq(&sub, &g_p010) ? FOURCC_P010 : FOURCC_NV12;
        return dec_read_size(d, hr_out, err_buf, err_len);
    }
}

int32_t planck_d3d11_dec_is_windows(void) {
    return 1;
}

int32_t planck_d3d11_dec_list_decoders(
    uint32_t codec_fourcc,
    uint8_t *names_buf,
    size_t names_cap,
    size_t *names_len_out,
    uint32_t *count_out,
    uint32_t *hr_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (names_len_out) *names_len_out = 0;
    if (count_out) *count_out = 0;
    if (hr_out) *hr_out = 0;

    int32_t rc = ensure_mf_started(hr_out, err_buf, err_len);
    if (rc != PLANCK_D3D11_DEC_OK) return rc;

    mf_guid in_type[2];
    in_type[0] = GUID_MT_VIDEO;
    in_type[1] = video_fmt_guid(codec_fourcc);

    com_obj **acts = NULL;
    uint32_t n = 0;
    uint32_t hr = g_mf.mft_enum_ex(
        &GUID_CAT_VIDEO_DEC, MFT_ENUM_SYNC_MFT | MFT_ENUM_SORT_FILTER, in_type, NULL, &acts, &n);
    if (hr_failed(hr)) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "MFTEnumEx", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }

    size_t pos = 0;
    for (uint32_t i = 0; i < n; i++) {
        char name[256];
        attr_get_utf8(acts[i], &GUID_ATTR_FRIENDLY_NAME, name, sizeof(name));
        if (names_buf && pos < names_cap) {
            int wrote = snprintf((char *)names_buf + pos, names_cap - pos, "%s\n", name);
            if (wrote > 0) {
                size_t add = (size_t)wrote;
                pos += (pos + add < names_cap) ? add : (names_cap - pos - 1);
            }
        }
        com_release(&acts[i]);
    }
    if (acts) g_mf.co_task_mem_free(acts);
    if (names_len_out) *names_len_out = pos;
    if (count_out) *count_out = n;
    return PLANCK_D3D11_DEC_OK;
}

int32_t planck_d3d11_dec_open(
    uint64_t d3d11_device,
    uint32_t codec_fourcc,
    uint32_t hint_width,
    uint32_t hint_height,
    uint32_t fps,
    uint32_t max_wait_ms,
    uint64_t *handle_out,
    uint8_t *name_buf,
    size_t name_cap,
    uint32_t *out_format_out,
    uint32_t *out_width_out,
    uint32_t *out_height_out,
    uint32_t *hr_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (handle_out) *handle_out = 0;
    if (hr_out) *hr_out = 0;
    if (d3d11_device == 0) {
        write_err(err_buf, err_len, "d3d11: no device");
        return PLANCK_D3D11_DEC_ERR_INVALID_ARG;
    }

    int32_t rc = ensure_mf_started(hr_out, err_buf, err_len);
    if (rc != PLANCK_D3D11_DEC_OK) return rc;

    mf_guid sub = video_fmt_guid(codec_fourcc);
    mf_guid in_type[2] = {GUID_MT_VIDEO, sub};

    com_obj **acts = NULL;
    uint32_t n = 0;
    uint32_t hr = g_mf.mft_enum_ex(
        &GUID_CAT_VIDEO_DEC, MFT_ENUM_SYNC_MFT | MFT_ENUM_SORT_FILTER, in_type, NULL, &acts, &n);
    if (hr_failed(hr)) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "MFTEnumEx", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    if (n == 0 || !acts) {
        write_err(err_buf, err_len, "d3d11: no decoder transform is installed");
        return PLANCK_D3D11_DEC_ERR_UNSUPPORTED;
    }

    typedef uint32_t (WINAPI *pfn_activate)(com_obj *, const mf_guid *, void **);
    typedef uint32_t (WINAPI *pfn_get_attrs)(com_obj *, com_obj **);
    typedef uint32_t (WINAPI *pfn_get_u32)(com_obj *, const mf_guid *, uint32_t *);
    typedef uint32_t (WINAPI *pfn_set_u32)(com_obj *, const mf_guid *, uint32_t);
    typedef uint32_t (WINAPI *pfn_set_u64)(com_obj *, const mf_guid *, uint64_t);
    typedef uint32_t (WINAPI *pfn_set_guid)(com_obj *, const mf_guid *, const mf_guid *);
    typedef uint32_t (WINAPI *pfn_qi)(com_obj *, const mf_guid *, void **);
    typedef int32_t (WINAPI *pfn_set_mt)(com_obj *, int32_t);
    typedef uint32_t (WINAPI *pfn_reset_dev)(com_obj *, void *, uint32_t);
    typedef uint32_t (WINAPI *pfn_proc_msg)(com_obj *, uint32_t, uintptr_t);
    typedef uint32_t (WINAPI *pfn_get_out_attrs)(com_obj *, uint32_t, com_obj **);
    typedef uint32_t (WINAPI *pfn_set_in_type)(com_obj *, uint32_t, com_obj *, uint32_t);

    d3d11_dec_state *opened = NULL;
    char chosen_name[256] = {0};

    for (uint32_t i = 0; i < n && !opened; i++) {
        char fname[256];
        attr_get_utf8(acts[i], &GUID_ATTR_FRIENDLY_NAME, fname, sizeof(fname));

        com_obj *mft = NULL;
        hr = ((pfn_activate)acts[i]->vtbl[VT_ACTIVATE_OBJECT])(acts[i], &GUID_IID_TRANSFORM, (void **)&mft);
        if (hr_failed(hr) || !mft) continue;

        com_obj *attrs = NULL;
        hr = ((pfn_get_attrs)mft->vtbl[VT_MFT_GET_ATTRIBUTES])(mft, &attrs);
        if (hr_failed(hr) || !attrs) {
            com_release(&mft);
            continue;
        }
        uint32_t aware = 0;
        (void)((pfn_get_u32)attrs->vtbl[VT_ATTR_GET_UINT32])(attrs, &GUID_ATTR_D3D11_AWARE, &aware);
        (void)((pfn_set_u32)attrs->vtbl[VT_ATTR_SET_UINT32])(attrs, &GUID_ATTR_LOW_LATENCY, 1u);
        com_release(&attrs);
        if (!aware) {
            com_release(&mft);
            continue;
        }

        com_obj *dev = (com_obj *)(uintptr_t)d3d11_device;
        com_obj *mt_iface = NULL;
        if (!hr_failed(((pfn_qi)dev->vtbl[VT_QI])(dev, &GUID_IID_MULTITHREAD, (void **)&mt_iface)) && mt_iface) {
            (void)((pfn_set_mt)mt_iface->vtbl[VT_MT_SET_PROTECTED])(mt_iface, 1);
            com_release(&mt_iface);
        }

        uint32_t token = 0;
        com_obj *mgr = NULL;
        hr = g_mf.mf_create_dxgi_mgr(&token, &mgr);
        if (hr_failed(hr) || !mgr) {
            com_release(&mft);
            continue;
        }
        hr = ((pfn_reset_dev)mgr->vtbl[VT_MGR_RESET_DEVICE])(mgr, (void *)dev, token);
        if (hr_failed(hr)) {
            com_release(&mgr);
            com_release(&mft);
            continue;
        }
        hr = ((pfn_proc_msg)mft->vtbl[VT_MFT_PROCESS_MESSAGE])(mft, MSG_SET_D3D_MANAGER, (uintptr_t)mgr);
        if (hr_failed(hr)) {
            com_release(&mgr);
            com_release(&mft);
            continue;
        }

        com_obj *out_attrs = NULL;
        if (!hr_failed(((pfn_get_out_attrs)mft->vtbl[VT_MFT_GET_OUTPUT_STREAM_ATTRS])(mft, 0u, &out_attrs)) && out_attrs) {
            (void)((pfn_set_u32)out_attrs->vtbl[VT_ATTR_SET_UINT32])(out_attrs, &GUID_ATTR_BIND_FLAGS, D3D11_BIND_DECODER_SRV);
            com_release(&out_attrs);
        }

        com_obj *in_mt = NULL;
        hr = g_mf.mf_create_media_type(&in_mt);
        if (hr_failed(hr) || !in_mt) {
            com_release(&mgr);
            com_release(&mft);
            continue;
        }
        (void)((pfn_set_guid)in_mt->vtbl[VT_ATTR_SET_GUID])(in_mt, &GUID_MT_MAJOR_TYPE, &GUID_MT_VIDEO);
        (void)((pfn_set_guid)in_mt->vtbl[VT_ATTR_SET_GUID])(in_mt, &GUID_MT_SUBTYPE, &sub);
        (void)((pfn_set_u32)in_mt->vtbl[VT_ATTR_SET_UINT32])(in_mt, &GUID_MT_INTERLACE, INTERLACE_PROGRESSIVE);
        uint32_t fw = (hint_width > 0 && hint_height > 0) ? hint_width : 1920u;
        uint32_t fh = (hint_width > 0 && hint_height > 0) ? hint_height : 1080u;
        (void)((pfn_set_u64)in_mt->vtbl[VT_ATTR_SET_UINT64])(in_mt, &GUID_MT_FRAME_SIZE, ((uint64_t)fw << 32) | (uint64_t)fh);
        if (fps > 0) {
            (void)((pfn_set_u64)in_mt->vtbl[VT_ATTR_SET_UINT64])(in_mt, &GUID_MT_FRAME_RATE, ((uint64_t)fps << 32) | 1ULL);
        }
        hr = ((pfn_set_in_type)mft->vtbl[VT_MFT_SET_INPUT_TYPE])(mft, 0u, in_mt, 0u);
        com_release(&in_mt);
        if (hr_failed(hr)) {
            com_release(&mgr);
            com_release(&mft);
            continue;
        }

        d3d11_dec_state *st = (d3d11_dec_state *)calloc(1, sizeof(d3d11_dec_state));
        if (!st) {
            com_release(&mgr);
            com_release(&mft);
            continue;
        }
        st->mft = mft;
        st->manager = mgr;
        st->max_wait_ms = max_wait_ms > 0 ? max_wait_ms : 50u;
        if (dec_choose_output(st, hr_out, err_buf, err_len) != PLANCK_D3D11_DEC_OK) {
            planck_d3d11_dec_close((uint64_t)(uintptr_t)st);
            continue;
        }
        (void)((pfn_proc_msg)mft->vtbl[VT_MFT_PROCESS_MESSAGE])(mft, MSG_BEGIN_STREAMING, 0u);
        (void)((pfn_proc_msg)mft->vtbl[VT_MFT_PROCESS_MESSAGE])(mft, MSG_START_OF_STREAM, 0u);

        opened = st;
        memcpy(chosen_name, fname, sizeof(chosen_name));
    }

    for (uint32_t i = 0; i < n; i++) com_release(&acts[i]);
    g_mf.co_task_mem_free(acts);

    if (!opened) {
        if (err_buf && err_len > 0 && err_buf[0] == '\0') {
            write_err(err_buf, err_len, "d3d11: no D3D11-aware decoder transform could be opened");
        }
        return PLANCK_D3D11_DEC_ERR_UNSUPPORTED;
    }

    if (name_buf && name_cap > 0) write_err(name_buf, name_cap, chosen_name);
    if (out_format_out) *out_format_out = opened->format_fourcc;
    if (out_width_out) *out_width_out = opened->width;
    if (out_height_out) *out_height_out = opened->height;
    if (handle_out) *handle_out = (uint64_t)(uintptr_t)opened;
    return PLANCK_D3D11_DEC_OK;
}

int32_t planck_d3d11_dec_decode(
    uint64_t handle,
    const uint8_t *au,
    size_t au_len,
    int64_t pts,
    uint64_t *texture_out,
    uint32_t *slice_out,
    uint64_t *sample_ref_out,
    uint32_t *format_out,
    uint32_t *width_out,
    uint32_t *height_out,
    int64_t *pts_out,
    uint64_t *latency_ns_out,
    uint32_t *dropped_delta_out,
    uint32_t *hr_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (dropped_delta_out) *dropped_delta_out = 0;
    if (hr_out) *hr_out = 0;
    d3d11_dec_state *d = (d3d11_dec_state *)(uintptr_t)handle;
    if (!d || !d->mft) {
        write_err(err_buf, err_len, "d3d11: decoder is closed");
        return PLANCK_D3D11_DEC_ERR_CLOSED;
    }
    if (!au || au_len == 0) {
        write_err(err_buf, err_len, "d3d11: empty access unit");
        return PLANCK_D3D11_DEC_ERR_INVALID_ARG;
    }

    uint64_t start_ns = qpc_now_ns();

    com_obj *mbuf = NULL;
    uint32_t hr = g_mf.mf_create_mem_buf((uint32_t)au_len, &mbuf);
    if (hr_failed(hr) || !mbuf) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "MFCreateMemoryBuffer", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    uint8_t *locked = NULL;
    typedef uint32_t (WINAPI *pfn_lock)(com_obj *, uint8_t **, uint32_t *, uint32_t *);
    typedef uint32_t (WINAPI *pfn_unlock)(com_obj *);
    typedef uint32_t (WINAPI *pfn_set_len)(com_obj *, uint32_t);
    hr = ((pfn_lock)mbuf->vtbl[VT_BUF_LOCK])(mbuf, &locked, NULL, NULL);
    if (hr_failed(hr) || !locked) {
        com_release(&mbuf);
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "IMFMediaBuffer::Lock", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    memcpy(locked, au, au_len);
    (void)((pfn_unlock)mbuf->vtbl[VT_BUF_UNLOCK])(mbuf);
    (void)((pfn_set_len)mbuf->vtbl[VT_BUF_SET_CURRENT_LEN])(mbuf, (uint32_t)au_len);

    com_obj *in_sample = NULL;
    hr = g_mf.mf_create_sample(&in_sample);
    if (hr_failed(hr) || !in_sample) {
        com_release(&mbuf);
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "MFCreateSample", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    typedef uint32_t (WINAPI *pfn_add_buf)(com_obj *, com_obj *);
    typedef uint32_t (WINAPI *pfn_set_time)(com_obj *, int64_t);
    typedef uint32_t (WINAPI *pfn_proc_in)(com_obj *, uint32_t, com_obj *, uint32_t);
    (void)((pfn_add_buf)in_sample->vtbl[VT_SAMPLE_ADD_BUFFER])(in_sample, mbuf);
    (void)((pfn_set_time)in_sample->vtbl[VT_SAMPLE_SET_TIME])(in_sample, pts);
    com_release(&mbuf);

    hr = ((pfn_proc_in)d->mft->vtbl[VT_MFT_PROCESS_INPUT])(d->mft, 0u, in_sample, 0u);
    com_release(&in_sample);
    if (hr == HR_NOT_ACCEPTING) {
        if (hr_out) *hr_out = hr;
        write_err(err_buf, err_len, "d3d11: decoder holds an undelivered picture; release frames before decoding more");
        return PLANCK_D3D11_DEC_ERR_NOT_ACCEPTING;
    }
    if (hr_failed(hr)) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "ProcessInput", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }

    typedef uint32_t (WINAPI *pfn_proc_out)(com_obj *, uint32_t, uint32_t, mft_output_data_buffer *, uint32_t *);
    typedef uint32_t (WINAPI *pfn_proc_msg)(com_obj *, uint32_t, uintptr_t);
    typedef uint32_t (WINAPI *pfn_get_buf_idx)(com_obj *, uint32_t, com_obj **);
    typedef uint32_t (WINAPI *pfn_qi)(com_obj *, const mf_guid *, void **);
    typedef uint32_t (WINAPI *pfn_get_subres)(com_obj *, uint32_t *);
    typedef uint32_t (WINAPI *pfn_get_res)(com_obj *, const mf_guid *, void **);
    typedef uint32_t (WINAPI *pfn_get_time)(com_obj *, int64_t *);

    int have = 0;
    int drained = 0;
    uint32_t dropped = 0;
    com_obj *best_sample = NULL;
    uint64_t best_tex = 0;
    uint32_t best_slice = 0;
    int64_t best_pts = 0;
    uint64_t max_wait_ns = (uint64_t)d->max_wait_ms * 1000000ULL;

    for (;;) {
        mft_output_data_buffer out_buf;
        memset(&out_buf, 0, sizeof(out_buf));
        uint32_t out_status = 0;
        hr = ((pfn_proc_out)d->mft->vtbl[VT_MFT_PROCESS_OUTPUT])(d->mft, 0u, 1u, &out_buf, &out_status);
        if (out_buf.events) com_release(&out_buf.events);

        if (hr == HR_STREAM_CHANGE || hr == HR_TYPE_NOT_SET) {
            int32_t crc = dec_choose_output(d, hr_out, err_buf, err_len);
            if (crc != PLANCK_D3D11_DEC_OK) {
                com_release(&best_sample);
                if (dropped_delta_out) *dropped_delta_out = dropped;
                return crc;
            }
            continue;
        }
        if (hr == HR_NEED_MORE_INPUT || (!hr_failed(hr) && !out_buf.sample)) {
            if (have) {
                break;
            }
            if (!drained) {
                (void)((pfn_proc_msg)d->mft->vtbl[VT_MFT_PROCESS_MESSAGE])(d->mft, MSG_COMMAND_DRAIN, 0u);
                drained = 1;
                continue;
            }
            if (qpc_now_ns() - start_ns > max_wait_ns) {
                if (dropped_delta_out) *dropped_delta_out = dropped;
                return PLANCK_D3D11_DEC_ERR_NO_FRAME;
            }
            SwitchToThread();
            continue;
        }
        if (hr_failed(hr)) {
            com_release(&best_sample);
            if (dropped_delta_out) *dropped_delta_out = dropped;
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "ProcessOutput", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }

        com_obj *sample = out_buf.sample;
        com_obj *sbuf = NULL;
        hr = ((pfn_get_buf_idx)sample->vtbl[VT_SAMPLE_GET_BUFFER_BY_INDEX])(sample, 0u, &sbuf);
        if (hr_failed(hr) || !sbuf) {
            com_release(&sample);
            com_release(&best_sample);
            if (dropped_delta_out) *dropped_delta_out = dropped;
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "GetBufferByIndex", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }
        com_obj *dxgi_buf = NULL;
        hr = ((pfn_qi)sbuf->vtbl[VT_QI])(sbuf, &GUID_IID_DXGI_BUFFER, (void **)&dxgi_buf);
        com_release(&sbuf);
        if (hr_failed(hr) || !dxgi_buf) {
            com_release(&sample);
            com_release(&best_sample);
            if (dropped_delta_out) *dropped_delta_out = dropped;
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "QueryInterface IMFDXGIBuffer", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }

        uint32_t subres = 0;
        (void)((pfn_get_subres)dxgi_buf->vtbl[VT_DXGIBUF_GET_SUBRESOURCE_IDX])(dxgi_buf, &subres);
        com_obj *tex = NULL;
        hr = ((pfn_get_res)dxgi_buf->vtbl[VT_DXGIBUF_GET_RESOURCE])(dxgi_buf, &GUID_IID_ID3D11_TEX2D, (void **)&tex);
        com_release(&dxgi_buf);
        if (hr_failed(hr) || !tex) {
            com_release(&sample);
            com_release(&best_sample);
            if (dropped_delta_out) *dropped_delta_out = dropped;
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "IMFDXGIBuffer::GetResource", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }
        uint64_t tex_addr = (uint64_t)(uintptr_t)tex;
        com_release(&tex);

        int64_t sample_pts = 0;
        (void)((pfn_get_time)sample->vtbl[VT_SAMPLE_GET_TIME])(sample, &sample_pts);

        if (have) {
            com_release(&best_sample);
            dropped++;
        }
        best_sample = sample;
        best_tex = tex_addr;
        best_slice = subres;
        best_pts = sample_pts;
        have = 1;
    }

    if (texture_out) *texture_out = best_tex;
    if (slice_out) *slice_out = best_slice;
    if (sample_ref_out) *sample_ref_out = (uint64_t)(uintptr_t)best_sample;
    if (format_out) *format_out = d->format_fourcc;
    if (width_out) *width_out = d->width;
    if (height_out) *height_out = d->height;
    if (pts_out) *pts_out = best_pts;
    if (latency_ns_out) *latency_ns_out = qpc_now_ns() - start_ns;
    if (dropped_delta_out) *dropped_delta_out = dropped;
    return PLANCK_D3D11_DEC_OK;
}

void planck_d3d11_dec_release_sample(uint64_t sample_ref) {
    com_obj *s = (com_obj *)(uintptr_t)sample_ref;
    com_release(&s);
}

void planck_d3d11_dec_close(uint64_t handle) {
    d3d11_dec_state *d = (d3d11_dec_state *)(uintptr_t)handle;
    if (!d) return;
    if (d->mft) {
        typedef uint32_t (WINAPI *pfn_proc_msg)(com_obj *, uint32_t, uintptr_t);
        (void)((pfn_proc_msg)d->mft->vtbl[VT_MFT_PROCESS_MESSAGE])(d->mft, MSG_COMMAND_FLUSH, 0u);
        com_release(&d->mft);
    }
    com_release(&d->manager);
    free(d);
}

#else

int32_t planck_d3d11_dec_is_windows(void) { return 0; }
int32_t planck_d3d11_dec_list_decoders(uint32_t c, uint8_t *nb, size_t nc, size_t *nl, uint32_t *cnt, uint32_t *hr, uint8_t *e, size_t el) {
    (void)c; (void)nb; (void)nc;
    if (nl) *nl = 0; if (cnt) *cnt = 0; if (hr) *hr = 0; if (e && el > 0) e[0] = 0;
    return PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM;
}
int32_t planck_d3d11_dec_open(
    uint64_t d, uint32_t c, uint32_t w, uint32_t h, uint32_t fps, uint32_t mw,
    uint64_t *ho, uint8_t *nb, size_t nc, uint32_t *of, uint32_t *ow, uint32_t *oh,
    uint32_t *hr, uint8_t *e, size_t el
) {
    (void)d; (void)c; (void)w; (void)h; (void)fps; (void)mw;
    if (ho) *ho = 0; if (nb && nc > 0) nb[0] = 0; if (of) *of = 0;
    if (ow) *ow = 0; if (oh) *oh = 0; if (hr) *hr = 0; if (e && el > 0) e[0] = 0;
    return PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM;
}
int32_t planck_d3d11_dec_decode(
    uint64_t h, const uint8_t *au, size_t al, int64_t pts,
    uint64_t *t, uint32_t *sl, uint64_t *sr, uint32_t *f, uint32_t *w, uint32_t *ht,
    int64_t *op, uint64_t *lat, uint32_t *dd, uint32_t *hr, uint8_t *e, size_t el
) {
    (void)h; (void)au; (void)al; (void)pts;
    if (t) *t = 0; if (sl) *sl = 0; if (sr) *sr = 0; if (f) *f = 0;
    if (w) *w = 0; if (ht) *ht = 0; if (op) *op = 0; if (lat) *lat = 0;
    if (dd) *dd = 0; if (hr) *hr = 0; if (e && el > 0) e[0] = 0;
    return PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM;
}
void planck_d3d11_dec_release_sample(uint64_t sr) { (void)sr; }
void planck_d3d11_dec_close(uint64_t h) { (void)h; }

#endif
