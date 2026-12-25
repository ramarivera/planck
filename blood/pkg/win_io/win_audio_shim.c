/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows C11 runtime-loaded WASAPI audio shim (capture, render sink, devices, */
/* Toolhelp32 running apps, PlanckVAD registry check, and output mute guard). */

#include "win_io_shim.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>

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
    uint32_t hr = g_aapi.co_init(NULL, 0u /* COINIT_MULTITHREADED */);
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

static void append_str(char **buf, size_t *len, size_t *cap, const char *s) {
    size_t sl = strlen(s);
    if (*len + sl + 1 > *cap) {
        size_t ncap = (*cap == 0) ? 1024u : (*cap * 2u);
        while (ncap < *len + sl + 1) {
            ncap *= 2u;
        }
        char *nb = (char *)realloc(*buf, ncap);
        if (!nb) {
            return;
        }
        *buf = nb;
        *cap = ncap;
    }
    memcpy(*buf + *len, s, sl);
    *len += sl;
    (*buf)[*len] = '\0';
}

int32_t planck_win_audio_list_devices(
    uint32_t is_input, uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    if (needed_out) {
        *needed_out = 0;
    }
    if (!ensure_audio_api(err_ptr, err_len)) {
        return PLANCK_WIN_ERR_BACKEND;
    }
    int need_uninit = 0;
    uint32_t hr = 0;
    if (!com_begin(&need_uninit, &hr, err_ptr, err_len)) {
        return PLANCK_WIN_ERR_HRESULT;
    }
    uint32_t flow = is_input ? W_E_CAPTURE : W_E_RENDER;
    char def_id[256];
    char dummy_name[256];
    def_id[0] = '\0';
    com_obj *def_dev = open_mm_device(flow, NULL, 0, NULL, NULL, 0);
    if (def_dev) {
        dev_id_and_name(def_dev, def_id, sizeof(def_id), dummy_name, sizeof(dummy_name));
        com_rel(&def_dev);
    }

    com_obj *en = NULL;
    hr = g_aapi.co_create(&CLSID_MM_DEV_ENUM, NULL, W_CLSCTX_ALL, &IID_MM_DEV_ENUM, (void **)&en);
    if (hr_bad(hr) || !en) {
        com_end(need_uninit);
        set_hr_err(NULL, err_ptr, err_len, "CoCreateInstance", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    com_obj *coll = NULL;
    typedef uint32_t (WINAPI *pfn_enum)(com_obj *, uint32_t, uint32_t, com_obj **);
    hr = ((pfn_enum)en->vtbl[VT_ENUM_ENDPOINTS])(en, flow, W_DEV_ACTIVE, &coll);
    com_rel(&en);
    if (hr_bad(hr) || !coll) {
        com_end(need_uninit);
        set_hr_err(NULL, err_ptr, err_len, "EnumAudioEndpoints", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    uint32_t count = 0;
    typedef uint32_t (WINAPI *pfn_cnt)(com_obj *, uint32_t *);
    typedef uint32_t (WINAPI *pfn_item)(com_obj *, uint32_t, com_obj **);
    (void)((pfn_cnt)coll->vtbl[VT_COLL_COUNT])(coll, &count);

    char *acc = NULL;
    size_t acc_len = 0;
    size_t acc_cap = 0;
    for (uint32_t i = 0; i < count; i++) {
        com_obj *dev = NULL;
        if (hr_bad(((pfn_item)coll->vtbl[VT_COLL_ITEM])(coll, i, &dev)) || !dev) {
            continue;
        }
        char id[256];
        char name[256];
        dev_id_and_name(dev, id, sizeof(id), name, sizeof(name));
        com_rel(&dev);
        if (id[0] != '\0') {
            int is_def = (def_id[0] != '\0' && strcmp(id, def_id) == 0) ? 1 : 0;
            append_str(&acc, &acc_len, &acc_cap, is_def ? "1\t" : "0\t");
            append_str(&acc, &acc_len, &acc_cap, id);
            append_str(&acc, &acc_len, &acc_cap, "\t");
            append_str(&acc, &acc_len, &acc_cap, name);
            append_str(&acc, &acc_len, &acc_cap, "\n");
        }
    }
    com_rel(&coll);
    com_end(need_uninit);

    if (needed_out) {
        *needed_out = acc_len + 1;
    }
    if (!out_ptr || out_len < acc_len + 1) {
        free(acc);
        return PLANCK_WIN_ERR_TOO_LARGE;
    }
    if (acc && acc_len > 0) {
        memcpy(out_ptr, acc, acc_len);
    }
    out_ptr[acc_len] = 0;
    free(acc);
    return PLANCK_WIN_OK;
}

int32_t planck_win_audio_running_apps(
    uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    if (needed_out) {
        *needed_out = 0;
    }
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        if (err_ptr && err_len > 0) {
            (void)snprintf((char *)err_ptr, err_len, "CreateToolhelp32Snapshot failed (%lu)", (unsigned long)GetLastError());
        }
        return PLANCK_WIN_ERR_WIN32;
    }
    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof(pe));
    pe.dwSize = sizeof(pe);
    char *acc = NULL;
    size_t acc_len = 0;
    size_t acc_cap = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID != 0 && pe.szExeFile[0] != 0) {
                char utf8[512];
                utf8[0] = '\0';
                (void)WideCharToMultiByte(CP_UTF8, 0, pe.szExeFile, -1, utf8, (int)sizeof(utf8), NULL, NULL);
                utf8[sizeof(utf8) - 1] = '\0';
                char line[600];
                (void)snprintf(line, sizeof(line), "%lu\t%s\n", (unsigned long)pe.th32ProcessID, utf8);
                append_str(&acc, &acc_len, &acc_cap, line);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    if (needed_out) {
        *needed_out = acc_len + 1;
    }
    if (!out_ptr || out_len < acc_len + 1) {
        free(acc);
        return PLANCK_WIN_ERR_TOO_LARGE;
    }
    if (acc && acc_len > 0) {
        memcpy(out_ptr, acc, acc_len);
    }
    out_ptr[acc_len] = 0;
    free(acc);
    return PLANCK_WIN_OK;
}

int32_t planck_win_audio_planck_driver_installed(
    uint32_t *installed_out, uint8_t *err_ptr, size_t err_len) {
    if (installed_out) {
        *installed_out = 0;
    }
    (void)InitOnceExecuteOnce(&g_aapi_once, audio_api_init_cb, NULL, NULL);
    if (!g_aapi.reg_open_w || !g_aapi.reg_close) {
        if (err_ptr && err_len > 0) {
            (void)snprintf((char *)err_ptr, err_len, "advapi32.dll registry APIs unavailable");
        }
        return PLANCK_WIN_ERR_BACKEND;
    }
    HKEY k = NULL;
    LSTATUS st = g_aapi.reg_open_w(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\PlanckVAD", 0, KEY_QUERY_VALUE, &k);
    if (st == ERROR_SUCCESS && k) {
        (void)g_aapi.reg_close(k);
        if (installed_out) {
            *installed_out = 1;
        }
    }
    return PLANCK_WIN_OK;
}

static int32_t read_endpoint_locked(
    const uint8_t *id_ptr, size_t id_len, planck_win_endpoint_state_t *st,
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

int32_t planck_win_audio_read_endpoint(
    const uint8_t *id_ptr, size_t id_len, planck_win_endpoint_state_t *state_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (!state_out) {
        return PLANCK_WIN_ERR_INVALID;
    }
    if (!ensure_audio_api(err_ptr, err_len)) {
        return PLANCK_WIN_ERR_BACKEND;
    }
    int need_uninit = 0;
    if (!com_begin(&need_uninit, hr_out, err_ptr, err_len)) {
        return PLANCK_WIN_ERR_HRESULT;
    }
    int32_t rc = read_endpoint_locked(id_ptr, id_len, state_out, hr_out, err_ptr, err_len);
    com_end(need_uninit);
    return rc;
}

int32_t planck_win_audio_mute_default_output(
    uint8_t *id_out, size_t id_cap, size_t *id_len_out, uint32_t *was_muted_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (id_len_out) {
        *id_len_out = 0;
    }
    if (was_muted_out) {
        *was_muted_out = 0;
    }
    if (!ensure_audio_api(err_ptr, err_len)) {
        return PLANCK_WIN_ERR_BACKEND;
    }
    int need_uninit = 0;
    if (!com_begin(&need_uninit, hr_out, err_ptr, err_len)) {
        return PLANCK_WIN_ERR_HRESULT;
    }
    com_obj *dev = open_mm_device(W_E_RENDER, NULL, 0, hr_out, err_ptr, err_len);
    if (!dev) {
        com_end(need_uninit);
        return PLANCK_WIN_ERR_HRESULT;
    }
    char id[256];
    char name[256];
    dev_id_and_name(dev, id, sizeof(id), name, sizeof(name));
    com_rel(&dev);
    size_t idl = strlen(id);
    planck_win_endpoint_state_t st;
    int32_t rc = read_endpoint_locked((const uint8_t *)id, idl, &st, hr_out, err_ptr, err_len);
    if (rc == PLANCK_WIN_OK) {
        rc = set_mute_locked((const uint8_t *)id, idl, 1u, hr_out, err_ptr, err_len);
    }
    com_end(need_uninit);
    if (rc != PLANCK_WIN_OK) {
        return rc;
    }
    if (was_muted_out) {
        *was_muted_out = st.muted;
    }
    if (id_out && id_cap > 0) {
        size_t cp = (idl < id_cap - 1) ? idl : (id_cap - 1);
        memcpy(id_out, id, cp);
        id_out[cp] = 0;
        if (id_len_out) {
            *id_len_out = cp;
        }
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_audio_set_mute(
    const uint8_t *id_ptr, size_t id_len, uint32_t mute,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (!ensure_audio_api(err_ptr, err_len)) {
        return PLANCK_WIN_ERR_BACKEND;
    }
    int need_uninit = 0;
    if (!com_begin(&need_uninit, hr_out, err_ptr, err_len)) {
        return PLANCK_WIN_ERR_HRESULT;
    }
    int32_t rc = set_mute_locked(id_ptr, id_len, mute, hr_out, err_ptr, err_len);
    com_end(need_uninit);
    return rc;
}

/* --- Process Loopback COM Completion Handler --- */
typedef struct act_handler {
    void **vtbl;
    HANDLE ev;
    LONG refs;
} act_handler;

static uint32_t WINAPI act_qi(act_handler *self, const w_guid *riid, void **ppv) {
    if (!riid || !ppv) {
        return W_E_NOINTERFACE;
    }
    if (memcmp(riid, &IID_IUNKNOWN, sizeof(w_guid)) == 0 ||
        memcmp(riid, &IID_IAGILE, sizeof(w_guid)) == 0 ||
        memcmp(riid, &IID_ACTIVATE_HANDLER, sizeof(w_guid)) == 0) {
        InterlockedIncrement(&self->refs);
        *ppv = self;
        return 0;
    }
    *ppv = NULL;
    return W_E_NOINTERFACE;
}

static uint32_t WINAPI act_addref(act_handler *self) {
    return (uint32_t)InterlockedIncrement(&self->refs);
}

static uint32_t WINAPI act_release(act_handler *self) {
    LONG n = InterlockedDecrement(&self->refs);
    if (n == 0) {
        if (self->ev) {
            CloseHandle(self->ev);
        }
        free(self);
    }
    return (uint32_t)n;
}

static uint32_t WINAPI act_completed(act_handler *self, void *op) {
    (void)op;
    if (self && self->ev) {
        SetEvent(self->ev);
    }
    return 0;
}

static void *g_act_vtbl[4] = {
    (void *)act_qi,
    (void *)act_addref,
    (void *)act_release,
    (void *)act_completed,
};

static com_obj *activate_process_loopback(uint32_t pid) {
    if (!g_aapi.act_async) {
        return NULL;
    }
    act_handler *h = (act_handler *)calloc(1, sizeof(*h));
    if (!h) {
        return NULL;
    }
    h->vtbl = g_act_vtbl;
    h->refs = 1;
    h->ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!h->ev) {
        free(h);
        return NULL;
    }
    w_activation_params params;
    params.activation_type = 1u;
    params.target_pid = pid;
    params.loopback_mode = 1u;
    w_propvariant pv;
    memset(&pv, 0, sizeof(pv));
    pv.vt = W_VT_BLOB;
    pv.val = sizeof(params);
    pv.ptr = &params;

    com_obj *op = NULL;
    uint32_t hr = g_aapi.act_async(L"VAD\\Process_Loopback", &IID_AUDIO_CLIENT, &pv, h, &op);
    if (hr_bad(hr) || !op) {
        (void)act_release(h);
        return NULL;
    }
    DWORD w = WaitForSingleObject(h->ev, 5000u);
    (void)act_release(h);
    if (w != WAIT_OBJECT_0) {
        com_rel(&op);
        return NULL;
    }
    uint32_t act_hr = 0;
    com_obj *client = NULL;
    typedef uint32_t (WINAPI *pfn_res)(com_obj *, uint32_t *, com_obj **);
    hr = ((pfn_res)op->vtbl[VT_ACT_GET_RESULT])(op, &act_hr, &client);
    com_rel(&op);
    if (hr_bad(hr) || hr_bad(act_hr) || !client) {
        com_rel(&client);
        return NULL;
    }
    return client;
}

/* --- WASAPI Capturer --- */
typedef struct win_capture_ctx {
    com_obj *client;
    com_obj *capture;
    HANDLE event;
    HANDLE mmcss;
    uint32_t channels;
    uint32_t mode;
    int need_uninit;
    volatile LONG stopped;
    int64_t last_data_ns;
} win_capture_ctx;

void *planck_win_audio_capture_open(
    uint32_t is_mic, uint32_t endpoint_only, const uint8_t *id_ptr, size_t id_len,
    uint32_t *mode_out, uint32_t *channels_out, int32_t *err_code_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (!ensure_audio_api(err_ptr, err_len)) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        return NULL;
    }
    win_capture_ctx *c = (win_capture_ctx *)calloc(1, sizeof(*c));
    if (!c) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }
    if (!com_begin(&c->need_uninit, hr_out, err_ptr, err_len)) {
        free(c);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_HRESULT;
        }
        return NULL;
    }

    int loopback = 0;
    if (is_mic) {
        com_obj *dev = open_mm_device(W_E_CAPTURE, id_ptr, id_len, hr_out, err_ptr, err_len);
        if (dev) {
            c->client = activate_iface(dev, &IID_AUDIO_CLIENT, hr_out, err_ptr, err_len);
            com_rel(&dev);
        }
        c->mode = PLANCK_WIN_CAP_MODE_MICROPHONE;
        c->channels = 1u;
    } else {
        loopback = 1;
        c->channels = 2u;
        if (!endpoint_only && (!id_ptr || id_len == 0)) {
            c->client = activate_process_loopback(GetCurrentProcessId());
            if (c->client) {
                c->mode = PLANCK_WIN_CAP_MODE_PROCESS_LOOPBACK;
            }
        }
        if (!c->client) {
            com_obj *dev = open_mm_device(W_E_RENDER, id_ptr, id_len, hr_out, err_ptr, err_len);
            if (dev) {
                c->client = activate_iface(dev, &IID_AUDIO_CLIENT, hr_out, err_ptr, err_len);
                com_rel(&dev);
            }
            c->mode = PLANCK_WIN_CAP_MODE_ENDPOINT_LOOPBACK;
        }
    }
    if (!c->client) {
        com_end(c->need_uninit);
        free(c);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_HRESULT;
        }
        return NULL;
    }

    w_waveformatex fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.format_tag = 1u;
    fmt.channels = (uint16_t)c->channels;
    fmt.samples_per_sec = W_SAMPLE_RATE;
    fmt.block_align = (uint16_t)(c->channels * 2u);
    fmt.avg_bytes_per_sec = W_SAMPLE_RATE * c->channels * 2u;
    fmt.bits_per_sample = 16u;

    uint32_t flags = W_SF_EVENT | W_SF_AUTOCONV | W_SF_SRC_DEF | (loopback ? W_SF_LOOPBACK : 0u);
    typedef uint32_t (WINAPI *pfn_init)(com_obj *, uint32_t, uint32_t, int64_t, int64_t, const w_waveformatex *, const w_guid *);
    uint32_t hr = ((pfn_init)c->client->vtbl[VT_CLIENT_INIT])(c->client, W_SHAREMODE_SHARED, flags, (int64_t)W_BUF_DUR_100NS, 0, &fmt, NULL);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "IAudioClient::Initialize", hr);
        goto fail_cap;
    }
    c->event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!c->event) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        goto fail_cap;
    }
    typedef uint32_t (WINAPI *pfn_se)(com_obj *, HANDLE);
    hr = ((pfn_se)c->client->vtbl[VT_CLIENT_SET_EVENT])(c->client, c->event);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "SetEventHandle", hr);
        goto fail_cap;
    }
    typedef uint32_t (WINAPI *pfn_gs)(com_obj *, const w_guid *, void **);
    hr = ((pfn_gs)c->client->vtbl[VT_CLIENT_GET_SVC])(c->client, &IID_AUDIO_CAPTURE, (void **)&c->capture);
    if (hr_bad(hr) || !c->capture) {
        set_hr_err(hr_out, err_ptr, err_len, "GetService(IAudioCaptureClient)", hr);
        goto fail_cap;
    }
    if (g_aapi.av_set_mm) {
        DWORD task = 0;
        c->mmcss = g_aapi.av_set_mm(L"Pro Audio", &task);
    }
    typedef uint32_t (WINAPI *pfn_start)(com_obj *);
    hr = ((pfn_start)c->client->vtbl[VT_CLIENT_START])(c->client);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "Start", hr);
        goto fail_cap;
    }
    c->last_data_ns = audio_qpc_now_ns();
    if (mode_out) {
        *mode_out = c->mode;
    }
    if (channels_out) {
        *channels_out = c->channels;
    }
    return c;

