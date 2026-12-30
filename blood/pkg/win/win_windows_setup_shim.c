// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// What scripts/service-setup needs of Windows: the service's registration,
// HKLM state, the profile to import and the scheduled task it replaces.

#include "win_svc_shim.h"

#ifdef _WIN32

#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>
#include <wchar.h>
#include <wtsapi32.h>

static wchar_t *widen(const uint8_t *s, size_t len) {
    if (len > 100000) return NULL;
    wchar_t *w = (wchar_t *)calloc(len + 1, sizeof(wchar_t));
    if (!w || len == 0) return w;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)s, (int)len, w, (int)len) <= 0) {
        free(w);
        return NULL;
    }
    return w;
}

static int32_t os_error(uint32_t *out, DWORD err) {
    if (out) *out = err;
    if (err == ERROR_ACCESS_DENIED) return PLANCK_WIN_ERR_ACCESS_DENIED;
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_SERVICE_DOES_NOT_EXIST) return PLANCK_WIN_ERR_NOT_FOUND;
    return PLANCK_WIN_ERR_OS;
}

// Whole or not at all: a cut path must never pass for the real one.
static int32_t narrow(const wchar_t *w, uint8_t *out, size_t cap, size_t *len_out, uint32_t *winerr_out) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0 || (size_t)n > cap || !out || !len_out) return os_error(winerr_out, ERROR_INSUFFICIENT_BUFFER);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, (char *)out, n, NULL, NULL);
    *len_out = (size_t)n - 1;
    return PLANCK_WIN_OK;
}

static SC_HANDLE open_service(const uint8_t *name, size_t name_len, DWORD access, SC_HANDLE *scm) {
    wchar_t *w = widen(name, name_len);
    if (!w) {
        SetLastError(ERROR_INVALID_NAME);
        return NULL;
    }
    SC_HANDLE s = NULL;
    *scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (*scm) {
        s = OpenServiceW(*scm, w, access);
        if (!s) {
            DWORD err = GetLastError();
            CloseServiceHandle(*scm);
            SetLastError(err);
        }
    }
    DWORD err = GetLastError();
    free(w);
    SetLastError(err);
    return s;
}

static void close_service(SC_HANDLE s, SC_HANDLE scm) {
    CloseServiceHandle(s);
    CloseServiceHandle(scm);
}

int32_t planck_win_svc_config(
    const uint8_t *name, size_t name_len,
    int32_t *found_out,
    uint8_t *path_out, size_t path_cap, size_t *path_len_out,
    uint8_t *account_out, size_t account_cap, size_t *account_len_out,
    uint32_t *winerr_out
) {
    SC_HANDLE scm = NULL;
    *found_out = 0;
    SC_HANDLE s = open_service(name, name_len, SERVICE_QUERY_CONFIG, &scm);
    if (!s) {
        DWORD err = GetLastError();
        return err == ERROR_SERVICE_DOES_NOT_EXIST ? PLANCK_WIN_OK : os_error(winerr_out, err);
    }
    *found_out = 1;
    DWORD need = 0;
    QueryServiceConfigW(s, NULL, 0, &need);
    QUERY_SERVICE_CONFIGW *c = (QUERY_SERVICE_CONFIGW *)calloc(1, need + 1);
    int32_t rc;
    if (!c || !QueryServiceConfigW(s, c, need, &need)) {
        rc = os_error(winerr_out, GetLastError());
    } else {
        rc = narrow(c->lpBinaryPathName, path_out, path_cap, path_len_out, winerr_out);
        if (rc == PLANCK_WIN_OK) {
            rc = narrow(c->lpServiceStartName ? c->lpServiceStartName : L"",
                        account_out, account_cap, account_len_out, winerr_out);
        }
    }
    free(c);
    close_service(s, scm);
    return rc;
}

int32_t planck_win_svc_status(const uint8_t *name, size_t name_len, uint32_t *state_out, uint32_t *winerr_out) {
    SC_HANDLE scm = NULL;
    SC_HANDLE s = open_service(name, name_len, SERVICE_QUERY_STATUS, &scm);
    if (!s) return os_error(winerr_out, GetLastError());
    SERVICE_STATUS st;
    int32_t rc = PLANCK_WIN_OK;
    if (QueryServiceStatus(s, &st)) *state_out = st.dwCurrentState;
    else rc = os_error(winerr_out, GetLastError());
    close_service(s, scm);
    return rc;
}

