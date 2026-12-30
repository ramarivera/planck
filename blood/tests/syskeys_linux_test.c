// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/build-blood-gui-linux.sh --test-syskeys runs this against the staged shell on a private
// Xvfb display and a private Wayland server of its own. Keys are typed through XTEST on that
// display alone, where a stand-in window manager holds Alt+Tab.
#include "shell_linux.c"
#include <assert.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <wayland-server.h>
#include <xcb/xtest.h>

static LinuxShell shell;
static uint64_t host;
static xcb_connection_t *wm;
static xcb_window_t root, theirs;
enum { ALT = 64, TAB = 23 }; // Xvfb's evdev or pc105 key codes, both the same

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

static void sleep_ms(long ms) {
    nanosleep(&(struct timespec){ .tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000 }, NULL);
}

static void focus(xcb_window_t w) {
    xcb_set_input_focus(wm, XCB_INPUT_FOCUS_POINTER_ROOT, w, XCB_CURRENT_TIME);
    sync_x(wm);
}

static xcb_window_t window(xcb_connection_t *c) {
    xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
    xcb_window_t id = xcb_generate_id(c);
    uint32_t mask = XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_FOCUS_CHANGE;
    xcb_create_window(c, 0, id, screen->root, 0, 0, 64, 64, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, XCB_CW_EVENT_MASK, &mask);
    xcb_map_window(c, id);
    sync_x(c);
    return id;
}

static void open_shell(const char *display) {
    assert(!pthread_mutex_init(&shell.mu, NULL));
    shell.wake_fds[0] = shell.wake_fds[1] = -1;
    host = ui_host_table_alloc(&g_shells, &shell);
    shell.kind = UI_SURFACE_XCB;
    shell.xcb = xcb_connect(display, NULL);
    assert(host && !xcb_connection_has_error(shell.xcb));
    shell.xroot = xcb_setup_roots_iterator(xcb_get_setup(shell.xcb)).data->root;
    shell.xwin = window(shell.xcb);
}

