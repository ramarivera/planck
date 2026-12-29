// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the Linux UI shell, alongside the raw pointer implementation.
#include <xcb/render.h>

static bool cursor_request(xcb_connection_t *c, xcb_void_cookie_t cookie) {
    xcb_generic_error_t *error = xcb_request_check(c, cookie);
    if (!error) return true;
    free(error);
    return false;
}

static xcb_render_pictformat_t cursor_argb_format(xcb_connection_t *c) {
    const xcb_query_extension_reply_t *render = xcb_get_extension_data(c, &xcb_render_id);
    if (!render || !render->present || xcb_get_setup(c)->image_byte_order != XCB_IMAGE_ORDER_LSB_FIRST)
        return XCB_NONE;
    xcb_render_query_pict_formats_reply_t *r =
        xcb_render_query_pict_formats_reply(c, xcb_render_query_pict_formats(c), NULL);
    if (!r) return XCB_NONE;
    xcb_render_pictformat_t format = XCB_NONE;
    for (xcb_render_pictforminfo_iterator_t i = xcb_render_query_pict_formats_formats_iterator(r);
         i.rem; xcb_render_pictforminfo_next(&i)) {
        const xcb_render_directformat_t d = i.data->direct;
        if (i.data->type == XCB_RENDER_PICT_TYPE_DIRECT && i.data->depth == 32 &&
            d.alpha_shift == 24 && d.red_shift == 16 && d.green_shift == 8 && d.blue_shift == 0 &&
            d.alpha_mask == 255 && d.red_mask == 255 && d.green_mask == 255 && d.blue_mask == 255) {
            format = i.data->id;
            break;
        }
    }
    free(r);
    return format;
}

static xcb_cursor_t make_x11_cursor(LinuxShell *s, uint16_t w, uint16_t h,
                                     uint16_t hot_x, uint16_t hot_y, const uint8_t *bgra) {
    xcb_connection_t *c = s->xcb;
    xcb_render_pictformat_t format = cursor_argb_format(c);
    if (!format) return XCB_NONE;
    xcb_pixmap_t pixmap = xcb_generate_id(c);
    xcb_gcontext_t gc = xcb_generate_id(c);
    xcb_render_picture_t picture = xcb_generate_id(c);
    xcb_cursor_t cursor = XCB_NONE;
    if (!cursor_request(c, xcb_create_pixmap_checked(c, 32, pixmap, s->xwin, w, h))) return XCB_NONE;
    if (!cursor_request(c, xcb_create_gc_checked(c, gc, pixmap, 0, NULL))) goto end;
    // Keep requests within the server limit even on scaled 512px cursors.
    uint32_t limit = xcb_get_setup(c)->maximum_request_length * 4u;
    uint32_t stride = w * 4u;
    if (limit < stride + sizeof(xcb_put_image_request_t)) goto drop_gc;
    uint32_t rows = (limit - sizeof(xcb_put_image_request_t)) / stride;
    for (uint32_t y = 0; y < h; y += rows) {
        uint16_t n = rows < h - y ? rows : h - y;
        if (!cursor_request(c, xcb_put_image_checked(c, XCB_IMAGE_FORMAT_Z_PIXMAP, pixmap, gc,
                w, n, 0, y, 0, 32, n * stride, bgra + stride * y))) goto drop_gc;
    }
    if (!cursor_request(c, xcb_render_create_picture_checked(c, picture, pixmap, format, 0, NULL)))
        goto drop_gc;
    cursor = xcb_generate_id(c);
    if (!cursor_request(c, xcb_render_create_cursor_checked(c, cursor, picture, hot_x, hot_y)))
        cursor = XCB_NONE;
    xcb_render_free_picture(c, picture);
drop_gc:
    xcb_free_gc(c, gc);
end:
    xcb_free_pixmap(c, pixmap);
    return cursor;
}

static xcb_cursor_t invisible_x11_cursor(LinuxShell *s) {
    // A relative grab must work even when the server lacks RENDER.
    xcb_connection_t *c = s->xcb;
    xcb_pixmap_t blank = xcb_generate_id(c);
    xcb_gcontext_t gc = xcb_generate_id(c);
    xcb_cursor_t cursor = XCB_NONE;
    const uint32_t clear = XCB_GX_CLEAR;
    const xcb_rectangle_t rect = {0, 0, 1, 1};
    if (!cursor_request(c, xcb_create_pixmap_checked(c, 1, blank, s->xwin, 1, 1)))
        return XCB_NONE;
    if (cursor_request(c, xcb_create_gc_checked(c, gc, blank, XCB_GC_FUNCTION, &clear))) {
        if (cursor_request(c, xcb_poly_fill_rectangle_checked(c, blank, gc, 1, &rect))) {
            cursor = xcb_generate_id(c);
            if (!cursor_request(c, xcb_create_cursor_checked(
                    c, cursor, blank, blank, 0, 0, 0, 0, 0, 0, 0, 0)))
                cursor = XCB_NONE;
        }
        xcb_free_gc(c, gc);
    }
    xcb_free_pixmap(c, blank);
    return cursor;
}

uint32_t planck_gui_cursor_dpi(uint64_t host) {
    BORROW_SHELL(s, host);
    if (!s || s->dead) return 0;
    if (s->wl_dpy) return planck_wayland_dpi(s);
    return (uint32_t)(96 * effective_scale(s) + 0.5f);
}

int32_t planck_gui_cursor(uint64_t host, int32_t mode, uint64_t revision, uint32_t width,
                          uint32_t height, uint32_t hot_x, uint32_t hot_y,
                          const uint8_t *bgra, uint64_t count) {
    BORROW_SHELL(s, host);
    if (!s) return 0;
    if (!s->focused || s->dead || mode < 0 || mode > 2 ||
        (mode == 2 && (!width || !height || width > 512 || height > 512 ||
                       hot_x >= width || hot_y >= height || !bgra || count != width * height * 4)))
        mode = 0;
    if (s->wl_dpy)
        return planck_wayland_cursor(s, mode, revision, width, height, hot_x, hot_y, bgra, count);
    if (!s->xcb || !s->xwin || s->dead) return 0;
    static uint64_t owner, current_revision;
    static int32_t current_mode;
    if (host == owner && current_mode == mode && (mode != 2 || revision == current_revision)) return 1;
    xcb_cursor_t cursor = XCB_NONE;
    if (mode == 1) cursor = invisible_x11_cursor(s);
    if (mode == 2) cursor = make_x11_cursor(s, width, height, hot_x, hot_y, bgra);
    // A window holds its own reference. Release our XID immediately.
    bool ok = cursor_request(s->xcb, xcb_change_window_attributes_checked(
        s->xcb, s->xwin, XCB_CW_CURSOR, &cursor));
    if (cursor) xcb_free_cursor(s->xcb, cursor);
    if (!ok) {
        uint32_t none = XCB_NONE;
        xcb_change_window_attributes(s->xcb, s->xwin, XCB_CW_CURSOR, &none);
    }
    xcb_flush(s->xcb);
    owner = host;
    current_mode = ok && cursor ? mode : 0;
    current_revision = revision;
    return ok && current_mode == mode;
}
