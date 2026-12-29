// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// The parts of org.freedesktop.portal.GlobalShortcuts that hotkey_portal_linux.c uses, on a
// private test bus. It answers from its own thread, as the desktop does.
#pragma once
#include <assert.h>
#include <dbus/dbus.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define FAKE_PATH "/org/freedesktop/portal/desktop"
#define FAKE_SESSION FAKE_PATH "/session/test/planck_shortcuts"

static struct {
    DBusConnection *bus;
    pthread_t thread;
    atomic_bool stop, decline, refuse;
    atomic_int created, closed, bound;
    pthread_mutex_t mu;
    char client[64], app[64], parent[64], keys[256]; // guarded by mu
} fake = { .mu = PTHREAD_MUTEX_INITIALIZER };

static void fake_open(DBusMessageIter *dict, const char *key, const char *type, DBusMessageIter *entry, DBusMessageIter *value) {
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, entry);
    dbus_message_iter_append_basic(entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(entry, DBUS_TYPE_VARIANT, type, value);
}

static void fake_close(DBusMessageIter *dict, DBusMessageIter *entry, DBusMessageIter *value) {
    dbus_message_iter_close_container(entry, value);
    dbus_message_iter_close_container(dict, entry);
}

// Lists the bound keys as the desktop shows them. FAKE_UNBOUND stays without any, and the user
// always turns FAKE_DECLINED down.
#define FAKE_UNBOUND "CTRL+F4"
#define FAKE_DECLINED "CTRL+F5"
static void fake_list(DBusMessageIter *to) {
    DBusMessageIter list, item, props, entry, value;
    char keys[sizeof fake.keys], *rest = keys;
    dbus_message_iter_open_container(to, DBUS_TYPE_ARRAY, "(sa{sv})", &list);
    pthread_mutex_lock(&fake.mu);
    strcpy(keys, fake.keys);
    pthread_mutex_unlock(&fake.mu);
    for (const char *id; (id = strtok_r(rest, ";", &rest));) {
        const char *shown = strcmp(id, FAKE_UNBOUND) ? id : "";
        if (!strcmp(id, FAKE_DECLINED)) continue;
        dbus_message_iter_open_container(&list, DBUS_TYPE_STRUCT, NULL, &item);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &id);
        dbus_message_iter_open_container(&item, DBUS_TYPE_ARRAY, "{sv}", &props);
        fake_open(&props, "trigger_description", "s", &entry, &value);
        dbus_message_iter_append_basic(&value, DBUS_TYPE_STRING, &shown);
        fake_close(&props, &entry, &value);
        dbus_message_iter_close_container(&item, &props);
        dbus_message_iter_close_container(&list, &item);
    }
    dbus_message_iter_close_container(to, &list);
}

static void fake_respond(const char *client, const char *path, bool session) {
    DBusMessage *s = dbus_message_new_signal(path, "org.freedesktop.portal.Request", "Response");
    DBusMessageIter args, dict, entry, value;
    dbus_uint32_t code = atomic_load(&fake.decline) ? 1 : 0;
    dbus_message_set_destination(s, client);
    dbus_message_iter_init_append(s, &args);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_UINT32, &code);
    dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &dict);
    if (session && !code) {
        const char *handle = FAKE_SESSION;
        fake_open(&dict, "session_handle", "s", &entry, &value);
        dbus_message_iter_append_basic(&value, DBUS_TYPE_STRING, &handle);
        fake_close(&dict, &entry, &value);
    } else if (!code) {
        fake_open(&dict, "shortcuts", "a(sa{sv})", &entry, &value);
        fake_list(&value);
        fake_close(&dict, &entry, &value);
    }
    dbus_message_iter_close_container(&args, &dict);
    dbus_connection_send(fake.bus, s, NULL);
    dbus_message_unref(s);
}

// The handle_token of a request's options, which `at` points to.
static const char *fake_token(DBusMessageIter at) {
    DBusMessageIter dict, entry, value;
    const char *key, *token = "none";
    dbus_message_iter_recurse(&at, &dict);
    for (; dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&dict)) {
        dbus_message_iter_recurse(&dict, &entry);
        dbus_message_iter_get_basic(&entry, &key);
        if (strcmp(key, "handle_token")) continue;
        dbus_message_iter_next(&entry);
        dbus_message_iter_recurse(&entry, &value);
        dbus_message_iter_get_basic(&value, &token);
    }
    return token;
}

static void fake_request(DBusMessage *m, DBusMessageIter options, bool session) {
    char path[256], client[64];
    snprintf(client, sizeof client, "%s", dbus_message_get_sender(m));
    char clean[64];
    snprintf(clean, sizeof clean, "%s", client + 1);
    for (char *c = clean; *c; c++) if (*c == '.') *c = '_';
    snprintf(path, sizeof path, FAKE_PATH "/request/%s/%s", clean, fake_token(options));
    const char *handle = path;
    // Answer before the method returns: a client must not lose that signal.
    fake_respond(client, path, session);
    DBusMessage *r = dbus_message_new_method_return(m);
    dbus_message_append_args(r, DBUS_TYPE_OBJECT_PATH, &handle, DBUS_TYPE_INVALID);
    dbus_connection_send(fake.bus, r, NULL);
    dbus_message_unref(r);
}

