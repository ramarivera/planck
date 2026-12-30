/*
 * Whether the desktop asks for less motion, from the settings portal. Ported from portalSettings and
 * portalReducesMotion in third_party/mygo/internal/linux/system.go: the appearance's reduced-motion of
 * 1, or, for portals without it, GNOME's animations turned off. KDE's Instant speed comes this way too.
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <dbus/dbus.h>
#include <stdint.h>
#include <string.h>

static const char *const APPEARANCE = "org.freedesktop.appearance";
static const char *const GNOME = "org.gnome.desktop.interface";

/* The value of key in namespace ns of a ReadAll reply, a{sa{sv}}, if it has the type. */
static int setting(DBusMessage *reply, const char *ns, const char *key, int type, dbus_uint32_t *out) {
    DBusMessageIter top, spaces, space, keys, entry, value;
    if (!dbus_message_has_signature(reply, "a{sa{sv}}") || !dbus_message_iter_init(reply, &top)) return 0;
    for (dbus_message_iter_recurse(&top, &spaces); dbus_message_iter_get_arg_type(&spaces) == DBUS_TYPE_DICT_ENTRY;
         dbus_message_iter_next(&spaces)) {
        const char *name = NULL;
        dbus_message_iter_recurse(&spaces, &space);
        dbus_message_iter_get_basic(&space, &name);
        if (strcmp(name, ns) != 0) continue;
        dbus_message_iter_next(&space);
        for (dbus_message_iter_recurse(&space, &keys); dbus_message_iter_get_arg_type(&keys) == DBUS_TYPE_DICT_ENTRY;
             dbus_message_iter_next(&keys)) {
            dbus_message_iter_recurse(&keys, &entry);
            dbus_message_iter_get_basic(&entry, &name);
            if (strcmp(name, key) != 0) continue;
            dbus_message_iter_next(&entry);
            dbus_message_iter_recurse(&entry, &value);
            if (dbus_message_iter_get_arg_type(&value) != type) return 0;
            /* A boolean is as wide as a uint32 on the bus. */
            dbus_message_iter_get_basic(&value, out);
            return 1;
        }
    }
    return 0;
}

static int32_t wants_less_motion(DBusMessage *reply) {
    dbus_uint32_t v = 0;
    if (setting(reply, APPEARANCE, "reduced-motion", DBUS_TYPE_UINT32, &v) && v == 1u) return 1;
    if (setting(reply, GNOME, "enable-animations", DBUS_TYPE_BOOLEAN, &v)) return v ? 0 : 1;
    return 0;
}

/* 1 for less motion, 0 for no such wish, -1 when no portal answers in time. Blocks up to timeout_ms. */
int32_t planck_portal_less_motion(uint32_t timeout_ms) {
    dbus_threads_init_default();
    DBusConnection *bus = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
    if (!bus) return -1;
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    int32_t answer = -1;
    DBusMessage *ask = dbus_message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                                    "org.freedesktop.portal.Settings", "ReadAll");
    const char *spaces[] = {APPEARANCE, GNOME};
    const char **list = spaces;
    if (ask && dbus_message_append_args(ask, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &list, 2, DBUS_TYPE_INVALID)) {
        DBusMessage *reply = dbus_connection_send_with_reply_and_block(bus, ask, (int)timeout_ms, NULL);
        if (reply) {
            answer = wants_less_motion(reply);
            dbus_message_unref(reply);
        }
    }
    if (ask) dbus_message_unref(ask);
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
    return answer;
}
