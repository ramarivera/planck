/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Internal Windows COM / WASAPI helpers shared by `win_audio_shim.c`. */

#ifndef PLANCK_WIN_AUDIO_COM_WIN_H
#define PLANCK_WIN_AUDIO_COM_WIN_H

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct com_obj {
    void **vtbl;
} com_obj;

typedef struct w_guid {
    uint32_t d1;
    uint16_t d2;
    uint16_t d3;
    uint8_t d4[8];
} w_guid;

typedef struct w_propkey {
    w_guid fmtid;
    uint32_t pid;
} w_propkey;

typedef struct w_propvariant {
    uint16_t vt;
    uint16_t r1;
    uint16_t r2;
    uint16_t r3;
    uintptr_t val;
    void *ptr;
} w_propvariant;

typedef struct w_waveformatex {
    uint16_t format_tag;
    uint16_t channels;
    uint32_t samples_per_sec;
    uint32_t avg_bytes_per_sec;
    uint16_t block_align;
    uint16_t bits_per_sample;
    uint16_t cb_size;
} w_waveformatex;

typedef struct w_activation_params {
    uint32_t activation_type;
    uint32_t target_pid;
    uint32_t loopback_mode;
} w_activation_params;

static const w_guid CLSID_MM_DEV_ENUM = {0xBCDE0395u, 0xE52Fu, 0x467Cu, {0x8Eu, 0x3Du, 0xC4u, 0x57u, 0x92u, 0x91u, 0x69u, 0x2Eu}};
static const w_guid IID_MM_DEV_ENUM = {0xA95664D2u, 0x9614u, 0x4F35u, {0xA7u, 0x46u, 0xDEu, 0x8Du, 0xB6u, 0x36u, 0x17u, 0xE6u}};
static const w_guid IID_AUDIO_CLIENT = {0x1CB9AD4Cu, 0xDBFAu, 0x4C32u, {0xB1u, 0x78u, 0xC2u, 0xF5u, 0x68u, 0xA7u, 0x03u, 0xB2u}};
static const w_guid IID_AUDIO_CAPTURE = {0xC8ADBD64u, 0xE71Eu, 0x48A0u, {0xA4u, 0xDEu, 0x18u, 0x5Cu, 0x39u, 0x5Cu, 0xD3u, 0x17u}};
static const w_guid IID_AUDIO_RENDER = {0xF294ACFCu, 0x3146u, 0x4483u, {0xA7u, 0xBFu, 0xADu, 0xDCu, 0xA7u, 0xC2u, 0x60u, 0xE2u}};
static const w_guid IID_ENDPOINT_VOL = {0x5CDF2C82u, 0x841Eu, 0x4546u, {0x97u, 0x22u, 0x0Cu, 0xF7u, 0x40u, 0x78u, 0x22u, 0x9Au}};
static const w_guid IID_IUNKNOWN = {0x00000000u, 0x0000u, 0x0000u, {0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u}};
static const w_guid IID_IAGILE = {0x94EA2B94u, 0xE9CCu, 0x49E0u, {0xC0u, 0xFFu, 0xEEu, 0x64u, 0xCAu, 0x8Fu, 0x5Bu, 0x90u}};
static const w_guid IID_ACTIVATE_HANDLER = {0x41D949ABu, 0x9862u, 0x444Au, {0x80u, 0xF6u, 0xC2u, 0x61u, 0x33u, 0x4Du, 0xA5u, 0xEBu}};
static const w_propkey PKEY_FRIENDLY_NAME = {
    {0xA45C254Eu, 0xDF1Cu, 0x4EFDu, {0x80u, 0x20u, 0x67u, 0xD1u, 0x46u, 0xA8u, 0x50u, 0xE0u}}, 14u
};

