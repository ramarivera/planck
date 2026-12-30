// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Native Windows C11 shim (DisplayConfig SDR white, desktop/DPI thread
// switching, MMCSS/EcoQoS, non-activating animator window, and Windows Service
// Manager / ACL helpers) for `planck.win`.

#include "win_shim.h"

#ifdef _WIN32

#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <avrt.h>
#include <dwmapi.h>
#include <limits.h>
#include <sddl.h>
#include <shlobj.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>
#include <wtsapi32.h>

typedef DPI_AWARENESS_CONTEXT (WINAPI *pfn_SetThreadDpiAwarenessContext)(DPI_AWARENESS_CONTEXT);
typedef BOOL (WINAPI *pfn_SetProcessInformation)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
typedef BOOL (WINAPI *pfn_GetProcessInformation)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);

static INIT_ONCE g_win_procs_once = INIT_ONCE_STATIC_INIT;
static pfn_SetThreadDpiAwarenessContext g_set_thread_dpi_ctx = NULL;
static pfn_SetProcessInformation g_set_process_info = NULL;
static pfn_GetProcessInformation g_get_process_info = NULL;

static BOOL CALLBACK load_win_procs_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        g_set_thread_dpi_ctx = (pfn_SetThreadDpiAwarenessContext)(void *)GetProcAddress(
            u32, "SetThreadDpiAwarenessContext"
        );
    }
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (k32) {
        g_set_process_info = (pfn_SetProcessInformation)(void *)GetProcAddress(
            k32, "SetProcessInformation"
        );
        g_get_process_info = (pfn_GetProcessInformation)(void *)GetProcAddress(
            k32, "GetProcessInformation"
        );
    }
    return TRUE;
}

static void ensure_win_procs(void) {
    InitOnceExecuteOnce(&g_win_procs_once, load_win_procs_cb, NULL, NULL);
}

static int utf8_to_wide(const uint8_t *src, size_t src_len, wchar_t *dst, int dst_cap) {
    if (!dst || dst_cap <= 0 || src_len > (size_t)INT_MAX) {
        return -1;
    }
    if (!src || src_len == 0) {
        dst[0] = L'\0';
        return 0;
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)src, (int)src_len, dst, dst_cap - 1);
    if (n <= 0) {
        return -1;
    }
    dst[n] = L'\0';
    return n;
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

int32_t planck_win_sdr_white_nits(const uint8_t *gdi_name, size_t gdi_len, double *nits_out, uint32_t *winerr_out) {
    if (nits_out) {
        *nits_out = 80.0;
    }
    if (!gdi_name || gdi_len == 0) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    wchar_t want[64];
    if (utf8_to_wide(gdi_name, gdi_len, want, 64) < 0) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }

    for (int attempt = 0; attempt < 4; attempt++) {
        UINT32 np = 0, nm = 0;
        LONG r = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm);
        if (r != ERROR_SUCCESS) {
            if (winerr_out) {
                *winerr_out = (uint32_t)r;
            }
            return PLANCK_WIN_ERR_OS;
        }
        DISPLAYCONFIG_PATH_INFO *paths = (DISPLAYCONFIG_PATH_INFO *)calloc(np + 1, sizeof(*paths));
        DISPLAYCONFIG_MODE_INFO *modes = (DISPLAYCONFIG_MODE_INFO *)calloc(nm + 1, sizeof(*modes));
        if (!paths || !modes) {
            free(paths);
            free(modes);
            return PLANCK_WIN_ERR_OS;
        }
        UINT32 cap_p = np + 1, cap_m = nm + 1;
        r = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &cap_p, paths, &cap_m, modes, NULL);
        if (r == ERROR_INSUFFICIENT_BUFFER) {
            free(paths);
            free(modes);
            continue;
        }
        if (r != ERROR_SUCCESS) {
            free(paths);
            free(modes);
            if (winerr_out) {
                *winerr_out = (uint32_t)r;
            }
            return PLANCK_WIN_ERR_OS;
        }
        for (UINT32 i = 0; i < cap_p; i++) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME sn;
            memset(&sn, 0, sizeof(sn));
            sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            sn.header.size = sizeof(sn);
            sn.header.adapterId = paths[i].sourceInfo.adapterId;
            sn.header.id = paths[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&sn.header) != ERROR_SUCCESS) {
                continue;
            }
            if (wcscmp(sn.viewGdiDeviceName, want) != 0) {
                continue;
            }
            DISPLAYCONFIG_SDR_WHITE_LEVEL wl;
            memset(&wl, 0, sizeof(wl));
            wl.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            wl.header.size = sizeof(wl);
            wl.header.adapterId = paths[i].targetInfo.adapterId;
            wl.header.id = paths[i].targetInfo.id;
            r = DisplayConfigGetDeviceInfo(&wl.header);
            free(paths);
            free(modes);
            if (r != ERROR_SUCCESS) {
                if (winerr_out) {
                    *winerr_out = (uint32_t)r;
                }
                return PLANCK_WIN_ERR_OS;
            }
            if (nits_out) {
                *nits_out = wl.SDRWhiteLevel == 0 ? 80.0 : ((double)wl.SDRWhiteLevel / 1000.0) * 80.0;
            }
            return PLANCK_WIN_OK;
        }
        free(paths);
        free(modes);
        return PLANCK_WIN_ERR_NOT_FOUND;
    }
    return PLANCK_WIN_ERR_OS;
}

