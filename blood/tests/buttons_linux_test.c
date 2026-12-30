// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/build-blood-gui-linux.sh --test-buttons runs this against the staged shell on a private
// Xvfb display. X11 buttons are pressed through XTEST on that display alone. The Wayland half calls
// the pointer callbacks as a compositor would.
#include "shell_linux.c"
#include <assert.h>
#include <xcb/xtest.h>

static LinuxShell shell;
static uint64_t host, second;
static xcb_connection_t *other;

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

static void fake(uint8_t type, uint8_t detail, int16_t x, int16_t y) {
    xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(other)).data->root;
    xcb_test_fake_input(other, type, detail, XCB_CURRENT_TIME, type == XCB_MOTION_NOTIFY ? root : XCB_NONE, x, y, 0);
    sync_x(other);
}

static void pump(void) {
    sync_x(shell.xcb);
    pump_x11(&shell);
}

static bool next_event(HostEvent *e) {
    while (shell.head != shell.tail) {
        *e = shell.inbox[shell.head];
        shell.head = (shell.head + 1) % INBOX_CAP;
        if (e->kind == EV_DOWN || e->kind == EV_UP || e->kind == EV_SCROLL) return true;
    }
    return false;
}

static void no_event(void) { HostEvent e; assert(!next_event(&e)); }

static void one_event(uint32_t kind, uint32_t button) {
    HostEvent e;
    assert(next_event(&e) && e.kind == kind && ((e.mods >> 16) & 3u) == button);
    no_event();
}

static uint32_t next_edge(int32_t *x, int32_t *y) {
    uint32_t code;
    return planck_gui_keys_read(UINT64_MAX, &code, x, y) == 1 ? code : 0;
}

static void test_x11(void) {
    static const struct { uint8_t x11; uint32_t planck, scene; } buttons[] = {
        { 1, 1, 0 }, { 3, 2, 1 }, { 2, 3, 2 }, { 8, 4, 0 }, { 9, 5, 0 },
    };
    int32_t x, y;
    fake(XCB_MOTION_NOTIFY, 0, 20, 30);
    pump();
    no_event();
    assert(planck_gui_buttons_down(host) == 0);
    for (int i = 0; i < 5; i++) {
        bool side = buttons[i].planck > 3;
        for (int up = 0; up < 2; up++) {
            fake(up ? XCB_BUTTON_RELEASE : XCB_BUTTON_PRESS, buttons[i].x11, 0, 0);
            pump();
            if (side) {
                assert(next_edge(&x, &y) == (EDGE_BUTTON | buttons[i].planck | (up ? EDGE_UP : 0)));
                assert(x == 20 * 16 && y == 30 * 16);
                no_event();
            } else {
                one_event(up ? EV_UP : EV_DOWN, buttons[i].scene);
            }
            assert(!next_edge(&x, &y));
            assert(planck_gui_buttons_down(host) == (up ? 0 : 1 << buttons[i].planck));
        }
    }
    // Every button at once, and the wheel is still only the wheel.
    for (int i = 0; i < 5; i++) fake(XCB_BUTTON_PRESS, buttons[i].x11, 0, 0);
    assert(planck_gui_buttons_down(host) == 0x3e);
    for (int i = 0; i < 5; i++) fake(XCB_BUTTON_RELEASE, buttons[i].x11, 0, 0);
    pump();
    HostEvent e;
    while (next_event(&e)) assert(e.kind != EV_SCROLL);
    while (next_edge(&x, &y)) {}
    for (uint8_t wheel = 4; wheel < 8; wheel++) {
        fake(XCB_BUTTON_PRESS, wheel, 0, 0);
        fake(XCB_BUTTON_RELEASE, wheel, 0, 0);
        pump();
        one_event(EV_SCROLL, 0);
        assert(!next_edge(&x, &y) && !planck_gui_buttons_down(host));
    }

    // A side button pressed over our window and let go over the desktop still comes up.
    fake(XCB_BUTTON_PRESS, 8, 0, 0);
    fake(XCB_MOTION_NOTIFY, 0, 300, 300);
    fake(XCB_BUTTON_RELEASE, 8, 0, 0);
    pump();
    assert(next_edge(&x, &y) == (EDGE_BUTTON | 4) && next_edge(&x, &y) == (EDGE_BUTTON | 4 | EDGE_UP));
    assert(x == 300 * 16 && y == 300 * 16);

    // Off hears nothing and forgets what was queued.
    fake(XCB_MOTION_NOTIFY, 0, 20, 30);
    fake(XCB_BUTTON_PRESS, 9, 0, 0);
    pump();
    assert(planck_gui_keys_enable(host, 0) == 1);
    fake(XCB_BUTTON_RELEASE, 9, 0, 0);
    pump();
    assert(!next_edge(&x, &y));

    // Another window of ours has them now: a click in this one is not for the host.
    assert(planck_gui_keys_enable(second, 1) == 1);
    fake(XCB_BUTTON_PRESS, 8, 0, 0);
    fake(XCB_BUTTON_RELEASE, 8, 0, 0);
    pump();
    assert(!next_edge(&x, &y));
    assert(planck_gui_keys_enable(host, 1) == 1);
}

