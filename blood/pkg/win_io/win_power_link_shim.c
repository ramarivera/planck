/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows C11 runtime-loaded shim for power, linkinfo, DPI, thread desktop & NVAPI DRS. */

#include "win_io_shim.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

static void pl_write_err(uint8_t *buf, size_t cap, const char *msg) {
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

static void pl_write_win32_err(uint8_t *buf, size_t cap, const char *op, DWORD err) {
    if (!buf || cap == 0) {
        return;
    }
    (void)snprintf((char *)buf, cap, "%s failed (win32=%lu)", op, (unsigned long)err);
}

/* --- Lazy runtime DLL resolution via InitOnceExecuteOnce --- */
typedef DWORD (WINAPI *pfn_set_exec_state)(DWORD);
typedef BOOL (WINAPI *pfn_lock_workstation)(void);
typedef HDESK (WINAPI *pfn_open_input_desktop)(DWORD, BOOL, ACCESS_MASK);
typedef BOOL (WINAPI *pfn_set_thread_desktop)(HDESK);
typedef BOOL (WINAPI *pfn_close_desktop)(HDESK);
typedef HDESK (WINAPI *pfn_get_thread_desktop)(DWORD);
typedef BOOL (WINAPI *pfn_get_user_obj_info_w)(HANDLE, int, PVOID, DWORD, LPDWORD);
typedef HANDLE (WINAPI *pfn_set_thread_dpi_ctx)(HANDLE);
typedef ULONG (WINAPI *pfn_get_adapters_addrs)(ULONG, ULONG, PVOID, PIP_ADAPTER_ADDRESSES, PULONG);
typedef DWORD (WINAPI *pfn_get_best_iface_ex)(struct sockaddr *, PDWORD);
typedef void *(CDECL *pfn_nvapi_query_interface)(uint32_t);

typedef struct win_pl_api {
    pfn_set_exec_state set_exec_state;
    pfn_lock_workstation lock_workstation;
    pfn_open_input_desktop open_input_desktop;
    pfn_set_thread_desktop set_thread_desktop;
    pfn_close_desktop close_desktop;
    pfn_get_thread_desktop get_thread_desktop;
    pfn_get_user_obj_info_w get_user_obj_info_w;
    pfn_set_thread_dpi_ctx set_thread_dpi_ctx;
    pfn_get_adapters_addrs get_adapters_addrs;
    pfn_get_best_iface_ex get_best_iface_ex;
    int64_t qpc_freq;
} win_pl_api;

static win_pl_api g_pl_api;
static INIT_ONCE g_pl_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK pl_init_once_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    HMODULE k32 = LoadLibraryW(L"kernel32.dll");
    HMODULE u32 = LoadLibraryW(L"user32.dll");
    HMODULE iph = LoadLibraryW(L"iphlpapi.dll");
    if (k32) {
        g_pl_api.set_exec_state = (pfn_set_exec_state)(void *)GetProcAddress(k32, "SetThreadExecutionState");
    }
    if (u32) {
        g_pl_api.lock_workstation = (pfn_lock_workstation)(void *)GetProcAddress(u32, "LockWorkStation");
        g_pl_api.open_input_desktop = (pfn_open_input_desktop)(void *)GetProcAddress(u32, "OpenInputDesktop");
        g_pl_api.set_thread_desktop = (pfn_set_thread_desktop)(void *)GetProcAddress(u32, "SetThreadDesktop");
        g_pl_api.close_desktop = (pfn_close_desktop)(void *)GetProcAddress(u32, "CloseDesktop");
        g_pl_api.get_thread_desktop = (pfn_get_thread_desktop)(void *)GetProcAddress(u32, "GetThreadDesktop");
        g_pl_api.get_user_obj_info_w = (pfn_get_user_obj_info_w)(void *)GetProcAddress(u32, "GetUserObjectInformationW");
        g_pl_api.set_thread_dpi_ctx = (pfn_set_thread_dpi_ctx)(void *)GetProcAddress(u32, "SetThreadDpiAwarenessContext");
    }
    if (iph) {
        g_pl_api.get_adapters_addrs = (pfn_get_adapters_addrs)(void *)GetProcAddress(iph, "GetAdaptersAddresses");
        g_pl_api.get_best_iface_ex = (pfn_get_best_iface_ex)(void *)GetProcAddress(iph, "GetBestInterfaceEx");
    }
    LARGE_INTEGER freq;
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
        g_pl_api.qpc_freq = (int64_t)freq.QuadPart;
    }
    return TRUE;
}