static _Thread_local HDESK g_thread_owned_desktop = NULL;

int32_t planck_win_sync_thread_desktop(uint32_t *winerr_out) {
    HDESK h = OpenInputDesktop(DF_ALLOWOTHERACCOUNTHOOK, FALSE, GENERIC_ALL);
    if (!h) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_WIN_ERR_ACCESS_DENIED;
    }
    HDESK cur = GetThreadDesktop(GetCurrentThreadId());
    if (cur) {
        wchar_t n1[256] = {0};
        wchar_t n2[256] = {0};
        DWORD need = 0;
        if (GetUserObjectInformationW(h, UOI_NAME, n1, sizeof(n1), &need) &&
            GetUserObjectInformationW(cur, UOI_NAME, n2, sizeof(n2), &need) &&
            n1[0] != L'\0' && wcscmp(n1, n2) == 0) {
            CloseDesktop(h);
            return PLANCK_WIN_OK;
        }
    }
    if (!SetThreadDesktop(h)) {
        DWORD err = GetLastError();
        CloseDesktop(h);
        if (winerr_out) {
            *winerr_out = err;
        }
        return PLANCK_WIN_ERR_OS;
    }
    if (g_thread_owned_desktop != NULL && g_thread_owned_desktop != h) {
        CloseDesktop(g_thread_owned_desktop);
    }
    g_thread_owned_desktop = h;
    return PLANCK_WIN_OK;
}

int32_t planck_win_per_monitor_dpi(uint64_t *prev_ctx_out, uint32_t *winerr_out) {
    if (!prev_ctx_out) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    ensure_win_procs();
    if (!g_set_thread_dpi_ctx) {
        return PLANCK_WIN_ERR_UNSUPPORTED_OP;
    }
    DPI_AWARENESS_CONTEXT prev = g_set_thread_dpi_ctx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!prev) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_WIN_ERR_OS;
    }
    *prev_ctx_out = (uint64_t)(uintptr_t)prev;
    return PLANCK_WIN_OK;
}

