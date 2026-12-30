// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Immersive mode on Windows, included in pointer_win.c. A WH_KEYBOARD_LL hook
// on a thread of its own, which pumps the messages the hook is called through.
// Windows drops the hook with the thread, so a crash frees the keyboard.
#pragma once
#define SYS_WAKES
#include "syskeys.h"

#define INJECT_MARKER 0x504C4E4Bu // planck.input.INJECT_MARKER

static struct {
    HWND window;
    volatile HKL layout; // the GUI thread's, as its shortcuts go by it
    HANDLE thread, ready;
    DWORD id;
    BOOL installed;
} hook;

// Any message does.
static void sys_wake(void) { PostMessageW(hook.window, WM_NULL, 0, 0); }

static uint8_t hook_usage(DWORD vk, DWORD scan, bool extended) {
    // Injected text, no key.
    if (vk > 255 || vk == VK_PACKET) return 0;
    // Windows makes this Shift up around a keypad key typed with Num Lock on.
    if (scan == 0x2a && extended) return 0;
    unsigned e0 = extended ? 0x100u : 0u;
    // The hook flags the right Shift as extended, which no scan code table has,
    // and Pause shares its scan code with Num Lock.
    bool named = vk == VK_PAUSE || vk == VK_LWIN || vk == VK_RWIN || (vk >= VK_LSHIFT && vk <= VK_RMENU);
    uint8_t usage = named || !scan || scan > 255 ? 0 : sys.usage[scan | e0];
    return usage ? usage : sys.usage[512 + (vk | e0)];
}

// As the toolkit reads a shortcut's key.
static uint8_t layout_usage(UINT vk, HKL layout) {
    bool plain = (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9');
    return usage_of_char(plain ? vk : MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, layout) & 0xffff);
}

// The usage of what the queued key types, or 0.
int32_t planck_gui_key_layout(uint64_t host, uint32_t code) {
    (void)host;
    return layout_usage((code >> 16) & 0xff, GetKeyboardLayout(0));
}

// Whether the key is kept from the system. Planck's own injected keys and every
// key while another window is in front pass untouched.
static bool hook_takes(const KBDLLHOOKSTRUCT *k) {
    if ((k->flags & LLKHF_INJECTED) && k->dwExtraInfo == INJECT_MARKER) return false;
    if (GetForegroundWindow() != hook.window) return false;
    unsigned chord = (GetAsyncKeyState(VK_CONTROL) & 0x8000 ? SYS_CTRL : 0) |
        (GetAsyncKeyState(VK_MENU) & 0x8000 ? SYS_ALT : 0) | (GetAsyncKeyState(VK_SHIFT) & 0x8000 ? SYS_SHIFT : 0);
    bool alt_gr = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) && (GetAsyncKeyState(VK_RMENU) & 0x8000);
    return sys_edge(hook_usage(k->vkCode, k->scanCode, (k->flags & LLKHF_EXTENDED) != 0),
                    layout_usage(k->vkCode, hook.layout), !(k->flags & LLKHF_UP), chord, alt_gr);
}

static LRESULT CALLBACK hook_proc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && hook_takes((const KBDLLHOOKSTRUCT *)lp)) return 1;
    return CallNextHookEx(NULL, code, wp, lp);
}

static DWORD WINAPI hook_main(LPVOID unused) {
    (void)unused;
    MSG msg;
    // PostThreadMessageW needs a queue, which this makes.
    PeekMessageW(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);
    HHOOK h = SetWindowsHookExW(WH_KEYBOARD_LL, hook_proc, GetModuleHandleW(NULL), 0);
    hook.installed = h != NULL;
    SetEvent(hook.ready);
    if (!h) return 1;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {}
    UnhookWindowsHookEx(h);
    return 0;
}

static void hook_stop(void) {
    if (!hook.thread) return;
    // From here the hook lets every key through, even before it is gone.
    sys_end();
    PostThreadMessageW(hook.id, WM_QUIT, 0, 0);
    WaitForSingleObject(hook.thread, INFINITE);
    CloseHandle(hook.thread);
    CloseHandle(hook.ready);
    hook.thread = hook.ready = NULL;
}

static BOOL hook_start(HWND window) {
    bool held[256] = {false};
    for (int vk = 1; vk < 255; vk++) {
        if (!(GetAsyncKeyState(vk) & 0x8000) || vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU) continue;
        UINT scan = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC_EX);
        held[hook_usage((DWORD)vk, scan & 0xff, (scan & 0xff00) == 0xe000)] = true;
    }
    hook.window = window;
    hook.installed = FALSE;
    hook.ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!hook.ready) return FALSE;
    sys_begin(held);
    hook.thread = CreateThread(NULL, 0, hook_main, NULL, 0, &hook.id);
    if (hook.thread) WaitForSingleObject(hook.ready, INFINITE);
    if (hook.installed) return TRUE;
    sys_end();
    if (hook.thread) {
        WaitForSingleObject(hook.thread, INFINITE);
        CloseHandle(hook.thread);
    }
    CloseHandle(hook.ready);
    hook.thread = hook.ready = NULL;
    return FALSE;
}

int32_t planck_gui_system_keys(uint64_t host, int32_t on) {
    HWND window = on ? (HWND)ui_win_hwnd_for_host(host) : NULL;
    if (hook.thread && (!window || window != hook.window)) hook_stop();
    if (!on) return SYS_OFF;
    if (!window) return SYS_FAILED;
    hook.layout = GetKeyboardLayout(0);
    if (hook.thread) return sys_alive() ? SYS_AGAIN : SYS_ON;
    return hook_start(window) ? SYS_ON : SYS_FAILED;
}