enum {
    W_CLSCTX_ALL = 0x17u,
    W_E_RENDER = 0u,
    W_E_CAPTURE = 1u,
    W_E_CONSOLE = 0u,
    W_DEV_ACTIVE = 1u,
    W_STGM_READ = 0u,
    W_SHAREMODE_SHARED = 0u,
    W_SF_LOOPBACK = 0x00020000u,
    W_SF_EVENT = 0x00040000u,
    W_SF_AUTOCONV = 0x80000000u,
    W_SF_SRC_DEF = 0x08000000u,
    W_BF_SILENT = 0x2u,
    W_VT_LPWSTR = 31u,
    W_VT_BLOB = 65u,
    W_E_NOINTERFACE = 0x80004002u,
    W_HR_RPC_CHANGED = 0x80010106u,
    W_SAMPLE_RATE = 48000u,
    W_FRAME_SAMPLES_10MS = 480u,
    W_BUF_DUR_100NS = 200000u,

    VT_RELEASE = 2,
    VT_ENUM_ENDPOINTS = 3,
    VT_ENUM_DEFAULT = 4,
    VT_ENUM_GET_DEV = 5,
    VT_COLL_COUNT = 3,
    VT_COLL_ITEM = 4,
    VT_DEV_ACTIVATE = 3,
    VT_DEV_OPEN_PROPS = 4,
    VT_DEV_GET_ID = 5,
    VT_PROPS_GET_VAL = 5,
    VT_CLIENT_INIT = 3,
    VT_CLIENT_BUF_SIZE = 4,
    VT_CLIENT_CUR_PAD = 6,
    VT_CLIENT_MIX_FMT = 8,
    VT_CLIENT_START = 10,
    VT_CLIENT_STOP = 11,
    VT_CLIENT_SET_EVENT = 13,
    VT_CLIENT_GET_SVC = 14,
    VT_CAP_GET_BUF = 3,
    VT_CAP_REL_BUF = 4,
    VT_CAP_NEXT_PKT = 5,
    VT_REN_GET_BUF = 3,
    VT_REN_REL_BUF = 4,
    VT_ACT_GET_RESULT = 3,
    VT_VOL_GET_DB = 8,
    VT_VOL_SET_MUTE = 14,
    VT_VOL_GET_MUTE = 15,
};

typedef uint32_t (WINAPI *pfn_co_init)(void *, uint32_t);
typedef void (WINAPI *pfn_co_uninit)(void);
typedef uint32_t (WINAPI *pfn_co_create)(const w_guid *, void *, uint32_t, const w_guid *, void **);
typedef void (WINAPI *pfn_co_free)(void *);
typedef uint32_t (WINAPI *pfn_pv_clear)(w_propvariant *);
typedef HANDLE (WINAPI *pfn_av_set_mm)(LPCWSTR, LPDWORD);
typedef BOOL (WINAPI *pfn_av_rev_mm)(HANDLE);
typedef uint32_t (WINAPI *pfn_act_async)(LPCWSTR, const w_guid *, w_propvariant *, void *, com_obj **);
typedef LSTATUS (WINAPI *pfn_reg_open_w)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY);
typedef LSTATUS (WINAPI *pfn_reg_close)(HKEY);

typedef struct audio_api {
    pfn_co_init co_init;
    pfn_co_uninit co_uninit;
    pfn_co_create co_create;
    pfn_co_free co_free;
    pfn_pv_clear pv_clear;
    pfn_av_set_mm av_set_mm;
    pfn_av_rev_mm av_rev_mm;
    pfn_act_async act_async;
    pfn_reg_open_w reg_open_w;
    pfn_reg_close reg_close;
    int64_t qpc_freq;
} audio_api;

