// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone on Windows: cl /std:c11 /W4 /WX drop_win_test.c shell32.lib
// Simulate the GUI and volume mappings. Use real global memory, DragFinish
// and strict Windows Unicode conversion. No windows, input or file access.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #x); exit(1); \
} } while (0)

static HWND viewer = (HWND)(uintptr_t)1234;
static SUBCLASSPROC handler;
static BOOL mock_accept, fail_set, fail_accept, fail_remove, stale, child;
static DWORD tid, mock_pid;
static int allocated, finished, queries;

void *ui_win_hwnd_for_host(uint64_t host) {
    return host == 9 || host == 10 ? viewer : NULL;
}

static DWORD fake_thread(HWND w, DWORD *owner) {
    CHECK(w == viewer);
    *owner = mock_pid;
    return tid;
}

static HWND fake_ancestor(HWND w, UINT flag) {
    CHECK(w == viewer && flag == GA_ROOT);
    return child ? NULL : viewer;
}

static BOOL fake_set(HWND w, SUBCLASSPROC proc, UINT_PTR id, DWORD_PTR data) {
    CHECK(w == viewer && !handler && id == 5 && !data);
    if (fail_set) return FALSE;
    handler = proc;
    return TRUE;
}

static BOOL fake_remove(HWND w, SUBCLASSPROC proc, UINT_PTR id) {
    CHECK(w == viewer && handler == proc && id == 5);
    if (fail_remove) return FALSE;
    handler = NULL;
    return TRUE;
}

static void fake_accept(HWND w, BOOL value) {
    CHECK(w == viewer && handler);
    if (!fail_accept) mock_accept = value;
}

static DWORD fake_device(const WCHAR *drive, WCHAR *out, DWORD cap) {
    ++queries;
    CHECK(drive[1] == L':' && !drive[2]);
    const WCHAR *name = NULL;
    switch (drive[0]) {
        case L'C': case L'c': name = L"\\Device\\HarddiskVolume12"; break;
        case L'D': name = L"\\Device\\CdRom0"; break;
        case L'R': name = L"\\Device\\Mup\\server\\share"; break;
        case L'S': name = L"\\??\\UNC\\server\\share"; break;
        case L'T': name = L"\\Device\\HarddiskVolume2\\alias"; break;
        default: return 0;
    }
    DWORD n = (DWORD)wcslen(name) + 1;
    CHECK(n <= cap);
    memcpy(out, name, n * sizeof(WCHAR));
    return n;
}

static void finish(HDROP h) {
    ++finished;
    DragFinish(h);
}

#undef GetWindowLongPtrW
#define GetWindowLongPtrW(w, key) (mock_accept ? WS_EX_ACCEPTFILES : 0)
#define GetWindowThreadProcessId fake_thread
#define GetAncestor fake_ancestor
#define SetWindowSubclass fake_set
#define RemoveWindowSubclass fake_remove
#define DragAcceptFiles fake_accept
#define DragFinish finish
#define DefSubclassProc(w, msg, wp, lp) ((void)(lp), 73)
#define PeekMessageW(msg, w, low, high, flags) ((void)(msg), stale)
#define QueryDosDeviceW fake_device
#include "../cmd/planck_gui/drop_win.c"

static void send_batch(const WCHAR *list, size_t bytes) {
    HGLOBAL h = GlobalAlloc(GHND, sizeof(DROPFILES) + bytes);
    CHECK(h);
    ++allocated;
    DROPFILES *d = GlobalLock(h);
    CHECK(d);
    d->pFiles = sizeof *d;
    d->fWide = TRUE;
    memcpy(d + 1, list, bytes);
    GlobalUnlock(h);
    CHECK(handler && handler(viewer, WM_DROPFILES, (WPARAM)h, 0, 5, 0) == 0);
}

static uint8_t out[DROP_LIMIT + 1];
static const WCHAR good[] = L"C:\\\x03bb.txt\0D:\\\xd83d\xde80.bin\0";
static const char expected[] = "C:\\\xce\xbb.txt\0D:\\\xf0\x9f\x9a\x80.bin";
#define SEND(list) send_batch(list, sizeof(list))
#define POLL() planck_gui_drop(9, 1, out, DROP_LIMIT)
#define DISABLE() planck_gui_drop(9, 0, NULL, 0)

static void test_registration(void) {
    tid = GetCurrentThreadId();
    mock_pid = GetCurrentProcessId();
    CHECK(DISABLE() == 0 && !handler);
    CHECK(planck_gui_drop(8, 1, out, sizeof out) == -2);
    ++tid;
    CHECK(POLL() == -2 && !handler);
    --tid;
    ++mock_pid;
    CHECK(POLL() == -2 && !handler);
    --mock_pid;
    child = TRUE;
    CHECK(POLL() == -2 && !handler);
    child = FALSE;
    mock_accept = TRUE;
    CHECK(POLL() == -2 && !handler && mock_accept);
    mock_accept = FALSE;
    stale = TRUE;
    CHECK(POLL() == -2 && !handler);
    stale = FALSE;
    fail_set = TRUE;
    CHECK(POLL() == -2 && !mock_accept);
    fail_set = FALSE;
    fail_accept = TRUE;
    CHECK(POLL() == -2 && !handler);
    fail_accept = FALSE;
    CHECK(POLL() == 0 && handler && mock_accept);
    CHECK(handler(viewer, WM_APP, 0, 0, 5, 0) == 73);
    CHECK(POLL() == 0 && !queries);
    puts("PASS host, thread, process, queued message and registration checks");
}

