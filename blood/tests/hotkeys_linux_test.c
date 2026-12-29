// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/build-blood-gui-linux.sh --test-hotkeys runs this against the staged shell on a private
// Xvfb display and a private D-Bus. Keys are typed through XTEST on that display alone.
#include "shell_linux.c"
#include "hotkey_portal_fake.h"
#include <xcb/xtest.h>

static LinuxShell shell;
static uint64_t host;
static xcb_connection_t *other;
static xcb_window_t theirs;

void ui_gpu_resize(UiGpu *g, uint32_t w, uint32_t h, float scale) {
    (void)g; (void)w; (void)h; (void)scale;
    abort();
}
uint32_t ui_gpu_max_dim(const UiGpu *g) { (void)g; abort(); }
uint32_t ui_gpu_upload_image(UiGpu *g, uint32_t id, const uint8_t *rgba, uint64_t len, uint32_t w, uint32_t h) {
    (void)g; (void)id; (void)rgba; (void)len; (void)w; (void)h;
    abort();
}

static void sync_x(xcb_connection_t *c) {
    xcb_get_input_focus_reply_t *r = xcb_get_input_focus_reply(c, xcb_get_input_focus(c), NULL);
    assert(r);
    free(r);
}

static void focus(xcb_window_t w) {
    xcb_set_input_focus(other, XCB_INPUT_FOCUS_POINTER_ROOT, w, XCB_CURRENT_TIME);
    sync_x(other);
}

