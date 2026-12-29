/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows C11 runtime-loaded shim for SendInput, SendSAS, WH_KEYBOARD_LL hook, */
/* and Win32 pointer confinement/cursor helpers. */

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

typedef UINT (WINAPI *pfn_send_input)(UINT, LPINPUT, int);
typedef BOOL (WINAPI *pfn_spi_w)(UINT, UINT, PVOID, UINT);
typedef VOID (WINAPI *pfn_send_sas)(BOOL);
typedef BOOL (WINAPI *pfn_is_well_known_sid)(PSID, WELL_KNOWN_SID_TYPE);
typedef BOOL (WINAPI *pfn_get_token_info)(HANDLE, TOKEN_INFORMATION_CLASS, LPVOID, DWORD, PDWORD);
typedef HHOOK (WINAPI *pfn_set_hook_w)(int, HOOKPROC, HINSTANCE, DWORD);
typedef BOOL (WINAPI *pfn_unhook)(HHOOK);
typedef LRESULT (WINAPI *pfn_call_next_hook)(HHOOK, int, WPARAM, LPARAM);
typedef HWND (WINAPI *pfn_get_fg_wnd)(void);
typedef SHORT (WINAPI *pfn_get_async_key)(int);
typedef BOOL (WINAPI *pfn_clip_cursor)(const RECT *);
typedef BOOL (WINAPI *pfn_set_cursor_pos)(int, int);
typedef int (WINAPI *pfn_show_cursor)(BOOL);

typedef struct win_in_api {
    pfn_send_input send_input;
    pfn_spi_w spi_w;
    pfn_send_sas send_sas;
    pfn_is_well_known_sid is_well_known_sid;
    pfn_get_token_info get_token_info;
    pfn_set_hook_w set_hook_w;
    pfn_unhook unhook;
    pfn_call_next_hook call_next_hook;
    pfn_get_fg_wnd get_fg_wnd;
    pfn_get_async_key get_async_key;
    pfn_get_async_key get_key;
    pfn_clip_cursor clip_cursor;
    pfn_set_cursor_pos set_cursor_pos;
    pfn_show_cursor show_cursor;
    int is_local_system;
} win_in_api;

static win_in_api g_in_api;
static INIT_ONCE g_in_once = INIT_ONCE_STATIC_INIT;

static void in_write_err(uint8_t *buf, size_t cap, const char *op, DWORD err) {
    if (!buf || cap == 0) {
        return;
    }
    if (err != 0) {
        (void)snprintf((char *)buf, cap, "%s failed (win32=%lu)", op, (unsigned long)err);
    } else {
        (void)snprintf((char *)buf, cap, "%s", op);
    }
}

static int detect_local_system(pfn_get_token_info get_ti, pfn_is_well_known_sid is_wk) {
    if (!get_ti || !is_wk) {
        return 0;
    }
    HANDLE tok = (HANDLE)(intptr_t)-4; /* GetCurrentProcessToken() pseudo-handle */
    DWORD need = 0;
    (void)get_ti(tok, TokenUser, NULL, 0, &need);
    if (need == 0 || need > 65536u) {
        return 0;
    }
    TOKEN_USER *tu = (TOKEN_USER *)malloc(need);
    if (!tu) {
        return 0;
    }
    int res = 0;
    if (get_ti(tok, TokenUser, tu, need, &need) && tu->User.Sid) {
        res = is_wk(tu->User.Sid, WinLocalSystemSid) ? 1 : 0;
    }
    free(tu);
    return res;
}

static BOOL CALLBACK in_init_once_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    HMODULE u32 = LoadLibraryW(L"user32.dll");
    HMODULE adv = LoadLibraryW(L"advapi32.dll");
    HMODULE sas = LoadLibraryW(L"sas.dll");
    if (u32) {
        g_in_api.send_input = (pfn_send_input)(void *)GetProcAddress(u32, "SendInput");
        g_in_api.spi_w = (pfn_spi_w)(void *)GetProcAddress(u32, "SystemParametersInfoW");
        g_in_api.set_hook_w = (pfn_set_hook_w)(void *)GetProcAddress(u32, "SetWindowsHookExW");
        g_in_api.unhook = (pfn_unhook)(void *)GetProcAddress(u32, "UnhookWindowsHookEx");
        g_in_api.call_next_hook = (pfn_call_next_hook)(void *)GetProcAddress(u32, "CallNextHookEx");
        g_in_api.get_fg_wnd = (pfn_get_fg_wnd)(void *)GetProcAddress(u32, "GetForegroundWindow");
        g_in_api.get_key = (pfn_get_async_key)(void *)GetProcAddress(u32, "GetKeyState");
        g_in_api.get_async_key = (pfn_get_async_key)(void *)GetProcAddress(u32, "GetAsyncKeyState");
        g_in_api.clip_cursor = (pfn_clip_cursor)(void *)GetProcAddress(u32, "ClipCursor");
        g_in_api.set_cursor_pos = (pfn_set_cursor_pos)(void *)GetProcAddress(u32, "SetCursorPos");
        g_in_api.show_cursor = (pfn_show_cursor)(void *)GetProcAddress(u32, "ShowCursor");
    }
    if (adv) {
        g_in_api.is_well_known_sid = (pfn_is_well_known_sid)(void *)GetProcAddress(adv, "IsWellKnownSid");
        g_in_api.get_token_info = (pfn_get_token_info)(void *)GetProcAddress(adv, "GetTokenInformation");
    }
    if (sas) {
        g_in_api.send_sas = (pfn_send_sas)(void *)GetProcAddress(sas, "SendSAS");
    }
    g_in_api.is_local_system = detect_local_system(g_in_api.get_token_info, g_in_api.is_well_known_sid);
    return TRUE;
}

