/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows C11 WASAPI audio devices, Toolhelp32 running apps, PlanckVAD check, */
/* and output mute guard. */

#include "win_io_shim.h"

#ifdef _WIN32

#include "win_audio_com_win.h"

static void append_str(char **buf, size_t *len, size_t *cap, const char *s, int *oom) {
    if (*oom) {
        return;
    }
    size_t sl = strlen(s);
    if (*len + sl + 1 > *cap) {
        size_t ncap = (*cap == 0) ? 1024u : (*cap * 2u);
        while (ncap < *len + sl + 1) {
            ncap *= 2u;
        }
        char *nb = (char *)realloc(*buf, ncap);
        if (!nb) {
            *oom = 1;
            return;
        }
        *buf = nb;
        *cap = ncap;
    }
    memcpy(*buf + *len, s, sl);
    *len += sl;
    (*buf)[*len] = '\0';
}

int32_t planck_winio_audio_list_devices(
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
    int oom = 0;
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
            append_str(&acc, &acc_len, &acc_cap, is_def ? "1\t" : "0\t", &oom);
            append_str(&acc, &acc_len, &acc_cap, id, &oom);
            append_str(&acc, &acc_len, &acc_cap, "\t", &oom);
            append_str(&acc, &acc_len, &acc_cap, name, &oom);
            append_str(&acc, &acc_len, &acc_cap, "\n", &oom);
        }
    }
    com_rel(&coll);
    com_end(need_uninit);
    if (oom) {
        free(acc);
        return PLANCK_WIN_ERR_NOMEM;
    }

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

int32_t planck_winio_audio_running_apps(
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
    int oom = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID != 0 && pe.szExeFile[0] != 0) {
                char utf8[512];
                utf8[0] = '\0';
                (void)WideCharToMultiByte(CP_UTF8, 0, pe.szExeFile, -1, utf8, (int)sizeof(utf8), NULL, NULL);
                utf8[sizeof(utf8) - 1] = '\0';
                char line[600];
                (void)snprintf(line, sizeof(line), "%lu\t%s\n", (unsigned long)pe.th32ProcessID, utf8);
                append_str(&acc, &acc_len, &acc_cap, line, &oom);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    if (oom) {
        free(acc);
        return PLANCK_WIN_ERR_NOMEM;
    }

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

int32_t planck_winio_audio_planck_driver_installed(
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

int32_t planck_winio_audio_read_endpoint(
    const uint8_t *id_ptr, size_t id_len, planck_winio_endpoint_state_t *state_out,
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

int32_t planck_winio_audio_mute_default_output(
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
    planck_winio_endpoint_state_t st;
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

int32_t planck_winio_audio_set_mute(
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

#else /* !_WIN32 */
typedef int planck_winio_audio_dev_non_windows_tu;
#endif /* _WIN32 */
