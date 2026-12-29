// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// The running service and its worker: internal/winsvc/{service,launch}_windows.go.

#include "win_svc_shim.h"

#ifdef _WIN32

#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#include <stdlib.h>
#include <string.h>
#include <userenv.h>
#include <wchar.h>
#include <wtsapi32.h>

enum { WAIT_NOTHING = 0, WAIT_STOP = 1, WAIT_SESSION = 2, WAIT_WORKER = 3 };

static struct {
    wchar_t name[256];
    SERVICE_STATUS_HANDLE status;
    HANDLE ready, stop, session, finished, dispatcher;
    volatile LONG connected;
    DWORD dispatch_error;
} g_svc;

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
    return err == ERROR_ACCESS_DENIED ? PLANCK_WIN_ERR_ACCESS_DENIED : PLANCK_WIN_ERR_OS;
}

static void report(DWORD state, DWORD exit_code, DWORD wait_hint) {
    SERVICE_STATUS st;
    memset(&st, 0, sizeof(st));
    st.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    st.dwCurrentState = state;
    st.dwWin32ExitCode = exit_code;
    st.dwWaitHint = wait_hint;
    if (state == SERVICE_RUNNING) {
        st.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE;
    }
    SetServiceStatus(g_svc.status, &st);
}

static DWORD WINAPI on_control(DWORD control, DWORD event, LPVOID data, LPVOID ctx) {
    (void)data;
    (void)ctx;
    switch (control) {
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        // The worker's grace period and five seconds more.
        report(SERVICE_STOP_PENDING, 0, 10000);
        SetEvent(g_svc.stop);
        return NO_ERROR;
    case SERVICE_CONTROL_SESSIONCHANGE:
        // Only these can move the console to another session.
        if (event == WTS_CONSOLE_CONNECT || event == WTS_CONSOLE_DISCONNECT ||
            event == WTS_SESSION_LOGON || event == WTS_SESSION_LOGOFF) {
            SetEvent(g_svc.session);
        }
        return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static void WINAPI service_main(DWORD argc, LPWSTR *argv) {
    (void)argc;
    (void)argv;
    g_svc.status = RegisterServiceCtrlHandlerExW(g_svc.name, on_control, NULL);
    if (!g_svc.status) {
        g_svc.dispatch_error = GetLastError();
        SetEvent(g_svc.ready);
        return;
    }
    report(SERVICE_START_PENDING, 0, 0);
    report(SERVICE_RUNNING, 0, 0);
    InterlockedExchange(&g_svc.connected, 1);
    SetEvent(g_svc.ready);
    WaitForSingleObject(g_svc.finished, INFINITE);
    report(SERVICE_STOPPED, 0, 0);
}

static DWORD WINAPI dispatch(LPVOID arg) {
    (void)arg;
    SERVICE_TABLE_ENTRYW table[2] = { { g_svc.name, service_main }, { NULL, NULL } };
    if (!StartServiceCtrlDispatcherW(table)) {
        g_svc.dispatch_error = GetLastError();
        SetEvent(g_svc.ready);
    }
    return 0;
}

int32_t planck_win_svc_begin(const uint8_t *name, size_t name_len, uint32_t *winerr_out) {
    wchar_t *w = widen(name, name_len);
    if (!w || name_len == 0 || wcslen(w) >= 256 || g_svc.dispatcher) {
        free(w);
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    wcscpy(g_svc.name, w);
    free(w);
    g_svc.ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_svc.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_svc.session = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_svc.finished = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_svc.ready || !g_svc.stop || !g_svc.session || !g_svc.finished) {
        return os_error(winerr_out, GetLastError());
    }
    g_svc.dispatcher = CreateThread(NULL, 0, dispatch, NULL, 0, NULL);
    if (!g_svc.dispatcher) return os_error(winerr_out, GetLastError());
    WaitForSingleObject(g_svc.ready, INFINITE);
    if (InterlockedCompareExchange(&g_svc.connected, 0, 0)) return PLANCK_WIN_OK;
    return os_error(winerr_out, g_svc.dispatch_error);
}

void planck_win_svc_end(uint32_t exit_code) {
    if (!InterlockedExchange(&g_svc.connected, 0)) return;
    // Windows restarts a service that ends without reporting that it stopped.
    // After an orderly stop with an exit code it would need to be told to, and
    // not every installer does. The caller now ends the process.
    if (exit_code != 0) return;
    SetEvent(g_svc.finished);
    WaitForSingleObject(g_svc.dispatcher, 5000);
}

typedef struct {
    HANDLE proc, stop, job;
} worker_t;

int32_t planck_win_svc_wait(uint64_t worker, uint32_t timeout_ms, uint32_t *winerr_out) {
    worker_t *w = (worker_t *)(uintptr_t)worker;
    HANDLE h[3] = { g_svc.stop, w ? w->proc : g_svc.session, g_svc.session };
    DWORD r = WaitForMultipleObjects(w ? 3 : 2, h, FALSE, timeout_ms);
    if (r == WAIT_TIMEOUT) return WAIT_NOTHING;
    if (r == WAIT_OBJECT_0) return WAIT_STOP;
    if (r == WAIT_OBJECT_0 + 1) return w ? WAIT_WORKER : WAIT_SESSION;
    if (r == WAIT_OBJECT_0 + 2) return WAIT_SESSION;
    return os_error(winerr_out, GetLastError());
}

static void worker_release(worker_t *w) {
    // Closing the job kills what is left in it.
    if (w->job) CloseHandle(w->job);
    if (w->proc) CloseHandle(w->proc);
    if (w->stop) CloseHandle(w->stop);
    free(w);
}

// A primary copy of this process's token in session. Changing a token's
// session needs SeTcbPrivilege, which LocalSystem holds.
static HANDLE session_token(DWORD session, int32_t *step) {
    HANDLE self = NULL, tok = NULL;
    *step = 1;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &self)) return NULL;
    *step = 2;
    BOOL ok = DuplicateTokenEx(self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &tok);
    DWORD err = GetLastError();
    CloseHandle(self);
    if (!ok) {
        SetLastError(err);
        return NULL;
    }
    *step = 3;
    if (!SetTokenInformation(tok, TokenSessionId, &session, sizeof(session))) {
        err = GetLastError();
        CloseHandle(tok);
        SetLastError(err);
        return NULL;
    }
    return tok;
}

