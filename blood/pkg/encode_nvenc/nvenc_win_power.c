// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// NVIDIA GPUs stay at an idle clock under a paced encode load, which doubles
// the encode time. The driver setting "Power management mode" = "Prefer
// maximum performance", bound to this executable in a driver settings (DRS)
// profile, keeps them boosted. It is written before the D3D11 device exists,
// which is when the driver reads it, and taken back on release (port of
// pkg/gpu/power_windows.go).

#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

#include "nvenc_abi.h"

enum {
    NVAPI_OK = 0,
    NVAPI_NO_IMPLEMENTATION = -3,
    NVAPI_SETTING_NOT_FOUND = -160,
    NVAPI_PROFILE_NOT_FOUND = -163,
    NVAPI_EXECUTABLE_NOT_FOUND = -166,

    PREFERRED_PSTATE_ID = 0x1057eb71,
    PREFER_MAX = 1,
    DRS_CURRENT_LOCATION = 0,

    UNICODE_MAX = 2048,
    SIZE_SETTING = 12320,     // NVDRS_SETTING_V1, pack 4
    SIZE_PROFILE = 4116,      // NVDRS_PROFILE_V1
    SIZE_APPLICATION = 12296, // NVDRS_APPLICATION_V1
    SETTING_ID = 4100,
    SETTING_TYPE = 4104,
    SETTING_LOCATION = 4108,
    SETTING_CURRENT = 8220,
    APP_NAME = 8,
    APP_FRIENDLY_NAME = 8 + 2 * UNICODE_MAX,
    PROFILE_NAME = 4,
};

// NVAPI interface IDs (nvapi_interface.h).
#define ID_INITIALIZE 0x0150e828u
#define ID_CREATE_SESSION 0x0694d52eu
#define ID_DESTROY_SESSION 0xdad9cff8u
#define ID_LOAD_SETTINGS 0x375dbd6bu
#define ID_SAVE_SETTINGS 0xfcbc7e14u
#define ID_CREATE_PROFILE 0xcc176068u
#define ID_DELETE_PROFILE 0x17093206u
#define ID_FIND_PROFILE 0x7e4a9a0bu
#define ID_PROFILE_INFO 0x61cd6fd6u
#define ID_CREATE_APPLICATION 0x4347a9deu
#define ID_DELETE_APPLICATION 0x2c694bc6u
#define ID_FIND_APPLICATION 0xeee566b2u
#define ID_SET_SETTING 0x577dd202u
#define ID_GET_SETTING 0x73bf8338u
#define ID_DELETE_SETTING 0xe4a26362u

static const wchar_t POWER_PROFILE[] = L"Planck";

typedef void *(*nvapi_query_t)(uint32_t);
typedef int32_t (*nvapi_fn_t)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);

static nvapi_query_t g_query;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
// Guards of one process must not interleave a read, change and save.
static SRWLOCK g_lock = SRWLOCK_INIT;

static int32_t nv_call(uint32_t id, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    void *p = g_query(id);
    if (!p) {
        return NVAPI_NO_IMPLEMENTATION;
    }
    nvapi_fn_t fn = NULL;
    memcpy(&fn, &p, sizeof(fn));
    return fn(a, b, c, d);
}

static BOOL CALLBACK load_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    HMODULE dll = LoadLibraryExW(L"nvapi64.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    FARPROC p = dll ? GetProcAddress(dll, "nvapi_QueryInterface") : NULL;
    if (p) {
        memcpy(&g_query, &p, sizeof(g_query));
        if (nv_call(ID_INITIALIZE, 0, 0, 0, 0) != NVAPI_OK) {
            g_query = NULL;
        }
    }
    return TRUE;
}

typedef struct {
    wchar_t exe[MAX_PATH];
    wchar_t profile[UNICODE_MAX];
    bool created_profile;
    bool created_app;
    bool changed_setting;
    bool had_value;
    uint32_t old_value;
} PowerGuard;

typedef struct {
    uintptr_t session;
    uint8_t *setting;
    uint8_t *profile;
    uint8_t *app;
    wchar_t name[UNICODE_MAX];
} Drs;

