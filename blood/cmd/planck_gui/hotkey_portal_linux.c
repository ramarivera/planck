// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
//
// Ported from third_party/mygo/internal/linux/hotkey_portal.go and portal.go:
//
// MIT License
//
// Copyright (c) 2026 MyGo contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

// Wayland lets apps grab no keys. The desktop binds them for apps that ask its GlobalShortcuts
// portal, in a session. A session binds its shortcuts once, so a change replaces it with a new
// one that binds them all. Desktops remember the keys the user picks for each shortcut id, here
// the trigger we prefer, and may ask the user to confirm new ones.
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "hotkey_portal_linux.h"

#include <dbus/dbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PORTAL    "org.freedesktop.portal.Desktop"
#define PATH      "/org/freedesktop/portal/desktop"
#define SHORTCUTS "org.freedesktop.portal.GlobalShortcuts"
#define REQUEST   "org.freedesktop.portal.Request"
#define SESSION   "org.freedesktop.portal.Session"
// The desktop entry scripts/install-linux.sh installs. Portals know an unsandboxed app by it.
#define APP_ID    "planck"

enum { KEYS = 8, CALL_MS = 3000 };

typedef struct {
    uint32_t id;
    char     trigger[64];
    bool     settled; // the desktop has answered for it
    bool     refused; // the app hasn't heard yet that it was declined
} Key;

struct PlanckHotkeyPortal {
    DBusConnection *bus;
    char            parent[32];
    Key             keys[KEYS];
    unsigned        count;
    unsigned        token;
    char            session[256]; // the session the keys are bound in
    char            request[256]; // the request whose Response we wait for
    enum { IDLE, CREATING, BINDING } phase;
    bool            stale; // the keys changed while the desktop was binding them
};

static void complain(const char *what, const char *why) {
    fprintf(stderr, "planck-client: desktop shortcuts: %s: %s\n", what, why);
}

// NULL after complaining, unless quiet. Takes the message.
static DBusMessage *call(PlanckHotkeyPortal *p, DBusMessage *m, bool quiet) {
    if (!m) return NULL;
    DBusError e = DBUS_ERROR_INIT;
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(p->bus, m, CALL_MS, &e);
    if (!reply && !quiet) {
        complain(dbus_message_get_member(m), dbus_error_has_name(&e, "org.freedesktop.portal.Error.NotAllowed")
            ? "the app must be installed, with its desktop entry " APP_ID ".desktop"
            : e.message ? e.message : "no reply");
    }
    dbus_error_free(&e);
    dbus_message_unref(m);
    return reply;
}

static DBusMessage *method(const char *path, const char *iface, const char *name) {
    return dbus_message_new_method_call(PORTAL, path, iface, name);
}

static void open_entry(DBusMessageIter *dict, const char *key, const char *type,
                       DBusMessageIter *entry, DBusMessageIter *value) {
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, entry);
    dbus_message_iter_append_basic(entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(entry, DBUS_TYPE_VARIANT, type, value);
}

static void close_entry(DBusMessageIter *dict, DBusMessageIter *entry, DBusMessageIter *value) {
    dbus_message_iter_close_container(entry, value);
    dbus_message_iter_close_container(dict, entry);
}

static void put_str(DBusMessageIter *dict, const char *key, const char *text) {
    DBusMessageIter entry, value;
    open_entry(dict, key, "s", &entry, &value);
    dbus_message_iter_append_basic(&value, DBUS_TYPE_STRING, &text);
    close_entry(dict, &entry, &value);
}

// The a(sa{sv}) that describes the shortcuts, in the order they were registered.
static void put_keys(const PlanckHotkeyPortal *p, DBusMessageIter *to) {
    DBusMessageIter list, item, props;
    dbus_message_iter_open_container(to, DBUS_TYPE_ARRAY, "(sa{sv})", &list);
    for (unsigned i = 0; i < p->count; i++) {
        const char *trigger = p->keys[i].trigger;
        dbus_message_iter_open_container(&list, DBUS_TYPE_STRUCT, NULL, &item);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &trigger);
        dbus_message_iter_open_container(&item, DBUS_TYPE_ARRAY, "{sv}", &props);
        put_str(&props, "description", trigger);
        put_str(&props, "preferred_trigger", trigger);
        dbus_message_iter_close_container(&item, &props);
        dbus_message_iter_close_container(&list, &item);
    }
    dbus_message_iter_close_container(to, &list);
}

// Appends the token a request's reply comes under, then sends it. The desktop answers with a
// Response signal, which may arrive before this returns and waits in the queue.
static bool request(PlanckHotkeyPortal *p, DBusMessage *m, DBusMessageIter *args, DBusMessageIter *options) {
    char token[32];
    snprintf(token, sizeof token, "planck%u", ++p->token);
    put_str(options, "handle_token", token);
    dbus_message_iter_close_container(args, options);
    DBusMessage *reply = call(p, m, false);
    if (!reply) return false;
    const char *path = NULL;
    bool ok = dbus_message_get_args(reply, NULL, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID)
        && strlen(path) < sizeof p->request;
    if (ok) strcpy(p->request, path);
    dbus_message_unref(reply);
    return ok;
}