// A job that kills its processes when its last handle closes. Children may
// break away, so a game the worker starts does not die with it.
static HANDLE new_job(void) {
    HANDLE job = CreateJobObjectW(NULL, NULL);
    if (!job) return NULL;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
    memset(&info, 0, sizeof(info));
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
        DWORD err = GetLastError();
        CloseHandle(job);
        SetLastError(err);
        return NULL;
    }
    return job;
}

// A manual-reset event only LocalSystem may open, under a fresh name.
static HANDLE new_stop_event(wchar_t name[64]) {
    unsigned char b[8];
    if (BCryptGenRandom(NULL, b, sizeof(b), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        SetLastError(ERROR_GEN_FAILURE);
        return NULL;
    }
    swprintf(name, 64, L"Global\\PlanckHostStop-%02x%02x%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
    PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)", SDDL_REVISION_1, &sd, NULL)) {
        return NULL;
    }
    SECURITY_ATTRIBUTES sa = { sizeof(sa), sd, FALSE };
    HANDLE h = CreateEventW(&sa, TRUE, FALSE, name);
    DWORD err = GetLastError();
    LocalFree(sd);
    if (h && err == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        h = NULL;
    }
    SetLastError(err);
    return h;
}

// The token's environment and the stop event's name.
static wchar_t *worker_env(HANDLE tok, const wchar_t *stop_name) {
    LPVOID base = NULL;
    if (!CreateEnvironmentBlock(&base, tok, FALSE)) return NULL;
    const wchar_t *p = (const wchar_t *)base;
    while (*p) p += wcslen(p) + 1;
    size_t n = (size_t)(p - (const wchar_t *)base);
    static const wchar_t key[] = L"PLANCK_HOST_STOP_EVENT=";
    size_t cap = n + wcslen(key) + wcslen(stop_name) + 2;
    wchar_t *env = (wchar_t *)calloc(cap, sizeof(wchar_t));
    if (env) {
        memcpy(env, base, n * sizeof(wchar_t));
        wcscpy(env + n, key);
        wcscat(env + n, stop_name);
    } else {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    }
    DestroyEnvironmentBlock(base);
    return env;
}

