/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows C11 runtime-loaded Win32 clipboard listener (`WM_CLIPBOARDUPDATE` on */
/* message-only HWND thread) with secret-format filtering and PNG/CF_DIB I/O. */

#include "win_io_shim.h"

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    W_CLIP_OP_NONE = 0,
    W_CLIP_OP_READ = 1,
    W_CLIP_OP_WRITE_TEXT = 2,
    W_CLIP_OP_WRITE_IMAGE = 3,
    W_WM_CLIP_UPDATE = 0x031Du,
    W_WM_APP_OP = WM_APP + 1,
    W_MAX_DIB = (4u * (1u << 26)) + 1024u,
};

typedef BOOL (WINAPI *pfn_add_clip_listener)(HWND);
typedef BOOL (WINAPI *pfn_rem_clip_listener)(HWND);

typedef struct clip_api {
    pfn_add_clip_listener add_listener;
    pfn_rem_clip_listener rem_listener;
    UINT fmt_exclude;
    UINT fmt_no_history;
    UINT fmt_viewer_skip;
    UINT fmt_png;
    ATOM cls_atom;
} clip_api;

static clip_api g_clip_api;
static INIT_ONCE g_clip_once = INIT_ONCE_STATIC_INIT;

typedef struct clip_ctx {
    CRITICAL_SECTION op_cs;
    HANDLE ready_ev;
    HANDLE change_ev;
    HANDLE op_done_ev;
    HANDLE thread;
    HWND hwnd;
    int ready_ok;
    DWORD open_err;
    volatile LONG changed_flag;
    volatile LONG last_change_seq;
    volatile LONG closed;
    volatile LONG refs;
    uint8_t *storage;

    /* Serialized single-slot synchronous op dispatched to the window thread */
    int op_kind;
    int32_t op_rc;
    uint32_t op_max_bytes;
    uint8_t *op_out_buf;
    size_t op_out_cap;
    size_t op_out_len;
    uint64_t op_reported_size;
    uint32_t op_fmt;
    uint32_t op_has_item;
    const uint8_t *op_in1;
    size_t op_in1_len;
    const uint8_t *op_in2;
    size_t op_in2_len;
    uint32_t op_seq_after;
    char op_err[256];
} clip_ctx;

/* A delayed-rendering owner can stall GetClipboardData. The window thread
 * keeps a reference and its own buffers until it finishes, even if the
 * calling Blood task timed out and already dropped its handle. */
static void clip_release(clip_ctx *c) {
    if (InterlockedDecrement(&c->refs)) return;
    if (c->thread) CloseHandle(c->thread);
    CloseHandle(c->ready_ev);
    CloseHandle(c->change_ev);
    CloseHandle(c->op_done_ev);
    DeleteCriticalSection(&c->op_cs);
    free(c->storage);
    free(c);
}

static int clip_begin(clip_ctx *c, size_t capacity) {
    EnterCriticalSection(&c->op_cs);
    if (InterlockedCompareExchange(&c->closed, 0, 0)) {
        LeaveCriticalSection(&c->op_cs);
        return PLANCK_WIN_ERR_CLOSED;
    }
    free(c->storage);
    c->storage = malloc(capacity ? capacity : 1);
    if (!c->storage) {
        LeaveCriticalSection(&c->op_cs);
        return PLANCK_WIN_ERR_NOMEM;
    }
    return PLANCK_WIN_OK;
}

static int open_clip_retry(HWND hwnd) {
    for (int i = 0; i < 10; i++) {
        if (OpenClipboard(hwnd)) {
            return 1;
        }
        Sleep(5u);
    }
    return 0;
}

static int read_global_bytes(HGLOBAL h, size_t limit, uint8_t *dst, size_t dst_cap, size_t *written_out, uint64_t *size_out) {
    SIZE_T sz = GlobalSize(h);
    *size_out = (uint64_t)sz;
    *written_out = 0;
    if (sz == 0) {
        return 0;
    }
    if ((size_t)sz > limit || (size_t)sz > dst_cap) {
        return 1; /* oversize: reported_size carries actual size, written = 0 */
    }
    void *p = GlobalLock(h);
    if (!p) {
        *size_out = 0;
        return 0;
    }
    memcpy(dst, p, (size_t)sz);
    GlobalUnlock(h);
    *written_out = (size_t)sz;
    return 1;
}

