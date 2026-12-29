// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the pinned Linux shell, after the Wayland data-device definitions.
// All state belongs to the borrowed window. Never retain the caller's slice.
#pragma once

#define PD_MIME "text/uri-list"
enum { PD_LIMIT = 1024 * 1024, PD_TYPES = 128 };
#define PD_TIMEOUT_NS 5000000000ULL

typedef struct PlanckDrop {
    uint8_t raw[PD_LIMIT];
    size_t size;
    int32_t result;
    uint64_t since;

    struct wl_callback *barrier;
    struct wl_data_offer *hover, *receiving;
    uint32_t action;
    int fd;

    xcb_connection_t *c;
    xcb_window_t win, source, owner, requestor;
    xcb_atom_t aware, enter, position, status, leave, drop, finished;
    xcb_atom_t selection, types, copy, uri, property, incr;
    uint32_t version, time;
    unsigned registration, query;
    unsigned atoms[13], next_atom;
    enum { PD_INIT, PD_IDLE, PD_LIST, PD_OWNER, PD_READY, PD_NOTIFY,
           PD_PROPERTY, PD_CHUNK, PD_VERIFY, PD_FAILED } phase;
    bool offered, positioned, accepted, incremental;
    uint32_t requested;
} PlanckDrop;

#include "drop_wayland.h"
#include "drop_x11.h"

static void pd_disable(LinuxShell *s) {
    PlanckDrop *d = s->planck_drop;
    if (!d) return;
    if (d->c) pd_x11_detach(d);
    else pd_wl_detach(d);
    free(d);
    s->planck_drop = NULL;
}

int32_t planck_gui_drop(uint64_t host, int32_t enable, uint8_t *out, size_t cap) {
    BORROW_SHELL(s, host);
    if (!s) return enable ? -2 : 0;
    if (!enable || s->dead) {
        pd_disable(s);
        return enable ? -2 : 0;
    }
    PlanckDrop *d = s->planck_drop;
    if (!d) {
        if (s->kind == UI_SURFACE_WAYLAND) {
            WlClipState *cs = wl_clip_find(s);
            if (!cs || !cs->dev || !s->wl_surf || !s->wl_dpy) return -2;
        } else if (s->kind != UI_SURFACE_XCB || !s->xcb || !s->xwin) return -2;
        d = calloc(1, sizeof *d);
        if (!d) return -2;
        s->planck_drop = d;
        d->fd = -1;
        if (s->kind == UI_SURFACE_XCB) pd_x11_attach(d, s);
        else if (!pd_wl_attach(d, s)) {
            pd_disable(s);
            return -2;
        }
    }
    if (d->c) pd_x11_tick(d);
    else pd_wl_tick(d);
    if (d->phase == PD_FAILED) return -2;
    int32_t result = d->result;
    d->result = 0;
    if (result > 0) {
        d->size = 0;
        if (!out || (size_t)result > cap) return -1;
        memcpy(out, d->raw, (size_t)result);
    }
    return result;
}
