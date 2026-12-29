// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Native Windows C11 shim (SudoVDA device discovery, IOCTL protocol 0.2.1, and
// registry configuration) for `planck.vdd`.
// DisplayConfig and GDI mode functions live in `vdd_windows_dc_shim.c`.

#include "vdd_shim.h"

#ifdef _WIN32

#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cfgmgr32.h>
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum {
    SUDOVDA_IOCTL_ADD = 0x222000u,
    SUDOVDA_IOCTL_REMOVE = 0x222004u,
    SUDOVDA_IOCTL_SET_RENDER_ADAPTER = 0x222008u,
    SUDOVDA_IOCTL_GET_WATCHDOG = 0x22200Cu,
    SUDOVDA_IOCTL_PING = 0x222220u,
    SUDOVDA_IOCTL_PROTOCOL_VERSION = 0x2223FCu,
};

static const GUID SUDOVDA_IFACE_GUID = {
    0xe5bcc234u, 0x1e0cu, 0x418au,
    { 0xa0u, 0xd4u, 0xefu, 0x8bu, 0x75u, 0x01u, 0x41u, 0x4du }
};

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t refresh_rate;
    uint8_t monitor_guid[16];
    uint8_t device_name[14];
    uint8_t serial_number[14];
} sudovda_add_params;

typedef struct {
    LUID adapter_luid;
    uint32_t target_id;
} sudovda_add_out;

typedef struct {
    uint32_t timeout;
    uint32_t countdown;
} sudovda_watchdog_out;

typedef struct {
    uint8_t major;
    uint8_t minor;
    uint8_t incremental;
    uint8_t test;
} sudovda_protocol_version;

_Static_assert(sizeof(sudovda_add_params) == 56, "VIRTUAL_DISPLAY_ADD_PARAMS size");
_Static_assert(sizeof(sudovda_add_out) == 12, "VIRTUAL_DISPLAY_ADD_OUT size");
_Static_assert(sizeof(sudovda_watchdog_out) == 8, "watchdog_out size");
_Static_assert(sizeof(sudovda_protocol_version) == 4, "protocol_version size");

static LUID luid_from_u64(uint64_t v) {
    LUID l;
    l.LowPart = (DWORD)(v & 0xffffffffu);
    l.HighPart = (LONG)(int32_t)(uint32_t)(v >> 32);
    return l;
}

static uint64_t luid_to_u64(LUID l) {
    return ((uint64_t)(uint32_t)l.HighPart << 32) | (uint64_t)(uint32_t)l.LowPart;
}

static size_t wide_to_utf8(const wchar_t *src, uint8_t *dst, size_t dst_cap) {
    if (!src || !dst || dst_cap == 0) {
        return 0;
    }
    int cap_i = dst_cap > (size_t)INT_MAX ? INT_MAX : (int)dst_cap;
    int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, (char *)dst, cap_i, NULL, NULL);
    if (n <= 1) {
        return 0;
    }
    return (size_t)(n - 1);
}

static int32_t first_device_path_w(wchar_t *out, size_t out_cap_chars, uint32_t *winerr_out) {
    ULONG list_len = 0;
    GUID iface = SUDOVDA_IFACE_GUID;
    CONFIGRET cr = CM_Get_Device_Interface_List_SizeW(
        &list_len, &iface, NULL, CM_GET_DEVICE_INTERFACE_LIST_PRESENT
    );
    if (cr != CR_SUCCESS || list_len <= 1) {
        if (winerr_out) {
            *winerr_out = (uint32_t)cr;
        }
        return PLANCK_VDD_ERR_NOT_INSTALLED;
    }
    wchar_t *buf = (wchar_t *)calloc((size_t)list_len + 1, sizeof(wchar_t));
    if (!buf) {
        return PLANCK_VDD_ERR_OS;
    }
    cr = CM_Get_Device_Interface_ListW(
        &iface, NULL, buf, list_len, CM_GET_DEVICE_INTERFACE_LIST_PRESENT
    );
    if (cr != CR_SUCCESS || buf[0] == L'\0') {
        free(buf);
        if (winerr_out) {
            *winerr_out = (uint32_t)cr;
        }
        return PLANCK_VDD_ERR_NOT_INSTALLED;
    }
    size_t slen = wcslen(buf);
    if (slen + 1 > out_cap_chars) {
        free(buf);
        return PLANCK_VDD_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out, buf, (slen + 1) * sizeof(wchar_t));
    free(buf);
    return PLANCK_VDD_OK;
}