static audio_api g_aapi;
static INIT_ONCE g_aapi_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK audio_api_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    HMODULE ole32 = LoadLibraryW(L"ole32.dll");
    HMODULE avrt = LoadLibraryW(L"avrt.dll");
    HMODULE mmdev = LoadLibraryW(L"mmdevapi.dll");
    HMODULE adv = LoadLibraryW(L"advapi32.dll");
    if (ole32) {
        g_aapi.co_init = (pfn_co_init)(void *)GetProcAddress(ole32, "CoInitializeEx");
        g_aapi.co_uninit = (pfn_co_uninit)(void *)GetProcAddress(ole32, "CoUninitialize");
        g_aapi.co_create = (pfn_co_create)(void *)GetProcAddress(ole32, "CoCreateInstance");
        g_aapi.co_free = (pfn_co_free)(void *)GetProcAddress(ole32, "CoTaskMemFree");
        g_aapi.pv_clear = (pfn_pv_clear)(void *)GetProcAddress(ole32, "PropVariantClear");
    }
    if (avrt) {
        g_aapi.av_set_mm = (pfn_av_set_mm)(void *)GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW");
        g_aapi.av_rev_mm = (pfn_av_rev_mm)(void *)GetProcAddress(avrt, "AvRevertMmThreadCharacteristics");
    }
    if (mmdev) {
        g_aapi.act_async = (pfn_act_async)(void *)GetProcAddress(mmdev, "ActivateAudioInterfaceAsync");
    }
    if (adv) {
        g_aapi.reg_open_w = (pfn_reg_open_w)(void *)GetProcAddress(adv, "RegOpenKeyExW");
        g_aapi.reg_close = (pfn_reg_close)(void *)GetProcAddress(adv, "RegCloseKey");
    }
    LARGE_INTEGER f;
    if (QueryPerformanceFrequency(&f) && f.QuadPart > 0) {
        g_aapi.qpc_freq = (int64_t)f.QuadPart;
    }
    return TRUE;
}

static int ensure_audio_api(uint8_t *err_ptr, size_t err_len) {
    (void)InitOnceExecuteOnce(&g_aapi_once, audio_api_init_cb, NULL, NULL);
    if (!g_aapi.co_init || !g_aapi.co_uninit || !g_aapi.co_create || !g_aapi.co_free) {
        if (err_ptr && err_len > 0) {
            (void)snprintf((char *)err_ptr, err_len, "ole32.dll COM functions unavailable");
        }
        return 0;
    }
    return 1;
}

static int hr_bad(uint32_t hr) {
    return (hr & 0x80000000u) != 0u;
}

static void com_rel(com_obj **o) {
    if (o && *o) {
        typedef uint32_t (WINAPI *pfn_r)(com_obj *);
        (void)((pfn_r)(*o)->vtbl[VT_RELEASE])(*o);
        *o = NULL;
    }
}

static void set_hr_err(uint32_t *hr_out, uint8_t *err_ptr, size_t err_len, const char *op, uint32_t hr) {
    if (hr_out) {
        *hr_out = hr;
    }
    if (err_ptr && err_len > 0) {
        (void)snprintf((char *)err_ptr, err_len, "wasapi %s: HRESULT 0x%08x", op, hr);
    }
}

static int64_t audio_qpc_now_ns(void) {
    if (g_aapi.qpc_freq <= 0) {
        return 0;
    }
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    uint64_t cv = (uint64_t)c.QuadPart;
    uint64_t fv = (uint64_t)g_aapi.qpc_freq;
    return (int64_t)((cv / fv) * 1000000000ULL + ((cv % fv) * 1000000000ULL) / fv);
}

static int com_begin(int *need_uninit, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    *need_uninit = 0;
    uint32_t hr = g_aapi.co_init(NULL, 0u);
    if (hr == W_HR_RPC_CHANGED) {
        return 1;
    }
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "CoInitializeEx", hr);
        return 0;
    }
    *need_uninit = 1;
    return 1;
}

static void com_end(int need_uninit) {
    if (need_uninit) {
        g_aapi.co_uninit();
    }
}

