#define _POSIX_C_SOURCE 200809L

#include <dbus/dbus.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *const LOGIN_NAME = "org.freedesktop.login1";
static const char *const LOGIN_PATH = "/org/freedesktop/login1";
static const char *const LOGIN_MGR_IFACE = "org.freedesktop.login1.Manager";
static const char *const LOGIN_SESSION_AUTO = "/org/freedesktop/login1/session/auto";
static const char *const LOGIN_SESSION_IFACE = "org.freedesktop.login1.Session";

static const char *const SS_NAME = "org.freedesktop.ScreenSaver";
static const char *const SS_PATHS[2] = {
    "/org/freedesktop/ScreenSaver",
    "/ScreenSaver",
};

static const int DBUS_TIMEOUT_MS = 5000;

static int copy_bytes_to_cstr(const uint8_t *src, size_t len, char *dst, size_t cap) {
    if (dst == NULL || cap == 0 || len >= cap) {
        return 0;
    }
    if (len > 0) {
        if (src == NULL) {
            return 0;
        }
        for (size_t i = 0; i < len; i++) {
            if (src[i] == 0) {
                return 0;
            }
        }
        memcpy(dst, src, len);
    }
    dst[len] = '\0';
    return 1;
}

static void close_private_conn(DBusConnection *conn) {
    if (conn != NULL) {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
    }
}

int32_t planck_power_screensaver_inhibit(
    const uint8_t *app,
    size_t app_len,
    const uint8_t *reason,
    size_t reason_len,
    uint64_t *out_conn,
    uint32_t *out_cookie
) {
    if (out_conn == NULL || out_cookie == NULL) {
        return 10;
    }
    *out_conn = 0;
    *out_cookie = 0;

    char app_str[128];
    char reason_str[512];
    if (!copy_bytes_to_cstr(app, app_len, app_str, sizeof(app_str)) ||
        !copy_bytes_to_cstr(reason, reason_len, reason_str, sizeof(reason_str))) {
        return 10;
    }

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (conn == NULL) {
        dbus_error_free(&err);
        return 1;
    }
    dbus_connection_set_exit_on_disconnect(conn, FALSE);

    for (size_t i = 0; i < 2; i++) {
        DBusMessage *call = dbus_message_new_method_call(
            SS_NAME, SS_PATHS[i], SS_NAME, "Inhibit"
        );
        if (call == NULL) {
            continue;
        }
        const char *p_app = app_str;
        const char *p_reason = reason_str;
        if (!dbus_message_append_args(
                call,
                DBUS_TYPE_STRING, &p_app,
                DBUS_TYPE_STRING, &p_reason,
                DBUS_TYPE_INVALID
            )) {
            dbus_message_unref(call);
            continue;
        }

        dbus_error_init(&err);
        DBusMessage *reply = dbus_connection_send_with_reply_and_block(
            conn, call, DBUS_TIMEOUT_MS, &err
        );
        dbus_message_unref(call);
        if (reply == NULL) {
            dbus_error_free(&err);
            continue;
        }

        dbus_uint32_t cookie = 0;
        dbus_error_init(&err);
        dbus_bool_t parsed = dbus_message_get_args(
            reply, &err, DBUS_TYPE_UINT32, &cookie, DBUS_TYPE_INVALID
        );
        dbus_message_unref(reply);
        if (parsed) {
            *out_conn = (uint64_t)(uintptr_t)conn;
            *out_cookie = (uint32_t)cookie;
            return 0;
        }
        dbus_error_free(&err);
    }

    close_private_conn(conn);
    return 2;
}

int32_t planck_power_screensaver_uninhibit(uint64_t conn_handle, uint32_t cookie) {
    if (conn_handle == 0) {
        return 0;
    }
    DBusConnection *conn = (DBusConnection *)(uintptr_t)conn_handle;
    for (size_t i = 0; i < 2; i++) {
        DBusMessage *call = dbus_message_new_method_call(
            SS_NAME, SS_PATHS[i], SS_NAME, "UnInhibit"
        );
        if (call == NULL) {
            continue;
        }
        dbus_uint32_t c = (dbus_uint32_t)cookie;
        if (!dbus_message_append_args(
                call, DBUS_TYPE_UINT32, &c, DBUS_TYPE_INVALID
            )) {
            dbus_message_unref(call);
            continue;
        }
        DBusError err;
        dbus_error_init(&err);
        DBusMessage *reply = dbus_connection_send_with_reply_and_block(
            conn, call, DBUS_TIMEOUT_MS, &err
        );
        dbus_message_unref(call);
        if (reply != NULL) {
            dbus_message_unref(reply);
            break;
        }
        dbus_error_free(&err);
    }
    close_private_conn(conn);
    return 0;
}

