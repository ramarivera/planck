/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows C11 runtime-loaded NVIDIA DRS GPU high-performance power guard (`nvapi64.dll`). */

#include "win_io_shim.h"

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    NV_OK = 0,
    NV_SETTING_NOT_FOUND = -160,
    NV_PROFILE_NOT_FOUND = -163,
    NV_EXE_MISSING = -166,
    NV_PSTATE_ID = 0x1057EB71u,
    NV_PSTATE_PREF_MAX = 1u,
    NV_UNICODE_MAX = 2048u,
    NV_SZ_SETTING = 12320u,
    NV_SZ_PROFILE = 4116u,
    NV_SZ_APP = 12296u,
    NV_OFF_SETTING_ID = 4100u,
    NV_OFF_SETTING_TYPE = 4104u,
    NV_OFF_SETTING_LOC = 4108u,
    NV_OFF_SETTING_VAL = 8220u,
    NV_OFF_APP_NAME = 8u,
    NV_OFF_APP_FRIENDLY = 8u + 2u * 2048u,
    NV_OFF_PROF_NAME = 4u,

    NV_ID_INIT = 0x0150E828u,
    NV_ID_CREATE_SESS = 0x0694D52Eu,
    NV_ID_DESTROY_SESS = 0xDAD9CFF8u,
    NV_ID_LOAD = 0x375DBD6Bu,
    NV_ID_SAVE = 0xFCBC7E14u,
    NV_ID_CREATE_PROF = 0xCC176068u,
    NV_ID_DELETE_PROF = 0x17093206u,
    NV_ID_FIND_PROF = 0x7E4A9A0Bu,
    NV_ID_GET_PROF_INFO = 0x61CD6FD6u,
    NV_ID_CREATE_APP = 0x4347A9DEu,
    NV_ID_DELETE_APP = 0x2C694BC6u,
    NV_ID_FIND_APP = 0xEEE566B2u,
    NV_ID_SET_SETTING = 0x577DD202u,
    NV_ID_GET_SETTING = 0x73BF8338u,
    NV_ID_DEL_SETTING = 0xE4A26362u,
};

typedef void *(CDECL *pfn_nvapi_query_interface)(uint32_t);
typedef int32_t (CDECL *nv_fn0)(void);
typedef int32_t (CDECL *nv_fn1)(uintptr_t);
typedef int32_t (CDECL *nv_fn2)(uintptr_t, uintptr_t);
typedef int32_t (CDECL *nv_fn3)(uintptr_t, uintptr_t, uintptr_t);
typedef int32_t (CDECL *nv_fn4)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);

static INIT_ONCE g_nv_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_nv_cs;
static pfn_nvapi_query_interface g_nv_query = NULL;
static int32_t g_nv_init_status = -1;

static void drs_write_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0 || !msg) {
        return;
    }
    size_t n = strlen(msg);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(buf, msg, n);
    buf[n] = '\0';
}

static BOOL CALLBACK nv_init_once_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_nv_cs);
    HMODULE dll = LoadLibraryW(L"nvapi64.dll");
    if (!dll) {
        g_nv_init_status = -2;
        return TRUE;
    }
    g_nv_query = (pfn_nvapi_query_interface)(void *)GetProcAddress(dll, "nvapi_QueryInterface");
    if (!g_nv_query) {
        g_nv_init_status = -3;
        return TRUE;
    }
    nv_fn0 init_fn = (nv_fn0)g_nv_query(NV_ID_INIT);
    if (!init_fn) {
        g_nv_init_status = -3;
        return TRUE;
    }
    g_nv_init_status = init_fn();
    return TRUE;
}

static int ensure_nvapi(int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len) {
    (void)InitOnceExecuteOnce(&g_nv_once, nv_init_once_cb, NULL, NULL);
    if (g_nv_init_status != NV_OK || !g_nv_query) {
        if (nv_status_out) {
            *nv_status_out = g_nv_init_status;
        }
        drs_write_err(err_ptr, err_len, "nvapi64.dll unavailable or NvAPI_Initialize failed");
        return 0;
    }
    return 1;
}