static wchar_t *utf8_to_wide_dup(const uint8_t *src, size_t len) {
    if (!src || len == 0 || len > (size_t)INT_MAX / 2) {
        return NULL;
    }
    int need = MultiByteToWideChar(CP_UTF8, 0, (const char *)src, (int)len, NULL, 0);
    if (need <= 0) {
        return NULL;
    }
    wchar_t *w = (wchar_t *)calloc((size_t)need + 1u, sizeof(wchar_t));
    if (!w) {
        return NULL;
    }
    (void)MultiByteToWideChar(CP_UTF8, 0, (const char *)src, (int)len, w, need);
    w[need] = 0;
    return w;
}

static com_obj *open_mm_device(uint32_t flow, const uint8_t *id_ptr, size_t id_len, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    com_obj *en = NULL;
    uint32_t hr = g_aapi.co_create(&CLSID_MM_DEV_ENUM, NULL, W_CLSCTX_ALL, &IID_MM_DEV_ENUM, (void **)&en);
    if (hr_bad(hr) || !en) {
        set_hr_err(hr_out, err_ptr, err_len, "CoCreateInstance(MMDeviceEnumerator)", hr);
        return NULL;
    }
    com_obj *dev = NULL;
    if (!id_ptr || id_len == 0) {
        typedef uint32_t (WINAPI *pfn_def)(com_obj *, uint32_t, uint32_t, com_obj **);
        hr = ((pfn_def)en->vtbl[VT_ENUM_DEFAULT])(en, flow, W_E_CONSOLE, &dev);
        com_rel(&en);
        if (hr_bad(hr) || !dev) {
            set_hr_err(hr_out, err_ptr, err_len, "GetDefaultAudioEndpoint", hr);
            return NULL;
        }
        return dev;
    }
    wchar_t *wid = utf8_to_wide_dup(id_ptr, id_len);
    if (!wid) {
        com_rel(&en);
        return NULL;
    }
    typedef uint32_t (WINAPI *pfn_get)(com_obj *, LPCWSTR, com_obj **);
    hr = ((pfn_get)en->vtbl[VT_ENUM_GET_DEV])(en, wid, &dev);
    free(wid);
    com_rel(&en);
    if (hr_bad(hr) || !dev) {
        set_hr_err(hr_out, err_ptr, err_len, "GetDevice", hr);
        return NULL;
    }
    return dev;
}

static com_obj *activate_iface(com_obj *dev, const w_guid *iid, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    com_obj *obj = NULL;
    typedef uint32_t (WINAPI *pfn_act)(com_obj *, const w_guid *, uint32_t, void *, void **);
    uint32_t hr = ((pfn_act)dev->vtbl[VT_DEV_ACTIVATE])(dev, iid, W_CLSCTX_ALL, NULL, (void **)&obj);
    if (hr_bad(hr) || !obj) {
        set_hr_err(hr_out, err_ptr, err_len, "IMMDevice::Activate", hr);
        return NULL;
    }
    return obj;
}

static void dev_id_and_name(com_obj *dev, char *id_buf, size_t id_cap, char *name_buf, size_t name_cap) {
    id_buf[0] = '\0';
    name_buf[0] = '\0';
    wchar_t *wid = NULL;
    typedef uint32_t (WINAPI *pfn_gid)(com_obj *, wchar_t **);
    if (!hr_bad(((pfn_gid)dev->vtbl[VT_DEV_GET_ID])(dev, &wid)) && wid) {
        (void)WideCharToMultiByte(CP_UTF8, 0, wid, -1, id_buf, (int)id_cap, NULL, NULL);
        id_buf[id_cap - 1] = '\0';
        g_aapi.co_free(wid);
    }
    com_obj *props = NULL;
    typedef uint32_t (WINAPI *pfn_op)(com_obj *, uint32_t, com_obj **);
    if (hr_bad(((pfn_op)dev->vtbl[VT_DEV_OPEN_PROPS])(dev, W_STGM_READ, &props)) || !props) {
        return;
    }
    w_propvariant pv;
    memset(&pv, 0, sizeof(pv));
    typedef uint32_t (WINAPI *pfn_gv)(com_obj *, const w_propkey *, w_propvariant *);
    if (!hr_bad(((pfn_gv)props->vtbl[VT_PROPS_GET_VAL])(props, &PKEY_FRIENDLY_NAME, &pv))) {
        if (pv.vt == W_VT_LPWSTR && pv.val != 0) {
            (void)WideCharToMultiByte(CP_UTF8, 0, (LPCWSTR)pv.val, -1, name_buf, (int)name_cap, NULL, NULL);
            name_buf[name_cap - 1] = '\0';
        }
        if (g_aapi.pv_clear) {
            (void)g_aapi.pv_clear(&pv);
        }
    }
    com_rel(&props);
}