static void pointer_at(int16_t x, int16_t y) {
    xcb_query_pointer_reply_t *at = xcb_query_pointer_reply(other, xcb_query_pointer(other, shell.xwin), NULL);
    assert(at && at->win_x == x && at->win_y == y);
    free(at);
}

// A held pointer stays on its spot while its motion goes on, and moves only when it is put elsewhere.
static void test_x11_hold(void) {
    double dx = 0, dy = 0;
    fake(XCB_MOTION_NOTIFY, 0, 20, 30);
    pump();
    assert(planck_gui_pointer(host, 1, &dx, &dy) == 0);
    shell.focused = true;
    assert(planck_gui_pointer(host, 1, &dx, &dy) == 1 && dx == 0 && dy == 0);
    for (int i = 0; i < 100; i++) fake(XCB_MOTION_NOTIFY, 1, -25, 3);
    pump();
    pointer_at(20, 30);
    assert(planck_gui_pointer(host, 1, &dx, &dy) == 1 && dx == -2500 && dy == 300);
    // Ending a confinement that isn't there leaves the hold alone.
    assert(planck_gui_confine(host, 0, 0, 0, 0, 0, 0, 0) == 0);
    assert(planck_gui_pointer_place(host, 64, 64, 40, 64) == 1);
    pump();
    pointer_at(40, 63);
    fake(XCB_MOTION_NOTIFY, 1, 7, -7);
    pump();
    pointer_at(40, 63);
    assert(planck_gui_pointer(host, 1, &dx, &dy) == 1 && dx == 7 && dy == -7);
    // Let go, the cursor starts from there. Confined, it keeps to the picture.
    assert(planck_gui_pointer(host, 0, &dx, &dy) == 0);
    fake(XCB_MOTION_NOTIFY, 1, -2, -3);
    pointer_at(38, 60);
    assert(planck_gui_pointer_place(host, 64, 64, 65, 1) == 0);
    assert(planck_gui_confine(host, 1, 64, 64, 8, 8, 32, 32) == 1);
    assert(planck_gui_pointer(host, 0, &dx, &dy) == 0);
    fake(XCB_MOTION_NOTIFY, 1, -100, -100);
    pointer_at(8, 8);
    assert(planck_gui_pointer(host, 1, &dx, &dy) == 1 && planck_gui_pointer(host, 0, &dx, &dy) == 0);
    fake(XCB_MOTION_NOTIFY, 0, 20, 30);
    pointer_at(20, 30);
    shell.focused = false;
}

