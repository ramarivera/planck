// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Exercise the native timer and callback teardown without opening a device.
// clang -std=c11 vdd_watchdog_win_test.c -lcfgmgr32 -ladvapi32 -o watch.exe
#ifdef _WIN32
#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static volatile LONG calls, active;
static HANDLE blocked, allow_return;

static BOOL WINAPI fake_ioctl(HANDLE device, DWORD code, LPVOID in, DWORD in_len,
                              LPVOID out, DWORD out_len, LPDWORD got, LPOVERLAPPED overlap);
#define DeviceIoControl fake_ioctl
#include "../pkg/vdd/vdd_windows_shim.c"
#undef DeviceIoControl

static BOOL WINAPI fake_ioctl(HANDLE device, DWORD code, LPVOID in, DWORD in_len,
                              LPVOID out, DWORD out_len, LPDWORD got, LPOVERLAPPED overlap) {
    assert((uintptr_t)device == 42 && code == SUDOVDA_IOCTL_PING);
    assert(!in && !in_len && !out && !out_len && got && !overlap);
    assert(InterlockedIncrement(&active) == 1);
    LONG n = InterlockedIncrement(&calls);
    if (n == 5 || n == 7) {
        SetEvent(blocked);
        assert(WaitForSingleObject(allow_return, 5000) == WAIT_OBJECT_0);
    }
    *got = 0;
    InterlockedDecrement(&active);
    if (n == 3 || n >= 7) return TRUE;
    SetLastError(ERROR_DEVICE_NOT_CONNECTED);
    return FALSE;
}

int main(void) {
    blocked = CreateEventW(NULL, FALSE, FALSE, NULL);
    allow_return = CreateEventW(NULL, FALSE, FALSE, NULL);
    assert(blocked && allow_return);
    uint64_t watch = 0;
    uint32_t err = 0;
    assert(planck_vdd_watch_start(0, 10, 3, &watch, &err) == PLANCK_VDD_ERR_INVALID_ARG);
    assert(!watch);
    assert(planck_vdd_watch_start(42, 10, 3, &watch, &err) == PLANCK_VDD_OK);
    // Two failures, a success, one more failure and a stalled fifth ping.
    assert(WaitForSingleObject(blocked, 5000) == WAIT_OBJECT_0);
    assert(!planck_vdd_watch_error(watch));
    Sleep(50);
    assert(InterlockedCompareExchange(&calls, 0, 0) == 5);
    SetEvent(allow_return);
    assert(WaitForSingleObject(blocked, 5000) == WAIT_OBJECT_0);
    assert(planck_vdd_watch_error(watch) == ERROR_DEVICE_NOT_CONNECTED);
    SetEvent(allow_return);
    Sleep(40);
    assert(planck_vdd_watch_error(watch) == ERROR_DEVICE_NOT_CONNECTED);
    planck_vdd_watch_stop(watch);
    assert(InterlockedCompareExchange(&active, 0, 0) == 0);
    LONG stopped = InterlockedCompareExchange(&calls, 0, 0);
    Sleep(50);
    assert(InterlockedCompareExchange(&calls, 0, 0) == stopped);
    CloseHandle(blocked);
    CloseHandle(allow_return);
    puts("Windows VDD timer passed with simulated driver: reset, stall, failure latch and stop");
    return 0;
}
#endif
