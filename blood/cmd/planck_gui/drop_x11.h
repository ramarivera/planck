// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#pragma once

// Only the toolkit pumps X events. Poll our own replies by cookie on UI
// ticks, including during registration and external XdndTypeList lookup.
static const char *const pd_names[] = {
    "XdndAware", "XdndEnter", "XdndPosition", "XdndStatus", "XdndLeave",
    "XdndDrop", "XdndFinished", "XdndSelection", "XdndTypeList",
    "XdndActionCopy", PD_MIME, "_PLANCK_XDND_DATA", "INCR"
};
#define PD_ATOMS (sizeof pd_names / sizeof *pd_names)

static void pd_x11_attach(PlanckDrop *d, LinuxShell *s) {
    d->c = s->xcb;
    d->win = s->xwin;
    static_assert(sizeof d->atoms / sizeof *d->atoms == PD_ATOMS);
    for (unsigned i = 0; i < PD_ATOMS; ++i) {
        const char *name = pd_names[i];
        d->atoms[i] = xcb_intern_atom(d->c, 0, (uint16_t)strlen(name), name).sequence;
    }
    xcb_flush(d->c);
}

static bool pd_reply(PlanckDrop *d, unsigned seq, void **reply) {
    xcb_generic_error_t *error = NULL;
    if (!xcb_poll_for_reply(d->c, seq, reply, &error)) return false;
    free(error);
    return true;
}

static void pd_register(PlanckDrop *d) {
    xcb_atom_t *ids[] = { &d->aware, &d->enter, &d->position, &d->status,
        &d->leave, &d->drop, &d->finished, &d->selection, &d->types,
        &d->copy, &d->uri, &d->property, &d->incr };
    static_assert(sizeof ids / sizeof *ids == PD_ATOMS);
    while (d->next_atom < PD_ATOMS) {
        void *reply = NULL;
        unsigned i = d->next_atom;
        if (!pd_reply(d, d->atoms[i], &reply)) return;
        ++d->next_atom;
        if (!reply) { d->phase = PD_FAILED; return; }
        *ids[i] = ((xcb_intern_atom_reply_t *)reply)->atom;
        free(reply);
    }
    uint32_t version = 5;
    d->registration = xcb_change_property(d->c, XCB_PROP_MODE_REPLACE,
        d->win, d->aware, XCB_ATOM_ATOM, 32, 1, &version).sequence;
    d->phase = PD_IDLE;
    xcb_flush(d->c);
}

static void pd_reply_to(PlanckDrop *d, xcb_window_t source, bool finish, bool ok) {
    xcb_client_message_event_t e = {0};
    e.response_type = XCB_CLIENT_MESSAGE;
    e.format = 32;
    e.window = source;
    e.type = finish ? d->finished : d->status;
    e.data.data32[0] = d->win;
    if (!finish || d->version >= 5) {
        e.data.data32[1] = (finish ? 0u : 2u) | (unsigned)ok;
        if (ok) e.data.data32[finish ? 2 : 4] = d->copy;
    }
    xcb_send_event(d->c, 0, source, XCB_EVENT_MASK_NO_EVENT, (const char *)&e);
    xcb_flush(d->c);
}

static void pd_end(PlanckDrop *d, bool dropped, bool ok) {
    if (d->query) xcb_discard_reply(d->c, d->query);
    if (d->requestor) xcb_destroy_window(d->c, d->requestor);
    if (dropped) pd_reply_to(d, d->source, true, ok);
    d->query = 0;
    d->requestor = d->source = d->owner = XCB_NONE;
    d->accepted = d->offered = d->positioned = d->incremental = false;
    d->phase = PD_IDLE;
    d->result = ok ? (int32_t)d->size : dropped ? -1 : -4;
    if (!ok) d->size = 0;
}

static void pd_x11_detach(PlanckDrop *d) {
    if (d->source) pd_end(d, !!d->requestor, false);
    for (unsigned i = d->next_atom; i < PD_ATOMS; ++i)
        xcb_discard_reply(d->c, d->atoms[i]);
    if (d->registration) xcb_delete_property(d->c, d->win, d->aware);
    xcb_flush(d->c);
}

static bool pd_has(const uint32_t *ids, uint32_t n, uint32_t uri) {
    for (uint32_t i = 0; i < n; ++i)
        if (ids[i] == uri) return true;
    return false;
}

static void pd_status(PlanckDrop *d) {
    if (!d->positioned || d->phase != PD_READY) return;
    bool ok = d->offered && d->owner && d->requested == d->copy;
    if (ok != d->accepted) d->result = ok ? -3 : -4;
    d->accepted = ok;
    pd_reply_to(d, d->source, false, ok);
}

static void pd_check_owner(PlanckDrop *d) {
    d->phase = d->requestor ? PD_VERIFY : PD_OWNER;
    d->query = xcb_get_selection_owner(d->c, d->selection).sequence;
    xcb_flush(d->c);
}

static void pd_read(PlanckDrop *d) {
    d->phase = PD_PROPERTY;
    d->query = xcb_get_property(d->c, 0, d->requestor, d->property,
        XCB_GET_PROPERTY_TYPE_ANY, 0, PD_LIMIT / 4).sequence;
    xcb_flush(d->c);
}