int32_t planck_win_svc_create(
    const uint8_t *name, size_t name_len,
    const uint8_t *display, size_t display_len,
    const uint8_t *cmdline, size_t cmdline_len,
    uint32_t *winerr_out
) {
    wchar_t *n = widen(name, name_len), *d = widen(display, display_len), *c = widen(cmdline, cmdline_len);
    int32_t rc = PLANCK_WIN_ERR_INVALID_ARG;
    if (n && d && c) {
        SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
        SC_HANDLE s = scm ? CreateServiceW(scm, n, d, SERVICE_QUERY_STATUS, SERVICE_WIN32_OWN_PROCESS,
                                          SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, c,
                                          NULL, NULL, NULL, L"LocalSystem", NULL) : NULL;
        rc = s ? PLANCK_WIN_OK : os_error(winerr_out, GetLastError());
        if (s) CloseServiceHandle(s);
        if (scm) CloseServiceHandle(scm);
    }
    free(n);
    free(d);
    free(c);
    return rc;
}

int32_t planck_win_svc_set_recovery(const uint8_t *name, size_t name_len, uint32_t *winerr_out) {
    SC_HANDLE scm = NULL;
    // SC_ACTION_RESTART also needs the right to start the service.
    SC_HANDLE s = open_service(name, name_len, SERVICE_CHANGE_CONFIG | SERVICE_START, &scm);
    if (!s) return os_error(winerr_out, GetLastError());
    SC_ACTION a[3] = { { SC_ACTION_RESTART, 5000 }, { SC_ACTION_RESTART, 5000 }, { SC_ACTION_RESTART, 30000 } };
    SERVICE_FAILURE_ACTIONSW f;
    memset(&f, 0, sizeof(f));
    f.dwResetPeriod = 86400;
    f.cActions = 3;
    f.lpsaActions = a;
    int32_t rc = ChangeServiceConfig2W(s, SERVICE_CONFIG_FAILURE_ACTIONS, &f)
        ? PLANCK_WIN_OK : os_error(winerr_out, GetLastError());
    close_service(s, scm);
    return rc;
}

int32_t planck_win_svc_start(const uint8_t *name, size_t name_len, uint32_t *winerr_out) {
    SC_HANDLE scm = NULL;
    SC_HANDLE s = open_service(name, name_len, SERVICE_START, &scm);
    if (!s) return os_error(winerr_out, GetLastError());
    int32_t rc = StartServiceW(s, 0, NULL) ? PLANCK_WIN_OK : os_error(winerr_out, GetLastError());
    close_service(s, scm);
    return rc;
}

int32_t planck_win_svc_request_stop(const uint8_t *name, size_t name_len, uint32_t *winerr_out) {
    SC_HANDLE scm = NULL;
    SC_HANDLE s = open_service(name, name_len, SERVICE_STOP, &scm);
    if (!s) return os_error(winerr_out, GetLastError());
    SERVICE_STATUS st;
    int32_t rc = PLANCK_WIN_OK;
    if (!ControlService(s, SERVICE_CONTROL_STOP, &st)) {
        DWORD err = GetLastError();
        if (err != ERROR_SERVICE_NOT_ACTIVE) rc = os_error(winerr_out, err);
    }
    close_service(s, scm);
    return rc;
}

int32_t planck_win_svc_delete(const uint8_t *name, size_t name_len, uint32_t *winerr_out) {
    SC_HANDLE scm = NULL;
    SC_HANDLE s = open_service(name, name_len, DELETE, &scm);
    if (!s) return os_error(winerr_out, GetLastError());
    int32_t rc = DeleteService(s) ? PLANCK_WIN_OK : os_error(winerr_out, GetLastError());
    close_service(s, scm);
    return rc;
}

int32_t planck_win_svc_split_command(
    const uint8_t *cmdline, size_t cmdline_len,
    uint8_t *out, size_t cap, size_t *len_out, uint32_t *winerr_out
) {
    *len_out = 0;
    // An empty line would make CommandLineToArgvW answer with this program.
    if (cmdline_len == 0) return PLANCK_WIN_OK;
    wchar_t *w = widen(cmdline, cmdline_len);
    if (!w) return PLANCK_WIN_ERR_INVALID_ARG;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(w, &argc);
    DWORD err = GetLastError();
    free(w);
    if (!argv) return os_error(winerr_out, err);
    int32_t rc = PLANCK_WIN_OK;
    size_t at = 0;
    for (int i = 0; i < argc && rc == PLANCK_WIN_OK; i++) {
        size_t n = 0;
        rc = narrow(argv[i], out + at, cap - at, &n, winerr_out);
        if (rc == PLANCK_WIN_OK) at += n + 1;
    }
    LocalFree(argv);
    *len_out = at;
    return rc;
}