static void nv_put_u32(uint8_t *b, size_t off, uint32_t v) {
    memcpy(b + off, &v, sizeof(v));
}

static uint32_t nv_get_u32(const uint8_t *b, size_t off) {
    uint32_t v = 0;
    memcpy(&v, b + off, sizeof(v));
    return v;
}

static void nv_put_utf16(uint8_t *b, size_t off, const uint8_t *utf8, size_t utf8_len) {
    uint16_t *dst = (uint16_t *)(void *)(b + off);
    memset(dst, 0, NV_UNICODE_MAX * sizeof(uint16_t));
    if (!utf8 || utf8_len == 0) {
        return;
    }
    if (utf8_len > (size_t)INT_MAX) {
        utf8_len = (size_t)INT_MAX;
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)utf8, (int)utf8_len, (LPWSTR)dst, (int)(NV_UNICODE_MAX - 1));
    if (n >= 0 && (size_t)n < NV_UNICODE_MAX) {
        dst[n] = 0;
    } else {
        dst[NV_UNICODE_MAX - 1] = 0;
    }
}

typedef struct nv_drs_undo {
    uint16_t exe_w[NV_UNICODE_MAX];
    uint16_t prof_w[NV_UNICODE_MAX];
    int created_profile;
    int created_app;
    int changed_setting;
    int had_value;
    uint32_t old_value;
} nv_drs_undo;