#define ADDR(p) ((uintptr_t)(p))

static uintptr_t unicode(Drs *d, const wchar_t *s) {
    memset(d->name, 0, sizeof(d->name));
    wcsncpy(d->name, s, UNICODE_MAX - 1);
    return ADDR(d->name);
}

static uintptr_t versioned(uint8_t *b, uint32_t size) {
    memset(b, 0, size);
    put_u32(b, 0, size | 1u << 16);
    return ADDR(b);
}

static int32_t drs_failed(const char *call, int32_t st, uint8_t *err_buf, size_t err_cap) {
    write_err(err_buf, err_cap, "nvapi: %s: status %d", call, st);
    return SHIM_ERR;
}

static void drs_close(Drs *d) {
    if (d->session) {
        nv_call(ID_DESTROY_SESSION, d->session, 0, 0, 0);
    }
    free(d->setting);
    free(d->profile);
    free(d->app);
    free(d);
}

static int32_t drs_open(Drs **out, uint8_t *err_buf, size_t err_cap) {
    *out = NULL;
    InitOnceExecuteOnce(&g_once, load_once, NULL, NULL);
    if (!g_query) {
        write_err(err_buf, err_cap, "nvapi: no NVIDIA driver settings");
        return SHIM_NOT_AVAILABLE;
    }
    Drs *d = (Drs *)calloc(1, sizeof(Drs));
    if (!d) {
        return SHIM_ERR;
    }
    d->setting = (uint8_t *)malloc(SIZE_SETTING);
    d->profile = (uint8_t *)malloc(SIZE_PROFILE);
    d->app = (uint8_t *)malloc(SIZE_APPLICATION);
    int32_t st = NVAPI_NO_IMPLEMENTATION;
    if (d->setting && d->profile && d->app) {
        st = nv_call(ID_CREATE_SESSION, ADDR(&d->session), 0, 0, 0);
        if (st == NVAPI_OK) {
            st = nv_call(ID_LOAD_SETTINGS, d->session, 0, 0, 0);
        }
    }
    if (st != NVAPI_OK) {
        drs_close(d);
        return drs_failed("NvAPI_DRS_LoadSettings", st, err_buf, err_cap);
    }
    *out = d;
    return SHIM_OK;
}

static int32_t find_app(Drs *d, const wchar_t *exe, uintptr_t *profile) {
    versioned(d->app, SIZE_APPLICATION);
    return nv_call(ID_FIND_APPLICATION, d->session, unicode(d, exe), ADDR(profile), ADDR(d->app));
}

// The profile's own power mode; set is false when it inherits one.
static int32_t read_pstate(Drs *d, uintptr_t profile, bool *set, uint32_t *value) {
    *set = false;
    *value = 0;
    int32_t st = nv_call(ID_GET_SETTING, d->session, profile, PREFERRED_PSTATE_ID, versioned(d->setting, SIZE_SETTING));
    if (st == NVAPI_OK && get_u32(d->setting, SETTING_LOCATION) == DRS_CURRENT_LOCATION) {
        *set = true;
        *value = get_u32(d->setting, SETTING_CURRENT);
    }
    return st == NVAPI_SETTING_NOT_FOUND ? NVAPI_OK : st;
}

static int32_t write_pstate(Drs *d, uintptr_t profile, uint32_t value) {
    versioned(d->setting, SIZE_SETTING);
    put_u32(d->setting, SETTING_ID, PREFERRED_PSTATE_ID);
    put_u32(d->setting, SETTING_CURRENT, value);
    return nv_call(ID_SET_SETTING, d->session, profile, ADDR(d->setting), 0);
}

static int32_t find_or_create_profile(Drs *d, PowerGuard *g, uintptr_t *profile) {
    int32_t st = nv_call(ID_FIND_PROFILE, d->session, unicode(d, POWER_PROFILE), ADDR(profile), 0);
    if (st == NVAPI_PROFILE_NOT_FOUND) {
        versioned(d->profile, SIZE_PROFILE);
        memcpy(d->profile + PROFILE_NAME, POWER_PROFILE, sizeof(POWER_PROFILE));
        st = nv_call(ID_CREATE_PROFILE, d->session, ADDR(d->profile), ADDR(profile), 0);
        g->created_profile = st == NVAPI_OK;
    }
    return st;
}