int32_t planck_win_svc_worker_start(
    uint32_t session,
    const uint8_t *exe, size_t exe_len,
    const uint8_t *cmdline, size_t cmdline_len,
    uint64_t *worker_out, int32_t *step_out, uint32_t *winerr_out
) {
    int32_t step = 0;
    int32_t rc = PLANCK_WIN_OK;
    HANDLE tok = NULL;
    wchar_t *env = NULL, *dir = NULL, stop_name[64];
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    wchar_t *wexe = widen(exe, exe_len), *wcmd = widen(cmdline, cmdline_len);
    worker_t *w = (worker_t *)calloc(1, sizeof(*w));
    if (!wexe || !wcmd || !w || !worker_out) {
        rc = PLANCK_WIN_ERR_INVALID_ARG;
        goto done;
    }
    if (!(tok = session_token(session, &step))) goto failed;
    step = 4;
    if (!(w->job = new_job())) goto failed;
    step = 5;
    if (!(w->stop = new_stop_event(stop_name))) goto failed;
    step = 6;
    if (!(env = worker_env(tok, stop_name))) goto failed;
    step = 7;
    if (!(dir = _wcsdup(wexe))) goto failed;
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (slash) *slash = L'\0';
    wchar_t desktop[] = L"winsta0\\default";
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.lpDesktop = desktop;
    // The worker inherits no handles: a session 0 handle means nothing in
    // another session, so the worker opens its own log.
    if (!CreateProcessAsUserW(tok, wexe, wcmd, NULL, NULL, FALSE,
                              CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
                              env, slash ? dir : NULL, &si, &pi)) {
        goto failed;
    }
    w->proc = pi.hProcess;
    step = 8;
    if (!AssignProcessToJobObject(w->job, w->proc)) goto failed;
    step = 9;
    if (ResumeThread(pi.hThread) == (DWORD)-1) goto failed;
    *worker_out = (uint64_t)(uintptr_t)w;
    w = NULL;
    goto done;
failed:
    rc = os_error(winerr_out, GetLastError());
    if (step_out) *step_out = step;
    if (w->proc) TerminateProcess(w->proc, 1);
done:
    if (pi.hThread) CloseHandle(pi.hThread);
    if (tok) CloseHandle(tok);
    if (w) worker_release(w);
    free(env);
    free(dir);
    free(wexe);
    free(wcmd);
    return rc;
}

void planck_win_svc_worker_stop(uint64_t worker, uint32_t grace_ms) {
    worker_t *w = (worker_t *)(uintptr_t)worker;
    if (!w) return;
    SetEvent(w->stop);
    if (WaitForSingleObject(w->proc, grace_ms) != WAIT_OBJECT_0) {
        TerminateProcess(w->proc, 1);
        WaitForSingleObject(w->proc, INFINITE);
    }
}

uint32_t planck_win_svc_worker_exit_code(uint64_t worker) {
    worker_t *w = (worker_t *)(uintptr_t)worker;
    DWORD code = 0;
    if (w) GetExitCodeProcess(w->proc, &code);
    return code;
}

void planck_win_svc_worker_close(uint64_t worker) {
    worker_t *w = (worker_t *)(uintptr_t)worker;
    if (!w) return;
    if (WaitForSingleObject(w->proc, 0) != WAIT_OBJECT_0) {
        TerminateProcess(w->proc, 1);
        WaitForSingleObject(w->proc, INFINITE);
    }
    worker_release(w);
}

#else

typedef int planck_win_svc_shim_nonempty_tu;

#endif
