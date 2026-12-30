/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows C11 runtime-loaded shim for power, DPI, thread desktop & LinkInfo. */

#include "win_io_shim.h"

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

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

typedef DWORD (WINAPI *pfn_set_exec_state)(DWORD);
typedef BOOL (WINAPI *pfn_lock_workstation)(void);
typedef BOOL (WINAPI *pfn_spi)(UINT, UINT, PVOID, UINT);
typedef HDESK (WINAPI *pfn_open_input_desktop)(DWORD, BOOL, ACCESS_MASK);
typedef BOOL (WINAPI *pfn_set_thread_desktop)(HDESK);
typedef BOOL (WINAPI *pfn_close_desktop)(HDESK);
typedef HDESK (WINAPI *pfn_get_thread_desktop)(DWORD);
typedef BOOL (WINAPI *pfn_get_user_obj_info_w)(HANDLE, int, PVOID, DWORD, LPDWORD);
typedef HANDLE (WINAPI *pfn_set_thread_dpi_ctx)(HANDLE);
typedef ULONG (WINAPI *pfn_get_adapters_addrs)(ULONG, ULONG, PVOID, PIP_ADAPTER_ADDRESSES, PULONG);
typedef DWORD (WINAPI *pfn_get_best_iface_ex)(struct sockaddr *, PDWORD);

typedef struct win_pl_api {
    pfn_set_exec_state set_exec_state;
    pfn_lock_workstation lock_workstation;
    pfn_spi system_parameters;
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
        g_pl_api.system_parameters = (pfn_spi)(void *)GetProcAddress(u32, "SystemParametersInfoW");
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

int32_t planck_winio_is_windows(void) {
    return 1;
}

int32_t planck_winio_qpc_now_ns(int64_t *ns_out) {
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
    (void)g_pl_api.set_exec_state(0x80000000u);
    return 0;
}

void *planck_winio_power_keep_awake(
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

void planck_winio_power_release_awake(void *ctx) {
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

int32_t planck_winio_less_motion(void) {
    ensure_pl_api();
    BOOL animate = TRUE;
    /* SPI_GETCLIENTAREAANIMATION */
    if (!g_pl_api.system_parameters || !g_pl_api.system_parameters(0x1042u, 0, &animate, 0)) return 0;
    return animate ? 0 : 1;
}

int32_t planck_winio_power_lock_screen(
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
    if (!g_pl_api.get_user_obj_info_w(a, 2, na, (DWORD)(sizeof(na) - sizeof(wchar_t)), &need_a)) {
        return 0;
    }
    if (!g_pl_api.get_user_obj_info_w(b, 2, nb, (DWORD)(sizeof(nb) - sizeof(wchar_t)), &need_b)) {
        return 0;
    }
    return na[0] != 0 && wcscmp(na, nb) == 0;
}

static _Thread_local HDESK g_pl_owned_desktop = NULL;

int32_t planck_winio_sync_thread_desktop(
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
    if (g_pl_owned_desktop != NULL && g_pl_owned_desktop != input_desk) {
        (void)g_pl_api.close_desktop(g_pl_owned_desktop);
    }
    g_pl_owned_desktop = input_desk;
    return PLANCK_WIN_OK;
}

int32_t planck_winio_dpi_enter_per_monitor_v2(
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
    HANDLE old = g_pl_api.set_thread_dpi_ctx((HANDLE)(intptr_t)-4);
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

int32_t planck_winio_dpi_restore(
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
    if (!g_pl_api.set_thread_dpi_ctx((HANDLE)(uintptr_t)prev_ctx)) {
        DWORD e = GetLastError();
        if (win32_err_out) {
            *win32_err_out = e;
        }
        pl_write_win32_err(err_ptr, err_len, "SetThreadDpiAwarenessContext(restore)", e);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

static void fill_link_info(planck_winio_link_info_t *dst, const IP_ADAPTER_ADDRESSES *a) {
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

static int32_t probe_index_for_family(
    uint32_t if_index, int family, planck_winio_link_info_t *info_out,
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
        if ((family != AF_INET6 && a->IfIndex == if_index) ||
            (family != AF_INET && a->Ipv6IfIndex == if_index)) {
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

int32_t planck_winio_link_probe_index(
    uint32_t if_index, planck_winio_link_info_t *info_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    return probe_index_for_family(if_index, AF_UNSPEC, info_out, win32_err_out, err_ptr, err_len);
}

int32_t planck_winio_link_list_adapters(
    planck_winio_link_info_t *out_ptr, size_t out_len, size_t *count_out,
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
        if (a->OperStatus != IfOperStatusUp) continue;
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

int32_t planck_winio_link_route_for_addr(
    uint32_t is_v6, const uint8_t *addr_ptr, size_t addr_len,
    planck_winio_link_info_t *info_out, uint32_t *win32_err_out,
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
    return probe_index_for_family(best_idx, ss.ss_family, info_out, win32_err_out, err_ptr, err_len);
}

#else /* !_WIN32 */
typedef int planck_winio_power_link_non_windows_tu;
#endif /* _WIN32 */