static void key(uint32_t sym, bool down) {
    xcb_keycode_t code = pk_keycode(&shell, sym);
    assert(code);
    // A release and a press in the same millisecond look like a held key repeating.
    nanosleep(&(struct timespec){ .tv_nsec = 2000000 }, NULL);
    xcb_test_fake_input(other, down ? XCB_KEY_PRESS : XCB_KEY_RELEASE, code, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
    sync_x(other);
}

static void tap(uint32_t sym) { key(sym, true); key(sym, false); }

static void chord(uint32_t mod, uint32_t sym) { key(mod, true); tap(sym); key(mod, false); }

enum { CTRL = 0xffe3, SHIFT = 0xffe1, CAPS = 0xffe5, NUM = 0xff7f, F3 = 0xffc0, F4 = 0xffc1, F5 = 0xffc2 };
static int refused; // the last id the desktop declined

// The ids of the hotkey events since the last call, as digits, and whether other events came.
static unsigned pressed(unsigned *rest) {
    sync_x(shell.xcb);
    pump_x11(&shell);
    unsigned ids = 0;
    if (rest) *rest = 0;
    while (shell.head != shell.tail) {
        HostEvent e = shell.inbox[shell.head];
        shell.head = (shell.head + 1) % INBOX_CAP;
        if (e.kind == UI_EV_HOTKEY && e.a < 0) refused = -e.a;
        else if (e.kind == UI_EV_HOTKEY) ids = ids * 10 + (unsigned)e.a;
        else if (rest) ++*rest;
    }
    return ids;
}

// The key presses the other app's window got.
static unsigned they_got(void) {
    sync_x(other);
    unsigned n = 0;
    xcb_generic_event_t *e;
    while ((e = xcb_poll_for_event(other))) {
        if ((e->response_type & 0x7f) == XCB_KEY_PRESS) n++;
        free(e);
    }
    return n;
}

static void test_x11(void) {
    unsigned rest;
    focus(theirs);
    assert(blood_ui_register_hotkey(host, 1, F3, UI_MOD_CMD) == 1);
    assert(blood_ui_register_hotkey(host, 2, 'k', UI_MOD_CMD | UI_MOD_SHIFT) == 1);
    (void)they_got();
    (void)pressed(NULL);

    // Another app has the focus. It sees Ctrl but never the shortcut.
    chord(CTRL, F3);
    assert(pressed(&rest) == 1 && rest == 0);
    assert(they_got() == 1);
    tap(F3);
    assert(pressed(NULL) == 0 && they_got() == 1);

    // The locks don't matter. Another modifier does.
    for (unsigned locks = 1; locks < 4; locks++) {
        if (locks & 1) tap(CAPS);
        if (locks & 2) tap(NUM);
        chord(CTRL, F3);
        assert(pressed(NULL) == 1);
        if (locks & 1) tap(CAPS);
        if (locks & 2) tap(NUM);
    }
    key(CTRL, true);
    chord(SHIFT, F3);
    assert(pressed(NULL) == 0);
    chord(SHIFT, 'k');
    key(CTRL, false);
    assert(pressed(NULL) == 2);

    // A held key fires once, though the server repeats it.
    struct timespec repeat = { .tv_sec = 1 };
    (void)they_got();
    key('a', true);
    nanosleep(&repeat, NULL);
    key('a', false);
    assert(they_got() > 2);
    key(CTRL, true);
    key(F3, true);
    nanosleep(&repeat, NULL);
    assert(pressed(NULL) == 1);
    key(F3, false);
    key(CTRL, false);
    assert(pressed(NULL) == 0);

    // With our own window in front the shortcut still wins, and the window sees Ctrl go up even
    // when it does before F3.
    focus(shell.xwin);
    pump_x11(&shell);
    shell.focused = true;
    (void)pressed(NULL);
    key(CTRL, true);
    key(F3, true);
    key(CTRL, false);
    key(F3, false);
    assert(pressed(&rest) == 1 && rest >= 2);
    shell.focused = false;
    focus(theirs);

    // Another app holds one of the lock variants of a chord: refused, and ours stay as they were.
    xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(other)).data->root;
    xcb_keycode_t f4 = pk_keycode(&shell, F4);
    xcb_grab_key(other, 0, root, XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_LOCK, f4, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
    sync_x(other);
    assert(blood_ui_register_hotkey(host, 3, F4, UI_MOD_CMD) == 0);
    chord(CTRL, F4);
    assert(pressed(NULL) == 0);
    chord(CTRL, F3);
    assert(pressed(NULL) == 1);
    xcb_ungrab_key(other, f4, root, XCB_MOD_MASK_ANY);
    sync_x(other);
    assert(blood_ui_register_hotkey(host, 3, F4, UI_MOD_CMD) == 1);
    chord(CTRL, F4);
    assert(pressed(NULL) == 3);

    // Letting go hands the key back.
    assert(blood_ui_unregister_hotkey(host, 1) == 1 && blood_ui_unregister_hotkey(host, 1) == 0);
    (void)they_got();
    chord(CTRL, F3);
    assert(pressed(NULL) == 0 && they_got() == 2);
    assert(blood_ui_register_hotkey(host, 4, 0x1008ffff, 0) == 0); // no such key here
    pk_close(&shell);
}

// Polls until n reaches want and then a little longer, for the replies that follow.
static bool settle(atomic_int *n, int want) {
    int after = 0;
    for (int i = 0; i < 300 && after < 15; i++) {
        pk_poll(&shell);
        if (atomic_load(n) >= want) after++;
        nanosleep(&(struct timespec){ .tv_nsec = 10000000 }, NULL);
    }
    return atomic_load(n) == want;
}

static unsigned activated(void) {
    unsigned ids = 0;
    for (int i = 0; i < 15 && !ids; i++) {
        nanosleep(&(struct timespec){ .tv_nsec = 10000000 }, NULL);
        pk_poll(&shell);
        ids = pressed(NULL);
    }
    return ids;
}

static void fake_keys(const char *want) {
    pthread_mutex_lock(&fake.mu);
    assert(!strcmp(fake.keys, want));
    pthread_mutex_unlock(&fake.mu);
}

static void test_portal(void) {
    // An X11 app in a Wayland session: with no portal it still grabs, which a real XWayland honors
    // only for X windows.
    setenv("WAYLAND_DISPLAY", "planck-test-none", 1);
    assert(blood_ui_register_hotkey(host, 1, F3, UI_MOD_CMD) == 1);
    assert(!shell.planck_hotkeys->portal && shell.planck_hotkeys->count == 1);
    pk_close(&shell);
    // A Wayland window can't grab.
    shell.kind = UI_SURFACE_WAYLAND;
    assert(blood_ui_register_hotkey(host, 1, F3, UI_MOD_CMD) == 0);
    pk_close(&shell);
    shell.kind = UI_SURFACE_XCB;

    fake_start();
    assert(blood_ui_register_hotkey(host, 1, F3, UI_MOD_CMD) == 1);
    assert(blood_ui_register_hotkey(host, 2, ']', UI_MOD_CMD | UI_MOD_OPT | UI_MOD_SHIFT | UI_MOD_CTRL) == 1);
    assert(shell.planck_hotkeys->portal && !shell.planck_hotkeys->count);
    // Both were asked for before the session existed, so one session binds both.
    assert(settle(&fake.bound, 1) && atomic_load(&fake.created) == 1);
    fake_keys("CTRL+F3;CTRL+ALT+SHIFT+LOGO+bracketright;");
    char parent[32];
    snprintf(parent, sizeof parent, "x11:%x", shell.xwin);
    pthread_mutex_lock(&fake.mu);
    assert(!strcmp(fake.app, "planck") && !strcmp(fake.parent, parent));
    pthread_mutex_unlock(&fake.mu);
    fake_press(FAKE_SESSION, "CTRL+F3");
    assert(activated() == 1);
    fake_press(FAKE_SESSION, "CTRL+ALT+SHIFT+LOGO+bracketright");
    assert(activated() == 2);
    fake_press(FAKE_SESSION "_old", "CTRL+F3");
    fake_press(FAKE_SESSION, "CTRL+F9");
    assert(activated() == 0);

    // A change replaces the session. The last one to go leaves none.
    assert(blood_ui_unregister_hotkey(host, 2) == 1);
    assert(settle(&fake.bound, 2) && atomic_load(&fake.closed) == 1);
    fake_keys("CTRL+F3;");
    // The desktop refuses to serve an edit: the old chord comes back.
    atomic_store(&fake.refuse, true);
    assert(blood_ui_register_hotkey(host, 3, F4, UI_MOD_CMD) == 0);
    atomic_store(&fake.refuse, false);
    assert(blood_ui_register_hotkey(host, 3, F4, UI_MOD_CMD) == 1);
    assert(settle(&fake.bound, 3));
    fake_keys("CTRL+F3;CTRL+F4;");
    // F4 was listed without keys, which is not a refusal. F5 is one, and is reported once.
    assert(activated() == 0 && !refused);
    assert(blood_ui_register_hotkey(host, 5, F5, UI_MOD_CMD) == 1);
    assert(settle(&fake.bound, 4) && activated() == 0 && refused == 5);
    refused = 0;
    assert(blood_ui_unregister_hotkey(host, 5) == 1);
    assert(settle(&fake.bound, 5) && activated() == 0 && !refused);
    fake_press(FAKE_SESSION, "CTRL+F3");
    assert(activated() == 1);
    // The user declines. Later changes still work.
    atomic_store(&fake.decline, true);
    int created = atomic_load(&fake.created);
    assert(blood_ui_unregister_hotkey(host, 3) == 1);
    assert(settle(&fake.created, created + 1));
    assert(activated() == 0 && !refused); // F3 had been accepted before
    assert(blood_ui_register_hotkey(host, 6, 'j', UI_MOD_CMD) == 1);
    assert(settle(&fake.created, created + 2) && activated() == 0 && refused == 6);
    assert(blood_ui_unregister_hotkey(host, 6) == 1 && settle(&fake.created, created + 3));
    int bound = atomic_load(&fake.bound), closed = atomic_load(&fake.closed);
    atomic_store(&fake.decline, false);
    assert(blood_ui_register_hotkey(host, 4, F4, UI_MOD_CMD) == 1);
    assert(settle(&fake.bound, bound + 1));
    assert(blood_ui_unregister_hotkey(host, 1) == 1 && settle(&fake.bound, bound + 2));
    assert(blood_ui_unregister_hotkey(host, 4) == 1 && atomic_load(&fake.closed) == closed + 2);
    assert(settle(&fake.bound, bound + 2));
    pk_close(&shell);
    fake_stop();
}

static xcb_window_t window(xcb_connection_t *c) {
    xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
    xcb_window_t id = xcb_generate_id(c);
    uint32_t mask = XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE;
    xcb_create_window(c, 0, id, screen->root, 0, 0, 64, 64, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, XCB_CW_EVENT_MASK, &mask);
    xcb_map_window(c, id);
    sync_x(c);
    return id;
}

int main(void) {
    assert(!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY"));
    const char *display = getenv("PLANCK_TEST_XVFB");
    assert(display && display[0] == ':');
    assert(!pthread_mutex_init(&shell.mu, NULL));
    shell.wake_fds[0] = shell.wake_fds[1] = -1;
    host = ui_host_table_alloc(&g_shells, &shell);
    assert(host);
    shell.kind = UI_SURFACE_XCB;
    shell.xcb = xcb_connect(display, NULL);
    other = xcb_connect(display, NULL);
    assert(!xcb_connection_has_error(shell.xcb) && !xcb_connection_has_error(other));
    const xcb_setup_t *setup = xcb_get_setup(shell.xcb);
    shell.xroot = xcb_setup_roots_iterator(setup).data->root;
    shell.x11_min_kc = setup->min_keycode;
    shell.x11_max_kc = setup->max_keycode;
    x11_keymap_refresh(&shell, shell.x11_min_kc, (uint8_t)(shell.x11_max_kc - shell.x11_min_kc + 1u), false);
    x11_keymap_refresh_mods(&shell);
    shell.xwin = window(shell.xcb);
    theirs = window(other);
    test_x11();
    puts("Xvfb hotkeys passed: another app focused, locks, repeats, own window, BadAccess, release");
    test_portal();
    puts("Portal hotkeys passed against a stand-in: session, bind, activate, change, refuse, decline");
    xcb_disconnect(other);
    xcb_disconnect(shell.xcb);
    shell.xcb = NULL;
    return 0;
}