int32_t planck_power_logind_inhibit(
    const uint8_t *what,
    size_t what_len,
    const uint8_t *who,
    size_t who_len,
    const uint8_t *why,
    size_t why_len,
    const uint8_t *mode,
    size_t mode_len,
    uint64_t *out_conn,
    int32_t *out_fd
) {
    if (out_conn == NULL || out_fd == NULL) {
        return 10;
    }
    *out_conn = 0;
    *out_fd = -1;

    char what_str[64];
    char who_str[128];
    char why_str[512];
    char mode_str[32];
    if (!copy_bytes_to_cstr(what, what_len, what_str, sizeof(what_str)) ||
        !copy_bytes_to_cstr(who, who_len, who_str, sizeof(who_str)) ||
        !copy_bytes_to_cstr(why, why_len, why_str, sizeof(why_str)) ||
        !copy_bytes_to_cstr(mode, mode_len, mode_str, sizeof(mode_str))) {
        return 10;
    }

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SYSTEM, &err);
    if (conn == NULL) {
        dbus_error_free(&err);
        return 1;
    }
    dbus_connection_set_exit_on_disconnect(conn, FALSE);

    DBusMessage *call = dbus_message_new_method_call(
        LOGIN_NAME, LOGIN_PATH, LOGIN_MGR_IFACE, "Inhibit"
    );
    if (call == NULL) {
        close_private_conn(conn);
        return 2;
    }
    const char *p_what = what_str;
    const char *p_who = who_str;
    const char *p_why = why_str;
    const char *p_mode = mode_str;
    if (!dbus_message_append_args(
            call,
            DBUS_TYPE_STRING, &p_what,
            DBUS_TYPE_STRING, &p_who,
            DBUS_TYPE_STRING, &p_why,
            DBUS_TYPE_STRING, &p_mode,
            DBUS_TYPE_INVALID
        )) {
        dbus_message_unref(call);
        close_private_conn(conn);
        return 2;
    }

    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(
        conn, call, DBUS_TIMEOUT_MS, &err
    );
    dbus_message_unref(call);
    if (reply == NULL) {
        dbus_error_free(&err);
        close_private_conn(conn);
        return 2;
    }

    int fd = -1;
    dbus_error_init(&err);
    dbus_bool_t parsed = dbus_message_get_args(
        reply, &err, DBUS_TYPE_UNIX_FD, &fd, DBUS_TYPE_INVALID
    );
    dbus_message_unref(reply);
    if (!parsed || fd < 0) {
        dbus_error_free(&err);
        close_private_conn(conn);
        return 3;
    }

    *out_conn = (uint64_t)(uintptr_t)conn;
    *out_fd = (int32_t)fd;
    return 0;
}

int32_t planck_power_logind_uninhibit(uint64_t conn_handle, int32_t fd) {
    if (fd >= 0) {
        close((int)fd);
    }
    if (conn_handle != 0) {
        close_private_conn((DBusConnection *)(uintptr_t)conn_handle);
    }
    return 0;
}

int32_t planck_power_logind_lock_session(void) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SYSTEM, &err);
    if (conn == NULL) {
        dbus_error_free(&err);
        return 1;
    }
    dbus_connection_set_exit_on_disconnect(conn, FALSE);

    DBusMessage *call = dbus_message_new_method_call(
        LOGIN_NAME, LOGIN_SESSION_AUTO, LOGIN_SESSION_IFACE, "Lock"
    );
    if (call == NULL) {
        close_private_conn(conn);
        return 2;
    }

    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(
        conn, call, DBUS_TIMEOUT_MS, &err
    );
    dbus_message_unref(call);
    if (reply == NULL) {
        dbus_error_free(&err);
        close_private_conn(conn);
        return 2;
    }
    dbus_message_unref(reply);
    close_private_conn(conn);
    return 0;
}
