// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
extern void *ui_win_hwnd_for_host(uint64_t host);
#endif

// Return the UTF-8 GDI device name length, or zero for a viewport-only offer.
// The video presentation HWND accessor filters out redirected windows. Both
// kinds of Blood window have a monitor, so resolve the UI host directly.
int32_t planck_gui_window_monitor(uint64_t host, uint32_t *width, uint32_t *height,
                                   uint32_t *dpi, uint32_t *hz, uint8_t *id, size_t cap) {
    if (!width || !height || !dpi || !hz) return 0;
    *width = *height = *dpi = *hz = 0;
    if (!host || !id || !cap || cap > INT32_MAX) return 0;
#ifdef _WIN32
    HWND hwnd = (HWND)ui_win_hwnd_for_host(host);
    DWORD pid = 0;
    if (!hwnd || GetWindowThreadProcessId(hwnd, &pid) != GetCurrentThreadId() ||
        pid != GetCurrentProcessId()) return 0;
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);
    if (!monitor) return 0;

    // System-aware and unaware windows report a virtualized DPI.
    DPI_AWARENESS_CONTEXT context = GetWindowDpiAwarenessContext(hwnd);
    if (!context || GetAwarenessFromDpiAwarenessContext(context) != DPI_AWARENESS_PER_MONITOR_AWARE)
        return 0;
    UINT scale = GetDpiForWindow(hwnd);
    MONITORINFOEXW info = {0};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, (MONITORINFO *)&info) || !info.szDevice[0] ||
        info.szDevice[CCHDEVICENAME - 1]) return 0;

    DEVMODEW mode = {0};
    mode.dmSize = sizeof(mode);
    const DWORD fields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
    if (!EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) ||
        (mode.dmFields & fields) != fields) return 0;
    // The resize wire format uses 16-bit fields. Frequencies 0 and 1
    // denote driver defaults, not measured rates.
    if (mode.dmPelsWidth < 2 || mode.dmPelsWidth > UINT16_MAX ||
        mode.dmPelsHeight < 2 || mode.dmPelsHeight > UINT16_MAX ||
        mode.dmDisplayFrequency <= 1 || mode.dmDisplayFrequency > UINT16_MAX ||
        scale < 48 || scale > 960) return 0;

    if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) != monitor) return 0;
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, info.szDevice, -1,
                                (char *)id, (int)cap, NULL, NULL);
    if (n <= 1) return 0;
    *width = mode.dmPelsWidth;
    *height = mode.dmPelsHeight;
    *dpi = scale;
    *hz = mode.dmDisplayFrequency;
    return n - 1;
#else
    return 0;
#endif
}

// Give the window the program's own icon, resource 1, as Go's toolkit does:
// Blood's window class has none, so the taskbar would show a blank one.
// Returns 1 when set, 0 for a build without the resource or another system.
int32_t planck_gui_window_icon(uint64_t host) {
#ifdef _WIN32
    HWND hwnd = host ? (HWND)ui_win_hwnd_for_host(host) : NULL;
    if (!hwnd) return 0;
    UINT dpi = GetDpiForWindow(hwnd);
    HINSTANCE self = GetModuleHandleW(NULL);
    HICON big = (HICON)LoadImageW(self, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetricsForDpi(SM_CXICON, dpi),
                                  GetSystemMetricsForDpi(SM_CYICON, dpi), LR_SHARED);
    HICON small = (HICON)LoadImageW(self, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetricsForDpi(SM_CXSMICON, dpi),
                                    GetSystemMetricsForDpi(SM_CYSMICON, dpi), LR_SHARED);
    if (!big || !small) return 0;
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
    return 1;
#else
    (void)host;
    return 0;
#endif
}