static void pd_property(PlanckDrop *d, xcb_get_property_reply_t *r) {
    if (!r || r->bytes_after) { pd_end(d, true, false); return; }
    if (!d->incremental && r->type == d->incr && r->format == 32 && r->value_len == 1 &&
            *(uint32_t *)xcb_get_property_value(r) <= PD_LIMIT) {
        d->incremental = true;
    } else {
        if (r->type != d->uri || r->format != 8 || r->value_len > PD_LIMIT - d->size) {
            pd_end(d, true, false);
            return;
        }
        memcpy(d->raw + d->size, xcb_get_property_value(r), r->value_len);
        d->size += r->value_len;
        if (!d->incremental || !r->value_len) {
            xcb_delete_property(d->c, d->requestor, d->property);
            if (d->size) pd_check_owner(d);
            else pd_end(d, true, false);
            return;
        }
    }
    // Acknowledge only after entering the state that accepts the next chunk.
    d->phase = PD_CHUNK;
    xcb_delete_property(d->c, d->requestor, d->property);
    xcb_flush(d->c);
}

static void pd_x11_tick(PlanckDrop *d) {
    if (xcb_connection_has_error(d->c)) { d->phase = PD_FAILED; return; }
    if (d->phase == PD_INIT) { pd_register(d); return; }
    if (d->source && mono_ns() - d->since >= (d->requestor ? PD_TIMEOUT_NS : 60000000000ULL)) {
        pd_end(d, !!d->requestor, false);
        return;
    }
    void *reply = NULL;
    if (!d->query || !pd_reply(d, d->query, &reply)) return;
    d->query = 0;
    if (d->phase == PD_LIST) {
        xcb_get_property_reply_t *r = reply;
        d->offered = r && r->type == XCB_ATOM_ATOM && r->format == 32 &&
            !r->bytes_after && r->value_len <= PD_TYPES &&
            pd_has(xcb_get_property_value(r), r->value_len, d->uri);
        pd_check_owner(d);
    } else if (d->phase == PD_PROPERTY) {
        pd_property(d, reply);
    } else {
        xcb_get_selection_owner_reply_t *r = reply;
        if (d->phase == PD_VERIFY) pd_end(d, true, r && r->owner == d->owner);
        else {
            d->owner = r ? r->owner : XCB_NONE;
            d->phase = PD_READY;
            pd_status(d);
        }
    }
    free(reply);
}

static void pd_start(PlanckDrop *d) {
    if (!d->accepted) { pd_end(d, true, false); return; }
    // A fresh unmapped requestor isolates late writes from earlier transfers.
    xcb_window_t w = xcb_generate_id(d->c);
    if (w == UINT32_MAX) { pd_end(d, true, false); return; }
    uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_create_window(d->c, 0, w, d->win, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY,
        XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, &mask);
    d->requestor = w;
    d->phase = PD_NOTIFY;
    xcb_convert_selection(d->c, w, d->selection, d->uri, d->property, d->time);
    xcb_flush(d->c);
}

static bool pd_x11_event(PlanckDrop *d, const xcb_generic_event_t *ev) {
    if (!d || !d->registration || (int32_t)(ev->full_sequence - d->registration) < 0) return false;
    unsigned type = ev->response_type & 127;
    if (type == XCB_PROPERTY_NOTIFY && d->phase == PD_CHUNK) {
        const xcb_property_notify_event_t *e = (const void *)ev;
        if (e->window != d->requestor || e->atom != d->property ||
                e->state != XCB_PROPERTY_NEW_VALUE) return false;
        pd_read(d);
        return true;
    }
    if (type == XCB_SELECTION_NOTIFY && d->phase == PD_NOTIFY) {
        const xcb_selection_notify_event_t *e = (const void *)ev;
        if (e->requestor != d->requestor || e->selection != d->selection ||
                e->target != d->uri || e->time != d->time) return false;
        if (e->property == d->property) pd_read(d);
        else pd_end(d, true, false);
        return true;
    }
    if (type != XCB_CLIENT_MESSAGE) return false;
    const xcb_client_message_event_t *e = (const void *)ev;
    const uint32_t *m = e->data.data32;
    if (e->format != 32 || e->window != d->win || !m[0]) return false;
    if (d->requestor || d->result > 0) {
        if (e->type == d->position) pd_reply_to(d, m[0], false, false);
        return e->type == d->position || e->type == d->enter;
    }
    if (e->type == d->enter) {
        if (d->source) pd_end(d, false, false);
        d->source = m[0];
        d->since = mono_ns();
        d->version = m[1] >> 24;
        if (d->version < 3 || d->version > 5) d->phase = PD_READY;
        else if (m[1] & 1) {
            d->phase = PD_LIST;
            d->query = xcb_get_property(d->c, 0, d->source, d->types, XCB_ATOM_ATOM,
                0, PD_TYPES).sequence;
            xcb_flush(d->c);
        } else {
            d->offered = pd_has(m + 2, 3, d->uri);
            pd_check_owner(d);
        }
        return true;
    }
    if (m[0] != d->source) return false;
    if (e->type == d->leave) pd_end(d, false, false);
    else if (e->type == d->position) {
        d->since = mono_ns();
        d->positioned = true;
        d->requested = m[4];
        pd_status(d);
    } else if (e->type == d->drop) {
        d->time = m[2];
        d->since = mono_ns();
        pd_start(d);
    } else return false;
    return true;
}