static void fake_call(DBusMessage *m) {
    const char *name = dbus_message_get_member(m);
    DBusMessageIter args;
    dbus_message_iter_init(m, &args);
    if (!strcmp(name, "Register")) {
        const char *id;
        dbus_message_iter_get_basic(&args, &id);
        pthread_mutex_lock(&fake.mu);
        snprintf(fake.app, sizeof fake.app, "%s", id);
        pthread_mutex_unlock(&fake.mu);
    } else if (!strcmp(name, "Get")) {
        DBusMessage *r = dbus_message_new_method_return(m);
        DBusMessageIter out, value;
        dbus_uint32_t version = 1;
        dbus_message_iter_init_append(r, &out);
        dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "u", &value);
        dbus_message_iter_append_basic(&value, DBUS_TYPE_UINT32, &version);
        dbus_message_iter_close_container(&out, &value);
        dbus_connection_send(fake.bus, r, NULL);
        dbus_message_unref(r);
        return;
    } else if (!strcmp(name, "CreateSession")) {
        if (atomic_load(&fake.refuse)) {
            DBusMessage *e = dbus_message_new_error(m, "org.freedesktop.portal.Error.NotAllowed", "An app id is required");
            dbus_connection_send(fake.bus, e, NULL);
            dbus_message_unref(e);
            return;
        }
        atomic_fetch_add(&fake.created, 1);
        fake_request(m, args, true);
        return;
    } else if (!strcmp(name, "BindShortcuts")) {
        DBusMessageIter list, item, props, entry, value;
        const char *session, *id, *parent, *key, *trigger;
        dbus_message_iter_get_basic(&args, &session);
        assert(!strcmp(session, FAKE_SESSION));
        dbus_message_iter_next(&args);
        pthread_mutex_lock(&fake.mu);
        fake.keys[0] = 0;
        dbus_message_iter_recurse(&args, &list);
        for (; dbus_message_iter_get_arg_type(&list) == DBUS_TYPE_STRUCT; dbus_message_iter_next(&list)) {
            dbus_message_iter_recurse(&list, &item);
            dbus_message_iter_get_basic(&item, &id);
            dbus_message_iter_next(&item);
            dbus_message_iter_recurse(&item, &props);
            for (; dbus_message_iter_get_arg_type(&props) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&props)) {
                dbus_message_iter_recurse(&props, &entry);
                dbus_message_iter_get_basic(&entry, &key);
                dbus_message_iter_next(&entry);
                dbus_message_iter_recurse(&entry, &value);
                dbus_message_iter_get_basic(&value, &trigger);
                assert(!strcmp(trigger, id));
            }
            strcat(strcat(fake.keys, id), ";");
        }
        dbus_message_iter_next(&args);
        dbus_message_iter_get_basic(&args, &parent);
        snprintf(fake.parent, sizeof fake.parent, "%s", parent);
        snprintf(fake.client, sizeof fake.client, "%s", dbus_message_get_sender(m));
        pthread_mutex_unlock(&fake.mu);
        dbus_message_iter_next(&args);
        fake_request(m, args, false);
        atomic_fetch_add(&fake.bound, 1);
        return;
    } else if (!strcmp(name, "Close")) {
        atomic_fetch_add(&fake.closed, 1);
    }
    DBusMessage *r = dbus_message_new_method_return(m);
    dbus_connection_send(fake.bus, r, NULL);
    dbus_message_unref(r);
}

static void *fake_serve(void *unused) {
    (void)unused;
    while (!atomic_load(&fake.stop) && dbus_connection_read_write(fake.bus, 20)) {
        DBusMessage *m;
        while ((m = dbus_connection_pop_message(fake.bus))) {
            if (dbus_message_get_type(m) == DBUS_MESSAGE_TYPE_METHOD_CALL) fake_call(m);
            dbus_message_unref(m);
        }
    }
    return NULL;
}

static void fake_start(void) {
    dbus_threads_init_default();
    fake.bus = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
    assert(fake.bus);
    assert(dbus_bus_request_name(fake.bus, "org.freedesktop.portal.Desktop", 0, NULL) == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER);
    assert(!pthread_create(&fake.thread, NULL, fake_serve, NULL));
}

static void fake_stop(void) {
    atomic_store(&fake.stop, true);
    pthread_join(fake.thread, NULL);
    dbus_connection_close(fake.bus);
    dbus_connection_unref(fake.bus);
}

// The user pressed a shortcut bound in `session`.
static void fake_press(const char *session, const char *id) {
    DBusMessage *s = dbus_message_new_signal(FAKE_PATH, "org.freedesktop.portal.GlobalShortcuts", "Activated");
    dbus_uint64_t at = 1;
    DBusMessageIter args, options;
    pthread_mutex_lock(&fake.mu);
    dbus_message_set_destination(s, fake.client);
    pthread_mutex_unlock(&fake.mu);
    dbus_message_iter_init_append(s, &args);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_OBJECT_PATH, &session);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &id);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_UINT64, &at);
    dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &options);
    dbus_message_iter_close_container(&args, &options);
    dbus_connection_send(fake.bus, s, NULL);
    dbus_connection_flush(fake.bus);
    dbus_message_unref(s);
}