static int set_global_format(UINT fmt, const uint8_t *data, size_t len) {
    size_t alloc_len = (len > 0) ? len : 1u;
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, alloc_len);
    if (!h) {
        return 0;
    }
    void *p = GlobalLock(h);
    if (!p) {
        GlobalFree(h);
        return 0;
    }
    if (len > 0) {
        memcpy(p, data, len);
    } else {
        ((uint8_t *)p)[0] = 0;
    }
    GlobalUnlock(h);
    if (!SetClipboardData(fmt, h)) {
        GlobalFree(h);
        return 0;
    }
    return 1;
}

static void exec_read_on_wnd_thread(clip_ctx *c) {
    c->op_rc = PLANCK_WIN_OK;
    c->op_has_item = 0;
    c->op_out_len = 0;
    c->op_reported_size = 0;
    c->op_fmt = 0;
    if (!open_clip_retry(c->hwnd)) {
        c->op_rc = PLANCK_WIN_ERR_BUSY;
        (void)snprintf(c->op_err, sizeof(c->op_err), "clipboard busy");
        return;
    }
    if ((g_clip_api.fmt_exclude && IsClipboardFormatAvailable(g_clip_api.fmt_exclude)) ||
        (g_clip_api.fmt_viewer_skip && IsClipboardFormatAvailable(g_clip_api.fmt_viewer_skip))) {
        CloseClipboard();
        return;
    }
    if (g_clip_api.fmt_no_history && IsClipboardFormatAvailable(g_clip_api.fmt_no_history)) {
        HGLOBAL nh = GetClipboardData(g_clip_api.fmt_no_history);
        if (nh) {
            uint8_t tmp[64];
            size_t wn = 0;
            uint64_t rsz = 0;
            if (read_global_bytes(nh, 64u, tmp, sizeof(tmp), &wn, &rsz) && wn >= 4u) {
                uint32_t v = 0;
                memcpy(&v, tmp, 4u);
                if (v == 0u) {
                    CloseClipboard();
                    return;
                }
            }
        }
    }
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HGLOBAL h = GetClipboardData(CF_UNICODETEXT);
        if (h) {
            size_t limit = (c->op_max_bytes > (UINT32_MAX / 4u))
                               ? (size_t)UINT32_MAX
                               : (size_t)c->op_max_bytes * 4u;
            if (read_global_bytes(h, limit, c->op_out_buf, c->op_out_cap, &c->op_out_len, &c->op_reported_size)) {
                c->op_fmt = PLANCK_WIN_CLIP_FMT_TEXT;
                c->op_has_item = 1u;
                CloseClipboard();
                return;
            }
        }
    }
    if (g_clip_api.fmt_png && IsClipboardFormatAvailable(g_clip_api.fmt_png)) {
        HGLOBAL h = GetClipboardData(g_clip_api.fmt_png);
        if (h && read_global_bytes(h, (size_t)c->op_max_bytes, c->op_out_buf, c->op_out_cap, &c->op_out_len, &c->op_reported_size)) {
            c->op_fmt = PLANCK_WIN_CLIP_FMT_PNG;
            c->op_has_item = 1u;
            CloseClipboard();
            return;
        }
    }
    UINT dib_fmts[2] = {CF_DIBV5, CF_DIB};
    for (int i = 0; i < 2; i++) {
        if (!IsClipboardFormatAvailable(dib_fmts[i])) {
            continue;
        }
        HGLOBAL h = GetClipboardData(dib_fmts[i]);
        if (h && read_global_bytes(h, W_MAX_DIB, c->op_out_buf, c->op_out_cap, &c->op_out_len, &c->op_reported_size)) {
            c->op_fmt = PLANCK_WIN_CLIP_FMT_DIB;
            c->op_has_item = 1u;
            CloseClipboard();
            return;
        }
    }
    CloseClipboard();
}

static void exec_write_on_wnd_thread(clip_ctx *c) {
    c->op_rc = PLANCK_WIN_OK;
    if (!open_clip_retry(c->hwnd)) {
        c->op_rc = PLANCK_WIN_ERR_BUSY;
        (void)snprintf(c->op_err, sizeof(c->op_err), "another app holds the clipboard");
        return;
    }
    (void)EmptyClipboard();
    if (c->op_kind == W_CLIP_OP_WRITE_TEXT) {
        if (!set_global_format(CF_UNICODETEXT, c->op_in1, c->op_in1_len)) {
            c->op_rc = PLANCK_WIN_ERR_WIN32;
            (void)snprintf(c->op_err, sizeof(c->op_err), "SetClipboardData(CF_UNICODETEXT) failed");
        }
    } else if (c->op_kind == W_CLIP_OP_WRITE_IMAGE) {
        if (g_clip_api.fmt_png && c->op_in1 && c->op_in1_len > 0) {
            if (!set_global_format(g_clip_api.fmt_png, c->op_in1, c->op_in1_len)) {
                c->op_rc = PLANCK_WIN_ERR_WIN32;
                (void)snprintf(c->op_err, sizeof(c->op_err), "SetClipboardData(PNG) failed");
            }
        }
        if (c->op_in2 && c->op_in2_len > 0) {
            if (!set_global_format(CF_DIB, c->op_in2, c->op_in2_len)) {
                c->op_rc = PLANCK_WIN_ERR_WIN32;
                (void)snprintf(c->op_err, sizeof(c->op_err), "SetClipboardData(CF_DIB) failed");
            }
        }
    }
    CloseClipboard();
    c->op_seq_after = (uint32_t)GetClipboardSequenceNumber();
}

