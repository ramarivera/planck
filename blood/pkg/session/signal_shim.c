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
