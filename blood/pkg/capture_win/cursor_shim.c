// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

#include "dxgi_shim.h"

#ifdef _WIN32
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// Compare clip and desktop in the same DPI context. Position is physical.
int32_t planck_dxgi_cursor_read(int32_t *s, size_t n, uint64_t *handle) {
    CURSORINFO ci = {0};
    RECT r;
    POINT p;
    if (!s || n != 11 || !handle) return PLANCK_DXGI_ERR_INVALID_ARG;
    ci.cbSize = sizeof ci;
    if (!GetCursorInfo(&ci)) return PLANCK_DXGI_ERR_CURSOR_DESKTOP;
    if (!GetClipCursor(&r)) return PLANCK_DXGI_ERR_OS;
    if (!GetPhysicalCursorPos(&p)) p = ci.ptScreenPos;

    int64_t w = (int64_t)r.right - r.left, h = (int64_t)r.bottom - r.top;
    if (w < 0 || h < 0 || w > INT32_MAX || h > INT32_MAX)
        return PLANCK_DXGI_ERR_OS;
    s[0] = p.x;
    s[1] = p.y;
    s[2] = (int32_t)ci.flags;
    s[3] = r.left;
    s[4] = r.top;
    s[5] = (int32_t)w;
    s[6] = (int32_t)h;
    s[7] = GetSystemMetrics(SM_XVIRTUALSCREEN);
    s[8] = GetSystemMetrics(SM_YVIRTUALSCREEN);
    s[9] = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    s[10] = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    *handle = (uintptr_t)ci.hCursor;
    return s[9] > 0 && s[10] > 0 ? PLANCK_DXGI_OK : PLANCK_DXGI_ERR_OS;
}

static int32_t cursor_dpi(POINT p) {
    typedef DPI_AWARENESS_CONTEXT (WINAPI *SetContext)(DPI_AWARENESS_CONTEXT);
    typedef HRESULT (WINAPI *GetDpi)(HMONITOR, int, UINT *, UINT *);
    SetContext set = (SetContext)(void *)GetProcAddress(
        GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext");
    if (!set) return 96;
    HMODULE lib = LoadLibraryExW(L"shcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return 96;
    GetDpi get = (GetDpi)(void *)GetProcAddress(lib, "GetDpiForMonitor");
    int32_t dpi = 96;
    DPI_AWARENESS_CONTEXT old = get ? set(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) : NULL;
    if (old) {
        HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
        UINT x = 0, y = 0;
        if (mon && SUCCEEDED(get(mon, 0, &x, &y)) && x && x <= INT32_MAX)
            dpi = (int32_t)x;
        set(old);
    }
    FreeLibrary(lib);
    return dpi;
}

static int dib(HDC dc, HBITMAP bmp, LONG w, LONG h, WORD depth, void *dst) {
    struct {
        BITMAPINFOHEADER header;
        RGBQUAD palette[2];
    } info = {0};
    info.header.biSize = sizeof info.header;
    info.header.biWidth = w;
    info.header.biHeight = -h;
    info.header.biPlanes = 1;
    info.header.biBitCount = depth;
    return GetDIBits(dc, bmp, 0, h, dst, (BITMAPINFO *)&info, DIB_RGB_COLORS) == h;
}

// Top-down DWORD-aligned AND (+ XOR for mono), then optional BGRA.
// Return required bytes on short buffer. No GDI object crosses the ABI.
int32_t planck_dxgi_cursor_bitmap(uint64_t handle, int32_t x, int32_t y,
                                  int32_t *m, size_t n, uint8_t *buf, size_t cap) {
    ICONINFO icon = {0};
    BITMAP mask, color;
    HDC dc = NULL;
    int32_t rc = PLANCK_DXGI_ERR_OS;
    if (!handle || handle > UINTPTR_MAX || !m || n != 6 || !buf)
        return PLANCK_DXGI_ERR_INVALID_ARG;
    if (!GetIconInfo((HCURSOR)(uintptr_t)handle, &icon)) return rc;
    if (GetObjectW(icon.hbmMask, sizeof mask, &mask) != sizeof mask) goto done;
    LONG w = mask.bmWidth, rows = mask.bmHeight;
    LONG h = icon.hbmColor ? rows : rows / 2;
    if (w < 1 || h < 1 || w > 1024 || h > 1024 || (!icon.hbmColor && rows % 2))
        goto done;
    if (icon.hbmColor &&
        (GetObjectW(icon.hbmColor, sizeof color, &color) != sizeof color ||
         color.bmWidth != w || color.bmHeight != h)) goto done;

    size_t bytes = ((w + 31) / 32) * 4 * rows;
    size_t need = bytes + (icon.hbmColor ? w * h * 4 : 0);
    if (cap < need) {
        rc = (int32_t)need;
        goto done;
    }
    dc = CreateCompatibleDC(NULL);
    if (!dc || !dib(dc, icon.hbmMask, w, rows, 1, buf)) goto done;
    if (icon.hbmColor && !dib(dc, icon.hbmColor, w, h, 32, buf + bytes)) goto done;
    m[0] = w;
    m[1] = h;
    m[2] = icon.xHotspot < (DWORD)w ? (LONG)icon.xHotspot : w - 1;
    m[3] = icon.yHotspot < (DWORD)h ? (LONG)icon.yHotspot : h - 1;
    m[4] = cursor_dpi((POINT){x, y});
    m[5] = icon.hbmColor != NULL;
    rc = PLANCK_DXGI_OK;
done:
    if (dc) DeleteDC(dc);
    if (icon.hbmColor) DeleteObject(icon.hbmColor);
    if (icon.hbmMask) DeleteObject(icon.hbmMask);
    return rc;
}

void planck_dxgi_cursor_context(int32_t x, int32_t y, uint64_t *hwnd, uint32_t *pid, int32_t *dpi) {
    HWND w = GetForegroundWindow();
    DWORD owner = 0;
    if (w) GetWindowThreadProcessId(w, &owner);
    *hwnd = (uintptr_t)w;
    *pid = owner;
    *dpi = cursor_dpi((POINT){x, y});
}
#else
void planck_dxgi_cursor_context(int32_t x, int32_t y, uint64_t *hwnd, uint32_t *pid, int32_t *dpi) {
    (void)x; (void)y;
    *hwnd = 0;
    *pid = 0;
    *dpi = 0;
}

int32_t planck_dxgi_cursor_read(int32_t *s, size_t n, uint64_t *handle) {
    (void)s; (void)n; (void)handle;
    return PLANCK_DXGI_ERR_UNSUPPORTED;
}

int32_t planck_dxgi_cursor_bitmap(uint64_t handle, int32_t x, int32_t y,
                                  int32_t *m, size_t n, uint8_t *buf, size_t cap) {
    (void)handle; (void)x; (void)y; (void)m; (void)n; (void)buf; (void)cap;
    return PLANCK_DXGI_ERR_UNSUPPORTED;
}
#endif
