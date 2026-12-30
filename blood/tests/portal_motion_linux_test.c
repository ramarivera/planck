// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// What the settings portal's answers mean. The answers are made here: no desktop and no bus. From the
// repository root: cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $(pkg-config --cflags dbus-1)
//   -o "$OUT" blood/tests/portal_motion_linux_test.c -ldbus-1 && "$OUT"
#include "../pkg/capture_linux/portal_motion_shim.c"
#include <assert.h>
#include <stdlib.h>

typedef struct { const char *ns, *key; int type; dbus_uint32_t v; } Setting;

// One namespace per setting, as a portal may send them.
static int32_t answer(const Setting *all, int n) {
    DBusMessage *m = dbus_message_new(DBUS_MESSAGE_TYPE_METHOD_RETURN);
    DBusMessageIter it, spaces, space, keys, entry, value;
    dbus_message_iter_init_append(m, &it);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sa{sv}}", &spaces);
    for (int i = 0; i < n; i++) {
        const char type[2] = {(char)all[i].type, 0};
        dbus_message_iter_open_container(&spaces, DBUS_TYPE_DICT_ENTRY, NULL, &space);
        dbus_message_iter_append_basic(&space, DBUS_TYPE_STRING, &all[i].ns);
        dbus_message_iter_open_container(&space, DBUS_TYPE_ARRAY, "{sv}", &keys);
        dbus_message_iter_open_container(&keys, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &all[i].key);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, type, &value);
        dbus_message_iter_append_basic(&value, all[i].type, &all[i].v);
        dbus_message_iter_close_container(&entry, &value);
        dbus_message_iter_close_container(&keys, &entry);
        dbus_message_iter_close_container(&space, &keys);
        dbus_message_iter_close_container(&spaces, &space);
    }
    dbus_message_iter_close_container(&it, &spaces);
    int32_t out = wants_less_motion(m);
    dbus_message_unref(m);
    return out;
}

int main(void) {
    const Setting less = {APPEARANCE, "reduced-motion", DBUS_TYPE_UINT32, 1}, any = {APPEARANCE, "reduced-motion", DBUS_TYPE_UINT32, 0};
    const Setting on = {GNOME, "enable-animations", DBUS_TYPE_BOOLEAN, 1}, off = {GNOME, "enable-animations", DBUS_TYPE_BOOLEAN, 0};
    const Setting scheme = {APPEARANCE, "color-scheme", DBUS_TYPE_UINT32, 1}, odd = {APPEARANCE, "reduced-motion", DBUS_TYPE_INT32, 1};
    assert(answer(NULL, 0) == 0);
    assert(answer(&less, 1) == 1 && answer(&any, 1) == 0 && answer(&on, 1) == 0 && answer(&off, 1) == 1);
    assert(answer((Setting[]){scheme, less}, 2) == 1 && answer((Setting[]){on, less}, 2) == 1);
    assert(answer((Setting[]){any, off}, 2) == 1 && answer((Setting[]){any, on}, 2) == 0);
    // Another type or shape is no answer to go by.
    assert(answer(&odd, 1) == 0);
    DBusMessage *empty = dbus_message_new(DBUS_MESSAGE_TYPE_METHOD_RETURN);
    assert(wants_less_motion(empty) == 0);
    dbus_message_unref(empty);
    // No bus: nobody answers.
    setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/planck", 1);
    assert(planck_portal_less_motion(100) == -1);
    dbus_shutdown();
    return 0;
}