// Alt+Tab, and how many of its presses the window manager got.
static unsigned alt_tab(void) {
    static const struct { uint8_t type, key; } keys[] = {
        { XCB_KEY_PRESS, ALT }, { XCB_KEY_PRESS, TAB }, { XCB_KEY_RELEASE, TAB }, { XCB_KEY_RELEASE, ALT },
    };
    if (shell.xcb) sync_x(shell.xcb); // what we asked for before comes first
    for (int i = 0; i < 4; i++) xcb_test_fake_input(wm, keys[i].type, keys[i].key, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
    sync_x(wm);
    unsigned n = 0;
    xcb_generic_event_t *e;
    while ((e = xcb_poll_for_event(wm))) {
        const xcb_key_press_event_t *k = (const xcb_key_press_event_t *)e;
        if ((e->response_type & 0x7f) == XCB_KEY_PRESS && k->event == root && k->detail == TAB) n++;
        free(e);
    }
    return n;
}

// The releases of Tab our window reported, which need no keymap, as the viewer reads them.
static unsigned our_tabs(unsigned *blurs) {
    sync_x(shell.xcb);
    pump_x11(&shell);
    unsigned n = 0;
    while (shell.head != shell.tail) {
        HostEvent e = shell.inbox[shell.head];
        shell.head = (shell.head + 1) % INBOX_CAP;
        if (e.kind == UI_EV_KEY_UP && e.b == TAB - 8) n++;
        if (e.kind == EV_BLUR && blurs) ++*blurs;
    }
    return n;
}

static void test_x11(pid_t crashed) {
    unsigned blurs = 0;
    // A viewer that dies with the keyboard in hand gives it back.
    focus(theirs);
    assert(alt_tab() == 0);
    assert(!kill(crashed, SIGKILL) && waitpid(crashed, NULL, 0) == crashed);
    sleep_ms(50);
    assert(alt_tab() == 1);

    focus(shell.xwin);
    (void)our_tabs(NULL);
    assert(shell.focused);
    assert(alt_tab() == 1 && our_tabs(NULL) == 0);
    assert(planck_gui_system_keys(host, 1) == SYS_ON && planck_gui_system_keys(host, 1) == SYS_ON);
    assert(alt_tab() == 0 && our_tabs(&blurs) == 1 && !blurs);
    assert(planck_gui_system_keys(host, 0) == SYS_OFF);
    assert(alt_tab() == 1 && our_tabs(&blurs) == 0 && !blurs);

    // The focus goes elsewhere: the window hears it and lets go by itself.
    assert(planck_gui_system_keys(host, 1) == SYS_ON);
    focus(theirs);
    (void)our_tabs(&blurs);
    assert(blurs == 1 && !shell.focused);
    assert(alt_tab() == 1);
    assert(planck_gui_system_keys(host, 1) == SYS_OFF);

    // The server repeats a held key. It goes up once, when it does.
    focus(shell.xwin);
    (void)our_tabs(NULL);
    xcb_test_fake_input(wm, XCB_KEY_PRESS, TAB, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
    sync_x(wm);
    for (int i = 0; i < 60; i++) {
        sleep_ms(20);
        assert(our_tabs(NULL) == 0);
    }
    xcb_test_fake_input(wm, XCB_KEY_RELEASE, TAB, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
    sync_x(wm);
    assert(our_tabs(NULL) == 1);

    // A window manager holding the keyboard moves the focus away and back, as its Alt+Tab does.
    focus(shell.xwin);
    (void)our_tabs(NULL);
    assert(shell.focused);
    for (int back = 0; back < 2; back++) {
        free(xcb_grab_keyboard_reply(wm, xcb_grab_keyboard(wm, 0, root, XCB_CURRENT_TIME,
            XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC), NULL));
        focus(back ? shell.xwin : theirs);
        xcb_ungrab_keyboard(wm, XCB_CURRENT_TIME);
        sync_x(wm);
        (void)our_tabs(NULL);
        assert(shell.focused == back);
    }

    // The GUI hangs. A second later the keyboard is the desktop's, until the GUI is back.
    focus(shell.xwin);
    (void)our_tabs(NULL);
    assert(planck_gui_system_keys(host, 1) == SYS_ON);
    sleep_ms(600);
    assert(planck_gui_system_keys(host, 1) == SYS_ON);
    sleep_ms(600);
    assert(alt_tab() == 0);
    sleep_ms(800);
    assert(alt_tab() == 1);
    assert(planck_gui_system_keys(host, 1) == SYS_AGAIN && planck_gui_system_keys(host, 1) == SYS_ON);
    assert(alt_tab() == 0);
    assert(planck_gui_system_keys(host, 0) == SYS_OFF && alt_tab() == 1);

    // Another app holds the keyboard.
    free(xcb_grab_keyboard_reply(wm, xcb_grab_keyboard(wm, 0, theirs, XCB_CURRENT_TIME,
        XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC), NULL));
    (void)our_tabs(NULL);
    shell.focused = true;
    assert(planck_gui_system_keys(host, 1) == SYS_TAKEN);
    xcb_ungrab_keyboard(wm, XCB_CURRENT_TIME);
    sync_x(wm);
}

static void test_layout(void) {
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    const struct { const char *layout; uint32_t semicolon, q, bracket; } wants[] = {
        { "us", 0x33, 0x14, 0x2f }, { "fr", 0x10, 0x04, 0 }, { "ru", 0, 0, 0 },
    };
    for (int i = 0; i < 3; i++) {
        struct xkb_rule_names names = { .rules = "evdev", .model = "pc105", .layout = wants[i].layout };
        shell.xkb_map = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
        shell.xkb_st = xkb_state_new(shell.xkb_map);
        assert(shell.xkb_st);
        assert(planck_gui_key_layout(host, 39) == (int32_t)wants[i].semicolon);
        assert(planck_gui_key_layout(host, 16) == (int32_t)wants[i].q);
        assert(planck_gui_key_layout(host, 26) == (int32_t)wants[i].bracket);
        assert(planck_gui_key_layout(host, 15) == 0 && planck_gui_key_layout(host, 70000) == 0);
        xkb_state_unref(shell.xkb_st);
        xkb_keymap_unref(shell.xkb_map);
        shell.xkb_st = NULL;
        shell.xkb_map = NULL;
    }
    xkb_context_unref(ctx);
}

// What the toolkit made of one press: its own quit or full screen, or a key for everyone else.
static uint32_t own_chord(bool ctrl, xkb_keycode_t key, int32_t *code) {
    shell.head = shell.tail;
    bool full = shell.fullscreen;
    if (ctrl) xkb_state_update_key(shell.xkb_st, 37, XKB_KEY_DOWN);
    key_down(&shell, key);
    if (ctrl) xkb_state_update_key(shell.xkb_st, 37, XKB_KEY_UP);
    if (shell.fullscreen != full) return 100;
    assert(shell.head != shell.tail);
    HostEvent e = shell.inbox[shell.head];
    shell.head = shell.tail;
    *code = e.a;
    return e.kind;
}

static void test_own_chords(void) {
    enum { Q = 24, F11 = 95 };
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_rule_names names = { .rules = "evdev", .model = "pc105", .layout = "us" };
    shell.xkb_map = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    shell.xkb_st = xkb_state_new(shell.xkb_map);
    int32_t code = 0;
    // 0 is a plain window, 1 immersive mode, 2 a chord being recorded.
    for (int kept = 0; kept < 4; kept++) {
        inhibit.owner = kept == 1 ? &shell : NULL;
        shell.focused = true;
        assert(planck_gui_keys_enable(host, kept == 2 ? 3 : 1) == 1);
        bool ours = kept == 0 || kept == 3;
        assert(own_chord(true, Q, &code) == (ours ? EV_QUIT : EV_KEY) && (ours || code == 'q'));
        assert(own_chord(false, F11, &code) == (ours ? 100 : EV_KEY) && (ours || code == UI_KEY_F11));
    }
    inhibit.owner = NULL;
    planck_gui_keys_enable(host, 0);
    xkb_state_unref(shell.xkb_st);
    xkb_keymap_unref(shell.xkb_map);
    xkb_context_unref(ctx);
    shell.xkb_st = NULL;
    shell.xkb_map = NULL;
}

static struct wl_display *server;
static atomic_int inhibitors;

static void gone(struct wl_resource *r) { (void)r; atomic_fetch_sub(&inhibitors, 1); }
static void destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void inhibit_request(struct wl_client *c, struct wl_resource *r, uint32_t id,
                            struct wl_resource *surface, struct wl_resource *seat) {
    static const struct { void (*destroy)(struct wl_client *, struct wl_resource *); } impl = { destroy };
    (void)r;
    assert(!strcmp(wl_resource_get_class(surface), "wl_surface") && !strcmp(wl_resource_get_class(seat), "wl_seat"));
    struct wl_resource *made = wl_resource_create(c, &zwp_keyboard_shortcuts_inhibitor_v1_interface, 1, id);
    wl_resource_set_implementation(made, &impl, NULL, gone);
    atomic_fetch_add(&inhibitors, 1);
}

static void bind_manager(struct wl_client *c, void *data, uint32_t version, uint32_t id) {
    // The generated header is the client's, so name the requests in the protocol's order.
    static const struct {
        void (*destroy)(struct wl_client *, struct wl_resource *);
        void (*inhibit)(struct wl_client *, struct wl_resource *, uint32_t, struct wl_resource *, struct wl_resource *);
    } impl = { destroy, inhibit_request };
    (void)data;
    struct wl_resource *r = wl_resource_create(c, &zwp_keyboard_shortcuts_inhibit_manager_v1_interface, (int)version, id);
    wl_resource_set_implementation(r, &impl, NULL, NULL);
}

static void bind_plain(struct wl_client *c, void *data, uint32_t version, uint32_t id) {
    wl_resource_create(c, data, (int)version, id);
}

static void bind_ours(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version) {
    (void)data; (void)version;
    if (!strcmp(iface, "wl_surface")) shell.wl_surf = wl_registry_bind(reg, name, &wl_surface_interface, 1);
    if (!strcmp(iface, "wl_seat")) shell.wl_seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
    if (!strcmp(iface, "wl_keyboard")) shell.wl_kbd = wl_registry_bind(reg, name, &wl_keyboard_interface, 1);
}

static atomic_bool serving;
static void *serve(void *unused) {
    (void)unused;
    while (atomic_load(&serving)) {
        wl_display_flush_clients(server);
        wl_event_loop_dispatch(wl_display_get_event_loop(server), 10);
    }
    return NULL;
}

static void test_wayland(bool offered) {
    static const struct wl_registry_listener ours = { bind_ours, inhibit_global_gone };
    int fds[2];
    pthread_t thread;
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds));
    server = wl_display_create();
    assert(server && wl_client_create(server, fds[0]));
    // The globals stand in for objects a compositor hands out.
    wl_global_create(server, &wl_surface_interface, 1, (void *)&wl_surface_interface, bind_plain);
    wl_global_create(server, &wl_seat_interface, 1, (void *)&wl_seat_interface, bind_plain);
    wl_global_create(server, &wl_keyboard_interface, 1, (void *)&wl_keyboard_interface, bind_plain);
    if (offered) wl_global_create(server, &zwp_keyboard_shortcuts_inhibit_manager_v1_interface, 1, NULL, bind_manager);
    atomic_store(&serving, true);
    assert(!pthread_create(&thread, NULL, serve, NULL));
    shell.xcb = NULL;
    shell.kind = UI_SURFACE_WAYLAND;
    shell.focused = true;
    shell.wl_dpy = wl_display_connect_to_fd(fds[1]);
    struct wl_registry *reg = wl_display_get_registry(shell.wl_dpy);
    wl_registry_add_listener(reg, &ours, NULL);
    assert(wl_display_roundtrip(shell.wl_dpy) > 0 && shell.wl_surf && shell.wl_seat && shell.wl_kbd);
    if (offered) {
        for (int i = 0; i < 2; i++) {
            assert(planck_gui_system_keys(host, 1) == SYS_ON && planck_gui_system_keys(host, 1) == SYS_ON);
            assert(wl_display_roundtrip(shell.wl_dpy) >= 0 && atomic_load(&inhibitors) == 1);
            // As the window loses the focus, and as the viewer switches it off.
            shell.focused = i == 1;
            assert(planck_gui_system_keys(host, i == 0) == SYS_OFF);
            shell.focused = true;
            assert(wl_display_roundtrip(shell.wl_dpy) >= 0 && atomic_load(&inhibitors) == 0);
        }
    } else {
        assert(planck_gui_system_keys(host, 1) == SYS_NO_PROTOCOL);
        assert(planck_gui_system_keys(host, 0) == SYS_OFF);
    }
    assert(!wl_display_get_error(shell.wl_dpy));
    wl_registry_destroy(reg);
    wl_display_disconnect(shell.wl_dpy);
    atomic_store(&serving, false);
    pthread_join(thread, NULL);
    wl_display_destroy_clients(server);
    wl_display_destroy(server);
}

int main(void) {
    assert(!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY"));
    const char *display = getenv("PLANCK_TEST_XVFB");
    assert(display && display[0] == ':');
    int ready[2];
    assert(!pipe(ready));
    pid_t crashed = fork();
    if (!crashed) {
        open_shell(display);
        shell.focused = true;
        char ok = planck_gui_system_keys(host, 1) == SYS_ON;
        assert(write(ready[1], &ok, 1) == 1);
        for (;;) {
            // Alive all the while, so only its end can free the keyboard.
            planck_gui_system_keys(host, 1);
            sleep_ms(50);
        }
    }
    char ok = 0;
    assert(read(ready[0], &ok, 1) == 1 && ok == 1);
    wm = xcb_connect(display, NULL);
    assert(!xcb_connection_has_error(wm));
    root = xcb_setup_roots_iterator(xcb_get_setup(wm)).data->root;
    theirs = window(wm);
    xcb_grab_key(wm, 0, root, XCB_MOD_MASK_1, TAB, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
    sync_x(wm);
    open_shell(display);
    test_x11(crashed);
    puts("Xvfb system keys passed: Alt+Tab, off, focus loss, focus under a grab, crash, hang and back, keyboard taken");
    test_own_chords();
    puts("Ctrl+Q and F11 passed: the window's own, but not in immersive mode or while recording");
    test_layout();
    puts("Layouts passed: US, French, Russian");
    xcb_connection_t *ours = shell.xcb;
    test_wayland(true);
    test_wayland(false);
    puts("Wayland system keys passed: inhibitor for our surface and seat, focus loss, off, no protocol");
    xcb_disconnect(wm);
    xcb_disconnect(ours);
    return 0;
}