int32_t planck_win_svc_folder(int32_t which, uint8_t *out, size_t cap, size_t *len_out, uint32_t *winerr_out) {
    if (which == 2) {
        static wchar_t self[32768];
        DWORD n = GetModuleFileNameW(NULL, self, 32768);
        if (n == 0 || n >= 32768) return os_error(winerr_out, GetLastError());
        return narrow(self, out, cap, len_out, winerr_out);
    }
    PWSTR p = NULL;
    HRESULT hr = SHGetKnownFolderPath(which == 0 ? &FOLDERID_ProgramFiles : &FOLDERID_System, 0, NULL, &p);
    int32_t rc = SUCCEEDED(hr) ? narrow(p, out, cap, len_out, winerr_out) : os_error(winerr_out, (DWORD)hr);
    CoTaskMemFree(p);
    return rc;
}

static void *token_info(HANDLE tok, TOKEN_INFORMATION_CLASS cls) {
    DWORD need = 0;
    GetTokenInformation(tok, cls, NULL, 0, &need);
    void *b = calloc(1, need + 1);
    if (b && !GetTokenInformation(tok, cls, b, need, &need)) {
        DWORD err = GetLastError();
        free(b);
        SetLastError(err);
        return NULL;
    }
    return b;
}

// Deferred MSI actions run as SYSTEM. Only import a profile when the
// initiating SID matches a logged-in administrator, never an arbitrary
// folder supplied on the command line.
int32_t planck_win_svc_import_profile(
    const uint8_t *sid, size_t sid_len,
    uint8_t *out, size_t cap, size_t *len_out, uint32_t *winerr_out
) {
    *len_out = 0;
    HANDLE tok = NULL;
    if (sid_len > 0) {
        if (!WTSQueryUserToken(WTSGetActiveConsoleSessionId(), &tok)) return PLANCK_WIN_OK;
        wchar_t *want = widen(sid, sid_len);
        TOKEN_USER *u = (TOKEN_USER *)token_info(tok, TokenUser);
        TOKEN_GROUPS *g = u ? (TOKEN_GROUPS *)token_info(tok, TokenGroups) : NULL;
        DWORD err = GetLastError();
        LPWSTR have = NULL;
        BOOL admin = FALSE;
        BOOL same = u && want && ConvertSidToStringSidW(u->User.Sid, &have) && wcscmp(have, want) == 0;
        for (DWORD i = 0; g && i < g->GroupCount; i++) {
            if (IsWellKnownSid(g->Groups[i].Sid, WinBuiltinAdministratorsSid)) admin = TRUE;
        }
        BOOL failed = !u || !g || !want;
        if (have) LocalFree(have);
        free(want);
        free(u);
        free(g);
        if (failed || !same || !admin) {
            CloseHandle(tok);
            return failed ? os_error(winerr_out, err) : PLANCK_WIN_OK;
        }
    }
    PWSTR p = NULL;
    HRESULT hr = SHGetKnownFolderPath(&FOLDERID_RoamingAppData, 0, tok, &p);
    int32_t rc = SUCCEEDED(hr) ? narrow(p, out, cap, len_out, winerr_out) : os_error(winerr_out, (DWORD)hr);
    CoTaskMemFree(p);
    if (tok) CloseHandle(tok);
    return rc;
}

int32_t planck_win_svc_registry(
    int32_t op,
    const uint8_t *key, size_t key_len,
    const uint8_t *value, size_t value_len,
    const uint8_t *data, size_t data_len,
    uint8_t *out, size_t cap, size_t *len_out, uint32_t *winerr_out
) {
    wchar_t *k = widen(key, key_len), *v = widen(value, value_len), *d = widen(data, data_len);
    HKEY h = NULL;
    LSTATUS r = ERROR_INVALID_PARAMETER;
    int32_t rc = PLANCK_WIN_OK;
    if (k && v && d) {
        r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, k, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY,
                            NULL, &h, NULL);
    }
    if (r == ERROR_SUCCESS && op == 0) {
        wchar_t buf[256];
        DWORD n = sizeof(buf);
        r = RegGetValueW(h, NULL, v, RRF_RT_REG_SZ, NULL, buf, &n);
        if (r == ERROR_SUCCESS) rc = narrow(buf, out, cap, len_out, winerr_out);
    } else if (r == ERROR_SUCCESS && op == 1) {
        r = RegSetValueExW(h, v, 0, REG_SZ, (const BYTE *)d, (DWORD)((wcslen(d) + 1) * sizeof(wchar_t)));
    } else if (r == ERROR_SUCCESS) {
        r = RegDeleteValueW(h, v);
    }
    if (h) RegCloseKey(h);
    free(k);
    free(v);
    free(d);
    return r == ERROR_SUCCESS ? rc : os_error(winerr_out, (DWORD)r);
}