fail_cap:
    if (c->mmcss && g_aapi.av_rev_mm) {
        (void)g_aapi.av_rev_mm(c->mmcss);
    }
    com_rel(&c->capture);
    if (c->event) {
        CloseHandle(c->event);
    }
    com_rel(&c->client);
    com_end(c->need_uninit);
    free(c);
    if (err_code_out && *err_code_out == 0) {
        *err_code_out = PLANCK_WIN_ERR_HRESULT;
    }
    return NULL;
}

int32_t planck_win_audio_capture_read(
    void *ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint32_t timeout_ms, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (!ctx || !pcm_ptr || pcm_len == 0) {
        return PLANCK_WIN_ERR_INVALID;
    }
    win_capture_ctx *c = (win_capture_ctx *)ctx;
    if (InterlockedCompareExchange(&c->stopped, 0, 0) != 0) {
        return PLANCK_WIN_ERR_CLOSED;
    }
    DWORD wait_ms = (timeout_ms > 0u) ? timeout_ms : 10u;
    (void)WaitForSingleObject(c->event, wait_ms);
    if (InterlockedCompareExchange(&c->stopped, 0, 0) != 0) {
        return PLANCK_WIN_ERR_CLOSED;
    }
    uint32_t pkt = 0;
    typedef uint32_t (WINAPI *pfn_np)(com_obj *, uint32_t *);
    uint32_t hr = ((pfn_np)c->capture->vtbl[VT_CAP_NEXT_PKT])(c->capture, &pkt);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "GetNextPacketSize", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    if (pkt == 0) {
        int64_t now = audio_qpc_now_ns();
        if (c->last_data_ns + 20000000LL <= now) {
            size_t sil = (size_t)W_FRAME_SAMPLES_10MS * c->channels;
            if (sil > pcm_len) {
                sil = pcm_len;
            }
            memset(pcm_ptr, 0, sil * sizeof(int16_t));
            c->last_data_ns += 10000000LL;
            if (pts_ns_out) {
                *pts_ns_out = c->last_data_ns;
            }
            return (int32_t)sil;
        }
        return 0;
    }
    uint8_t *data = NULL;
    uint32_t frames = 0;
    uint32_t flags = 0;
    uint64_t dev_pos = 0;
    uint64_t qpc_pos = 0;
    typedef uint32_t (WINAPI *pfn_gb)(com_obj *, uint8_t **, uint32_t *, uint32_t *, uint64_t *, uint64_t *);
    typedef uint32_t (WINAPI *pfn_rb)(com_obj *, uint32_t);
    hr = ((pfn_gb)c->capture->vtbl[VT_CAP_GET_BUF])(c->capture, &data, &frames, &flags, &dev_pos, &qpc_pos);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "GetBuffer", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    size_t samples = (size_t)frames * c->channels;
    size_t copy_n = (samples <= pcm_len) ? samples : pcm_len;
    if ((flags & W_BF_SILENT) != 0 || !data) {
        memset(pcm_ptr, 0, copy_n * sizeof(int16_t));
    } else {
        memcpy(pcm_ptr, data, copy_n * sizeof(int16_t));
    }
    (void)((pfn_rb)c->capture->vtbl[VT_CAP_REL_BUF])(c->capture, frames);
    int64_t now = audio_qpc_now_ns();
    c->last_data_ns = now;
    if (pts_ns_out) {
        *pts_ns_out = (qpc_pos != 0) ? (int64_t)(qpc_pos * 100ULL) : now;
    }
    if (copy_n > (size_t)INT32_MAX) {
        copy_n = (size_t)INT32_MAX;
    }
    return (int32_t)copy_n;
}

