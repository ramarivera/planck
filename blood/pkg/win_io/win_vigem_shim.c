/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows C11 runtime-loaded shim for ViGEmBus virtual controllers (Xbox 360 / DS4) */
/* and XInput physical gamepad capture (`cfgmgr32.dll`, `xinput1_4.dll`). */

#include "win_io_shim.h"

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef uint32_t (WINAPI *pfn_cm_list_size_w)(ULONG *, const GUID *, LPCWSTR, ULONG);
typedef uint32_t (WINAPI *pfn_cm_list_w)(const GUID *, LPCWSTR, LPWSTR, ULONG, ULONG);

typedef DWORD (WINAPI *pfn_xinput_get_state)(DWORD, void *);
typedef DWORD (WINAPI *pfn_xinput_set_state)(DWORD, void *);
typedef DWORD (WINAPI *pfn_xinput_get_caps)(DWORD, DWORD, void *);
typedef DWORD (WINAPI *pfn_xinput_get_batt)(DWORD, BYTE, void *);

static const GUID VIGEM_IFACE_GUID = {
    0x96E42B22u, 0xF5E9u, 0x42F8u,
    {0xB0u, 0x43u, 0xEDu, 0x0Fu, 0x93u, 0x2Fu, 0x01u, 0x4Fu}
};

enum {
    VIGEM_IOCTL_PLUGIN = (0x2Au << 16) | (2u << 14) | ((0x801u + 0x000u) << 2),
    VIGEM_IOCTL_UNPLUG = (0x2Au << 16) | (2u << 14) | ((0x801u + 0x001u) << 2),
    VIGEM_IOCTL_CHECK_VER = (0x2Au << 16) | (2u << 14) | ((0x801u + 0x002u) << 2),
    VIGEM_IOCTL_WAIT_READY = (0x2Au << 16) | (2u << 14) | ((0x801u + 0x003u) << 2),
    VIGEM_IOCTL_XUSB_NOTIFY = (0x2Au << 16) | (3u << 14) | ((0x801u + 0x200u) << 2),
    VIGEM_IOCTL_DS4_NOTIFY = (0x2Au << 16) | (2u << 14) | ((0x801u + 0x203u) << 2),
    VIGEM_COMMON_VER = 1u,
    VIGEM_MAX_SER = 255u,
};

typedef struct vg_api {
    pfn_cm_list_size_w cm_list_size_w;
    pfn_cm_list_w cm_list_w;
} vg_api;

static vg_api g_vg_api;
static INIT_ONCE g_vg_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK vg_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    HMODULE cm = LoadLibraryW(L"cfgmgr32.dll");
    if (cm) {
        g_vg_api.cm_list_size_w = (pfn_cm_list_size_w)(void *)GetProcAddress(cm, "CM_Get_Device_Interface_List_SizeW");
        g_vg_api.cm_list_w = (pfn_cm_list_w)(void *)GetProcAddress(cm, "CM_Get_Device_Interface_ListW");
    }
    return TRUE;
}

static void ensure_vg_api(void) {
    (void)InitOnceExecuteOnce(&g_vg_once, vg_init_cb, NULL, NULL);
}

static void vg_write_err(uint8_t *buf, size_t cap, const char *op, DWORD err) {
    if (!buf || cap == 0) {
        return;
    }
    if (err != 0) {
        (void)snprintf((char *)buf, cap, "%s failed (win32=%lu)", op, (unsigned long)err);
    } else {
        (void)snprintf((char *)buf, cap, "%s", op);
    }
}

static wchar_t *vigem_get_interface_list(void) {
    ensure_vg_api();
    if (!g_vg_api.cm_list_size_w || !g_vg_api.cm_list_w) {
        return NULL;
    }
    ULONG len = 0;
    if (g_vg_api.cm_list_size_w(&len, &VIGEM_IFACE_GUID, NULL, 0u /* PRESENT */) != 0 || len <= 1u || len > 65536u) {
        return NULL;
    }
    wchar_t *buf = (wchar_t *)calloc(len, sizeof(wchar_t));
    if (!buf) {
        return NULL;
    }
    if (g_vg_api.cm_list_w(&VIGEM_IFACE_GUID, NULL, buf, len, 0u) != 0 || buf[0] == 0) {
        free(buf);
        return NULL;
    }
    return buf;
}