static LRESULT CALLBACK clip_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    clip_ctx *c = (clip_ctx *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (c) {
        if (msg == W_WM_CLIP_UPDATE) {
            DWORD seq = GetClipboardSequenceNumber();
            InterlockedExchange(&c->last_change_seq, (LONG)seq);
            InterlockedExchange(&c->changed_flag, 1);
            SetEvent(c->change_ev);
            return 0;
        }
        if (msg == W_WM_APP_OP) {
            if (c->op_kind == W_CLIP_OP_READ) {
                exec_read_on_wnd_thread(c);
            } else if (c->op_kind == W_CLIP_OP_WRITE_TEXT || c->op_kind == W_CLIP_OP_WRITE_IMAGE) {
                exec_write_on_wnd_thread(c);
            }
            SetEvent(c->op_done_ev);
            return 0;
        }
        if (msg == WM_CLOSE) {
            if (g_clip_api.rem_listener) {
                (void)g_clip_api.rem_listener(hwnd);
            }
            DestroyWindow(hwnd);
            return 0;
        }
        if (msg == WM_DESTROY) {
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL CALLBACK clip_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    HMODULE u32 = LoadLibraryW(L"user32.dll");
    if (u32) {
        g_clip_api.add_listener = (pfn_add_clip_listener)(void *)GetProcAddress(u32, "AddClipboardFormatListener");
        g_clip_api.rem_listener = (pfn_rem_clip_listener)(void *)GetProcAddress(u32, "RemoveClipboardFormatListener");
    }
    g_clip_api.fmt_exclude = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    g_clip_api.fmt_no_history = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    g_clip_api.fmt_viewer_skip = RegisterClipboardFormatW(L"Clipboard Viewer Ignore");
    g_clip_api.fmt_png = RegisterClipboardFormatW(L"PNG");
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = clip_wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"PlanckBloodClipboard";
    g_clip_api.cls_atom = RegisterClassExW(&wc);
    return TRUE;
}

static DWORD WINAPI clip_thread_fn(LPVOID param) {
    clip_ctx *c = (clip_ctx *)param;
    HWND hwnd = CreateWindowExW(
        0, L"PlanckBloodClipboard", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, GetModuleHandleW(NULL), NULL);
    if (!hwnd) {
        c->open_err = GetLastError();
        SetEvent(c->ready_ev);
        clip_release(c);
        return 0;
    }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)c);
    c->hwnd = hwnd;
    if (!g_clip_api.add_listener || !g_clip_api.add_listener(hwnd)) {
        c->open_err = GetLastError();
        DestroyWindow(hwnd);
        c->hwnd = NULL;
        SetEvent(c->ready_ev);
        clip_release(c);
        return 0;
    }
    c->ready_ok = 1;
    SetEvent(c->ready_ev);
    if (InterlockedCompareExchange(&c->closed, 0, 0)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        DispatchMessageW(&m);
    }
    InterlockedExchange(&c->closed, 1);

    SetEvent(c->op_done_ev);
    SetEvent(c->change_ev);
    clip_release(c);
    return 0;
}

