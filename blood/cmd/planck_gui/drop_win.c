// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

extern void *ui_win_hwnd_for_host(uint64_t host);

// One viewer on the GUI thread. IDs 1-4 belong to pointer, keys, cursor and confinement.
enum { DROP_ID = 5, DROP_LIMIT = 1048576, DROP_COUNT = 500 };
static struct {
    HWND window;
    uint64_t host;
    BOOL enabled;
    HDROP batch;
    BOOL overflow;
} pending;

// Query the DOS link itself. Probing a mapped drive or removable medium for
// file attributes can stall the GUI. Only accept direct local volume names.
static BOOL local_drive(WCHAR letter) {
    WCHAR drive[] = {letter, L':', 0}, target[512];
    if (!QueryDosDeviceW(drive, target, ARRAYSIZE(target))) return FALSE;
    static const WCHAR *prefixes[] = {L"\\Device\\HarddiskVolume", L"\\Device\\CdRom"};
    for (size_t i = 0; i < ARRAYSIZE(prefixes); ++i) {
        size_t n = wcslen(prefixes[i]);
        if (_wcsnicmp(target, prefixes[i], n)) continue;
        const WCHAR *p = target + n;
        while (*p >= L'0' && *p <= L'9') ++p;
        if (p != target + n && !*p) return TRUE;
    }
    return FALSE;
}

static BOOL valid_component(const WCHAR *p, size_t n) {
    if (!n || p[n - 1] == L'.' || p[n - 1] == L' ') return FALSE;
    size_t stem = 0;
    while (stem < n && p[stem] != L'.') ++stem;
    while (stem && p[stem - 1] == L' ') --stem;
    static const WCHAR *devices[] = {
        L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"
    };
    for (size_t j = 0; j < ARRAYSIZE(devices); ++j)
        if (stem == wcslen(devices[j]) && !_wcsnicmp(p, devices[j], stem))
            return FALSE;
    if (stem == 4 && (!_wcsnicmp(p, L"COM", 3) || !_wcsnicmp(p, L"LPT", 3)) &&
        wcschr(L"0123456789\xB9\xB2\xB3", p[3])) return FALSE;
    return TRUE;
}

static BOOL local_path(const WCHAR *s, size_t n, DWORD *drives) {
    if (n < 4 || !((s[0] >= L'A' && s[0] <= L'Z') ||
                   (s[0] >= L'a' && s[0] <= L'z')) ||
        s[1] != L':' || s[2] != L'\\') return FALSE;
    DWORD bit = 1u << ((s[0] | 32) - L'a');
    if (!(*drives & bit) && !local_drive(s[0])) return FALSE;
    *drives |= bit;
    size_t start = 3;
    for (size_t i = start; i < n; ++i) {
        if (s[i] == L'\\') {
            if (!valid_component(s + start, i - start)) return FALSE;
            start = i + 1;
        } else if (s[i] < 32 || wcschr(L":/*?\"<>|", s[i])) return FALSE;
    }
    return valid_component(s + start, n - start);
}

// Bound the UTF-16 walk by the actual DROPFILES allocation. Repeated indexed
// DragQueryFileW calls would rescan the list for every file. Explorer uses wide paths.
static int32_t collect(const DROPFILES *drop, size_t size, uint8_t *out, size_t cap) {
    if (!out || !cap || size < sizeof *drop || !drop->fWide ||
        drop->pFiles < sizeof *drop || drop->pFiles > size ||
        drop->pFiles % sizeof(WCHAR)) return -1;
    if (cap > DROP_LIMIT) cap = DROP_LIMIT;
    const WCHAR *p = (const WCHAR *)((const BYTE *)drop + drop->pFiles);
    size_t remaining = (size - drop->pFiles) / sizeof(WCHAR);
    DWORD drives = 0;
    int used = 0;
    for (int count = 0; remaining && *p; ++count) {
        if (count >= DROP_COUNT || (size_t)used == cap) return -1;
        size_t n = 0;
        while (n < remaining && n <= 32760 && p[n]) ++n;
        if (n >= remaining || n > 32760 || !local_path(p, n, &drives)) return -1;
        int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, p, (int)n + 1,
                                       (char *)out + used, (int)cap - used, NULL, NULL);
        if (!bytes) return -1;
        used += bytes;
        p += n + 1;
        remaining -= n + 1;
    }
    return remaining && used ? used : -1;
}