void *planck_winio_gpu_drs_acquire(
    const uint8_t *exe_ptr, size_t exe_len, int32_t *err_code_out,
    int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len) {
    if (!exe_ptr || exe_len == 0) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_INVALID;
        }
        return NULL;
    }
    if (!ensure_nvapi(nv_status_out, err_ptr, err_len)) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        return NULL;
    }
    EnterCriticalSection(&g_nv_cs);
    nv_fn1 create_sess = (nv_fn1)g_nv_query(NV_ID_CREATE_SESS);
    nv_fn1 destroy_sess = (nv_fn1)g_nv_query(NV_ID_DESTROY_SESS);
    nv_fn1 load_fn = (nv_fn1)g_nv_query(NV_ID_LOAD);
    nv_fn1 save_fn = (nv_fn1)g_nv_query(NV_ID_SAVE);
    nv_fn4 find_app = (nv_fn4)g_nv_query(NV_ID_FIND_APP);
    nv_fn3 find_prof = (nv_fn3)g_nv_query(NV_ID_FIND_PROF);
    nv_fn3 create_prof = (nv_fn3)g_nv_query(NV_ID_CREATE_PROF);
    nv_fn3 get_prof_info = (nv_fn3)g_nv_query(NV_ID_GET_PROF_INFO);
    nv_fn3 create_app = (nv_fn3)g_nv_query(NV_ID_CREATE_APP);
    nv_fn4 get_setting = (nv_fn4)g_nv_query(NV_ID_GET_SETTING);
    nv_fn3 set_setting = (nv_fn3)g_nv_query(NV_ID_SET_SETTING);

    uintptr_t sess = 0;
    int32_t st = (create_sess && destroy_sess && load_fn && save_fn && find_app &&
                  find_prof && create_prof && get_prof_info && create_app &&
                  get_setting && set_setting)
                     ? create_sess((uintptr_t)&sess)
                     : -3;
    if (st != NV_OK) {
        LeaveCriticalSection(&g_nv_cs);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        if (nv_status_out) {
            *nv_status_out = st;
        }
        drs_write_err(err_ptr, err_len, "NvAPI_DRS_CreateSession failed");
        return NULL;
    }
    st = load_fn(sess);
    if (st != NV_OK) {
        (void)destroy_sess(sess);
        LeaveCriticalSection(&g_nv_cs);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        if (nv_status_out) {
            *nv_status_out = st;
        }
        drs_write_err(err_ptr, err_len, "NvAPI_DRS_LoadSettings failed");
        return NULL;
    }

    nv_drs_undo *u = (nv_drs_undo *)calloc(1, sizeof(*u));
    uint8_t *app_buf = (uint8_t *)calloc(1, NV_SZ_APP);
    uint8_t *prof_buf = (uint8_t *)calloc(1, NV_SZ_PROFILE);
    uint8_t *set_buf = (uint8_t *)calloc(1, NV_SZ_SETTING);
    if (!u || !app_buf || !prof_buf || !set_buf) {
        free(u);
        free(app_buf);
        free(prof_buf);
        free(set_buf);
        (void)destroy_sess(sess);
        LeaveCriticalSection(&g_nv_cs);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }

    nv_put_utf16((uint8_t *)u->exe_w, 0, exe_ptr, exe_len);
    static const uint8_t planck_name[] = "Planck";
    uint16_t planck_w[NV_UNICODE_MAX];
    nv_put_utf16((uint8_t *)planck_w, 0, planck_name, sizeof(planck_name) - 1);

    uintptr_t profile = 0;
    nv_put_u32(app_buf, 0, NV_SZ_APP | (1u << 16));
    st = find_app(sess, (uintptr_t)u->exe_w, (uintptr_t)&profile, (uintptr_t)app_buf);
    if (st == NV_OK) {
        nv_put_u32(prof_buf, 0, NV_SZ_PROFILE | (1u << 16));
        if (get_prof_info(sess, profile, (uintptr_t)prof_buf) == NV_OK) {
            memcpy(u->prof_w, prof_buf + NV_OFF_PROF_NAME, sizeof(u->prof_w));
            if (wcscmp((const wchar_t *)u->prof_w, L"Planck") == 0) {
                u->created_app = 1;
            }
        }
    } else if (st == NV_EXE_MISSING) {
        st = find_prof(sess, (uintptr_t)planck_w, (uintptr_t)&profile);
        if (st == NV_PROFILE_NOT_FOUND) {
            memset(prof_buf, 0, NV_SZ_PROFILE);
            nv_put_u32(prof_buf, 0, NV_SZ_PROFILE | (1u << 16));
            memcpy(prof_buf + NV_OFF_PROF_NAME, planck_w, sizeof(planck_w));
            st = create_prof(sess, (uintptr_t)prof_buf, (uintptr_t)&profile);
            if (st != NV_OK) {
                goto fail_drs;
            }
            u->created_profile = 1;
        } else if (st != NV_OK) {
            goto fail_drs;
        }
        memcpy(u->prof_w, planck_w, sizeof(planck_w));
        memset(app_buf, 0, NV_SZ_APP);
        nv_put_u32(app_buf, 0, NV_SZ_APP | (1u << 16));
        memcpy(app_buf + NV_OFF_APP_NAME, u->exe_w, sizeof(u->exe_w));
        memcpy(app_buf + NV_OFF_APP_FRIENDLY, u->exe_w, sizeof(u->exe_w));
        st = create_app(sess, profile, (uintptr_t)app_buf);
        if (st != NV_OK) {
            goto fail_drs;
        }
        u->created_app = 1;
    } else {
        goto fail_drs;
    }

    nv_put_u32(set_buf, 0, NV_SZ_SETTING | (1u << 16));
    st = get_setting(sess, profile, NV_PSTATE_ID, (uintptr_t)set_buf);
    if (st == NV_OK) {
        if (nv_get_u32(set_buf, NV_OFF_SETTING_LOC) == 0u) {
            u->had_value = 1;
            u->old_value = nv_get_u32(set_buf, NV_OFF_SETTING_VAL);
        }
    } else if (st != NV_SETTING_NOT_FOUND) {
        goto fail_drs;
    }

    u->changed_setting = (!u->had_value || u->old_value != NV_PSTATE_PREF_MAX) ? 1 : 0;
    if (u->changed_setting) {
        memset(set_buf, 0, NV_SZ_SETTING);
        nv_put_u32(set_buf, 0, NV_SZ_SETTING | (1u << 16));
        nv_put_u32(set_buf, NV_OFF_SETTING_ID, NV_PSTATE_ID);
        nv_put_u32(set_buf, NV_OFF_SETTING_TYPE, 0u);
        nv_put_u32(set_buf, NV_OFF_SETTING_LOC, 0u);
        nv_put_u32(set_buf, NV_OFF_SETTING_VAL, NV_PSTATE_PREF_MAX);
        st = set_setting(sess, profile, (uintptr_t)set_buf);
        if (st != NV_OK) {
            goto fail_drs;
        }
    }
    if (u->changed_setting || u->created_app) {
        st = save_fn(sess);
        if (st != NV_OK) {
            goto fail_drs;
        }
    }

    free(app_buf);
    free(prof_buf);
    free(set_buf);
    (void)destroy_sess(sess);
    LeaveCriticalSection(&g_nv_cs);
    return u;