void planck_win_audio_capture_stop(void *ctx) {
    if (!ctx) {
        return;
    }
    win_capture_ctx *c = (win_capture_ctx *)ctx;
    InterlockedExchange(&c->stopped, 1);
    if (c->event) {
        SetEvent(c->event);
    }
}

void planck_win_audio_capture_close(void *ctx) {
    if (!ctx) {
        return;
    }
    win_capture_ctx *c = (win_capture_ctx *)ctx;
    planck_win_audio_capture_stop(c);
    if (c->client) {
        typedef uint32_t (WINAPI *pfn_stop)(com_obj *);
        (void)((pfn_stop)c->client->vtbl[VT_CLIENT_STOP])(c->client);
    }
    if (c->mmcss && g_aapi.av_rev_mm) {
        (void)g_aapi.av_rev_mm(c->mmcss);
    }
    com_rel(&c->capture);
    if (c->event) {
        CloseHandle(c->event);
    }
    com_rel(&c->client);
    com_end(c->need_uninit);
    free(c);
}

/* --- WASAPI Float32 Render Sink (background render thread + ring buffer) --- */
typedef struct win_sink_ctx {
    CRITICAL_SECTION cs;
    int16_t *ring;
    size_t ring_cap;
    size_t ring_head;
    size_t ring_count;
    uint64_t dropped;
    uint32_t channels;
    uint32_t is_mic;
    float input_gain_db;
    char device_id[256];
    HANDLE ready_ev;
    HANDLE stop_ev;
    HANDLE thread;
    int ready_ok;
    int32_t open_rc;
    uint32_t open_hr;
    char open_err[256];
    volatile LONG stopped;
} win_sink_ctx;