static void close_session(PlanckHotkeyPortal *p) {
    if (!p->session[0]) return;
    DBusMessage *reply = call(p, method(p->session, SESSION, "Close"), true);
    if (reply) dbus_message_unref(reply);
    p->session[0] = 0;
}

// Replaces the session with one that binds the keys. A session on its way binds them once it is
// created.
static bool sync_keys(PlanckHotkeyPortal *p) {
    if (p->phase != IDLE) {
        p->stale = true;
        return true;
    }
    p->stale = false;
    close_session(p);
    if (!p->count) return true;
    DBusMessage *m = method(PATH, SHORTCUTS, "CreateSession");
    if (!m) return false;
    DBusMessageIter args, options, entry, value;
    dbus_message_iter_init_append(m, &args);
    dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &options);
    // KDE names the shortcuts of apps it can't identify after this token, so it never changes.
    put_str(&options, "session_handle_token", "planck_shortcuts");
    // KDE Plasma 5 binds the keys given here, as drafts of the portal had it.
    open_entry(&options, "shortcuts", "a(sa{sv})", &entry, &value);
    put_keys(p, &value);
    close_entry(&options, &entry, &value);
    if (!request(p, m, &args, &options)) return false;
    p->phase = CREATING;
    return true;
}

static bool bind_keys(PlanckHotkeyPortal *p) {
    DBusMessage *m = method(PATH, SHORTCUTS, "BindShortcuts");
    if (!m) return false;
    const char *session = p->session, *parent = p->parent;
    DBusMessageIter args, options;
    dbus_message_iter_init_append(m, &args);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_OBJECT_PATH, &session);
    put_keys(p, &args);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &parent);
    dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &options);
    return request(p, m, &args, &options);
}

// Finds key in an a{sv} and leaves value at what its variant holds.
static bool lookup(DBusMessageIter dict, const char *key, DBusMessageIter *value) {
    if (dbus_message_iter_get_arg_type(&dict) != DBUS_TYPE_ARRAY) return false;
    DBusMessageIter at, entry;
    dbus_message_iter_recurse(&dict, &at);
    for (; dbus_message_iter_get_arg_type(&at) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&at)) {
        const char *name;
        dbus_message_iter_recurse(&at, &entry);
        if (dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_STRING) return false;
        dbus_message_iter_get_basic(&entry, &name);
        dbus_message_iter_next(&entry);
        if (strcmp(name, key) || dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_VARIANT) continue;
        dbus_message_iter_recurse(&entry, value);
        return true;
    }
    return false;
}

static const char *text(DBusMessageIter *at) {
    int type = dbus_message_iter_get_arg_type(at);
    const char *s = "";
    if (type == DBUS_TYPE_STRING || type == DBUS_TYPE_OBJECT_PATH) dbus_message_iter_get_basic(at, &s);
    return s;
}

// What the desktop answered, results being its a{sv}, or NULL when it declined. A key left out of
// its list was declined too. One listed without keys stays registered: some desktops leave it to
// the user to bind those.
static void judge(PlanckHotkeyPortal *p, const DBusMessageIter *results) {
    DBusMessageIter list;
    if (p->stale) return; // the next session asks again
    bool listed = results && lookup(*results, "shortcuts", &list) && dbus_message_iter_get_arg_type(&list) == DBUS_TYPE_ARRAY;
    for (unsigned i = 0; i < p->count; i++) {
        Key *key = &p->keys[i];
        bool found = false, bound = false;
        DBusMessageIter at, item, keys;
        if (listed) dbus_message_iter_recurse(&list, &at);
        for (; listed && dbus_message_iter_get_arg_type(&at) == DBUS_TYPE_STRUCT; dbus_message_iter_next(&at)) {
            dbus_message_iter_recurse(&at, &item);
            if (strcmp(text(&item), key->trigger)) continue;
            found = true;
            bound = dbus_message_iter_next(&item) && lookup(item, "trigger_description", &keys) && *text(&keys);
        }
        if (!bound) complain(key->trigger, "the desktop bound no keys to it");
        if (!found && (listed || !results) && !key->settled) key->refused = true;
        key->settled = true;
    }
}

static void on_response(PlanckHotkeyPortal *p, DBusMessage *m) {
    if (p->phase == IDLE || !dbus_message_has_path(m, p->request)) return;
    dbus_uint32_t code = 2;
    DBusMessageIter args, value;
    if (dbus_message_iter_init(m, &args) && dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_UINT32) {
        dbus_message_iter_get_basic(&args, &code);
        dbus_message_iter_next(&args);
    }
    bool created = p->phase == CREATING;
    p->phase = IDLE;
    p->request[0] = 0;
    if (code) {
        complain(created ? "CreateSession" : "BindShortcuts", "the desktop or the user declined");
        judge(p, NULL);
    } else if (!created) {
        judge(p, &args);
    } else {
        const char *session = lookup(args, "session_handle", &value) ? text(&value) : "";
        if (!*session || strlen(session) >= sizeof p->session) {
            complain("CreateSession", "the desktop named no session");
            judge(p, NULL);
            return;
        }
        strcpy(p->session, session);
        p->stale = false; // this binds the keys as they are now
        if (!p->count) close_session(p);
        else if (bind_keys(p)) p->phase = BINDING;
        else judge(p, NULL);
    }
    if (p->phase == IDLE && p->stale) (void)sync_keys(p);
}