static int32_t read_endpoint_locked(
    const uint8_t *id_ptr, size_t id_len, planck_winio_endpoint_state_t *st,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    memset(st, 0, sizeof(*st));
    com_obj *dev = open_mm_device(W_E_RENDER, id_ptr, id_len, hr_out, err_ptr, err_len);
    if (!dev) {
        return PLANCK_WIN_ERR_HRESULT;
    }
    com_obj *client = activate_iface(dev, &IID_AUDIO_CLIENT, hr_out, err_ptr, err_len);
    if (!client) {
        com_rel(&dev);
        return PLANCK_WIN_ERR_HRESULT;
    }
    w_waveformatex *fmt = NULL;
    typedef uint32_t (WINAPI *pfn_mix)(com_obj *, w_waveformatex **);
    uint32_t hr = ((pfn_mix)client->vtbl[VT_CLIENT_MIX_FMT])(client, &fmt);
    com_rel(&client);
    if (hr_bad(hr) || !fmt) {
        com_rel(&dev);
        set_hr_err(hr_out, err_ptr, err_len, "GetMixFormat", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    st->channels = fmt->channels;
    st->sample_rate = fmt->samples_per_sec;
    g_aapi.co_free(fmt);

    com_obj *vol = activate_iface(dev, &IID_ENDPOINT_VOL, hr_out, err_ptr, err_len);
    com_rel(&dev);
    if (!vol) {
        return PLANCK_WIN_ERR_HRESULT;
    }
    typedef uint32_t (WINAPI *pfn_gdb)(com_obj *, float *);
    typedef uint32_t (WINAPI *pfn_gm)(com_obj *, int32_t *);
    int32_t muted = 0;
    (void)((pfn_gdb)vol->vtbl[VT_VOL_GET_DB])(vol, &st->level_db);
    (void)((pfn_gm)vol->vtbl[VT_VOL_GET_MUTE])(vol, &muted);
    st->muted = muted ? 1u : 0u;
    com_rel(&vol);
    return PLANCK_WIN_OK;
}

static int32_t set_mute_locked(
    const uint8_t *id_ptr, size_t id_len, uint32_t mute,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    com_obj *dev = open_mm_device(W_E_RENDER, id_ptr, id_len, hr_out, err_ptr, err_len);
    if (!dev) {
        return PLANCK_WIN_ERR_HRESULT;
    }
    com_obj *vol = activate_iface(dev, &IID_ENDPOINT_VOL, hr_out, err_ptr, err_len);
    com_rel(&dev);
    if (!vol) {
        return PLANCK_WIN_ERR_HRESULT;
    }
    typedef uint32_t (WINAPI *pfn_sm)(com_obj *, int32_t, const w_guid *);
    uint32_t hr = ((pfn_sm)vol->vtbl[VT_VOL_SET_MUTE])(vol, mute ? 1 : 0, NULL);
    com_rel(&vol);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "SetMute", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    return PLANCK_WIN_OK;
}

#endif /* _WIN32 */
#endif /* PLANCK_WIN_AUDIO_COM_WIN_H */
