// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the pinned Linux window shell on the GUI thread.
int32_t planck_gui_window_fullscreen(uint64_t host) {
    BORROW_SHELL(s, host);
    if (!s) return -1;
    if (s->kind == UI_SURFACE_WAYLAND) return s->acked_full;
    if (s->kind != UI_SURFACE_XCB || !s->xcb || !s->net_state || !s->net_full) return -1;

    // The WM can change fullscreen independently of the toolkit's last request.
    xcb_get_property_cookie_t cookie = xcb_get_property(
        s->xcb, 0, s->xwin, s->net_state, XCB_ATOM_ATOM, 0, 64);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(s->xcb, cookie, NULL);
    if (!reply) return -1;
    int32_t mode = -1;
    if (reply->type == XCB_ATOM_NONE) mode = 0;
    if (reply->type == XCB_ATOM_ATOM && reply->format == 32) {
        const xcb_atom_t *states = xcb_get_property_value(reply);
        mode = reply->bytes_after ? -1 : 0;
        for (uint32_t i = 0; i < reply->value_len; ++i) {
            if (states[i] == s->net_full) mode = 1;
        }
    }
    free(reply);
    return mode;
}