static void clear_batch(void) {
    if (pending.batch) DragFinish(pending.batch);
    pending.batch = NULL;
    pending.overflow = FALSE;
}

static LRESULT CALLBACK drop_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR data) {
    (void)data;
    if (msg == WM_DROPFILES && pending.window == w) {
        // Keep ownership until the next poll. Report any additional drop
        // separately so an overflow never silently replaces the first batch.
        if (pending.enabled && !pending.batch && !pending.overflow && wp) {
            pending.batch = (HDROP)wp;
        } else {
            if (pending.enabled) pending.overflow = TRUE;
            if (wp) DragFinish((HDROP)wp);
        }
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(w, drop_proc, id);
        if (pending.window == w) {
            clear_batch();
            memset(&pending, 0, sizeof pending);
        }
    }
    return DefSubclassProc(w, msg, wp, lp);
}

static BOOL detach(void) {
    HWND w = pending.window;
    pending.enabled = FALSE;
    clear_batch();
    DragAcceptFiles(w, FALSE);
    if (!pending.window) return TRUE; // Destroyed during style change.
    if ((GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_ACCEPTFILES) ||
        !RemoveWindowSubclass(w, drop_proc, DROP_ID)) return FALSE;
    memset(&pending, 0, sizeof pending);
    return TRUE;
}

static BOOL attach(HWND w, uint64_t host) {
    DWORD pid = 0;
    if (!w || GetWindowThreadProcessId(w, &pid) != GetCurrentThreadId() ||
        pid != GetCurrentProcessId() || GetAncestor(w, GA_ROOT) != w ||
        (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_ACCEPTFILES)) return FALSE;
    // Leave already posted messages from the last connection to the UI pump.
    // Retry registration once they have passed through the disabled window.
    MSG msg;
    if (PeekMessageW(&msg, w, WM_DROPFILES, WM_DROPFILES, PM_NOREMOVE)) return FALSE;
    if (!SetWindowSubclass(w, drop_proc, DROP_ID, 0)) return FALSE;
    pending.window = w;
    pending.host = host;
    DragAcceptFiles(w, TRUE);
    if (pending.window != w) return FALSE;
    if (!(GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_ACCEPTFILES)) {
        detach();
        return FALSE;
    }
    pending.enabled = TRUE;
    return TRUE;
}

// Positive byte count includes one NUL per UTF-8 path. Ignore out on error.
int32_t planck_gui_drop(uint64_t host, int32_t enable, uint8_t *out, size_t cap) {
    if (!enable && pending.host != host) return 0;
    HWND w = enable && host ? (HWND)ui_win_hwnd_for_host(host) : NULL;
    if (pending.window && (!pending.enabled || pending.window != w || pending.host != host)) {
        if (!detach()) return -2;
    }
    if (!enable) return 0;
    if (!pending.window && !attach(w, host)) return -2;
    if (!pending.batch) {
        if (!pending.overflow) return 0;
        pending.overflow = FALSE;
        return -1;
    }
    HDROP batch = pending.batch;
    pending.batch = NULL;
    HGLOBAL memory = (HGLOBAL)batch;
    const DROPFILES *drop = GlobalLock(memory);
    int32_t result = -1;
    if (drop) {
        result = collect(drop, GlobalSize(memory), out, cap);
        GlobalUnlock(memory);
    }
    DragFinish(batch);
    return result;
}