static void ensure_pl_api(void) {
    (void)InitOnceExecuteOnce(&g_pl_once, pl_init_once_cb, NULL, NULL);
}

int32_t planck_win_is_windows(void) {
    return 1;
}

int32_t planck_win_qpc_now_ns(int64_t *ns_out) {
    ensure_pl_api();
    if (!ns_out) {
        return PLANCK_WIN_ERR_INVALID;
    }
    if (g_pl_api.qpc_freq <= 0) {
        *ns_out = 0;
        return PLANCK_WIN_ERR_BACKEND;
    }
    LARGE_INTEGER cnt;
    QueryPerformanceCounter(&cnt);
    uint64_t c = (uint64_t)cnt.QuadPart;
    uint64_t f = (uint64_t)g_pl_api.qpc_freq;
    *ns_out = (int64_t)((c / f) * 1000000000ULL + ((c % f) * 1000000000ULL) / f);
    return PLANCK_WIN_OK;
}

/* --- WakeGuard thread holding SetThreadExecutionState --- */
typedef struct wake_guard_ctx {
    HANDLE ready_ev;
    HANDLE stop_ev;
    HANDLE thread;
    DWORD flags;
    DWORD err;
    int ok;
} wake_guard_ctx;

static DWORD WINAPI wake_guard_thread(LPVOID param) {
    wake_guard_ctx *w = (wake_guard_ctx *)param;
    DWORD prev = g_pl_api.set_exec_state(w->flags);
    if (prev == 0) {
        w->err = GetLastError();
        w->ok = 0;
        SetEvent(w->ready_ev);
        return 0;
    }
    w->ok = 1;
    SetEvent(w->ready_ev);
    (void)WaitForSingleObject(w->stop_ev, INFINITE);
    (void)g_pl_api.set_exec_state(0x80000000u); /* ES_CONTINUOUS */
    return 0;
}

void *planck_win_power_keep_awake(
    uint32_t flags, int32_t *err_code_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len) {
    ensure_pl_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_pl_api.set_exec_state) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        pl_write_err(err_ptr, err_len, "SetThreadExecutionState unavailable");
        return NULL;
    }
    wake_guard_ctx *w = (wake_guard_ctx *)calloc(1, sizeof(*w));
    if (!w) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }
    w->flags = flags;
    w->ready_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    w->stop_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!w->ready_ev || !w->stop_ev) {
        DWORD e = GetLastError();
        if (w->ready_ev) {
            CloseHandle(w->ready_ev);
        }
        if (w->stop_ev) {
            CloseHandle(w->stop_ev);
        }
        free(w);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        if (win32_err_out) {
            *win32_err_out = e;
        }
        pl_write_win32_err(err_ptr, err_len, "CreateEventW", e);
        return NULL;
    }
    w->thread = CreateThread(NULL, 0, wake_guard_thread, w, 0, NULL);
    if (!w->thread) {
        DWORD e = GetLastError();
        CloseHandle(w->ready_ev);
        CloseHandle(w->stop_ev);
        free(w);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        if (win32_err_out) {
            *win32_err_out = e;
        }
        pl_write_win32_err(err_ptr, err_len, "CreateThread", e);
        return NULL;
    }
    (void)WaitForSingleObject(w->ready_ev, INFINITE);
    if (!w->ok) {
        DWORD e = w->err;
        (void)WaitForSingleObject(w->thread, INFINITE);
        CloseHandle(w->thread);
        CloseHandle(w->ready_ev);
        CloseHandle(w->stop_ev);
        free(w);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        if (win32_err_out) {
            *win32_err_out = e;
        }
        pl_write_win32_err(err_ptr, err_len, "SetThreadExecutionState", e);
        return NULL;
    }
    return w;
}

