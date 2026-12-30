// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the pinned Linux window shell, on the GUI thread only. The scene
// takes any button it doesn't know for the left one, so Back and Forward go
// around it.
#pragma once
#include <xcb/xinput.h>
#include "window_keys.h"

static uint64_t edge_time_ns(void) { return mono_ns(); }

// The window whose buttons are wanted. Another of ours may be clicked meanwhile.
static const LinuxShell *edge_shell;

static void side_button(const LinuxShell *s, uint32_t button, bool down, double x, double y) {
    if (edge_mode && s == edge_shell) button_edge(button, down, clamp_fp16(x), clamp_fp16(y));
}

// 1 << planck.input.Button for each button down on this window's wl_pointer.
static uint32_t wayland_buttons;

// Codes from linux/input-event-codes.h, BTN_LEFT to BTN_EXTRA.
static void wayland_button(const LinuxShell *s, uint32_t code, bool down) {
    if (code < 0x110u || code > 0x114u) return;
    uint32_t button = code - 0x110u + 1u;
    if (down) wayland_buttons |= 1u << button;
    else wayland_buttons &= ~(1u << button);
    if (button > 3u) side_button(s, button, down, s->ptr_x, s->ptr_y);
}

static void x11_side_button(const LinuxShell *s, const xcb_button_press_event_t *e, bool down) {
    if (e->detail != 8 && e->detail != 9) return;
    side_button(s, e->detail - 4u, down, e->event_x / effective_scale(s), e->event_y / effective_scale(s));
}

static int32_t x11_buttons_down(LinuxShell *s) {
    static bool asked, usable;
    static xcb_input_device_id_t pointer;
    if (!asked) {
        asked = true;
        const xcb_query_extension_reply_t *ext = xcb_get_extension_data(s->xcb, &xcb_input_id);
        xcb_input_xi_query_version_reply_t *v = ext && ext->present ? xcb_input_xi_query_version_reply(s->xcb,
            xcb_input_xi_query_version(s->xcb, 2, 1), NULL) : NULL;
        xcb_input_xi_get_client_pointer_reply_t *p = v ? xcb_input_xi_get_client_pointer_reply(s->xcb,
            xcb_input_xi_get_client_pointer(s->xcb, XCB_NONE), NULL) : NULL;
        if (p && p->set) { usable = true; pointer = p->deviceid; }
        free(p);
        free(v);
    }
    if (!usable) return -1;
    xcb_input_xi_query_pointer_reply_t *r = xcb_input_xi_query_pointer_reply(s->xcb,
        xcb_input_xi_query_pointer(s->xcb, s->xwin, pointer), NULL);
    if (!r) return -1;
    static const uint8_t numbers[] = {1, 3, 2, 8, 9};
    uint32_t mask = r->buttons_len ? *xcb_input_xi_query_pointer_buttons(r) : 0;
    int32_t held = 0;
    for (int i = 0; i < 5; i++) {
        if (mask & (1u << numbers[i])) held |= 2 << i;
    }
    free(r);
    return held;
}