static int32_t apply(Drs *d, PowerGuard *g, uint8_t *err_buf, size_t err_cap) {
    uintptr_t profile = 0;
    // A program can belong to one profile only. When the driver already
    // lists this one, set the power mode there.
    int32_t st = find_app(d, g->exe, &profile);
    if (st == NVAPI_OK) {
        versioned(d->profile, SIZE_PROFILE);
        if (nv_call(ID_PROFILE_INFO, d->session, profile, ADDR(d->profile), 0) == NVAPI_OK) {
            memcpy(g->profile, d->profile + PROFILE_NAME, sizeof(g->profile));
            g->profile[UNICODE_MAX - 1] = 0;
        }
        // Left by a run that never released its guard: ours to remove.
        g->created_app = wcscmp(g->profile, POWER_PROFILE) == 0;
    } else if (st == NVAPI_EXECUTABLE_NOT_FOUND) {
        st = find_or_create_profile(d, g, &profile);
        if (st != NVAPI_OK) {
            return drs_failed("NvAPI_DRS_CreateProfile", st, err_buf, err_cap);
        }
        wcscpy(g->profile, POWER_PROFILE);
        versioned(d->app, SIZE_APPLICATION);
        size_t bytes = (wcslen(g->exe) + 1) * sizeof(wchar_t);
        memcpy(d->app + APP_NAME, g->exe, bytes);
        memcpy(d->app + APP_FRIENDLY_NAME, g->exe, bytes);
        st = nv_call(ID_CREATE_APPLICATION, d->session, profile, ADDR(d->app), 0);
        if (st != NVAPI_OK) {
            return drs_failed("NvAPI_DRS_CreateApplication", st, err_buf, err_cap);
        }
        g->created_app = true;
    } else {
        return drs_failed("NvAPI_DRS_FindApplicationByName", st, err_buf, err_cap);
    }
    st = read_pstate(d, profile, &g->had_value, &g->old_value);
    if (st != NVAPI_OK) {
        return drs_failed("NvAPI_DRS_GetSetting", st, err_buf, err_cap);
    }
    g->changed_setting = !g->had_value || g->old_value != PREFER_MAX;
    if (g->changed_setting) {
        st = write_pstate(d, profile, PREFER_MAX);
        if (st != NVAPI_OK) {
            return drs_failed("NvAPI_DRS_SetSetting", st, err_buf, err_cap);
        }
    }
    if (g->changed_setting || g->created_app) {
        st = nv_call(ID_SAVE_SETTINGS, d->session, 0, 0, 0);
        if (st != NVAPI_OK) {
            return drs_failed("NvAPI_DRS_SaveSettings", st, err_buf, err_cap);
        }
    }
    return SHIM_OK;
}

static int32_t restore(Drs *d, PowerGuard *g, uint8_t *err_buf, size_t err_cap) {
    uintptr_t profile = 0;
    int32_t st = nv_call(ID_FIND_PROFILE, d->session, unicode(d, g->profile), ADDR(&profile), 0);
    if (st == NVAPI_PROFILE_NOT_FOUND) {
        // Another Planck process that made the profile already removed it.
        return SHIM_OK;
    }
    if (st != NVAPI_OK) {
        return drs_failed("NvAPI_DRS_FindProfileByName", st, err_buf, err_cap);
    }
    if (g->created_profile) {
        st = nv_call(ID_DELETE_PROFILE, d->session, profile, 0, 0);
        if (st != NVAPI_OK) {
            return drs_failed("NvAPI_DRS_DeleteProfile", st, err_buf, err_cap);
        }
    } else {
        if (g->created_app) {
            st = nv_call(ID_DELETE_APPLICATION, d->session, profile, unicode(d, g->exe), 0);
            if (st != NVAPI_OK) {
                return drs_failed("NvAPI_DRS_DeleteApplication", st, err_buf, err_cap);
            }
        }
        if (g->changed_setting) {
            st = g->had_value ? write_pstate(d, profile, g->old_value)
                              : nv_call(ID_DELETE_SETTING, d->session, profile, PREFERRED_PSTATE_ID, 0);
            if (st != NVAPI_OK && st != NVAPI_SETTING_NOT_FOUND) {
                return drs_failed("NvAPI_DRS_SetSetting", st, err_buf, err_cap);
            }
        }
    }
    st = nv_call(ID_SAVE_SETTINGS, d->session, 0, 0, 0);
    return st == NVAPI_OK ? SHIM_OK : drs_failed("NvAPI_DRS_SaveSettings", st, err_buf, err_cap);
}