static void ensure_in_api(void) {
    (void)InitOnceExecuteOnce(&g_in_once, in_init_once_cb, NULL, NULL);
}

int32_t planck_winio_window_key_down(uint16_t vk) {
    ensure_in_api();
    return g_in_api.get_key && g_in_api.get_key((int)vk) < 0;
}

int32_t planck_winio_input_get_repeat_params(
    uint32_t *delay_val_out, uint32_t *speed_val_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_in_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_in_api.spi_w) {
        in_write_err(err_ptr, err_len, "SystemParametersInfoW unavailable", 0);
        return PLANCK_WIN_ERR_BACKEND;
    }
    DWORD delay_v = 1u;
    DWORD speed_v = 31u;
    (void)g_in_api.spi_w(0x0016u /* SPI_GETKEYBOARDDELAY */, 0, &delay_v, 0);
    (void)g_in_api.spi_w(0x000Au /* SPI_GETKEYBOARDSPEED */, 0, &speed_v, 0);
    if (delay_val_out) {
        *delay_val_out = (uint32_t)delay_v;
    }
    if (speed_val_out) {
        *speed_val_out = (uint32_t)speed_v;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_winio_input_send_key(
    uint16_t vk, uint16_t scan, uint32_t flags, uint64_t extra_info,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_in_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_in_api.send_input) {
        in_write_err(err_ptr, err_len, "SendInput unavailable", 0);
        return PLANCK_WIN_ERR_BACKEND;
    }
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = scan;
    in.ki.dwFlags = flags;
    in.ki.dwExtraInfo = (ULONG_PTR)extra_info;
    UINT sent = g_in_api.send_input(1, &in, (int)sizeof(in));
    if (sent != 1u) {
        DWORD e = GetLastError();
        if (win32_err_out) {
            *win32_err_out = e;
        }
        in_write_err(err_ptr, err_len, "SendInput(key)", e);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_winio_input_send_mouse(
    int32_t dx, int32_t dy, uint32_t mouse_data, uint32_t flags, uint64_t extra_info,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_in_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_in_api.send_input) {
        in_write_err(err_ptr, err_len, "SendInput unavailable", 0);
        return PLANCK_WIN_ERR_BACKEND;
    }
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.mouseData = mouse_data;
    in.mi.dwFlags = flags;
    in.mi.dwExtraInfo = (ULONG_PTR)extra_info;
    UINT sent = g_in_api.send_input(1, &in, (int)sizeof(in));
    if (sent != 1u) {
        DWORD e = GetLastError();
        if (win32_err_out) {
            *win32_err_out = e;
        }
        in_write_err(err_ptr, err_len, "SendInput(mouse)", e);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_winio_input_send_sas(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_in_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_in_api.send_sas) {
        in_write_err(err_ptr, err_len, "sas.dll!SendSAS unavailable", 0);
        return PLANCK_WIN_ERR_BACKEND;
    }
    g_in_api.send_sas(g_in_api.is_local_system ? FALSE : TRUE);
    return PLANCK_WIN_OK;
}

/* --- WH_KEYBOARD_LL thread hook --- */
enum {
    WIN_HOOK_RING_CAP = 128,
};

typedef struct win_hook_ctx {
    CRITICAL_SECTION cs;
    HANDLE ready_ev;
    HANDLE data_ev;
    HANDLE thread;
    DWORD tid;
    HWND target_hwnd;
    int ready_ok;
    DWORD open_err;
    planck_winio_llhook_event_t ring[WIN_HOOK_RING_CAP];
    size_t head;
    size_t count;
} win_hook_ctx;

static PVOID g_active_hook = NULL;

static uint32_t read_async_chord(uint32_t *alt_gr_out) {
    uint32_t m = 0;
    if (alt_gr_out) {
        *alt_gr_out = 0;
    }
    if (!g_in_api.get_async_key) {
        return 0;
    }
    if ((g_in_api.get_async_key(0x11) & 0x8000) != 0) {
        m |= 1u; /* Ctrl */
    }
    if ((g_in_api.get_async_key(0x12) & 0x8000) != 0) {
        m |= 2u; /* Alt */
    }
    if ((g_in_api.get_async_key(0x10) & 0x8000) != 0) {
        m |= 4u; /* Shift */
    }
    if ((m & 3u) == 3u && alt_gr_out) {
        SHORT lc = g_in_api.get_async_key(0xA2);
        SHORT ra = g_in_api.get_async_key(0xA5);
        if ((lc & ra & 0x8000) != 0) {
            *alt_gr_out = 1u;
        }
    }
    return m;
}

static LRESULT CALLBACK ll_kbd_proc(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && lparam != 0) {
        win_hook_ctx *h = (win_hook_ctx *)(uintptr_t)InterlockedCompareExchangePointer((PVOID *)&g_active_hook, NULL, NULL);
        if (h && g_in_api.get_fg_wnd && g_in_api.get_fg_wnd() == h->target_hwnd) {
            const KBDLLHOOKSTRUCT *kb = (const KBDLLHOOKSTRUCT *)(uintptr_t)lparam;
            uint32_t alt_gr = 0;
            uint32_t chord = read_async_chord(&alt_gr);
            EnterCriticalSection(&h->cs);
            if (h->count < WIN_HOOK_RING_CAP) {
                size_t idx = (h->head + h->count) % WIN_HOOK_RING_CAP;
                h->ring[idx].vk = kb->vkCode;
                h->ring[idx].scan = kb->scanCode;
                h->ring[idx].flags = kb->flags;
                h->ring[idx].chord = chord;
                h->ring[idx].extra_info = (uint64_t)kb->dwExtraInfo;
                h->ring[idx].alt_gr = alt_gr;
                h->ring[idx].pad0 = 0;
                h->count++;
                SetEvent(h->data_ev);
            }
            LeaveCriticalSection(&h->cs);
        }
    }
    return g_in_api.call_next_hook ? g_in_api.call_next_hook(NULL, code, wparam, lparam) : 0;
}

static DWORD WINAPI hook_thread_fn(LPVOID param) {
    win_hook_ctx *h = (win_hook_ctx *)param;
    h->tid = GetCurrentThreadId();
    MSG msg;
    PeekMessageW(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);
    HHOOK hk = g_in_api.set_hook_w(WH_KEYBOARD_LL, ll_kbd_proc, NULL, 0);
    if (!hk) {
        h->open_err = GetLastError();
        h->ready_ok = 0;
        SetEvent(h->ready_ev);
        return 0;
    }
    h->ready_ok = 1;
    SetEvent(h->ready_ev);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    (void)g_in_api.unhook(hk);
    return 0;
}

void *planck_winio_input_hook_open(
    uint64_t target_hwnd, int32_t *err_code_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len) {
    ensure_in_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_in_api.set_hook_w || !g_in_api.unhook || !g_in_api.call_next_hook) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        in_write_err(err_ptr, err_len, "SetWindowsHookExW unavailable", 0);
        return NULL;
    }
    win_hook_ctx *h = (win_hook_ctx *)calloc(1, sizeof(*h));
    if (!h) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }
    InitializeCriticalSection(&h->cs);
    h->target_hwnd = (HWND)(uintptr_t)target_hwnd;
    h->ready_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    h->data_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!h->ready_ev || !h->data_ev) {
        DWORD e = GetLastError();
        if (h->ready_ev) {
            CloseHandle(h->ready_ev);
        }
        if (h->data_ev) {
            CloseHandle(h->data_ev);
        }
        DeleteCriticalSection(&h->cs);
        free(h);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        if (win32_err_out) {
            *win32_err_out = e;
        }
        return NULL;
    }
    if (InterlockedCompareExchangePointer((PVOID *)&g_active_hook, h, NULL) != NULL) {
        CloseHandle(h->ready_ev);
        CloseHandle(h->data_ev);
        DeleteCriticalSection(&h->cs);
        free(h);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BUSY;
        }
        in_write_err(err_ptr, err_len, "keyboard hook already active", 0);
        return NULL;
    }
    h->thread = CreateThread(NULL, 0, hook_thread_fn, h, 0, NULL);
    if (!h->thread) {
        DWORD e = GetLastError();
        (void)InterlockedCompareExchangePointer((PVOID *)&g_active_hook, NULL, h);
        CloseHandle(h->ready_ev);
        CloseHandle(h->data_ev);
        DeleteCriticalSection(&h->cs);
        free(h);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        if (win32_err_out) {
            *win32_err_out = e;
        }
        return NULL;
    }
    (void)WaitForSingleObject(h->ready_ev, INFINITE);
    if (!h->ready_ok) {
        DWORD e = h->open_err;
        (void)WaitForSingleObject(h->thread, INFINITE);
        CloseHandle(h->thread);
        (void)InterlockedCompareExchangePointer((PVOID *)&g_active_hook, NULL, h);
        CloseHandle(h->ready_ev);
        CloseHandle(h->data_ev);
        DeleteCriticalSection(&h->cs);
        free(h);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        if (win32_err_out) {
            *win32_err_out = e;
        }
        in_write_err(err_ptr, err_len, "SetWindowsHookExW", e);
        return NULL;
    }
    return h;
}