fail_drs:
    free(u);
    free(app_buf);
    free(prof_buf);
    free(set_buf);
    (void)destroy_sess(sess);
    LeaveCriticalSection(&g_nv_cs);
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_BACKEND;
    }
    if (nv_status_out) {
        *nv_status_out = st;
    }
    drs_write_err(err_ptr, err_len, "NVAPI DRS apply policy failed");
    return NULL;
}

int32_t planck_winio_gpu_drs_release(
    void *ctx, int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len) {
    if (!ctx) {
        return PLANCK_WIN_OK;
    }
    nv_drs_undo *u = (nv_drs_undo *)ctx;
    if (!u->created_profile && !u->created_app && !u->changed_setting) {
        free(u);
        return PLANCK_WIN_OK;
    }
    if (!ensure_nvapi(nv_status_out, err_ptr, err_len)) {
        free(u);
        return PLANCK_WIN_ERR_BACKEND;
    }
    EnterCriticalSection(&g_nv_cs);
    nv_fn1 create_sess = (nv_fn1)g_nv_query(NV_ID_CREATE_SESS);
    nv_fn1 destroy_sess = (nv_fn1)g_nv_query(NV_ID_DESTROY_SESS);
    nv_fn1 load_fn = (nv_fn1)g_nv_query(NV_ID_LOAD);
    nv_fn1 save_fn = (nv_fn1)g_nv_query(NV_ID_SAVE);
    nv_fn3 find_prof = (nv_fn3)g_nv_query(NV_ID_FIND_PROF);
    nv_fn2 del_prof = (nv_fn2)g_nv_query(NV_ID_DELETE_PROF);
    nv_fn3 del_app = (nv_fn3)g_nv_query(NV_ID_DELETE_APP);
    nv_fn3 set_setting = (nv_fn3)g_nv_query(NV_ID_SET_SETTING);
    nv_fn3 del_setting = (nv_fn3)g_nv_query(NV_ID_DEL_SETTING);

    uintptr_t sess = 0;
    int32_t st = (create_sess && destroy_sess && load_fn && save_fn && find_prof &&
                  del_prof && del_app && set_setting && del_setting)
                     ? create_sess((uintptr_t)&sess)
                     : -3;
    if (st == NV_OK) {
        st = load_fn(sess);
        if (st == NV_OK) {
            uintptr_t profile = 0;
            st = find_prof(sess, (uintptr_t)u->prof_w, (uintptr_t)&profile);
            if (st == NV_PROFILE_NOT_FOUND) {
                st = NV_OK;
            } else if (st == NV_OK) {
                if (u->created_profile) {
                    st = del_prof(sess, profile);
                } else {
                    if (u->created_app) {
                        st = del_app(sess, profile, (uintptr_t)u->exe_w);
                    }
                    if (st == NV_OK && u->changed_setting) {
                        if (u->had_value) {
                            uint8_t *sb = (uint8_t *)calloc(1, NV_SZ_SETTING);
                            if (sb) {
                                nv_put_u32(sb, 0, NV_SZ_SETTING | (1u << 16));
                                nv_put_u32(sb, NV_OFF_SETTING_ID, NV_PSTATE_ID);
                                nv_put_u32(sb, NV_OFF_SETTING_TYPE, 0u);
                                nv_put_u32(sb, NV_OFF_SETTING_LOC, 0u);
                                nv_put_u32(sb, NV_OFF_SETTING_VAL, u->old_value);
                                st = set_setting(sess, profile, (uintptr_t)sb);
                                free(sb);
                            } else {
                                st = -1;
                            }
                        } else {
                            int32_t ds = del_setting(sess, profile, NV_PSTATE_ID);
                            if (ds != NV_OK && ds != NV_SETTING_NOT_FOUND) {
                                st = ds;
                            }
                        }
                    }
                }
                if (st == NV_OK) {
                    st = save_fn(sess);
                }
            }
        }
        (void)destroy_sess(sess);
    }
    LeaveCriticalSection(&g_nv_cs);
    free(u);
    if (nv_status_out) {
        *nv_status_out = st;
    }
    if (st != NV_OK) {
        drs_write_err(err_ptr, err_len, "NVAPI DRS restore policy failed");
        return PLANCK_WIN_ERR_BACKEND;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_winio_gpu_drs_read_pstate(
    const uint8_t *exe_ptr, size_t exe_len, uint32_t *value_out,
    uint32_t *is_set_out, int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len) {
    if (value_out) {
        *value_out = 0;
    }
    if (is_set_out) {
        *is_set_out = 0;
    }
    if (!exe_ptr || exe_len == 0) {
        return PLANCK_WIN_ERR_INVALID;
    }
    if (!ensure_nvapi(nv_status_out, err_ptr, err_len)) {
        return PLANCK_WIN_ERR_BACKEND;
    }
    EnterCriticalSection(&g_nv_cs);
    nv_fn1 create_sess = (nv_fn1)g_nv_query(NV_ID_CREATE_SESS);
    nv_fn1 destroy_sess = (nv_fn1)g_nv_query(NV_ID_DESTROY_SESS);
    nv_fn1 load_fn = (nv_fn1)g_nv_query(NV_ID_LOAD);
    nv_fn4 find_app = (nv_fn4)g_nv_query(NV_ID_FIND_APP);
    nv_fn4 get_setting = (nv_fn4)g_nv_query(NV_ID_GET_SETTING);
    uintptr_t sess = 0;
    int32_t st = (create_sess && destroy_sess && load_fn && find_app && get_setting)
                     ? create_sess((uintptr_t)&sess)
                     : -3;
    if (st != NV_OK) {
        LeaveCriticalSection(&g_nv_cs);
        if (nv_status_out) {
            *nv_status_out = st;
        }
        return PLANCK_WIN_ERR_BACKEND;
    }
    st = load_fn(sess);
    if (st == NV_OK) {
        uint16_t exe_w[NV_UNICODE_MAX];
        nv_put_utf16((uint8_t *)exe_w, 0, exe_ptr, exe_len);
        uint8_t *app_buf = (uint8_t *)calloc(1, NV_SZ_APP);
        uint8_t *set_buf = (uint8_t *)calloc(1, NV_SZ_SETTING);
        if (app_buf && set_buf) {
            uintptr_t profile = 0;
            nv_put_u32(app_buf, 0, NV_SZ_APP | (1u << 16));
            st = find_app(sess, (uintptr_t)exe_w, (uintptr_t)&profile, (uintptr_t)app_buf);
            if (st == NV_EXE_MISSING) {
                st = NV_OK;
            } else if (st == NV_OK) {
                nv_put_u32(set_buf, 0, NV_SZ_SETTING | (1u << 16));
                st = get_setting(sess, profile, NV_PSTATE_ID, (uintptr_t)set_buf);
                if (st == NV_OK && nv_get_u32(set_buf, NV_OFF_SETTING_LOC) == 0u) {
                    if (value_out) {
                        *value_out = nv_get_u32(set_buf, NV_OFF_SETTING_VAL);
                    }
                    if (is_set_out) {
                        *is_set_out = 1;
                    }
                } else if (st == NV_SETTING_NOT_FOUND) {
                    st = NV_OK;
                }
            }
        } else {
            st = -1;
        }
        free(app_buf);
        free(set_buf);
    }
    (void)destroy_sess(sess);
    LeaveCriticalSection(&g_nv_cs);
    if (nv_status_out) {
        *nv_status_out = st;
    }
    if (st != NV_OK) {
        drs_write_err(err_ptr, err_len, "NVAPI DRS read pstate failed");
        return PLANCK_WIN_ERR_BACKEND;
    }
    return PLANCK_WIN_OK;
}

#else /* !_WIN32 */
typedef int planck_winio_drs_non_windows_tu;
#endif /* _WIN32 */