static bool this_program(wchar_t *out, size_t cap) {
    wchar_t path[2 * MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, path, 2 * MAX_PATH);
    if (n == 0 || n >= 2 * MAX_PATH) {
        return false;
    }
    const wchar_t *base = wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    if (wcslen(base) >= cap) {
        return false;
    }
    wcscpy(out, base);
    return true;
}

// One policy for the whole process, taken back with its last holder: a stream
// that moves to another display opens its next encoder before it closes the
// last one.
static PowerGuard *g_held;
static uint32_t g_holders;

int32_t planck_nvenc_power_acquire(uint64_t *out_guard, uint8_t *err_buf, size_t err_cap) {
    *out_guard = 0;
    int32_t rc = SHIM_OK;
    AcquireSRWLockExclusive(&g_lock);
    if (!g_held) {
        PowerGuard *g = (PowerGuard *)calloc(1, sizeof(PowerGuard));
        Drs *d = NULL;
        if (!g || !this_program(g->exe, MAX_PATH)) {
            write_err(err_buf, err_cap, "nvapi: cannot name this program");
            rc = SHIM_ERR;
        } else {
            rc = drs_open(&d, err_buf, err_cap);
        }
        if (rc == SHIM_OK) {
            rc = apply(d, g, err_buf, err_cap);
            drs_close(d);
        }
        if (rc == SHIM_OK) {
            g_held = g;
        } else {
            free(g);
        }
    }
    if (rc == SHIM_OK) {
        g_holders++;
        *out_guard = 1;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return rc;
}

int32_t planck_nvenc_power_release(uint64_t guard, uint8_t *err_buf, size_t err_cap) {
    int32_t rc = SHIM_OK;
    if (!guard) {
        return rc;
    }
    AcquireSRWLockExclusive(&g_lock);
    if (g_holders > 0 && --g_holders == 0) {
        PowerGuard *g = g_held;
        g_held = NULL;
        if (g->created_profile || g->created_app || g->changed_setting) {
            Drs *d = NULL;
            rc = drs_open(&d, err_buf, err_cap);
            if (rc == SHIM_OK) {
                rc = restore(d, g, err_buf, err_cap);
                drs_close(d);
            }
        }
        free(g);
    }
    ReleaseSRWLockExclusive(&g_lock);
    return rc;
}

// What the driver holds for this program, for tests of the two above.
int32_t planck_nvenc_power_read(uint32_t *is_set, uint32_t *value, uint8_t *err_buf, size_t err_cap) {
    *is_set = 0;
    *value = 0;
    wchar_t exe[MAX_PATH];
    if (!this_program(exe, MAX_PATH)) {
        return SHIM_ERR;
    }
    AcquireSRWLockExclusive(&g_lock);
    Drs *d = NULL;
    int32_t rc = drs_open(&d, err_buf, err_cap);
    if (rc == SHIM_OK) {
        uintptr_t profile = 0;
        int32_t st = find_app(d, exe, &profile);
        bool set = false;
        if (st == NVAPI_OK) {
            st = read_pstate(d, profile, &set, value);
        }
        *is_set = set ? 1 : 0;
        if (st != NVAPI_OK && st != NVAPI_EXECUTABLE_NOT_FOUND) {
            rc = drs_failed("NvAPI_DRS_GetSetting", st, err_buf, err_cap);
        }
        drs_close(d);
    }
    ReleaseSRWLockExclusive(&g_lock);
    return rc;
}