static int32_t send_ioctl(
    HANDLE h,
    DWORD code,
    const void *in_buf,
    DWORD in_len,
    void *out_buf,
    DWORD out_len,
    uint32_t *winerr_out
) {
    DWORD got = 0;
    BOOL ok = DeviceIoControl(
        h, code, (LPVOID)in_buf, in_len, out_buf, out_len, &got, NULL
    );
    if (!ok) {
        DWORD err = GetLastError();
        if (winerr_out) {
            *winerr_out = (uint32_t)err;
        }
        if (err == ERROR_ACCESS_DENIED) {
            return PLANCK_VDD_ERR_ACCESS_DENIED;
        }
        if (err == ERROR_NOT_FOUND) {
            return PLANCK_VDD_ERR_NOT_FOUND;
        }
        return PLANCK_VDD_ERR_OS;
    }
    if (got < out_len) {
        if (winerr_out) {
            *winerr_out = 0;
        }
        return PLANCK_VDD_ERR_OS;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_is_windows(void) {
    return 1;
}

int32_t planck_vdd_device_path(
    uint8_t *path_out,
    size_t path_cap,
    size_t *path_len_out,
    uint32_t *winerr_out
) {
    wchar_t wpath[512];
    int32_t rc = first_device_path_w(wpath, 512, winerr_out);
    if (rc != PLANCK_VDD_OK) {
        if (path_len_out) {
            *path_len_out = 0;
        }
        return rc;
    }
    size_t n = wide_to_utf8(wpath, path_out, path_cap);
    if (path_len_out) {
        *path_len_out = n;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_open_device(
    uint64_t *handle_out,
    uint8_t *path_out,
    size_t path_cap,
    size_t *path_len_out,
    uint32_t *winerr_out
) {
    if (!handle_out) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    *handle_out = 0;
    wchar_t wpath[512];
    int32_t rc = first_device_path_w(wpath, 512, winerr_out);
    if (rc != PLANCK_VDD_OK) {
        if (path_len_out) {
            *path_len_out = 0;
        }
        return rc;
    }
    size_t n = wide_to_utf8(wpath, path_out, path_cap);
    if (path_len_out) {
        *path_len_out = n;
    }
    HANDLE h = CreateFileW(
        wpath,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        0,
        NULL
    );
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (winerr_out) {
            *winerr_out = (uint32_t)err;
        }
        if (err == ERROR_ACCESS_DENIED) {
            return PLANCK_VDD_ERR_ACCESS_DENIED;
        }
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return PLANCK_VDD_ERR_NOT_INSTALLED;
        }
        return PLANCK_VDD_ERR_OS;
    }
    *handle_out = (uint64_t)(uintptr_t)h;
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_close_device(uint64_t handle) {
    if (handle == 0) {
        return PLANCK_VDD_OK;
    }
    CloseHandle((HANDLE)(uintptr_t)handle);
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_get_protocol(
    uint64_t handle,
    uint8_t *major_out,
    uint8_t *minor_out,
    uint8_t *inc_out,
    uint8_t *test_out,
    uint32_t *winerr_out
) {
    if (handle == 0) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    sudovda_protocol_version v;
    memset(&v, 0, sizeof(v));
    int32_t rc = send_ioctl(
        (HANDLE)(uintptr_t)handle, SUDOVDA_IOCTL_PROTOCOL_VERSION,
        NULL, 0, &v, (DWORD)sizeof(v), winerr_out
    );
    if (rc != PLANCK_VDD_OK) {
        return rc;
    }
    if (major_out) {
        *major_out = v.major;
    }
    if (minor_out) {
        *minor_out = v.minor;
    }
    if (inc_out) {
        *inc_out = v.incremental;
    }
    if (test_out) {
        *test_out = v.test;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_get_watchdog(
    uint64_t handle,
    uint32_t *timeout_sec_out,
    uint32_t *countdown_sec_out,
    uint32_t *winerr_out
) {
    if (handle == 0) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    sudovda_watchdog_out w;
    memset(&w, 0, sizeof(w));
    int32_t rc = send_ioctl(
        (HANDLE)(uintptr_t)handle, SUDOVDA_IOCTL_GET_WATCHDOG,
        NULL, 0, &w, (DWORD)sizeof(w), winerr_out
    );
    if (rc != PLANCK_VDD_OK) {
        return rc;
    }
    if (timeout_sec_out) {
        *timeout_sec_out = w.timeout;
    }
    if (countdown_sec_out) {
        *countdown_sec_out = w.countdown;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_ping(uint64_t handle, uint32_t *winerr_out) {
    if (handle == 0) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    return send_ioctl(
        (HANDLE)(uintptr_t)handle, SUDOVDA_IOCTL_PING,
        NULL, 0, NULL, 0, winerr_out
    );
}

// The session can block in DisplayConfig, DXGI or AMF longer than the
// watchdog timeout. Keep the driver alive independently of video progress.
// The owner disarms the timer and joins pending callbacks before CloseHandle.
typedef struct {
    PTP_TIMER timer;
    uint64_t device;
    LONG limit;
    LONG failures;
    volatile LONG busy;
    volatile LONG broken;
} planck_vdd_timer;

static void CALLBACK vdd_keepalive(PTP_CALLBACK_INSTANCE instance, void *ctx, PTP_TIMER timer) {
    (void)instance;
    (void)timer;
    planck_vdd_timer *watch = ctx;
    if (InterlockedCompareExchange(&watch->busy, 1, 0) != 0) return;
    uint32_t err = 0;
    if (planck_vdd_ping(watch->device, &err) == PLANCK_VDD_OK) {
        watch->failures = 0;
    } else if (watch->failures < watch->limit && ++watch->failures == watch->limit) {
        // Latch the event. A later successful ping cannot revive a lost display.
        InterlockedExchange(&watch->broken, (LONG)(err ? err : ERROR_GEN_FAILURE));
    }
    InterlockedExchange(&watch->busy, 0);
}

int32_t planck_vdd_watch_start(uint64_t device, uint32_t interval_ms, uint32_t limit,
                                uint64_t *watch_out, uint32_t *winerr_out) {
    if (!device || !interval_ms || !limit || limit > INT_MAX || !watch_out || !winerr_out)
        return PLANCK_VDD_ERR_INVALID_ARG;
    *watch_out = 0;
    planck_vdd_timer *watch = calloc(1, sizeof(*watch));
    if (!watch) {
        *winerr_out = ERROR_NOT_ENOUGH_MEMORY;
        return PLANCK_VDD_ERR_OS;
    }
    watch->device = device;
    watch->limit = (LONG)limit;
    watch->timer = CreateThreadpoolTimer(vdd_keepalive, watch, NULL);
    if (!watch->timer) {
        *winerr_out = GetLastError();
        free(watch);
        return PLANCK_VDD_ERR_OS;
    }
    LARGE_INTEGER delay;
    delay.QuadPart = -(LONGLONG)interval_ms * 10000;
    FILETIME due = {delay.LowPart, (DWORD)delay.HighPart};
    SetThreadpoolTimer(watch->timer, &due, interval_ms, 0);
    *watch_out = (uint64_t)(uintptr_t)watch;
    return PLANCK_VDD_OK;
}

uint32_t planck_vdd_watch_error(uint64_t token) {
    planck_vdd_timer *watch = (planck_vdd_timer *)(uintptr_t)token;
    return watch ? (uint32_t)InterlockedCompareExchange(&watch->broken, 0, 0) : 0;
}

void planck_vdd_watch_stop(uint64_t token) {
    planck_vdd_timer *watch = (planck_vdd_timer *)(uintptr_t)token;
    if (!watch) return;
    SetThreadpoolTimer(watch->timer, NULL, 0, 0);
    WaitForThreadpoolTimerCallbacks(watch->timer, TRUE);
    CloseThreadpoolTimer(watch->timer);
    free(watch);
}

int32_t planck_vdd_set_render_adapter(uint64_t handle, uint64_t luid, uint32_t *winerr_out) {
    if (handle == 0) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    LUID in = luid_from_u64(luid);
    return send_ioctl(
        (HANDLE)(uintptr_t)handle, SUDOVDA_IOCTL_SET_RENDER_ADAPTER,
        &in, (DWORD)sizeof(in), NULL, 0, winerr_out
    );
}

int32_t planck_vdd_add(
    uint64_t handle,
    uint32_t width,
    uint32_t height,
    uint32_t refresh_mhz,
    const uint8_t *guid16,
    size_t guid_len,
    const uint8_t *name,
    size_t name_len,
    const uint8_t *serial,
    size_t serial_len,
    uint64_t *idd_luid_out,
    uint32_t *target_id_out,
    uint32_t *winerr_out
) {
    if (handle == 0 || !guid16 || guid_len != 16 || name_len > 13 || serial_len > 13) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    sudovda_add_params in;
    memset(&in, 0, sizeof(in));
    in.width = width;
    in.height = height;
    in.refresh_rate = refresh_mhz;
    memcpy(in.monitor_guid, guid16, 16);
    if (name && name_len > 0) {
        memcpy(in.device_name, name, name_len);
    }
    if (serial && serial_len > 0) {
        memcpy(in.serial_number, serial, serial_len);
    }
    sudovda_add_out out;
    memset(&out, 0, sizeof(out));
    int32_t rc = send_ioctl(
        (HANDLE)(uintptr_t)handle, SUDOVDA_IOCTL_ADD,
        &in, (DWORD)sizeof(in), &out, (DWORD)sizeof(out), winerr_out
    );
    if (rc != PLANCK_VDD_OK) {
        return rc;
    }
    if (idd_luid_out) {
        *idd_luid_out = luid_to_u64(out.adapter_luid);
    }
    if (target_id_out) {
        *target_id_out = out.target_id;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_remove(
    uint64_t handle,
    const uint8_t *guid16,
    size_t guid_len,
    uint32_t *winerr_out
) {
    if (handle == 0 || !guid16 || guid_len != 16) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    int32_t rc = send_ioctl(
        (HANDLE)(uintptr_t)handle, SUDOVDA_IOCTL_REMOVE,
        guid16, 16, NULL, 0, winerr_out
    );
    if (rc == PLANCK_VDD_ERR_NOT_FOUND) {
        return PLANCK_VDD_OK;
    }
    return rc;
}

int32_t planck_vdd_read_registry(
    uint8_t *gpu_name_out,
    size_t gpu_name_cap,
    size_t *gpu_name_len_out,
    uint32_t *max_monitors_out
) {
    if (gpu_name_len_out) {
        *gpu_name_len_out = 0;
    }
    if (max_monitors_out) {
        *max_monitors_out = 10;
    }
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\SudoMaker\\SudoVDA", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return PLANCK_VDD_OK;
    }
    wchar_t wgpu[256];
    DWORD sz = sizeof(wgpu) - sizeof(wchar_t);
    DWORD typ = 0;
    if (RegQueryValueExW(key, L"gpuName", NULL, &typ, (LPBYTE)wgpu, &sz) == ERROR_SUCCESS && typ == REG_SZ) {
        wgpu[sz / sizeof(wchar_t)] = L'\0';
        size_t n = wide_to_utf8(wgpu, gpu_name_out, gpu_name_cap);
        if (gpu_name_len_out) {
            *gpu_name_len_out = n;
        }
    }
    DWORD max_m = 0;
    sz = sizeof(max_m);
    if (RegQueryValueExW(key, L"maxMonitors", NULL, &typ, (LPBYTE)&max_m, &sz) == ERROR_SUCCESS &&
        typ == REG_DWORD && max_m > 0 && max_monitors_out) {
        *max_monitors_out = max_m;
    }
    RegCloseKey(key);
    return PLANCK_VDD_OK;
}

#else

#include "vdd_stub.c"

#endif