void planck_win_power_release_awake(void *ctx) {
    if (!ctx) {
        return;
    }
    wake_guard_ctx *w = (wake_guard_ctx *)ctx;
    if (w->stop_ev) {
        SetEvent(w->stop_ev);
    }
    if (w->thread) {
        (void)WaitForSingleObject(w->thread, INFINITE);
        CloseHandle(w->thread);
        w->thread = NULL;
    }
    if (w->ready_ev) {
        CloseHandle(w->ready_ev);
        w->ready_ev = NULL;
    }
    if (w->stop_ev) {
        CloseHandle(w->stop_ev);
        w->stop_ev = NULL;
    }
    free(w);
}

int32_t planck_win_power_lock_screen(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_pl_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_pl_api.lock_workstation) {
        pl_write_err(err_ptr, err_len, "LockWorkStation unavailable");
        return PLANCK_WIN_ERR_BACKEND;
    }
    if (!g_pl_api.lock_workstation()) {
        DWORD e = GetLastError();
        if (win32_err_out) {
            *win32_err_out = e;
        }
        pl_write_win32_err(err_ptr, err_len, "LockWorkStation", e);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

/* --- Input desktop sync & Per-Monitor-V2 DPI --- */
static int desktop_names_equal(HDESK a, HDESK b) {
    if (!a || !b || !g_pl_api.get_user_obj_info_w) {
        return 0;
    }
    wchar_t na[256];
    wchar_t nb[256];
    DWORD need_a = 0;
    DWORD need_b = 0;
    memset(na, 0, sizeof(na));
    memset(nb, 0, sizeof(nb));
    if (!g_pl_api.get_user_obj_info_w(a, 2 /* UOI_NAME */, na, (DWORD)(sizeof(na) - sizeof(wchar_t)), &need_a)) {
        return 0;
    }
    if (!g_pl_api.get_user_obj_info_w(b, 2 /* UOI_NAME */, nb, (DWORD)(sizeof(nb) - sizeof(wchar_t)), &need_b)) {
        return 0;
    }
    return na[0] != 0 && wcscmp(na, nb) == 0;
}

int32_t planck_win_sync_thread_desktop(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_pl_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_pl_api.open_input_desktop || !g_pl_api.set_thread_desktop || !g_pl_api.close_desktop) {
        pl_write_err(err_ptr, err_len, "desktop APIs unavailable");
        return PLANCK_WIN_ERR_BACKEND;
    }
    HDESK input_desk = g_pl_api.open_input_desktop(0x1u, FALSE, GENERIC_ALL);
    if (!input_desk) {
        DWORD e = GetLastError();
        if (win32_err_out) {
            *win32_err_out = e;
        }
        pl_write_win32_err(err_ptr, err_len, "OpenInputDesktop", e);
        return PLANCK_WIN_ERR_WIN32;
    }
    if (g_pl_api.get_thread_desktop) {
        HDESK cur = g_pl_api.get_thread_desktop(GetCurrentThreadId());
        if (cur && desktop_names_equal(input_desk, cur)) {
            g_pl_api.close_desktop(input_desk);
            return PLANCK_WIN_OK;
        }
    }
    if (!g_pl_api.set_thread_desktop(input_desk)) {
        DWORD e = GetLastError();
        g_pl_api.close_desktop(input_desk);
        if (win32_err_out) {
            *win32_err_out = e;
        }
        pl_write_win32_err(err_ptr, err_len, "SetThreadDesktop", e);
        return PLANCK_WIN_ERR_WIN32;
    }
    /* Close our handle reference; the thread holds its own reference now. */
    (void)g_pl_api.close_desktop(input_desk);
    return PLANCK_WIN_OK;
}