int32_t planck_win_restore_dpi(uint64_t prev_ctx) {
    ensure_win_procs();
    if (prev_ctx != 0 && g_set_thread_dpi_ctx) {
        g_set_thread_dpi_ctx((DPI_AWARENESS_CONTEXT)(uintptr_t)prev_ctx);
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_boost_thread(
    const uint8_t *task,
    size_t task_len,
    uint64_t *handle_out,
    int32_t *prev_prio_out,
    int32_t *used_mmcss_out,
    uint32_t *winerr_out
) {
    if (!handle_out || !prev_prio_out || !used_mmcss_out) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    wchar_t wtask[128];
    if (utf8_to_wide(task, task_len, wtask, 128) < 0) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    DWORD task_idx = 0;
    HANDLE h = AvSetMmThreadCharacteristicsW(wtask, &task_idx);
    if (h != NULL) {
        *handle_out = (uint64_t)(uintptr_t)h;
        *prev_prio_out = 0;
        *used_mmcss_out = 1;
        return PLANCK_WIN_OK;
    }
    HANDLE thr = GetCurrentThread();
    int old = GetThreadPriority(thr);
    if (!SetThreadPriority(thr, THREAD_PRIORITY_HIGHEST)) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_WIN_ERR_OS;
    }
    *handle_out = 0;
    *prev_prio_out = old;
    *used_mmcss_out = 0;
    return PLANCK_WIN_OK;
}

int32_t planck_win_revert_thread_boost(uint64_t handle, int32_t prev_prio, int32_t used_mmcss) {
    if (used_mmcss && handle != 0) {
        AvRevertMmThreadCharacteristics((HANDLE)(uintptr_t)handle);
    } else if (!used_mmcss) {
        SetThreadPriority(GetCurrentThread(), prev_prio);
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_disable_power_throttling(uint32_t *winerr_out) {
    ensure_win_procs();
    if (!g_set_process_info) {
        return PLANCK_WIN_ERR_UNSUPPORTED_OP;
    }
    PROCESS_POWER_THROTTLING_STATE st;
    memset(&st, 0, sizeof(st));
    st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    st.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    st.StateMask = 0;
    if (!g_set_process_info(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof(st))) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_WIN_ERR_OS;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_power_throttled(uint32_t *control_out, uint32_t *state_out, uint32_t *winerr_out) {
    ensure_win_procs();
    if (!g_get_process_info) {
        return PLANCK_WIN_ERR_UNSUPPORTED_OP;
    }
    PROCESS_POWER_THROTTLING_STATE st;
    memset(&st, 0, sizeof(st));
    st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    if (!g_get_process_info(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof(st))) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_WIN_ERR_OS;
    }
    if (control_out) {
        *control_out = st.ControlMask;
    }
    if (state_out) {
        *state_out = st.StateMask;
    }
    return PLANCK_WIN_OK;
}

typedef struct {
    int32_t x, y, size;
    volatile LONG stop_flag;
    HANDLE thread;
} planck_animator_ctx;

static DWORD WINAPI animator_thread_proc(LPVOID arg) {
    planck_animator_ctx *ctx = (planck_animator_ctx *)arg;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"PlanckSpikeAnimator";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"PlanckSpikeAnimator", NULL, WS_POPUP,
        ctx->x, ctx->y, ctx->size, ctx->size, NULL, NULL, NULL, NULL
    );
    if (!hwnd) {
        return 1;
    }
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    RECT rect = { 0, 0, ctx->size, ctx->size };
    MSG msg;
    for (int i = 0; InterlockedCompareExchange(&ctx->stop_flag, 0, 0) == 0; i++) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&msg);
        }
        HDC dc = GetDC(hwnd);
        if (dc) {
            COLORREF color = RGB((i * 37) % 256, (i * 91) % 256, (i * 13) % 256);
            HBRUSH br = CreateSolidBrush(color);
            if (br) {
                FillRect(dc, &rect, br);
                DeleteObject(br);
            }
            ReleaseDC(hwnd, dc);
        }
        GdiFlush();
        DwmFlush();
    }
    DestroyWindow(hwnd);
    return 0;
}

int32_t planck_win_animator_start(int32_t x, int32_t y, int32_t size, uint64_t *handle_out, uint32_t *winerr_out) {
    if (!handle_out || size <= 0) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    planck_animator_ctx *ctx = (planck_animator_ctx *)calloc(1, sizeof(*ctx));
    if (!ctx) {
        return PLANCK_WIN_ERR_OS;
    }
    ctx->x = x;
    ctx->y = y;
    ctx->size = size;
    ctx->thread = CreateThread(NULL, 0, animator_thread_proc, ctx, 0, NULL);
    if (!ctx->thread) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        free(ctx);
        return PLANCK_WIN_ERR_OS;
    }
    *handle_out = (uint64_t)(uintptr_t)ctx;
    return PLANCK_WIN_OK;
}