static DWORD WINAPI sink_render_thread(LPVOID param) {
    win_sink_ctx *s = (win_sink_ctx *)param;
    int need_uninit = 0;
    if (!com_begin(&need_uninit, &s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err))) {
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        SetEvent(s->ready_ev);
        return 0;
    }
    int unmuted = 0;
    size_t idl = strlen(s->device_id);
    if (s->is_mic && idl > 0) {
        planck_win_endpoint_state_t st;
        if (read_endpoint_locked((const uint8_t *)s->device_id, idl, &st, NULL, NULL, 0) == PLANCK_WIN_OK && st.muted) {
            if (set_mute_locked((const uint8_t *)s->device_id, idl, 0u, NULL, NULL, 0) == PLANCK_WIN_OK) {
                unmuted = 1;
            }
        }
    }
    float gain = (s->is_mic && s->input_gain_db > 0.0f) ? (float)pow(10.0, -(double)s->input_gain_db / 20.0) : 1.0f;
    com_obj *dev = open_mm_device(W_E_RENDER, (const uint8_t *)s->device_id, idl, &s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err));
    com_obj *client = dev ? activate_iface(dev, &IID_AUDIO_CLIENT, &s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err)) : NULL;
    com_rel(&dev);
    if (!client) {
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        goto sink_exit;
    }

    w_waveformatex fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.format_tag = 3u; /* IEEE_FLOAT */
    fmt.channels = (uint16_t)s->channels;
    fmt.samples_per_sec = W_SAMPLE_RATE;
    fmt.block_align = (uint16_t)(s->channels * 4u);
    fmt.avg_bytes_per_sec = W_SAMPLE_RATE * s->channels * 4u;
    fmt.bits_per_sample = 32u;

    typedef uint32_t (WINAPI *pfn_init)(com_obj *, uint32_t, uint32_t, int64_t, int64_t, const w_waveformatex *, const w_guid *);
    uint32_t hr = ((pfn_init)client->vtbl[VT_CLIENT_INIT])(client, W_SHAREMODE_SHARED, W_SF_EVENT | W_SF_AUTOCONV | W_SF_SRC_DEF, (int64_t)W_BUF_DUR_100NS, 0, &fmt, NULL);
    if (hr_bad(hr)) {
        set_hr_err(&s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err), "Initialize", hr);
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        goto sink_exit;
    }
    uint32_t buf_frames = 0;
    typedef uint32_t (WINAPI *pfn_u32)(com_obj *, uint32_t *);
    hr = ((pfn_u32)client->vtbl[VT_CLIENT_BUF_SIZE])(client, &buf_frames);
    if (hr_bad(hr) || buf_frames == 0) {
        set_hr_err(&s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err), "GetBufferSize", hr);
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        goto sink_exit;
    }
    HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!ev) {
        s->open_rc = PLANCK_WIN_ERR_WIN32;
        goto sink_exit;
    }
    typedef uint32_t (WINAPI *pfn_se)(com_obj *, HANDLE);
    hr = ((pfn_se)client->vtbl[VT_CLIENT_SET_EVENT])(client, ev);
    com_obj *render = NULL;
    typedef uint32_t (WINAPI *pfn_gs)(com_obj *, const w_guid *, void **);
    if (!hr_bad(hr)) {
        hr = ((pfn_gs)client->vtbl[VT_CLIENT_GET_SVC])(client, &IID_AUDIO_RENDER, (void **)&render);
    }
    if (hr_bad(hr) || !render) {
        set_hr_err(&s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err), "GetService(IAudioRenderClient)", hr);
        CloseHandle(ev);
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        goto sink_exit;
    }
    HANDLE mmcss = NULL;
    if (g_aapi.av_set_mm) {
        DWORD task = 0;
        mmcss = g_aapi.av_set_mm(L"Pro Audio", &task);
    }
    typedef uint32_t (WINAPI *pfn_void)(com_obj *);
    hr = ((pfn_void)client->vtbl[VT_CLIENT_START])(client);
    if (hr_bad(hr)) {
        set_hr_err(&s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err), "Start", hr);
        if (mmcss && g_aapi.av_rev_mm) {
            (void)g_aapi.av_rev_mm(mmcss);
        }
        com_rel(&render);
        CloseHandle(ev);
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        goto sink_exit;
    }
    s->ready_ok = 1;
    SetEvent(s->ready_ev);

    HANDLE waits[2] = {s->stop_ev, ev};
    while (WaitForMultipleObjects(2, waits, FALSE, 10u) != WAIT_OBJECT_0) {
        uint32_t padding = 0;
        if (hr_bad(((pfn_u32)client->vtbl[VT_CLIENT_CUR_PAD])(client, &padding))) {
            break;
        }
        EnterCriticalSection(&s->cs);
        uint32_t queued_frames = (uint32_t)(s->ring_count / s->channels);
        uint32_t avail = (buf_frames > padding) ? (buf_frames - padding) : 0u;
        uint32_t frames = (avail < queued_frames) ? avail : queued_frames;
        LeaveCriticalSection(&s->cs);
        if (frames == 0) {
            continue;
        }
        float *out_f = NULL;
        typedef uint32_t (WINAPI *pfn_rgb)(com_obj *, uint32_t, uint8_t **);
        typedef uint32_t (WINAPI *pfn_rrb)(com_obj *, uint32_t, uint32_t);
        if (hr_bad(((pfn_rgb)render->vtbl[VT_REN_GET_BUF])(render, frames, (uint8_t **)&out_f)) || !out_f) {
            break;
        }
        size_t need = (size_t)frames * s->channels;
        EnterCriticalSection(&s->cs);
        size_t take = (need < s->ring_count) ? need : s->ring_count;
        for (size_t i = 0; i < take; i++) {
            int16_t v = s->ring[s->ring_head];
            s->ring_head = (s->ring_head + 1u) % s->ring_cap;
            out_f[i] = ((float)v / 32768.0f) * gain;
        }
        s->ring_count -= take;
        LeaveCriticalSection(&s->cs);
        for (size_t i = take; i < need; i++) {
            out_f[i] = 0.0f;
        }
        if (hr_bad(((pfn_rrb)render->vtbl[VT_REN_REL_BUF])(render, frames, 0u))) {
            break;
        }
    }
    (void)((pfn_void)client->vtbl[VT_CLIENT_STOP])(client);
    if (mmcss && g_aapi.av_rev_mm) {
        (void)g_aapi.av_rev_mm(mmcss);
    }
    com_rel(&render);
    CloseHandle(ev);

