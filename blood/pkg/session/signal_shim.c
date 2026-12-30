/* Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0. */

/*
 * Minimal C11 POSIX SIGINT/SIGTERM atomic-flag shim for Planck Blood binaries.
 * Blood 0.0.22 stdlib does not expose OS signal registration; see
 * docs/blood-port/gaps/signals.md.
 */
#if defined(__unix__) || defined(__APPLE__)
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__unix__) || defined(__APPLE__) || defined(_WIN32)
#  include <signal.h>
#endif

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#endif

static _Atomic int g_planck_stop_flag = 0;

#if defined(__unix__) || defined(__APPLE__) || defined(_WIN32)
static void planck_handle_signal(int signo) {
    (void)signo;
    atomic_store_explicit(&g_planck_stop_flag, 1, memory_order_release);
}
#endif

int32_t planck_sig_install(void) {
    atomic_store_explicit(&g_planck_stop_flag, 0, memory_order_release);
#if defined(__unix__) || defined(__APPLE__)
    struct sigaction sa;
    sa.sa_handler = planck_handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) != 0) {
        return -1;
    }
    if (sigaction(SIGTERM, &sa, NULL) != 0) {
        return -1;
    }
    return 0;
#elif defined(_WIN32)
    if (signal(SIGINT, planck_handle_signal) == SIG_ERR) {
        return -1;
    }
    if (signal(SIGTERM, planck_handle_signal) == SIG_ERR) {
        return -1;
    }
    return 0;
#else
    return 0;
#endif
}

int32_t planck_sig_requested(void) {
    return atomic_load_explicit(&g_planck_stop_flag, memory_order_acquire) != 0 ? 1 : 0;
}

void planck_sig_reset(void) {
    atomic_store_explicit(&g_planck_stop_flag, 0, memory_order_release);
}

void planck_sig_trigger_for_test(void) {
    atomic_store_explicit(&g_planck_stop_flag, 1, memory_order_release);
}

#if defined(_WIN32)
static DWORD WINAPI planck_wait_stop_event(LPVOID event) {
    if (WaitForSingleObject((HANDLE)event, INFINITE) == WAIT_OBJECT_0) {
        atomic_store_explicit(&g_planck_stop_flag, 1, memory_order_release);
    }
    CloseHandle((HANDLE)event);
    return 0;
}
#endif

/* Treats the named Windows event as a stop signal: the Planck Host service
 * asks its worker this way, as no Ctrl+C reaches a process without a console.
 * Returns 1 once it watches, 0 without such an event. */
int32_t planck_sig_watch_event(const uint8_t *name, size_t len) {
#if defined(_WIN32)
    wchar_t w[128];
    if (len == 0 || len > 120) {
        return 0;
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)name, (int)len, w, 127);
    if (n <= 0) {
        return 0;
    }
    w[n] = L'\0';
    HANDLE h = OpenEventW(SYNCHRONIZE, FALSE, w);
    if (!h) {
        return 0;
    }
    HANDLE t = CreateThread(NULL, 0, planck_wait_stop_event, h, 0, NULL);
    if (!t) {
        CloseHandle(h);
        return 0;
    }
    CloseHandle(t);
    return 1;
#else
    (void)name;
    (void)len;
    return 0;
#endif
}