int32_t planck_win_animator_stop(uint64_t handle) {
    if (handle == 0) {
        return PLANCK_WIN_OK;
    }
    planck_animator_ctx *ctx = (planck_animator_ctx *)(uintptr_t)handle;
    InterlockedExchange(&ctx->stop_flag, 1);
    WaitForSingleObject(ctx->thread, INFINITE);
    CloseHandle(ctx->thread);
    free(ctx);
    return PLANCK_WIN_OK;
}

int32_t planck_win_svc_lock_dir_sddl(
    const uint8_t *dir,
    size_t dir_len,
    const uint8_t *sddl,
    size_t sddl_len,
    uint32_t *winerr_out
) {
    wchar_t wdir[512], wsddl[256];
    if (utf8_to_wide(dir, dir_len, wdir, 512) < 0 || utf8_to_wide(sddl, sddl_len, wsddl, 256) < 0) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(wsddl, SDDL_REVISION_1, &sd, NULL)) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_WIN_ERR_OS;
    }
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = NULL;
    if (!GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted)) {
        DWORD err = GetLastError();
        LocalFree(sd);
        if (winerr_out) {
            *winerr_out = err;
        }
        return PLANCK_WIN_ERR_OS;
    }
    DWORD res = SetNamedSecurityInfoW(
        wdir, SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        NULL, NULL, dacl, NULL
    );
    LocalFree(sd);
    if (res != ERROR_SUCCESS) {
        if (winerr_out) {
            *winerr_out = res;
        }
        return PLANCK_WIN_ERR_OS;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_svc_prepare_programdata(
    const uint8_t *sddl,
    size_t sddl_len,
    const uint8_t *parent,
    size_t parent_len,
    const uint8_t *child,
    size_t child_len,
    uint8_t *dir_out,
    size_t dir_cap,
    size_t *dir_len_out,
    uint32_t *winerr_out
) {
    wchar_t wsddl[256], names[2][64];
    if (utf8_to_wide(sddl, sddl_len, wsddl, 256) < 0 || parent_len == 0 || child_len == 0 ||
        utf8_to_wide(parent, parent_len, names[0], 64) < 0 || utf8_to_wide(child, child_len, names[1], 64) < 0 ||
        wcspbrk(names[0], L"\\/:.") || wcspbrk(names[1], L"\\/:.")) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    PWSTR base = NULL;
    HRESULT hr = SHGetKnownFolderPath(&FOLDERID_ProgramData, 0, NULL, &base);
    if (FAILED(hr) || !base) {
        if (winerr_out) {
            *winerr_out = (uint32_t)hr;
        }
        return PLANCK_WIN_ERR_OS;
    }
    if (wcslen(base) + 130 >= 512) {
        CoTaskMemFree(base);
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(wsddl, SDDL_REVISION_1, &sd, NULL)) {
        DWORD err = GetLastError();
        CoTaskMemFree(base);
        if (winerr_out) {
            *winerr_out = err;
        }
        return PLANCK_WIN_ERR_OS;
    }
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    wchar_t cur[512];
    wcsncpy(cur, base, 511);
    cur[511] = L'\0';
    CoTaskMemFree(base);

    for (int i = 0; i < 2; i++) {
        wcscat(cur, L"\\");
        wcscat(cur, names[i]);
        if (!CreateDirectoryW(cur, &sa)) {
            DWORD err = GetLastError();
            if (err != ERROR_ALREADY_EXISTS) {
                LocalFree(sd);
                if (winerr_out) {
                    *winerr_out = err;
                }
                return PLANCK_WIN_ERR_OS;
            }
            DWORD attr = GetFileAttributesW(cur);
            if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT) || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
                LocalFree(sd);
                return PLANCK_WIN_ERR_ACCESS_DENIED;
            }
            PSID owner = NULL;
            PSECURITY_DESCRIPTOR owner_sd = NULL;
            DWORD r = GetNamedSecurityInfoW(cur, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, NULL, NULL, NULL, &owner_sd);
            if (r != ERROR_SUCCESS || !owner ||
                (!IsWellKnownSid(owner, WinLocalSystemSid) && !IsWellKnownSid(owner, WinBuiltinAdministratorsSid))) {
                if (owner_sd) {
                    LocalFree(owner_sd);
                }
                LocalFree(sd);
                return PLANCK_WIN_ERR_ACCESS_DENIED;
            }
            LocalFree(owner_sd);
            // Ordinary users may have been granted access since.
            BOOL present = FALSE, defaulted = FALSE;
            PACL dacl = NULL;
            r = GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted)
                ? SetNamedSecurityInfoW(cur, SE_FILE_OBJECT,
                                        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                        NULL, NULL, dacl, NULL)
                : GetLastError();
            if (r != ERROR_SUCCESS) {
                LocalFree(sd);
                if (winerr_out) {
                    *winerr_out = r;
                }
                return PLANCK_WIN_ERR_OS;
            }
        }
    }
    LocalFree(sd);
    size_t n = wide_to_utf8(cur, dir_out, dir_cap);
    if (dir_len_out) {
        *dir_len_out = n;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_svc_query(
    const uint8_t *name,
    size_t name_len,
    int32_t *installed_out,
    int32_t *running_out,
    uint32_t *winerr_out
) {
    if (installed_out) {
        *installed_out = 0;
    }
    if (running_out) {
        *running_out = 0;
    }
    wchar_t wname[256];
    if (utf8_to_wide(name, name_len, wname, 256) < 0) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_WIN_ERR_OS;
    }
    SC_HANDLE svc = OpenServiceW(scm, wname, SERVICE_QUERY_STATUS);
    if (!svc) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        if (err == ERROR_SERVICE_DOES_NOT_EXIST) {
            return PLANCK_WIN_OK;
        }
        if (winerr_out) {
            *winerr_out = err;
        }
        return PLANCK_WIN_ERR_OS;
    }
    if (installed_out) {
        *installed_out = 1;
    }
    SERVICE_STATUS st;
    memset(&st, 0, sizeof(st));
    BOOL ok = QueryServiceStatus(svc, &st);
    DWORD err = ok ? 0 : GetLastError();
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    if (!ok) {
        if (winerr_out) {
            *winerr_out = err;
        }
        return PLANCK_WIN_ERR_OS;
    }
    if (running_out) {
        *running_out = (st.dwCurrentState != SERVICE_STOPPED) ? 1 : 0;
    }
    return PLANCK_WIN_OK;
}

