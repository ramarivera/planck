// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the pinned Linux window shell, whose own hotkey functions are stubs. GUI thread.
//
// The X11 half is ported from third_party/mygo/internal/linux/hotkey.go, Copyright (c) 2026 MyGo
// contributors, MIT. hotkey_portal_linux.c carries the license text.
//
// On X11 a shortcut is a passive grab of its key on the root window. Under XWayland a grab only
// gets keys while an X window has the focus, so there, as on Wayland, the desktop's portal binds
// them if it has one.
#pragma once
#include "hotkey_portal_linux.h"

enum { PK_GRABS = 8, PK_MODS = XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_1 | XCB_MOD_MASK_4 };

typedef struct PlanckHotkeys {
    struct { uint32_t id; xcb_keycode_t key; uint16_t mods; } grabs[PK_GRABS];
    unsigned            count;
    xcb_keycode_t       down, released; // for telling a held key's repeats from new presses
    xcb_timestamp_t     released_at;
    bool                asked;
    PlanckHotkeyPortal *portal;
} PlanckHotkeys;

static uint16_t pk_num_lock(const LinuxShell *s) {
    return s->x11_mods_valid && s->x11_mod_num_lock ? s->x11_mod_num_lock : XCB_MOD_MASK_2;
}

// The first key that types sym, unshifted ones first, as XKeysymToKeycode picks it.
static xcb_keycode_t pk_keycode(const LinuxShell *s, uint32_t sym) {
    if (!s->x11_syms) return 0;
    for (unsigned col = 0; col < s->x11_syms_per_kc; col++) {
        for (unsigned kc = s->x11_min_kc; kc <= s->x11_max_kc; kc++) {
            if (s->x11_syms[(kc - s->x11_min_kc) * s->x11_syms_per_kc + col] == sym) return (xcb_keycode_t)kc;
        }
    }
    return 0;
}

static void pk_ungrab(LinuxShell *s, xcb_keycode_t key, uint16_t mods) {
    uint16_t num = pk_num_lock(s);
    const uint16_t locks[] = { 0, XCB_MOD_MASK_LOCK, num, XCB_MOD_MASK_LOCK | num };
    for (unsigned i = 0; i < 4; i++) xcb_ungrab_key(s->xcb, key, s->xroot, mods | locks[i]);
    xcb_flush(s->xcb);
}