static uint32_t on_activated(const PlanckHotkeyPortal *p, DBusMessage *m) {
    const char *session, *trigger;
    if (!p->session[0] || !dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &session,
                                                  DBUS_TYPE_STRING, &trigger, DBUS_TYPE_INVALID)
        || strcmp(session, p->session)) return 0;
    for (unsigned i = 0; i < p->count; i++) {
        if (!strcmp(p->keys[i].trigger, trigger)) return p->keys[i].id;
    }
    return 0;
}

static bool offered(PlanckHotkeyPortal *p) {
    const char *iface = SHORTCUTS, *name = "version";
    DBusMessage *m = method(PATH, "org.freedesktop.DBus.Properties", "Get");
    if (!m || !dbus_message_append_args(m, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID)) return false;
    DBusMessage *reply = call(p, m, true);
    if (!reply) return false;
    DBusMessageIter at, value;
    dbus_uint32_t version = 0;
    if (dbus_message_iter_init(reply, &at) && dbus_message_iter_get_arg_type(&at) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&at, &value);
        if (dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_UINT32) dbus_message_iter_get_basic(&value, &version);
    }
    dbus_message_unref(reply);
    return version != 0;
}

// Portals take the app's id before any other call, from those they can't identify themselves.
// Older ones don't have this, and it fails when the desktop entry isn't installed.
static void introduce(PlanckHotkeyPortal *p) {
    const char *id = APP_ID;
    DBusMessage *m = method(PATH, "org.freedesktop.host.portal.Registry", "Register");
    if (!m) return;
    DBusMessageIter args, options;
    dbus_message_iter_init_append(m, &args);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &id);
    dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &options);
    dbus_message_iter_close_container(&args, &options);
    DBusMessage *reply = call(p, m, true);
    if (reply) dbus_message_unref(reply);
}

PlanckHotkeyPortal *planck_hotkey_portal_open(const char *parent) {
    PlanckHotkeyPortal *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    snprintf(p->parent, sizeof p->parent, "%s", parent);
    // A connection of our own: the screen capture and input portals block on theirs.
    dbus_threads_init_default();
    p->bus = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
    if (p->bus) {
        dbus_connection_set_exit_on_disconnect(p->bus, FALSE);
        introduce(p);
        if (offered(p)) {
            dbus_bus_add_match(p->bus, "type='signal',sender='" PORTAL "',interface='" REQUEST "',member='Response'", NULL);
            dbus_bus_add_match(p->bus, "type='signal',sender='" PORTAL "',interface='" SHORTCUTS "',member='Activated'", NULL);
            dbus_connection_flush(p->bus);
            return p;
        }
    }
    planck_hotkey_portal_close(p);
    return NULL;
}

bool planck_hotkey_portal_bind(PlanckHotkeyPortal *p, uint32_t id, const char *trigger) {
    if (p->count == KEYS || strlen(trigger) >= sizeof p->keys[0].trigger || !dbus_connection_get_is_connected(p->bus)) return false;
    Key *key = &p->keys[p->count++];
    *key = (Key){ .id = id };
    strcpy(key->trigger, trigger);
    if (sync_keys(p)) return true;
    p->count--;
    (void)sync_keys(p); // the others lost their session to this one
    return false;
}

bool planck_hotkey_portal_unbind(PlanckHotkeyPortal *p, uint32_t id) {
    for (unsigned i = 0; i < p->count; i++) {
        if (p->keys[i].id != id) continue;
        memmove(&p->keys[i], &p->keys[i + 1], (--p->count - i) * sizeof p->keys[0]);
        (void)sync_keys(p);
        return true;
    }
    return false;
}

int32_t planck_hotkey_portal_next(PlanckHotkeyPortal *p) {
    uint32_t id = 0;
    DBusMessage *m;
    if (dbus_connection_read_write(p->bus, 0)) while (!id && (m = dbus_connection_pop_message(p->bus))) {
        if (dbus_message_is_signal(m, REQUEST, "Response")) on_response(p, m);
        else if (dbus_message_is_signal(m, SHORTCUTS, "Activated")) id = on_activated(p, m);
        dbus_message_unref(m);
    }
    for (unsigned i = 0; !id && i < p->count; i++) {
        if (!p->keys[i].refused) continue;
        p->keys[i].refused = false;
        return -(int32_t)p->keys[i].id;
    }
    return (int32_t)id;
}

void planck_hotkey_portal_close(PlanckHotkeyPortal *p) {
    if (!p) return;
    // The desktop ends the session of a client that leaves the bus.
    if (p->bus) {
        dbus_connection_close(p->bus);
        dbus_connection_unref(p->bus);
    }
    free(p);
}