static void test_batch(void) {
    SEND(good);
    SEND(L"C:\\second\0");
    CHECK(!queries);
    CHECK(planck_gui_drop(8, 0, NULL, 0) == 0 && mock_accept);
    CHECK(planck_gui_drop(9, 1, out, sizeof expected) == sizeof expected);
    CHECK(!memcmp(out, expected, sizeof expected));
    CHECK(POLL() == -1 && POLL() == 0);
    SEND(good);
    CHECK(planck_gui_drop(9, 1, out, sizeof expected - 1) == -1 && POLL() == 0);
    SEND(good);
    CHECK(planck_gui_drop(9, 1, NULL, 0) == -1 && POLL() == 0);
    SEND(L"C:\\ok\0\\\\example\\share\\x\0");
    CHECK(POLL() == -1 && POLL() == 0);
    const WCHAR *invalid[] = {
        L"", L"\\\\?\\C:\\file", L"\\\\.\\device",
        L"R:\\mapped", L"S:\\remote", L"T:\\alias", L"X:\\unknown", L"C:relative",
        L"C:\\", L"D:\\dir\\", L"C:\\a\\\\b", L"C:\\..\\x", L"C:\\.\\x",
        L"C:\\file:stream", L"C:\\a/b", L"C:\\wild*", L"C:\\dir.\\file",
        L"C:\\space ", L"C:\\CON .txt", L"C:\\lpt\xB2.txt", L"C:\\CONOUT$",
        L"C:\\\xd800", L"C:\\\xdc00", L"C:\\control\t"
    };
    for (size_t i = 0; i < ARRAYSIZE(invalid); ++i) {
        size_t n = wcslen(invalid[i]);
        WCHAR list[64] = {0};
        CHECK(n + 2 <= ARRAYSIZE(list));
        memcpy(list, invalid[i], n * sizeof *list);
        send_batch(list, (n + 2) * sizeof *list);
        CHECK(POLL() == -1 && POLL() == 0);
    }
    struct { DROPFILES h; WCHAR paths[6]; } raw = {{0}, L"C:\\a\0"};
    raw.h.pFiles = sizeof raw.h;
    CHECK(collect(&raw.h, sizeof raw, out, sizeof out) == -1);
    raw.h.fWide = TRUE;
    CHECK(collect(&raw.h, sizeof raw - 2, out, sizeof out) == -1);
    CHECK(collect(&raw.h, sizeof raw - 4, out, sizeof out) == -1);
    raw.h.pFiles++;
    CHECK(collect(&raw.h, sizeof raw, out, sizeof out) == -1);
    raw.h.pFiles = MAXDWORD;
    CHECK(collect(&raw.h, sizeof raw, out, sizeof out) == -1);
    puts("PASS exact UTF-8, atomic rejection, overflow, malformed DROPFILES and local paths");
}

static void test_limits(void) {
    WCHAR list[501 * 5 + 1] = {0};
    for (int i = 0; i < 500; ++i) memcpy(list + i * 5, L"c:\\x", 5 * sizeof(WCHAR));
    queries = 0;
    SEND(list);
    CHECK(POLL() == 2500 && queries == 1);
    memcpy(list + 2500, L"c:\\x", 5 * sizeof(WCHAR));
    SEND(list);
    CHECK(POLL() == -1);
    // 64 paths each encoding to 16384 bytes, including their NUL.
    static WCHAR large[DROP_LIMIT + 2];
    for (int i = 0; i < DROP_LIMIT; i += 16384) {
        memcpy(large + i, L"C:\\", 3 * sizeof(WCHAR));
        for (int j = 3; j < 16383; ++j) large[i + j] = j % 128 ? L'a' : L'\\';
    }
    SEND(large);
    CHECK(POLL() == DROP_LIMIT && !out[DROP_LIMIT - 1]);
    large[DROP_LIMIT - 1] = L'x';
    SEND(large);
    CHECK(planck_gui_drop(9, 1, out, sizeof out) == -1);
    puts("PASS 500 / 501 paths and 1048576 / 1048577 bytes");
}

static void test_shutdown(void) {
    SEND(good);
    CHECK(DISABLE() == 0 && !handler && !mock_accept && finished == allocated);
    CHECK(POLL() == 0);
    SEND(good);
    CHECK(planck_gui_drop(10, 1, out, sizeof out) == 0 && finished == allocated);
    CHECK(POLL() == 0);
    SEND(good);
    fail_remove = TRUE;
    CHECK(DISABLE() == -2 && !mock_accept && finished == allocated);
    SEND(good);
    fail_remove = FALSE;
    CHECK(POLL() == 0 && finished == allocated);
    SEND(good);
    CHECK(handler(viewer, WM_NCDESTROY, 0, 0, 5, 0) == 73 && !handler);
    mock_accept = FALSE;
    CHECK(finished == allocated && POLL() == 0 && DISABLE() == 0);
    printf("PASS disconnect, host switch, failed removal, destroy, %d/%d handles finished\n",
           finished, allocated);
}

int main(void) {
    test_registration();
    test_batch();
    test_limits();
    test_shutdown();
    return 0;
}