static void test_wayland(void) {
    struct wl_surface *surface = (struct wl_surface *)&shell;
    int32_t x, y;
    shell.xcb = NULL;
    shell.kind = UI_SURFACE_WAYLAND;
    shell.wl_surf = surface;
    ptr_motion(&shell, NULL, 0, wl_fixed_from_double(12.5), wl_fixed_from_int(9));
    no_event();
    assert(planck_gui_keys_enable(second, 1) == 1);
    ptr_button(&shell, NULL, 0, 0, 0x113, WL_POINTER_BUTTON_STATE_PRESSED);
    ptr_button(&shell, NULL, 0, 0, 0x113, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(!next_edge(&x, &y));
    assert(planck_gui_keys_enable(host, 1) == 1);
    for (uint32_t code = 0x110; code <= 0x114; code++) {
        uint32_t button = code - 0x110 + 1;
        ptr_button(&shell, NULL, 0, 0, code, WL_POINTER_BUTTON_STATE_PRESSED);
        assert(planck_gui_buttons_down(host) == 1 << button);
        ptr_button(&shell, NULL, 0, 0, code, WL_POINTER_BUTTON_STATE_RELEASED);
        assert(planck_gui_buttons_down(host) == 0);
        if (button > 3) {
            assert(next_edge(&x, &y) == (EDGE_BUTTON | button) && x == 200 && y == 144);
            assert(next_edge(&x, &y) == (EDGE_BUTTON | button | EDGE_UP));
            no_event();
        } else {
            HostEvent e;
            assert(next_event(&e) && e.kind == EV_DOWN && ((e.mods >> 16) & 3u) == button - 1);
            one_event(EV_UP, button - 1);
        }
        assert(!next_edge(&x, &y));
    }
    // Task, forward and back keys of other mice are not among the host's five.
    ptr_button(&shell, NULL, 0, 0, 0x115, WL_POINTER_BUTTON_STATE_PRESSED);
    no_event();
    assert(!next_edge(&x, &y) && planck_gui_buttons_down(host) == 0);
    // The compositor takes the pointer away mid-press and never sends the release.
    ptr_button(&shell, NULL, 0, 0, 0x111, WL_POINTER_BUTTON_STATE_PRESSED);
    ptr_button(&shell, NULL, 0, 0, 0x113, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(planck_gui_buttons_down(host) == ((1 << 2) | (1 << 4)));
    ptr_leave(&shell, NULL, 0, surface);
    assert(planck_gui_buttons_down(host) == 0);
}

int main(void) {
    assert(!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY"));
    const char *display = getenv("PLANCK_TEST_XVFB");
    assert(display && display[0] == ':');
    assert(!pthread_mutex_init(&shell.mu, NULL));
    shell.wake_fds[0] = shell.wake_fds[1] = -1;
    shell.scale = shell.ui_scale = 1.0f;
    host = ui_host_table_alloc(&g_shells, &shell);
    assert(host);
    static LinuxShell launcher;
    assert(!pthread_mutex_init(&launcher.mu, NULL));
    launcher.wake_fds[0] = launcher.wake_fds[1] = -1;
    second = ui_host_table_alloc(&g_shells, &launcher);
    assert(second);
    shell.kind = UI_SURFACE_XCB;
    shell.xcb = xcb_connect(display, NULL);
    other = xcb_connect(display, NULL);
    assert(!xcb_connection_has_error(shell.xcb) && !xcb_connection_has_error(other));
    xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(shell.xcb)).data;
    shell.xroot = screen->root;
    shell.xwin = xcb_generate_id(shell.xcb);
    uint32_t mask = XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION;
    xcb_create_window(shell.xcb, 0, shell.xwin, screen->root, 0, 0, 64, 64, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, XCB_CW_EVENT_MASK, &mask);
    xcb_map_window(shell.xcb, shell.xwin);
    sync_x(shell.xcb);
    assert(planck_gui_keys_enable(host, 1) == 1);
    test_x11();
    test_x11_hold();
    puts("Xvfb pointer passed: held still, motion, moved, let go, confined");
    puts("Xvfb buttons passed: all five, wheel, release outside, held state, off, another window");
    xcb_connection_t *ours = shell.xcb;
    test_wayland();
    puts("Wayland buttons passed: all five, others ignored, pointer taken away");
    xcb_disconnect(other);
    xcb_disconnect(ours);
    return 0;
}