int32_t planck_win_dpi_enter_per_monitor_v2(
    uint64_t *prev_ctx_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_pl_api();
    if (prev_ctx_out) {
        *prev_ctx_out = 0;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_pl_api.set_thread_dpi_ctx) {
        pl_write_err(err_ptr, err_len, "SetThreadDpiAwarenessContext needs Windows 10 1607+");
        return PLANCK_WIN_ERR_BACKEND;
    }
    HANDLE pm_v2 = (HANDLE)(intptr_t)-4;
    HANDLE old = g_pl_api.set_thread_dpi_ctx(pm_v2);
    if (!old) {
        DWORD e = GetLastError();
        if (win32_err_out) {
            *win32_err_out = e;
        }
        pl_write_win32_err(err_ptr, err_len, "SetThreadDpiAwarenessContext", e);
        return PLANCK_WIN_ERR_WIN32;
    }
    if (prev_ctx_out) {
        *prev_ctx_out = (uint64_t)(uintptr_t)old;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_dpi_restore(
    uint64_t prev_ctx, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_pl_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!prev_ctx) {
        return PLANCK_WIN_OK;
    }
    if (!g_pl_api.set_thread_dpi_ctx) {
        pl_write_err(err_ptr, err_len, "SetThreadDpiAwarenessContext unavailable");
        return PLANCK_WIN_ERR_BACKEND;
    }
    HANDLE ok = g_pl_api.set_thread_dpi_ctx((HANDLE)(uintptr_t)prev_ctx);
    if (!ok) {
        DWORD e = GetLastError();
        if (win32_err_out) {
            *win32_err_out = e;
        }
        pl_write_win32_err(err_ptr, err_len, "SetThreadDpiAwarenessContext(restore)", e);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

/* --- LinkInfo via GetAdaptersAddresses / GetBestInterfaceEx --- */
static void fill_link_info(planck_win_link_info_t *dst, const IP_ADAPTER_ADDRESSES *a) {
    memset(dst, 0, sizeof(*dst));
    dst->if_index = a->IfIndex;
    dst->ipv6_if_index = a->Ipv6IfIndex;
    dst->if_type = a->IfType;
    dst->mtu = a->Mtu;
    dst->tx_link_speed_bps = a->TransmitLinkSpeed;
    dst->rx_link_speed_bps = a->ReceiveLinkSpeed;
    if (a->FriendlyName) {
        int n = WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, (char *)dst->name, (int)(sizeof(dst->name) - 1), NULL, NULL);
        if (n > 1) {
            dst->name_len = (uint32_t)(n - 1);
        }
    } else if (a->AdapterName) {
        size_t len = strlen(a->AdapterName);
        if (len >= sizeof(dst->name)) {
            len = sizeof(dst->name) - 1;
        }
        memcpy(dst->name, a->AdapterName, len);
        dst->name[len] = 0;
        dst->name_len = (uint32_t)len;
    }
}

static IP_ADAPTER_ADDRESSES *fetch_adapters(uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_pl_api();
    if (!g_pl_api.get_adapters_addrs) {
        pl_write_err(err_ptr, err_len, "GetAdaptersAddresses unavailable");
        return NULL;
    }
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG sz = 16384u;
    for (int attempt = 0; attempt < 4; attempt++) {
        if (sz > (16u * 1024u * 1024u)) {
            pl_write_err(err_ptr, err_len, "GetAdaptersAddresses buffer exceeded cap");
            return NULL;
        }
        IP_ADAPTER_ADDRESSES *buf = (IP_ADAPTER_ADDRESSES *)malloc(sz);
        if (!buf) {
            pl_write_err(err_ptr, err_len, "out of memory");
            return NULL;
        }
        ULONG rc = g_pl_api.get_adapters_addrs(AF_UNSPEC, flags, NULL, buf, &sz);
        if (rc == ERROR_SUCCESS) {
            return buf;
        }
        free(buf);
        if (rc != ERROR_BUFFER_OVERFLOW) {
            if (win32_err_out) {
                *win32_err_out = rc;
            }
            pl_write_win32_err(err_ptr, err_len, "GetAdaptersAddresses", rc);
            return NULL;
        }
    }
    pl_write_err(err_ptr, err_len, "GetAdaptersAddresses overflow persisted");
    return NULL;
}

int32_t planck_win_link_probe_index(
    uint32_t if_index, planck_win_link_info_t *info_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!info_out || if_index == 0) {
        return PLANCK_WIN_ERR_INVALID;
    }
    IP_ADAPTER_ADDRESSES *list = fetch_adapters(win32_err_out, err_ptr, err_len);
    if (!list) {
        return (win32_err_out && *win32_err_out != 0) ? PLANCK_WIN_ERR_WIN32 : PLANCK_WIN_ERR_BACKEND;
    }
    int found = 0;
    for (IP_ADAPTER_ADDRESSES *a = list; a != NULL; a = a->Next) {
        if (a->IfIndex == if_index || a->Ipv6IfIndex == if_index) {
            fill_link_info(info_out, a);
            found = 1;
            break;
        }
    }
    free(list);
    if (!found) {
        pl_write_err(err_ptr, err_len, "interface index not found");
        return PLANCK_WIN_ERR_NOT_FOUND;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_link_list_adapters(
    planck_win_link_info_t *out_ptr, size_t out_len, size_t *count_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (count_out) {
        *count_out = 0;
    }
    IP_ADAPTER_ADDRESSES *list = fetch_adapters(win32_err_out, err_ptr, err_len);
    if (!list) {
        return (win32_err_out && *win32_err_out != 0) ? PLANCK_WIN_ERR_WIN32 : PLANCK_WIN_ERR_BACKEND;
    }
    size_t n = 0;
    for (IP_ADAPTER_ADDRESSES *a = list; a != NULL; a = a->Next) {
        if (out_ptr && n < out_len) {
            fill_link_info(&out_ptr[n], a);
        }
        n++;
    }
    free(list);
    if (count_out) {
        *count_out = n;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_link_route_for_addr(
    uint32_t is_v6, const uint8_t *addr_ptr, size_t addr_len,
    planck_win_link_info_t *info_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len) {
    ensure_pl_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!addr_ptr || !info_out) {
        return PLANCK_WIN_ERR_INVALID;
    }
    if (!g_pl_api.get_best_iface_ex) {
        pl_write_err(err_ptr, err_len, "GetBestInterfaceEx unavailable");
        return PLANCK_WIN_ERR_BACKEND;
    }
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof(ss));
    if (is_v6 == 0) {
        if (addr_len < 4) {
            return PLANCK_WIN_ERR_INVALID;
        }
        struct sockaddr_in *sin = (struct sockaddr_in *)&ss;
        sin->sin_family = AF_INET;
        memcpy(&sin->sin_addr, addr_ptr, 4);
    } else {
        if (addr_len < 16) {
            return PLANCK_WIN_ERR_INVALID;
        }
        struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)&ss;
        sin6->sin6_family = AF_INET6;
        memcpy(&sin6->sin6_addr, addr_ptr, 16);
    }
    DWORD best_idx = 0;
    DWORD rc = g_pl_api.get_best_iface_ex((struct sockaddr *)&ss, &best_idx);
    if (rc != NO_ERROR) {
        if (win32_err_out) {
            *win32_err_out = rc;
        }
        pl_write_win32_err(err_ptr, err_len, "GetBestInterfaceEx", rc);
        return PLANCK_WIN_ERR_WIN32;
    }
    return planck_win_link_probe_index(best_idx, info_out, win32_err_out, err_ptr, err_len);
}

/* --- NVIDIA DRS GPU Power Guard via nvapi64.dll --- */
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
    NV_ID_GET_ERR = 0x6C2D048Cu,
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

static INIT_ONCE g_nv_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_nv_cs;
static pfn_nvapi_query_interface g_nv_query = NULL;
static int32_t g_nv_init_status = -1;

typedef int32_t (CDECL *nv_fn0)(void);
typedef int32_t (CDECL *nv_fn1)(uintptr_t);
typedef int32_t (CDECL *nv_fn2)(uintptr_t, uintptr_t);
typedef int32_t (CDECL *nv_fn3)(uintptr_t, uintptr_t, uintptr_t);
typedef int32_t (CDECL *nv_fn4)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);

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
        pl_write_err(err_ptr, err_len, "nvapi64.dll unavailable or NvAPI_Initialize failed");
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

void *planck_win_gpu_drs_acquire(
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
        pl_write_err(err_ptr, err_len, "NvAPI_DRS_CreateSession failed");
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
        pl_write_err(err_ptr, err_len, "NvAPI_DRS_LoadSettings failed");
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
    pl_write_err(err_ptr, err_len, "NVAPI DRS apply policy failed");
    return NULL;
}

int32_t planck_win_gpu_drs_release(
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
        pl_write_err(err_ptr, err_len, "NVAPI DRS restore policy failed");
        return PLANCK_WIN_ERR_BACKEND;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_gpu_drs_read_pstate(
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
        pl_write_err(err_ptr, err_len, "NVAPI DRS read pstate failed");
        return PLANCK_WIN_ERR_BACKEND;
    }
    return PLANCK_WIN_OK;
}

#else /* !_WIN32 */

int32_t planck_win_is_windows(void) {
    return 0;
}

int32_t planck_win_qpc_now_ns(int64_t *ns_out) {
    if (ns_out) {
        *ns_out = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void *planck_win_power_keep_awake(
    uint32_t flags, int32_t *err_code_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)flags;
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return NULL;
}

void planck_win_power_release_awake(void *ctx) {
    (void)ctx;
}

int32_t planck_win_power_lock_screen(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_sync_thread_desktop(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dpi_enter_per_monitor_v2(
    uint64_t *prev_ctx_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (prev_ctx_out) {
        *prev_ctx_out = 0;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_dpi_restore(
    uint64_t prev_ctx, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)prev_ctx;
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_link_probe_index(
    uint32_t if_index, planck_win_link_info_t *info_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)if_index;
    if (info_out) {
        memset(info_out, 0, sizeof(*info_out));
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_link_list_adapters(
    planck_win_link_info_t *out_ptr, size_t out_len, size_t *count_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)out_ptr;
    (void)out_len;
    if (count_out) {
        *count_out = 0;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_link_route_for_addr(
    uint32_t is_v6, const uint8_t *addr_ptr, size_t addr_len,
    planck_win_link_info_t *info_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)is_v6;
    (void)addr_ptr;
    (void)addr_len;
    if (info_out) {
        memset(info_out, 0, sizeof(*info_out));
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void *planck_win_gpu_drs_acquire(
    const uint8_t *exe_ptr, size_t exe_len, int32_t *err_code_out,
    int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len) {
    (void)exe_ptr;
    (void)exe_len;
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (nv_status_out) {
        *nv_status_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return NULL;
}

int32_t planck_win_gpu_drs_release(
    void *ctx, int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    if (nv_status_out) {
        *nv_status_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_gpu_drs_read_pstate(
    const uint8_t *exe_ptr, size_t exe_len, uint32_t *value_out,
    uint32_t *is_set_out, int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len) {
    (void)exe_ptr;
    (void)exe_len;
    if (value_out) {
        *value_out = 0;
    }
    if (is_set_out) {
        *is_set_out = 0;
    }
    if (nv_status_out) {
        *nv_status_out = 0;
    }
    if (err_ptr && err_len > 0) {
        err_ptr[0] = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

#endif /* _WIN32 */
