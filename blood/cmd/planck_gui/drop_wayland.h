// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#pragma once

// Ignore queued enter/drop events from a previous session, without a roundtrip.
static void pd_wl_ready(void *data, struct wl_callback *cb, uint32_t serial) {
    (void)serial;
    PlanckDrop *d = data;
    wl_callback_destroy(cb);
    d->barrier = NULL;
}

static bool pd_wl_attach(PlanckDrop *d, LinuxShell *s) {
    static const struct wl_callback_listener ready = { .done = pd_wl_ready };
    d->barrier = wl_display_sync(s->wl_dpy);
    return d->barrier && wl_callback_add_listener(d->barrier, &ready, d) == 0;
}

static void pd_wl_leave(PlanckDrop *d) {
    if (d && d->hover) {
        wl_data_offer_destroy(d->hover);
        d->hover = NULL;
        d->result = -4;
    }
}

static void pd_wl_detach(PlanckDrop *d) {
    if (d->barrier) wl_callback_destroy(d->barrier);
    pd_wl_leave(d);
    if (d->fd >= 0) close(d->fd);
    if (d->receiving) wl_data_offer_destroy(d->receiving);
}

// Only the data_device.enter callback can claim an offer. The selection
// callback still takes its own pending offer and never reaches this code.
static void pd_wl_enter(WlClipState *cs, struct wl_surface *surface,
                        uint32_t serial, struct wl_data_offer *id) {
    PlanckDrop *d = cs->owner->planck_drop;
    pd_wl_leave(d);
    if (!id) return;
    bool uri = false;
    for (unsigned i = 0; i < WL_CLIP_PENDING_CAP; ++i) {
        WlClipOffer *p = &cs->pending_offers[i];
        if (p->offer == id) {
            uri = p->has_uri;
            memset(p, 0, sizeof *p);
            break;
        }
    }
    if (!d || d->barrier || d->receiving || d->result > 0 ||
            surface != cs->owner->wl_surf || !uri) {
        wl_data_offer_accept(id, serial, NULL);
        wl_data_offer_destroy(id);
        return;
    }
    d->hover = id;
    d->action = 0;
    if (wl_data_offer_get_version(id) >= WL_DATA_OFFER_SET_ACTIONS_SINCE_VERSION) {
        uint32_t copy = WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
        wl_data_offer_set_actions(id, copy, copy);
    }
    wl_data_offer_accept(id, serial, PD_MIME);
    d->result = -3;
}

static void pd_wl_action(WlClipState *cs, struct wl_data_offer *id, uint32_t action) {
    PlanckDrop *d = cs->owner->planck_drop;
    if (d && d->hover == id) d->action = action;
}

static void pd_wl_drop(PlanckDrop *d) {
    if (!d || !d->hover) return;
    struct wl_data_offer *id = d->hover;
    d->hover = NULL;
    int fds[2];
    bool v3 = wl_data_offer_get_version(id) >= WL_DATA_OFFER_FINISH_SINCE_VERSION;
    if ((v3 && d->action != WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY) || pipe(fds) < 0) {
        wl_data_offer_destroy(id);
        d->result = -1;
        return;
    }
    // Only the reader is nonblocking. File managers may write the whole
    // batch in one call, which can exceed the kernel pipe buffer.
    if (fcntl(fds[0], F_SETFD, FD_CLOEXEC) < 0 || fcntl(fds[1], F_SETFD, FD_CLOEXEC) < 0 ||
            fcntl(fds[0], F_SETFL, O_NONBLOCK) < 0) {
        close(fds[0]);
        close(fds[1]);
        wl_data_offer_destroy(id);
        d->result = -1;
        return;
    }
    d->receiving = id; // A leave after drop must not cancel the transfer.
    d->since = mono_ns();
    d->fd = fds[0];
    d->size = 0;
    d->result = 0;
    wl_data_offer_receive(id, PD_MIME, fds[1]);
    close(fds[1]);
}

static void pd_wl_tick(PlanckDrop *d) {
    if (!d->receiving) return;
    bool ok = false;
    // Probe for EOF even at the exact limit. Never deliver a prefix.
    for (unsigned i = 0; i < 16; ++i) {
        if (mono_ns() - d->since >= PD_TIMEOUT_NS) break;
        uint8_t extra;
        size_t room = PD_LIMIT - d->size;
        ssize_t n = room ? read(d->fd, d->raw + d->size, room) : read(d->fd, &extra, 1);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
        if (!n) { ok = d->size > 0; break; }
        if (n < 0 || !room) break;
        d->size += (size_t)n;
        if (i == 15) return;
    }
    close(d->fd);
    d->fd = -1;
    if (ok && wl_data_offer_get_version(d->receiving) >= WL_DATA_OFFER_FINISH_SINCE_VERSION)
        wl_data_offer_finish(d->receiving);
    wl_data_offer_destroy(d->receiving);
    d->receiving = NULL;
    d->result = ok ? (int32_t)d->size : -1;
}