int32_t planck_winio_vigem_is_installed(uint32_t *installed_out) {
    wchar_t *list = vigem_get_interface_list();
    if (installed_out) {
        *installed_out = list ? 1u : 0u;
    }
    free(list);
    return PLANCK_WIN_OK;
}

/* Notification IOCTLs must stay armed while the session pumps video. Both
 * buffers and the OVERLAPPED must live until completion or cancellation. */
typedef struct vigem_notification {
    OVERLAPPED ov;
    uint8_t buf[16];
    BOOL pending;
} vigem_notification;

typedef struct vigem_bus_ctx {
    HANDLE h;
    HANDLE ev;
    CRITICAL_SECTION cs;
    vigem_notification notifications[VIGEM_MAX_SER + 1];
} vigem_bus_ctx;

static DWORD vigem_ioctl_sync(vigem_bus_ctx *b, DWORD code, const void *in, DWORD in_len, void *out, DWORD out_len) {
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = b->ev;
    ResetEvent(b->ev);
    DWORD n = 0;
    BOOL ok = DeviceIoControl(b->h, code, (LPVOID)in, in_len, out, out_len, &n, &ov);
    if (!ok) {
        DWORD e = GetLastError();
        if (e != ERROR_IO_PENDING) {
            return e;
        }
        if (!GetOverlappedResult(b->h, &ov, &n, TRUE)) {
            return GetLastError();
        }
    }
    return ERROR_SUCCESS;
}

typedef struct vigem_serial_req {
    uint32_t size;
    uint32_t serial_no;
} vigem_serial_req;

typedef struct vigem_plugin_req {
    uint32_t size;
    uint32_t serial_no;
    uint32_t target_type;
    uint16_t vid;
    uint16_t pid;
} vigem_plugin_req;

void *planck_winio_vigem_open(
    int32_t *err_code_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    wchar_t *list = vigem_get_interface_list();
    if (!list) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOT_FOUND;
        }
        vg_write_err(err_ptr, err_len, "ViGEmBus is not installed", 0);
        return NULL;
    }
    DWORD last_err = 0;
    vigem_bus_ctx *opened = NULL;
    for (wchar_t *p = list; *p != 0; p += wcslen(p) + 1u) {
        HANDLE h = CreateFileW(
            p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            NULL, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH | FILE_FLAG_OVERLAPPED,
            NULL);
        if (h == INVALID_HANDLE_VALUE) {
            last_err = GetLastError();
            continue;
        }
        HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!ev) {
            last_err = GetLastError();
            CloseHandle(h);
            continue;
        }
        vigem_bus_ctx *b = (vigem_bus_ctx *)calloc(1, sizeof(*b));
        if (!b) {
            CloseHandle(ev);
            CloseHandle(h);
            free(list);
            if (err_code_out) {
                *err_code_out = PLANCK_WIN_ERR_NOMEM;
            }
            return NULL;
        }
        b->h = h;
        b->ev = ev;
        InitializeCriticalSection(&b->cs);
        vigem_serial_req ver = {8u, VIGEM_COMMON_VER};
        DWORD rc = vigem_ioctl_sync(b, VIGEM_IOCTL_CHECK_VER, &ver, 8u, NULL, 0u);
        if (rc == ERROR_SUCCESS) {
            opened = b;
            break;
        }
        last_err = rc;
        DeleteCriticalSection(&b->cs);
        CloseHandle(ev);
        CloseHandle(h);
        free(b);
    }
    free(list);
    if (!opened) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        if (win32_err_out) {
            *win32_err_out = last_err;
        }
        vg_write_err(err_ptr, err_len, "open ViGEmBus", last_err);
    }
    return opened;
}