// Caps Lock and Num Lock count as modifiers to a grab, so take every mix of them. The server
// answers BadAccess for one that another app holds.
static bool pk_grab(LinuxShell *s, xcb_keycode_t key, uint16_t mods) {
    uint16_t num = pk_num_lock(s);
    const uint16_t locks[] = { 0, XCB_MOD_MASK_LOCK, num, XCB_MOD_MASK_LOCK | num };
    xcb_void_cookie_t sent[4];
    for (unsigned i = 0; i < 4; i++) {
        sent[i] = xcb_grab_key_checked(s->xcb, 0, s->xroot, mods | locks[i], key, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
    }
    bool ok = true;
    for (unsigned i = 0; i < 4; i++) {
        xcb_generic_error_t *e = xcb_request_check(s->xcb, sent[i]);
        if (e) ok = false;
        free(e);
    }
    if (!ok) pk_ungrab(s, key, mods);
    return ok;
}

// The events of our grabs come with the root window, which the shell asks no keys of.
static bool pk_x11_event(LinuxShell *s, const xcb_generic_event_t *ev) {
    PlanckHotkeys *h = s->planck_hotkeys;
    uint8_t type = ev->response_type;
    if (!h || (type != XCB_KEY_PRESS && type != XCB_KEY_RELEASE)) return false;
    const xcb_key_press_event_t *k = (const xcb_key_press_event_t *)ev;
    if (k->event != s->xroot) return false;
    if (type == XCB_KEY_RELEASE) {
        if (k->detail == h->down) h->down = 0;
        h->released = k->detail;
        h->released_at = k->time;
        return !s->focused; // a stream in our window must still see its modifiers go up
    }
    bool repeat = k->detail == h->down || (k->detail == h->released && k->time == h->released_at);
    for (unsigned i = 0; i < h->count; i++) {
        if (h->grabs[i].key != k->detail || h->grabs[i].mods != (k->state & PK_MODS)) continue;
        h->down = k->detail;
        if (!repeat) ui_linux_push(s, (HostEvent){ .kind = UI_EV_HOTKEY, .a = (int32_t)h->grabs[i].id, .t_ns = mono_ns() });
        return true;
    }
    return !s->focused;
}

static bool pk_through_portal(LinuxShell *s, PlanckHotkeys *h) {
    const char *wayland = getenv("WAYLAND_DISPLAY");
    if (!h->asked && (s->kind == UI_SURFACE_WAYLAND || (wayland && *wayland))) {
        h->asked = true;
        char parent[32] = "";
        if (s->kind == UI_SURFACE_XCB) snprintf(parent, sizeof parent, "x11:%x", s->xwin);
        h->portal = planck_hotkey_portal_open(parent);
    }
    return h->portal || s->kind == UI_SURFACE_WAYLAND;
}

// The desktop may decline a portal shortcut after we registered it. That comes as minus its id.
static void pk_poll(LinuxShell *s) {
    PlanckHotkeys *h = s->planck_hotkeys;
    int32_t id;
    while (h && h->portal && (id = planck_hotkey_portal_next(h->portal))) {
        ui_linux_push(s, (HostEvent){ .kind = UI_EV_HOTKEY, .a = id, .t_ns = mono_ns() });
    }
}

// The X server drops the grabs with the connection.
static void pk_close(LinuxShell *s) {
    if (!s->planck_hotkeys) return;
    planck_hotkey_portal_close(s->planck_hotkeys->portal);
    free(s->planck_hotkeys);
    s->planck_hotkeys = NULL;
}

uint64_t blood_ui_unregister_hotkey(uint64_t host, uint64_t id) {
    BORROW_SHELL(s, host);
    PlanckHotkeys *h = s ? s->planck_hotkeys : NULL;
    if (!h || s->dead) return 0u;
    if (h->portal) return planck_hotkey_portal_unbind(h->portal, (uint32_t)id);
    for (unsigned i = 0; i < h->count; i++) {
        if (h->grabs[i].id != id) continue;
        pk_ungrab(s, h->grabs[i].key, h->grabs[i].mods);
        h->grabs[i] = h->grabs[--h->count];
        return 1u;
    }
    return 0u;
}

// key_code is a keysym. mods are the toolkit's: on Linux UI_MOD_CMD is Ctrl and UI_MOD_CTRL Super.
uint64_t blood_ui_register_hotkey(uint64_t host, uint64_t id, uint64_t key_code, uint64_t mods) {
    BORROW_SHELL(s, host);
    if (!s || s->dead || !id || id > INT32_MAX || key_code > UINT32_MAX) return 0u;
    if (s->kind != UI_SURFACE_WAYLAND && (s->kind != UI_SURFACE_XCB || !s->xcb)) return 0u;
    (void)blood_ui_unregister_hotkey(host, id);
    if (!s->planck_hotkeys && !(s->planck_hotkeys = calloc(1, sizeof *s->planck_hotkeys))) return 0u;
    PlanckHotkeys *h = s->planck_hotkeys;
    if (pk_through_portal(s, h)) {
        char name[32], trigger[64];
        if (!h->portal || xkb_keysym_get_name((xkb_keysym_t)key_code, name, sizeof name) <= 0) return 0u;
        snprintf(trigger, sizeof trigger, "%s%s%s%s%s", mods & UI_MOD_CMD ? "CTRL+" : "", mods & UI_MOD_OPT ? "ALT+" : "",
                 mods & UI_MOD_SHIFT ? "SHIFT+" : "", mods & UI_MOD_CTRL ? "LOGO+" : "", name);
        return planck_hotkey_portal_bind(h->portal, (uint32_t)id, trigger);
    }
    xcb_keycode_t key = pk_keycode(s, (uint32_t)key_code);
    uint16_t state = (uint16_t)((mods & UI_MOD_CMD ? XCB_MOD_MASK_CONTROL : 0) | (mods & UI_MOD_OPT ? XCB_MOD_MASK_1 : 0)
        | (mods & UI_MOD_SHIFT ? XCB_MOD_MASK_SHIFT : 0) | (mods & UI_MOD_CTRL ? XCB_MOD_MASK_4 : 0));
    if (!key || h->count == PK_GRABS || !pk_grab(s, key, state)) return 0u;
    h->grabs[h->count].id = (uint32_t)id;
    h->grabs[h->count].key = key;
    h->grabs[h->count++].mods = state;
    return 1u;
}