sink_exit:
    InterlockedExchange(&s->stopped, 1);
    com_rel(&client);
    if (unmuted) {
        (void)set_mute_locked((const uint8_t *)s->device_id, idl, 1u, NULL, NULL, 0);
    }
    com_end(need_uninit);
    if (!s->ready_ok) {
        SetEvent(s->ready_ev);
    }
    return 0;
}

void *planck_win_audio_sink_open(
    const uint8_t *id_ptr, size_t id_len, uint32_t channels, uint32_t is_mic,
    float input_gain_db, uint32_t max_queue_ms, int32_t *err_code_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (channels == 0 || channels > 8u) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_INVALID;
        }
        return NULL;
    }
    if (!ensure_audio_api(err_ptr, err_len)) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        return NULL;
    }
    win_sink_ctx *s = (win_sink_ctx *)calloc(1, sizeof(*s));
    if (!s) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }
    uint32_t q_ms = (max_queue_ms > 0u) ? max_queue_ms : 60u;
    if (q_ms > 5000u) {
        q_ms = 5000u;
    }
    s->ring_cap = (size_t)((W_SAMPLE_RATE / 1000u) * q_ms) * channels;
    s->ring = (int16_t *)calloc(s->ring_cap, sizeof(int16_t));
    if (!s->ring) {
        free(s);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }
    InitializeCriticalSection(&s->cs);
    s->channels = channels;
    s->is_mic = is_mic;
    s->input_gain_db = input_gain_db;
    if (id_ptr && id_len > 0) {
        size_t cp = (id_len < sizeof(s->device_id) - 1) ? id_len : (sizeof(s->device_id) - 1);
        memcpy(s->device_id, id_ptr, cp);
        s->device_id[cp] = '\0';
    }
    s->ready_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    s->stop_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!s->ready_ev || !s->stop_ev) {
        if (s->ready_ev) {
            CloseHandle(s->ready_ev);
        }
        if (s->stop_ev) {
            CloseHandle(s->stop_ev);
        }
        DeleteCriticalSection(&s->cs);
        free(s->ring);
        free(s);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        return NULL;
    }
    s->thread = CreateThread(NULL, 0, sink_render_thread, s, 0, NULL);
    if (!s->thread) {
        CloseHandle(s->ready_ev);
        CloseHandle(s->stop_ev);
        DeleteCriticalSection(&s->cs);
        free(s->ring);
        free(s);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        return NULL;
    }
    (void)WaitForSingleObject(s->ready_ev, INFINITE);
    if (!s->ready_ok) {
        if (err_code_out) {
            *err_code_out = s->open_rc ? s->open_rc : PLANCK_WIN_ERR_BACKEND;
        }
        if (hr_out) {
            *hr_out = s->open_hr;
        }
        if (err_ptr && err_len > 0) {
            size_t el = strlen(s->open_err);
            if (el >= err_len) {
                el = err_len - 1;
            }
            memcpy(err_ptr, s->open_err, el);
            err_ptr[el] = 0;
        }
        planck_win_audio_sink_close(s);
        return NULL;
    }
    return s;
}