int32_t planck_win_svc_run_quiet(
    const uint8_t *exe, size_t exe_len,
    const uint8_t *cmdline, size_t cmdline_len,
    uint8_t *out, size_t cap, size_t *len_out,
    uint32_t *exit_out, uint32_t *winerr_out
) {
    wchar_t *e = widen(exe, exe_len), *c = widen(cmdline, cmdline_len);
    HANDLE rd = NULL, wr = NULL, nul = INVALID_HANDLE_VALUE;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    int32_t rc = PLANCK_WIN_ERR_INVALID_ARG;
    *len_out = 0;
    if (!e || !c) goto done;
    rc = PLANCK_WIN_OK;
    nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                      OPEN_EXISTING, 0, NULL);
    if (nul == INVALID_HANDLE_VALUE || !CreatePipe(&rd, &wr, &sa, 0) ||
        !SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0)) {
        rc = os_error(winerr_out, GetLastError());
        goto done;
    }
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = wr;
    si.hStdError = nul;
    if (!CreateProcessW(e, c, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        rc = os_error(winerr_out, GetLastError());
        goto done;
    }
    CloseHandle(wr);
    wr = NULL;
    // Read past what fits, so the child never blocks on a full pipe.
    size_t at = 0;
    uint8_t chunk[4096];
    DWORD got = 0;
    BOOL cut = FALSE;
    while (ReadFile(rd, chunk, sizeof(chunk), &got, NULL) && got > 0) {
        if (got > cap - at) {
            cut = TRUE;
            continue;
        }
        memcpy(out + at, chunk, got);
        at += got;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    *exit_out = code;
    *len_out = at;
    if (cut) rc = os_error(winerr_out, ERROR_INSUFFICIENT_BUFFER);
done:
    if (pi.hThread) CloseHandle(pi.hThread);
    if (pi.hProcess) CloseHandle(pi.hProcess);
    if (rd) CloseHandle(rd);
    if (wr) CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    free(e);
    free(c);
    return rc;
}

int32_t planck_win_svc_end_image(const uint8_t *path, size_t path_len, uint32_t *winerr_out) {
    wchar_t *want = widen(path, path_len);
    if (!want || path_len == 0) {
        free(want);
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    const wchar_t *base = wcsrchr(want, L'\\');
    base = base ? base + 1 : want;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        free(want);
        return os_error(winerr_out, err);
    }
    int32_t rc = PLANCK_WIN_OK;
    PROCESSENTRY32W p;
    p.dwSize = sizeof(p);
    static wchar_t image[32768];
    BOOL more = Process32FirstW(snap, &p);
    for (; more && rc == PLANCK_WIN_OK; more = Process32NextW(snap, &p)) {
        if (_wcsicmp(p.szExeFile, base) != 0) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE,
                               p.th32ProcessID);
        if (!h) continue;
        DWORD n = 32768;
        if (QueryFullProcessImageNameW(h, 0, image, &n) && _wcsicmp(image, want) == 0) {
            // Access denied means it is already on its way out; the wait tells.
            if (!TerminateProcess(h, 0) && GetLastError() != ERROR_ACCESS_DENIED) {
                rc = os_error(winerr_out, GetLastError());
            } else if (WaitForSingleObject(h, 5000) != WAIT_OBJECT_0) {
                rc = PLANCK_WIN_ERR_TIMEOUT;
            }
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    free(want);
    return rc;
}

int32_t planck_win_res_begin(const uint8_t *path, size_t path_len, uint64_t *update_out, uint32_t *winerr_out) {
    wchar_t *w = widen(path, path_len);
    if (!w || path_len == 0) {
        free(w);
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    HANDLE h = BeginUpdateResourceW(w, FALSE);
    DWORD err = GetLastError();
    free(w);
    if (!h) return os_error(winerr_out, err);
    *update_out = (uint64_t)(uintptr_t)h;
    return PLANCK_WIN_OK;
}

int32_t planck_win_res_set(
    uint64_t update, uint32_t type, uint32_t id, uint32_t lang, const uint8_t *data, size_t len, uint32_t *winerr_out
) {
    if (len == 0 || len > 0x7fffffff) return PLANCK_WIN_ERR_INVALID_ARG;
    return UpdateResourceW((HANDLE)(uintptr_t)update, MAKEINTRESOURCEW(type), MAKEINTRESOURCEW(id), (WORD)lang,
                           (void *)data, (DWORD)len)
        ? PLANCK_WIN_OK : os_error(winerr_out, GetLastError());
}

int32_t planck_win_res_end(uint64_t update, int32_t discard, uint32_t *winerr_out) {
    return EndUpdateResourceW((HANDLE)(uintptr_t)update, discard ? TRUE : FALSE)
        ? PLANCK_WIN_OK : os_error(winerr_out, GetLastError());
}

#else

typedef int planck_win_setup_shim_nonempty_tu;

#endif