void *planck_winio_clip_open(
    int32_t *err_code_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    (void)InitOnceExecuteOnce(&g_clip_once, clip_init_cb, NULL, NULL);
    if (g_clip_api.cls_atom == 0 || !g_clip_api.add_listener) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        if (err_ptr && err_len > 0) {
            (void)snprintf((char *)err_ptr, err_len, "clipboard window class or listener API unavailable");
        }
        return NULL;
    }
    clip_ctx *c = (clip_ctx *)calloc(1, sizeof(*c));
    if (!c) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }
    InitializeCriticalSection(&c->op_cs);
    c->ready_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    c->change_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    c->op_done_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!c->ready_ev || !c->change_ev || !c->op_done_ev) {
        DWORD e = GetLastError();
        if (c->ready_ev) {
            CloseHandle(c->ready_ev);
        }
        if (c->change_ev) {
            CloseHandle(c->change_ev);
        }
        if (c->op_done_ev) {
            CloseHandle(c->op_done_ev);
        }
        DeleteCriticalSection(&c->op_cs);
        free(c);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        if (win32_err_out) {
            *win32_err_out = e;
        }
        return NULL;
    }
    c->refs = 2;
    c->thread = CreateThread(NULL, 0, clip_thread_fn, c, 0, NULL);
    if (!c->thread) {
        DWORD e = GetLastError();
        CloseHandle(c->ready_ev);
        CloseHandle(c->change_ev);
        CloseHandle(c->op_done_ev);
        DeleteCriticalSection(&c->op_cs);
        free(c);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        if (win32_err_out) {
            *win32_err_out = e;
        }
        return NULL;
    }
    if (WaitForSingleObject(c->ready_ev, 3000) != WAIT_OBJECT_0) {
        InterlockedExchange(&c->closed, 1);
        if (WaitForSingleObject(c->ready_ev, 0) == WAIT_OBJECT_0 && c->ready_ok)
            PostMessageW(c->hwnd, WM_CLOSE, 0, 0);
        clip_release(c);
        if (err_code_out) *err_code_out = PLANCK_WIN_ERR_TIMEOUT;
        return NULL;
    }
    if (!c->ready_ok) {
        DWORD e = c->open_err;
        clip_release(c);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        if (win32_err_out) {
            *win32_err_out = e;
        }
        return NULL;
    }
    return c;
}

int32_t planck_winio_clip_sequence(void *ctx, uint32_t *seq_out) {
    if (!ctx) {
        return PLANCK_WIN_ERR_INVALID;
    }
    if (seq_out) {
        *seq_out = (uint32_t)GetClipboardSequenceNumber();
    }
    return PLANCK_WIN_OK;
}

static int32_t clip_dispatch_op(clip_ctx *c, uint8_t *err_ptr, size_t err_len) {
    if (InterlockedCompareExchange(&c->closed, 0, 0) != 0) {
        return PLANCK_WIN_ERR_CLOSED;
    }
    ResetEvent(c->op_done_ev);
    if (!PostMessageW(c->hwnd, W_WM_APP_OP, 0, 0)) {
        return PLANCK_WIN_ERR_CLOSED;
    }
    if (WaitForSingleObject(c->op_done_ev, 3000) != WAIT_OBJECT_0) {
        InterlockedExchange(&c->closed, 1);
        PostMessageW(c->hwnd, WM_CLOSE, 0, 0);
        return PLANCK_WIN_ERR_TIMEOUT;
    }
    if (InterlockedCompareExchange(&c->closed, 0, 0)) return PLANCK_WIN_ERR_CLOSED;
    if (c->op_rc != PLANCK_WIN_OK && err_ptr && err_len > 0) {
        size_t n = strlen(c->op_err);
        if (n >= err_len) {
            n = err_len - 1;
        }
        memcpy(err_ptr, c->op_err, n);
        err_ptr[n] = 0;
    }
    return c->op_rc;
}

int32_t planck_winio_clip_read(
    void *ctx, uint32_t max_bytes, uint8_t *out_ptr, size_t out_cap,
    size_t *out_len, uint64_t *reported_size_out, uint32_t *fmt_out,
    uint32_t *has_item_out, uint8_t *err_ptr, size_t err_len) {
    if (!ctx || !out_ptr) {
        return PLANCK_WIN_ERR_INVALID;
    }
    clip_ctx *c = (clip_ctx *)ctx;
    int32_t start = clip_begin(c, out_cap);
    if (start != PLANCK_WIN_OK) return start;
    c->op_kind = W_CLIP_OP_READ;
    c->op_max_bytes = max_bytes;
    c->op_out_buf = c->storage;
    c->op_out_cap = out_cap;
    c->op_err[0] = '\0';
    int32_t rc = clip_dispatch_op(c, err_ptr, err_len);
    if (rc != PLANCK_WIN_OK) {
        LeaveCriticalSection(&c->op_cs);
        return rc;
    }
    if (c->op_out_len) memcpy(out_ptr, c->storage, c->op_out_len);
    if (out_len) {
        *out_len = c->op_out_len;
    }
    if (reported_size_out) {
        *reported_size_out = c->op_reported_size;
    }
    if (fmt_out) {
        *fmt_out = c->op_fmt;
    }
    if (has_item_out) {
        *has_item_out = c->op_has_item;
    }
    LeaveCriticalSection(&c->op_cs);
    return rc;
}