int32_t planck_win_audio_sink_write(
    void *ctx, const int16_t *pcm_ptr, size_t pcm_len,
    uint8_t *err_ptr, size_t err_len) {
    if (!ctx) {
        return PLANCK_WIN_ERR_INVALID;
    }
    win_sink_ctx *s = (win_sink_ctx *)ctx;
    if (InterlockedCompareExchange(&s->stopped, 0, 0) != 0) {
        if (err_ptr && err_len > 0) {
            (void)snprintf((char *)err_ptr, err_len, "wasapi renderer stopped");
        }
        return PLANCK_WIN_ERR_CLOSED;
    }
    if (!pcm_ptr || pcm_len == 0) {
        return PLANCK_WIN_OK;
    }
    EnterCriticalSection(&s->cs);
    for (size_t i = 0; i < pcm_len; i++) {
        if (s->ring_count == s->ring_cap) {
            s->ring_head = (s->ring_head + 1u) % s->ring_cap;
            s->ring_count--;
            s->dropped++;
        }
        size_t tail = (s->ring_head + s->ring_count) % s->ring_cap;
        s->ring[tail] = pcm_ptr[i];
        s->ring_count++;
    }
    LeaveCriticalSection(&s->cs);
    return PLANCK_WIN_OK;
}

int32_t planck_win_audio_sink_stats(
    void *ctx, uint64_t *queued_samples_out, uint64_t *dropped_samples_out,
    uint32_t *stopped_out) {
    if (!ctx) {
        return PLANCK_WIN_ERR_INVALID;
    }
    win_sink_ctx *s = (win_sink_ctx *)ctx;
    EnterCriticalSection(&s->cs);
    if (queued_samples_out) {
        *queued_samples_out = (uint64_t)s->ring_count;
    }
    if (dropped_samples_out) {
        *dropped_samples_out = s->dropped;
    }
    LeaveCriticalSection(&s->cs);
    if (stopped_out) {
        *stopped_out = (InterlockedCompareExchange(&s->stopped, 0, 0) != 0) ? 1u : 0u;
    }
    return PLANCK_WIN_OK;
}