int32_t planck_winio_input_hook_poll(
    void *ctx, planck_winio_llhook_event_t *events_out, size_t events_cap,
    size_t *count_out, uint32_t timeout_ms) {
    if (count_out) {
        *count_out = 0;
    }
    if (!ctx || !events_out || events_cap == 0) {
        return PLANCK_WIN_ERR_INVALID;
    }
    win_hook_ctx *h = (win_hook_ctx *)ctx;
    EnterCriticalSection(&h->cs);
    size_t cur = h->count;
    LeaveCriticalSection(&h->cs);
    if (cur == 0 && timeout_ms > 0) {
        (void)WaitForSingleObject(h->data_ev, timeout_ms);
    }
    EnterCriticalSection(&h->cs);
    size_t n = 0;
    while (h->count > 0 && n < events_cap) {
        events_out[n++] = h->ring[h->head];
        h->head = (h->head + 1u) % WIN_HOOK_RING_CAP;
        h->count--;
    }
    LeaveCriticalSection(&h->cs);
    if (count_out) {
        *count_out = n;
    }
    return PLANCK_WIN_OK;
}

void planck_winio_input_hook_close(void *ctx) {
    if (!ctx) {
        return;
    }
    win_hook_ctx *h = (win_hook_ctx *)ctx;
    (void)InterlockedCompareExchangePointer((PVOID *)&g_active_hook, NULL, h);
    if (h->tid != 0) {
        (void)PostThreadMessageW(h->tid, WM_QUIT, 0, 0);
    }
    if (h->thread) {
        (void)WaitForSingleObject(h->thread, INFINITE);
        CloseHandle(h->thread);
    }
    if (h->ready_ev) {
        CloseHandle(h->ready_ev);
    }
    if (h->data_ev) {
        CloseHandle(h->data_ev);
    }
    DeleteCriticalSection(&h->cs);
    free(h);
}