int32_t planck_winio_vigem_plug(
    void *bus_ctx, uint32_t target_type, uint16_t vid, uint16_t pid,
    uint32_t *serial_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (serial_out) {
        *serial_out = 0;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!bus_ctx) {
        return PLANCK_WIN_ERR_INVALID;
    }
    vigem_bus_ctx *b = (vigem_bus_ctx *)bus_ctx;
    EnterCriticalSection(&b->cs);
    vigem_plugin_req req;
    req.size = (uint32_t)sizeof(req);
    req.target_type = target_type;
    req.vid = vid;
    req.pid = pid;
    DWORD rc = ERROR_GEN_FAILURE;
    for (uint32_t s = 1u; s <= VIGEM_MAX_SER; s++) {
        req.serial_no = s;
        rc = vigem_ioctl_sync(b, VIGEM_IOCTL_PLUGIN, &req, req.size, NULL, 0u);
        if (rc == ERROR_SUCCESS) {
            break;
        }
    }
    if (rc != ERROR_SUCCESS) {
        LeaveCriticalSection(&b->cs);
        if (win32_err_out) {
            *win32_err_out = rc;
        }
        vg_write_err(err_ptr, err_len, "ViGEmBus plug in", rc);
        return PLANCK_WIN_ERR_WIN32;
    }
    vigem_serial_req wait_req = {8u, req.serial_no};
    DWORD wrc = vigem_ioctl_sync(b, VIGEM_IOCTL_WAIT_READY, &wait_req, 8u, NULL, 0u);
    if (wrc != ERROR_SUCCESS && wrc != ERROR_INVALID_PARAMETER) {
        (void)vigem_ioctl_sync(b, VIGEM_IOCTL_UNPLUG, &wait_req, 8u, NULL, 0u);
        LeaveCriticalSection(&b->cs);
        if (win32_err_out) {
            *win32_err_out = wrc;
        }
        vg_write_err(err_ptr, err_len, "ViGEmBus wait device ready", wrc);
        return PLANCK_WIN_ERR_WIN32;
    }
    LeaveCriticalSection(&b->cs);
    if (serial_out) {
        *serial_out = req.serial_no;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_winio_vigem_submit_raw(
    void *bus_ctx, uint32_t ioctl_code, const uint8_t *report_ptr, size_t report_len,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!bus_ctx || !report_ptr || report_len == 0 || report_len > 256u) {
        return PLANCK_WIN_ERR_INVALID;
    }
    vigem_bus_ctx *b = (vigem_bus_ctx *)bus_ctx;
    EnterCriticalSection(&b->cs);
    DWORD rc = vigem_ioctl_sync(b, ioctl_code, report_ptr, (DWORD)report_len, NULL, 0u);
    LeaveCriticalSection(&b->cs);
    if (rc == ERROR_NO_MORE_ITEMS) {
        return PLANCK_WIN_ERR_NO_ITEMS;
    }
    if (rc != ERROR_SUCCESS) {
        if (win32_err_out) {
            *win32_err_out = rc;
        }
        vg_write_err(err_ptr, err_len, "ViGEmBus submit report", rc);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

static void vigem_stop_notification(vigem_bus_ctx *b, uint32_t serial) {
    vigem_notification *req = &b->notifications[serial];
    if (req->pending) {
        DWORD n;
        (void)CancelIoEx(b->h, &req->ov);
        (void)GetOverlappedResult(b->h, &req->ov, &n, TRUE);
    }
    if (req->ov.hEvent) CloseHandle(req->ov.hEvent);
    memset(req, 0, sizeof(*req));
}

static DWORD vigem_next_notification(vigem_bus_ctx *b, uint32_t serial, BOOL ds4,
                                     DWORD timeout_ms, uint8_t *buf) {
    vigem_notification *req = &b->notifications[serial];
    DWORD n = 0;
    if (!req->pending) {
        HANDLE ev = req->ov.hEvent;
        if (!ev) ev = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!ev) return GetLastError();
        memset(&req->ov, 0, sizeof(req->ov));
        req->ov.hEvent = ev;
        ResetEvent(ev);
        memset(req->buf, 0, sizeof(req->buf));
        DWORD sz = ds4 ? 16u : 12u;
        DWORD code = ds4 ? VIGEM_IOCTL_DS4_NOTIFY : VIGEM_IOCTL_XUSB_NOTIFY;
        memcpy(req->buf, &sz, 4u);
        memcpy(req->buf + 4, &serial, 4u);
        if (!DeviceIoControl(b->h, code, req->buf, sz, req->buf, sz, &n, &req->ov)) {
            DWORD rc = GetLastError();
            if (rc != ERROR_IO_PENDING) return rc;
            req->pending = TRUE;
        }
    }
    if (req->pending) {
        DWORD w = WaitForSingleObject(req->ov.hEvent, timeout_ms);
        if (w == WAIT_TIMEOUT) return ERROR_IO_INCOMPLETE;
        if (w == WAIT_FAILED) return GetLastError();
        if (!GetOverlappedResult(b->h, &req->ov, &n, FALSE)) {
            DWORD rc = GetLastError();
            req->pending = rc == ERROR_IO_INCOMPLETE;
            return rc;
        }
        req->pending = FALSE;
    }
    if (n < 10u) return ERROR_INVALID_DATA;
    memcpy(buf, req->buf, 10u);
    return ERROR_SUCCESS;
}

int32_t planck_winio_vigem_poll_rumble(
    void *bus_ctx, uint32_t serial, uint32_t is_ds4,
    uint8_t *large_out, uint8_t *small_out, uint32_t *has_event_out,
    uint32_t timeout_ms, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (large_out) {
        *large_out = 0;
    }
    if (small_out) {
        *small_out = 0;
    }
    if (has_event_out) {
        *has_event_out = 0;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!bus_ctx || serial == 0 || serial > VIGEM_MAX_SER) {
        return PLANCK_WIN_ERR_INVALID;
    }
    vigem_bus_ctx *b = (vigem_bus_ctx *)bus_ctx;
    uint8_t buf[10];
    EnterCriticalSection(&b->cs);
    DWORD rc = vigem_next_notification(b, serial, is_ds4 != 0u, timeout_ms, buf);
    LeaveCriticalSection(&b->cs);
    if (rc == ERROR_IO_INCOMPLETE) return PLANCK_WIN_OK;
    if (rc != ERROR_SUCCESS) {
        if (win32_err_out) *win32_err_out = rc;
        vg_write_err(err_ptr, err_len, "ViGEmBus notification", rc);
        return PLANCK_WIN_ERR_WIN32;
    }
    if (is_ds4) {
        if (small_out) {
            *small_out = buf[8];
        }
        if (large_out) {
            *large_out = buf[9];
        }
    } else {
        if (large_out) {
            *large_out = buf[8];
        }
        if (small_out) {
            *small_out = buf[9];
        }
    }
    if (has_event_out) {
        *has_event_out = 1u;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_winio_vigem_unplug(
    void *bus_ctx, uint32_t serial, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!bus_ctx || serial == 0 || serial > VIGEM_MAX_SER) {
        return PLANCK_WIN_ERR_INVALID;
    }
    vigem_bus_ctx *b = (vigem_bus_ctx *)bus_ctx;
    vigem_serial_req req = {8u, serial};
    EnterCriticalSection(&b->cs);
    vigem_stop_notification(b, serial);
    DWORD rc = vigem_ioctl_sync(b, VIGEM_IOCTL_UNPLUG, &req, 8u, NULL, 0u);
    LeaveCriticalSection(&b->cs);
    if (rc != ERROR_SUCCESS) {
        if (win32_err_out) {
            *win32_err_out = rc;
        }
        vg_write_err(err_ptr, err_len, "ViGEmBus unplug", rc);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

void planck_winio_vigem_close(void *bus_ctx) {
    if (!bus_ctx) {
        return;
    }
    vigem_bus_ctx *b = (vigem_bus_ctx *)bus_ctx;
    for (uint32_t i = 1; i <= VIGEM_MAX_SER; ++i) vigem_stop_notification(b, i);
    if (b->ev) {
        CloseHandle(b->ev);
    }
    if (b->h && b->h != INVALID_HANDLE_VALUE) {
        CloseHandle(b->h);
    }
    DeleteCriticalSection(&b->cs);
    free(b);
}

/* --- XInput capture --- */
typedef struct xinput_ctx {
    pfn_xinput_get_state get_state;
    pfn_xinput_set_state set_state;
    pfn_xinput_get_caps get_caps;
    pfn_xinput_get_batt get_batt;
} xinput_ctx;

static xinput_ctx g_xinput;
static INIT_ONCE g_xi_once = INIT_ONCE_STATIC_INIT;
static int g_xi_ok = 0;

static BOOL CALLBACK xi_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    static const wchar_t *dlls[3] = {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"};
    for (int i = 0; i < 3; i++) {
        HMODULE h = LoadLibraryExW(dlls[i], NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!h) {
            continue;
        }
        pfn_xinput_get_state gs = (pfn_xinput_get_state)(void *)GetProcAddress(h, (LPCSTR)(uintptr_t)100u);
        if (!gs) {
            gs = (pfn_xinput_get_state)(void *)GetProcAddress(h, "XInputGetState");
        }
        pfn_xinput_set_state ss = (pfn_xinput_set_state)(void *)GetProcAddress(h, "XInputSetState");
        if (!gs || !ss) {
            FreeLibrary(h);
            continue;
        }
        g_xinput.get_state = gs;
        g_xinput.set_state = ss;
        g_xinput.get_caps = (pfn_xinput_get_caps)(void *)GetProcAddress(h, "XInputGetCapabilities");
        g_xinput.get_batt = (pfn_xinput_get_batt)(void *)GetProcAddress(h, "XInputGetBatteryInformation");
        g_xi_ok = 1;
        return TRUE;
    }
    return TRUE;
}

void *planck_winio_xinput_open(
    int32_t *err_code_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    (void)InitOnceExecuteOnce(&g_xi_once, xi_init_cb, NULL, NULL);
    if (!g_xi_ok) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOT_FOUND;
        }
        vg_write_err(err_ptr, err_len, "no XInput DLL available", 0);
        return NULL;
    }
    return &g_xinput;
}

int32_t planck_winio_xinput_controllers(
    void *ctx, planck_winio_xinput_info_t *out_ptr, size_t out_len, size_t *count_out) {
    if (count_out) {
        *count_out = 0;
    }
    if (!ctx) {
        return PLANCK_WIN_ERR_INVALID;
    }
    xinput_ctx *x = (xinput_ctx *)ctx;
    size_t n = 0;
    for (DWORD i = 0; i < 4u; i++) {
        planck_winio_xinput_state_t st;
        if (x->get_state(i, &st) != ERROR_SUCCESS) {
            continue;
        }
        if (out_ptr && n < out_len) {
            memset(&out_ptr[n], 0, sizeof(out_ptr[n]));
            out_ptr[n].slot = i;
            out_ptr[n].subtype = 1u;
            out_ptr[n].battery_type = 0xFFu;
            out_ptr[n].connected = 1u;
            if (x->get_caps) {
                uint8_t caps[20];
                memset(caps, 0, sizeof(caps));
                if (x->get_caps(i, 0u, caps) == ERROR_SUCCESS) {
                    out_ptr[n].subtype = caps[1];
                }
            }
            if (x->get_batt) {
                uint8_t batt[2] = {0xFFu, 0u};
                if (x->get_batt(i, 0u, batt) == ERROR_SUCCESS) {
                    out_ptr[n].battery_type = batt[0];
                    out_ptr[n].battery_level = batt[1];
                }
            }
        }
        n++;
    }
    if (count_out) {
        *count_out = n;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_winio_xinput_read(
    void *ctx, uint32_t slot, planck_winio_xinput_state_t *state_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!ctx || !state_out || slot >= 4u) {
        return PLANCK_WIN_ERR_NOT_CONN;
    }
    xinput_ctx *x = (xinput_ctx *)ctx;
    DWORD r = x->get_state(slot, state_out);
    if (r == ERROR_DEVICE_NOT_CONNECTED) {
        return PLANCK_WIN_ERR_NOT_CONN;
    }
    if (r != ERROR_SUCCESS) {
        if (win32_err_out) {
            *win32_err_out = r;
        }
        vg_write_err(err_ptr, err_len, "XInputGetState", r);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_winio_xinput_rumble(
    void *ctx, uint32_t slot, uint16_t left_motor, uint16_t right_motor,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!ctx || slot >= 4u) {
        return PLANCK_WIN_ERR_NOT_CONN;
    }
    xinput_ctx *x = (xinput_ctx *)ctx;
    uint16_t vib[2] = {left_motor, right_motor};
    DWORD r = x->set_state(slot, vib);
    if (r == ERROR_DEVICE_NOT_CONNECTED) {
        return PLANCK_WIN_ERR_NOT_CONN;
    }
    if (r != ERROR_SUCCESS) {
        if (win32_err_out) {
            *win32_err_out = r;
        }
        vg_write_err(err_ptr, err_len, "XInputSetState", r);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

void planck_winio_xinput_close(void *ctx) {
    (void)ctx;
}

#else /* !_WIN32 */
typedef int planck_winio_vigem_non_windows_tu;
#endif /* _WIN32 */
