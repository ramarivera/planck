// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone: cl /std:c11 /W4 /WX window_monitor_win_test.c
// All window and monitor calls use owned fixtures, including the mid-query move.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #x); exit(1); \
} } while (0)

static HWND viewer = (HWND)(uintptr_t)50;
static HMONITOR current = (HMONITOR)(uintptr_t)1;
static const HMONITOR second = (HMONITOR)(uintptr_t)2;
static DWORD mock_pid, mock_tid;
static BOOL aware = TRUE, info_ok = TRUE, mode_ok = TRUE, move_during_query;
static UINT mock_dpi = 96;
static DEVMODEW mock_mode;
static unsigned queries;

void *ui_win_hwnd_for_host(uint64_t host) {
    return host == 9 ? viewer : NULL;
}

static DWORD owner(HWND hwnd, DWORD *out) {
    CHECK(hwnd == viewer);
    *out = mock_pid;
    return mock_tid;
}

static HMONITOR monitor_of(HWND hwnd, DWORD flags) {
    CHECK(hwnd == viewer && flags == MONITOR_DEFAULTTONULL);
    return current;
}

static BOOL info_of(HMONITOR monitor, MONITORINFO *info) {
    CHECK(monitor == current && info->cbSize == sizeof(MONITORINFOEXW));
    MONITORINFOEXW *ex = (MONITORINFOEXW *)info;
    const WCHAR *name = monitor == second ? L"DISPLAY2" : L"DISPLAY1";
    memcpy(ex->szDevice, name, 9 * sizeof(WCHAR));
    return info_ok;
}

static BOOL settings(const WCHAR *name, DWORD index, DEVMODEW *out) {
    CHECK(index == ENUM_CURRENT_SETTINGS && out->dmSize == sizeof(DEVMODEW));
    CHECK(!wcscmp(name, current == second ? L"DISPLAY2" : L"DISPLAY1"));
    ++queries;
    *out = mock_mode;
    if (move_during_query) current = NULL;
    return mode_ok;
}

#define GetWindowThreadProcessId owner
#define MonitorFromWindow monitor_of
#define GetWindowDpiAwarenessContext(w) DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define GetAwarenessFromDpiAwarenessContext(c) (aware ? DPI_AWARENESS_PER_MONITOR_AWARE : DPI_AWARENESS_SYSTEM_AWARE)
#define GetDpiForWindow(w) mock_dpi
#define GetMonitorInfoW info_of
#define EnumDisplaySettingsW settings
#include "../cmd/planck_gui/window_monitor_win.c"

static void probe(uint64_t host, size_t cap, const char *expected) {
    uint32_t w = 1, h = 2, d = 3, hz = 4;
    uint8_t id[128] = {0};
    int n = planck_gui_window_monitor(host, &w, &h, &d, &hz, id, cap);
    if (!expected) {
        CHECK(!n && !w && !h && !d && !hz);
        return;
    }
    CHECK(n == (int)strlen(expected) && !strcmp((const char *)id, expected));
    CHECK(w == mock_mode.dmPelsWidth && h == mock_mode.dmPelsHeight && d == mock_dpi && hz == mock_mode.dmDisplayFrequency);
    printf("host 9 -> %s %ux%u %u DPI %u Hz\n", expected, w, h, d, hz);
}

int main(void) {
    mock_pid = GetCurrentProcessId();
    mock_tid = GetCurrentThreadId();
    mock_mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
    mock_mode.dmPelsWidth = 1920;
    mock_mode.dmPelsHeight = 1080;
    mock_mode.dmDisplayFrequency = 60;
    probe(0, 128, NULL);
    probe(8, 128, NULL);
    ++mock_pid;
    probe(9, 128, NULL);
    --mock_pid;
    ++mock_tid;
    probe(9, 128, NULL);
    --mock_tid;
    aware = FALSE;
    probe(9, 128, NULL);
    aware = TRUE;
    CHECK(queries == 0);
    probe(9, 128, "DISPLAY1");
    current = second;
    mock_mode.dmPelsWidth = 2160;
    mock_mode.dmPelsHeight = 3840;
    mock_mode.dmDisplayFrequency = 144;
    mock_dpi = 144;
    probe(9, 128, "DISPLAY2");
    CHECK(queries == 2);
    probe(9, 4, NULL);
    info_ok = FALSE;
    probe(9, 128, NULL);
    info_ok = TRUE;
    mode_ok = FALSE;
    probe(9, 128, NULL);
    mode_ok = TRUE;
    mock_mode.dmFields &= ~DM_DISPLAYFREQUENCY;
    probe(9, 128, NULL);
    mock_mode.dmFields |= DM_DISPLAYFREQUENCY;
    mock_mode.dmDisplayFrequency = 1;
    probe(9, 128, NULL);
    mock_mode.dmDisplayFrequency = 0;
    probe(9, 128, NULL);
    mock_mode.dmDisplayFrequency = UINT32_MAX;
    probe(9, 128, NULL);
    mock_mode.dmDisplayFrequency = 120;
    mock_mode.dmPelsWidth = 65536;
    probe(9, 128, NULL);
    mock_mode.dmPelsWidth = 1920;
    mock_mode.dmPelsHeight = 0;
    probe(9, 128, NULL);
    mock_mode.dmPelsHeight = 1080;
    mock_dpi = 0;
    probe(9, 128, NULL);
    mock_dpi = UINT32_MAX;
    probe(9, 128, NULL);
    mock_dpi = 192;
    move_during_query = TRUE;
    probe(9, 128, NULL);
    CHECK(!current);
    probe(9, 128, NULL);
    puts("PASS simulated move, unavailable and invalid metadata, ownership and monitor race");
    return 0;
}