int32_t planck_winio_input_clip_cursor(
    uint32_t has_rect, int32_t left, int32_t top, int32_t right, int32_t bottom,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_in_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_in_api.clip_cursor) {
        in_write_err(err_ptr, err_len, "ClipCursor unavailable", 0);
        return PLANCK_WIN_ERR_BACKEND;
    }
    RECT r;
    r.left = left;
    r.top = top;
    r.right = right;
    r.bottom = bottom;
    if (!g_in_api.clip_cursor(has_rect ? &r : NULL)) {
        DWORD e = GetLastError();
        if (win32_err_out) {
            *win32_err_out = e;
        }
        in_write_err(err_ptr, err_len, "ClipCursor", e);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_winio_input_set_cursor_pos(
    int32_t x, int32_t y, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    ensure_in_api();
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    if (!g_in_api.set_cursor_pos) {
        in_write_err(err_ptr, err_len, "SetCursorPos unavailable", 0);
        return PLANCK_WIN_ERR_BACKEND;
    }
    if (!g_in_api.set_cursor_pos(x, y)) {
        DWORD e = GetLastError();
        if (win32_err_out) {
            *win32_err_out = e;
        }
        in_write_err(err_ptr, err_len, "SetCursorPos", e);
        return PLANCK_WIN_ERR_WIN32;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_winio_input_show_cursor(uint32_t show, int32_t *display_count_out) {
    ensure_in_api();
    if (!g_in_api.show_cursor) {
        if (display_count_out) {
            *display_count_out = 0;
        }
        return PLANCK_WIN_ERR_BACKEND;
    }
    int cnt = g_in_api.show_cursor(show ? TRUE : FALSE);
    if (display_count_out) {
        *display_count_out = (int32_t)cnt;
    }
    return PLANCK_WIN_OK;
}

#else /* !_WIN32 */
typedef int planck_winio_input_non_windows_tu;
#endif /* _WIN32 */