void planck_win_audio_sink_close(void *ctx) {
    if (!ctx) {
        return;
    }
    win_sink_ctx *s = (win_sink_ctx *)ctx;
    if (s->stop_ev) {
        SetEvent(s->stop_ev);
    }
    if (s->thread) {
        (void)WaitForSingleObject(s->thread, INFINITE);
        CloseHandle(s->thread);
        s->thread = NULL;
    }
    if (s->ready_ev) {
        CloseHandle(s->ready_ev);
    }
    if (s->stop_ev) {
        CloseHandle(s->stop_ev);
    }
    DeleteCriticalSection(&s->cs);
    free(s->ring);
    free(s);
}

#else /* !_WIN32 */

int32_t planck_win_audio_list_devices(
    uint32_t is_input, uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)is_input;
    (void)out_ptr;
    (void)out_len;
    if (needed_out) {
        *needed_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_audio_running_apps(
    uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)out_ptr;
    (void)out_len;
    if (needed_out) {
        *needed_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_audio_planck_driver_installed(
    uint32_t *installed_out, uint8_t *err_ptr, size_t err_len) {
    if (installed_out) {
        *installed_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_audio_read_endpoint(
    const uint8_t *id_ptr, size_t id_len, planck_win_endpoint_state_t *state_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)id_ptr;
    (void)id_len;
    if (state_out) {
        memset(state_out, 0, sizeof(*state_out));
    }
    if (hr_out) {
        *hr_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_audio_mute_default_output(
    uint8_t *id_out, size_t id_cap, size_t *id_len_out, uint32_t *was_muted_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (id_out && id_cap > 0) {
        id_out[0] = 0;
    }
    if (id_len_out) {
        *id_len_out = 0;
    }
    if (was_muted_out) {
        *was_muted_out = 0;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_audio_set_mute(
    const uint8_t *id_ptr, size_t id_len, uint32_t mute,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)id_ptr;
    (void)id_len;
    (void)mute;
    if (hr_out) {
        *hr_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void *planck_win_audio_capture_open(
    uint32_t is_mic, uint32_t endpoint_only, const uint8_t *id_ptr, size_t id_len,
    uint32_t *mode_out, uint32_t *channels_out, int32_t *err_code_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)is_mic;
    (void)endpoint_only;
    (void)id_ptr;
    (void)id_len;
    if (mode_out) {
        *mode_out = 0;
    }
    if (channels_out) {
        *channels_out = 0;
    }
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return NULL;
}

int32_t planck_win_audio_capture_read(
    void *ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint32_t timeout_ms, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)pcm_ptr;
    (void)pcm_len;
    (void)timeout_ms;
    if (pts_ns_out) {
        *pts_ns_out = 0;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_win_audio_capture_stop(void *ctx) {
    (void)ctx;
}

void planck_win_audio_capture_close(void *ctx) {
    (void)ctx;
}

void *planck_win_audio_sink_open(
    const uint8_t *id_ptr, size_t id_len, uint32_t channels, uint32_t is_mic,
    float input_gain_db, uint32_t max_queue_ms, int32_t *err_code_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)id_ptr;
    (void)id_len;
    (void)channels;
    (void)is_mic;
    (void)input_gain_db;
    (void)max_queue_ms;
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return NULL;
}

int32_t planck_win_audio_sink_write(
    void *ctx, const int16_t *pcm_ptr, size_t pcm_len,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)pcm_ptr;
    (void)pcm_len;
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_audio_sink_stats(
    void *ctx, uint64_t *queued_samples_out, uint64_t *dropped_samples_out,
    uint32_t *stopped_out) {
    (void)ctx;
    if (queued_samples_out) {
        *queued_samples_out = 0;
    }
    if (dropped_samples_out) {
        *dropped_samples_out = 0;
    }
    if (stopped_out) {
        *stopped_out = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_win_audio_sink_close(void *ctx) {
    (void)ctx;
}

#endif /* _WIN32 */