// Session 0 alone is not enough: an SSH shell runs there too. The service
// control manager's own children are services.
int32_t planck_win_svc_is_service(int32_t *is_svc_out, uint32_t *winerr_out) {
    if (!is_svc_out) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    *is_svc_out = 0;
    DWORD sid = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &sid)) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_WIN_ERR_OS;
    }
    if (sid != 0) {
        return PLANCK_WIN_OK;
    }
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_WIN_ERR_OS;
    }
    DWORD parent = 0, manager = 0;
    PROCESSENTRY32W p;
    p.dwSize = sizeof(p);
    for (BOOL more = Process32FirstW(snap, &p); more; more = Process32NextW(snap, &p)) {
        DWORD session = 1;
        if (p.th32ProcessID == GetCurrentProcessId()) {
            parent = p.th32ParentProcessID;
        }
        if (_wcsicmp(p.szExeFile, L"services.exe") == 0 &&
            ProcessIdToSessionId(p.th32ProcessID, &session) && session == 0) {
            manager = p.th32ProcessID;
        }
    }
    CloseHandle(snap);
    *is_svc_out = (parent != 0 && parent == manager) ? 1 : 0;
    return PLANCK_WIN_OK;
}

int32_t planck_win_svc_console_session(uint32_t *session_out, int32_t *has_session_out) {
    DWORD sid = WTSGetActiveConsoleSessionId();
    if (session_out) {
        *session_out = sid;
    }
    if (has_session_out) {
        *has_session_out = (sid != 0xffffffffu) ? 1 : 0;
    }
    return PLANCK_WIN_OK;
}

#else

typedef int planck_win_sys_shim_nonempty_tu;

#endif