int32_t planck_winio_clip_write_text(
    void *ctx, const uint8_t *utf16_ptr, size_t utf16_len,
    uint32_t *seq_after_out, uint8_t *err_ptr, size_t err_len) {
    if (!ctx || !utf16_ptr || utf16_len == 0) {
        return PLANCK_WIN_ERR_INVALID;
    }
    clip_ctx *c = (clip_ctx *)ctx;
    int32_t start = clip_begin(c, utf16_len);
    if (start != PLANCK_WIN_OK) return start;
    c->op_kind = W_CLIP_OP_WRITE_TEXT;
    c->op_in1 = memcpy(c->storage, utf16_ptr, utf16_len);
    c->op_in1_len = utf16_len;
    c->op_in2 = NULL;
    c->op_in2_len = 0;
    c->op_err[0] = '\0';
    int32_t rc = clip_dispatch_op(c, err_ptr, err_len);
    if (rc == PLANCK_WIN_OK && seq_after_out) {
        *seq_after_out = c->op_seq_after;
    }
    LeaveCriticalSection(&c->op_cs);
    return rc;
}

int32_t planck_winio_clip_write_image(
    void *ctx, const uint8_t *png_ptr, size_t png_len,
    const uint8_t *dib_ptr, size_t dib_len,
    uint32_t *seq_after_out, uint8_t *err_ptr, size_t err_len) {
    if (!ctx || !png_ptr || png_len == 0) {
        return PLANCK_WIN_ERR_INVALID;
    }
    clip_ctx *c = (clip_ctx *)ctx;
    if (dib_len > SIZE_MAX - png_len || (dib_len && !dib_ptr)) return PLANCK_WIN_ERR_INVALID;
    int32_t start = clip_begin(c, png_len + dib_len);
    if (start != PLANCK_WIN_OK) return start;
    c->op_kind = W_CLIP_OP_WRITE_IMAGE;
    c->op_in1 = memcpy(c->storage, png_ptr, png_len);
    c->op_in1_len = png_len;
    c->op_in2 = dib_len ? memcpy(c->storage + png_len, dib_ptr, dib_len) : NULL;
    c->op_in2_len = dib_len;
    c->op_err[0] = '\0';
    int32_t rc = clip_dispatch_op(c, err_ptr, err_len);
    if (rc == PLANCK_WIN_OK && seq_after_out) {
        *seq_after_out = c->op_seq_after;
    }
    LeaveCriticalSection(&c->op_cs);
    return rc;
}

int32_t planck_winio_clip_poll_changed(
    void *ctx, uint32_t timeout_ms, uint32_t *changed_out, uint32_t *seq_out) {
    if (changed_out) {
        *changed_out = 0;
    }
    if (seq_out) {
        *seq_out = 0;
    }
    if (!ctx) {
        return PLANCK_WIN_ERR_INVALID;
    }
    clip_ctx *c = (clip_ctx *)ctx;
    if (InterlockedCompareExchange(&c->closed, 0, 0) != 0) {
        return PLANCK_WIN_ERR_CLOSED;
    }
    LONG had = InterlockedExchange(&c->changed_flag, 0);
    if (had == 0 && timeout_ms > 0) {
        if (WaitForSingleObject(c->change_ev, timeout_ms) == WAIT_OBJECT_0) {
            if (InterlockedCompareExchange(&c->closed, 0, 0) != 0) {
                return PLANCK_WIN_ERR_CLOSED;
            }
            (void)InterlockedExchange(&c->changed_flag, 0);
            had = 1;
        }
    }
    if (seq_out) {
        *seq_out = (uint32_t)GetClipboardSequenceNumber();
    }
    if (changed_out) {
        *changed_out = had ? 1u : 0u;
    }
    return PLANCK_WIN_OK;
}

void planck_winio_clip_close(void *ctx) {
    if (!ctx) {
        return;
    }
    clip_ctx *c = (clip_ctx *)ctx;
    if (!InterlockedExchange(&c->closed, 1)) {
        SetEvent(c->change_ev);
        PostMessageW(c->hwnd, WM_CLOSE, 0, 0);
    }
    clip_release(c);
}

#else /* !_WIN32 */
typedef int planck_winio_clipboard_non_windows_tu;
#endif /* _WIN32 */
