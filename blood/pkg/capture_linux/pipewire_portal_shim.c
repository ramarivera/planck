/*
 * Narrow C11 shim bridging `planck.capture_linux` to:
 *   1. XDG Desktop Portal ScreenCast over `libdbus-1`
 *   2. PipeWire video capture streams over `libpipewire-0.3` / `libspa-0.2`
 *      with zero-copy DMA-BUF fd handoff and MemFd/MemPtr fallback.
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>
#include <unistd.h>

#include <dbus/dbus.h>
#include <pipewire/pipewire.h>
#include <spa/buffer/buffer.h>
#include <spa/param/buffers.h>
#include <spa/param/format.h>
#include <spa/param/param.h>
#include <spa/param/video/format.h>
#include <spa/param/video/raw.h>
#include <spa/param/video/raw-utils.h>
#include <spa/pod/builder.h>
#include <spa/pod/iter.h>
#include <spa/pod/pod.h>

#define PLANCK_SHIM_OK             0
#define PLANCK_SHIM_ERR_INVALID   -1
#define PLANCK_SHIM_ERR_NOMEM     -2
#define PLANCK_SHIM_ERR_NO_DISP   -3
#define PLANCK_SHIM_ERR_NO_EXT    -4
#define PLANCK_SHIM_ERR_TIMEOUT   -5
#define PLANCK_SHIM_ERR_LOST      -6
#define PLANCK_SHIM_ERR_SMALL_BUF -7
#define PLANCK_SHIM_ERR_NO_PORTAL -8
#define PLANCK_SHIM_ERR_DECLINED  -9
#define PLANCK_SHIM_ERR_CLOSED    -10
#define PLANCK_SHIM_ERR_UNSUP     -11
#define PLANCK_SHIM_ERR_BACKEND   -12

#define PORTAL_DEST       "org.freedesktop.portal.Desktop"
#define PORTAL_PATH       "/org/freedesktop/portal/desktop"
#define SCREENCAST_IFACE  "org.freedesktop.portal.ScreenCast"
#define REQUEST_IFACE     "org.freedesktop.portal.Request"
#define SESSION_IFACE     "org.freedesktop.portal.Session"
#define DBUS_PROPS_IFACE  "org.freedesktop.DBus.Properties"

#define SOURCE_MONITOR        1u
#define CURSOR_HIDDEN         1u
#define CURSOR_EMBEDDED       2u
#define PERSIST_UNTIL_REVOKED 2u

#define FOURCC_XRGB8888 0x34325258u
#define FOURCC_ARGB8888 0x34325241u
#define FOURCC_XBGR8888 0x34324258u
#define FOURCC_ABGR8888 0x34324241u

static uint64_t mono_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void write_err(uint8_t *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf((char *)buf, cap, fmt, ap);
    va_end(ap);
    if (n < 0) {
        buf[0] = '\0';
    } else if ((size_t)n >= cap) {
        buf[cap - 1u] = '\0';
    }
}

int32_t planck_portal_random_bytes(uint8_t *out, size_t len) {
    if (!out || len == 0) return PLANCK_SHIM_OK;
    size_t done = 0;
    while (done < len) {
        ssize_t n = getrandom(out + done, len - done, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return PLANCK_SHIM_ERR_BACKEND;
        }
        done += (size_t)n;
    }
    return PLANCK_SHIM_OK;
}

/* -------------------------------------------------------------------------- */
/* XDG Desktop Portal ScreenCast over libdbus-1                               */
/* -------------------------------------------------------------------------- */

static pthread_once_t g_dbus_once = PTHREAD_ONCE_INIT;
static void init_dbus_threads(void) {
    dbus_threads_init_default();
}

static void make_token(char out[32]) {
    uint8_t raw[8];
    if (planck_portal_random_bytes(raw, sizeof(raw)) != PLANCK_SHIM_OK) {
        uint64_t t = mono_ns();
        memcpy(raw, &t, sizeof(raw));
    }
    static const char hex[] = "0123456789abcdef";
    memcpy(out, "planck", 6);
    for (int i = 0; i < 8; i++) {
        out[6 + i * 2] = hex[(raw[i] >> 4u) & 0xfu];
        out[6 + i * 2 + 1] = hex[raw[i] & 0xfu];
    }
    out[22] = '\0';
}

static void make_request_path(const char *sender, const char *token, char *out, size_t cap) {
    char clean[128];
    size_t j = 0;
    const char *p = (sender && sender[0] == ':') ? sender + 1 : (sender ? sender : "");
    for (; *p && j + 1 < sizeof(clean); p++) {
        clean[j++] = (*p == '.') ? '_' : *p;
    }
    clean[j] = '\0';
    snprintf(out, cap, "/org/freedesktop/portal/desktop/request/%s/%s", clean, token);
}

static DBusConnection *connect_session_bus(uint8_t *err_out, size_t err_cap) {
    pthread_once(&g_dbus_once, init_dbus_threads);
    DBusError derr;
    dbus_error_init(&derr);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &derr);
    if (!conn || dbus_error_is_set(&derr)) {
        write_err(err_out, err_cap, "pipewire: no desktop portal with ScreenCast: %s",
                  derr.message ? derr.message : "cannot connect to session bus");
        dbus_error_free(&derr);
        if (conn) {
            dbus_connection_close(conn);
            dbus_connection_unref(conn);
        }
        return NULL;
    }
    dbus_connection_set_exit_on_disconnect(conn, FALSE);
    return conn;
}

static int query_u32_prop(
    DBusConnection *conn,
    const char *iface,
    const char *prop,
    int timeout_ms,
    uint32_t *val_out,
    uint8_t *err_out,
    size_t err_cap
) {
    DBusMessage *msg = dbus_message_new_method_call(PORTAL_DEST, PORTAL_PATH, DBUS_PROPS_IFACE, "Get");
    if (!msg) return PLANCK_SHIM_ERR_NOMEM;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);

    DBusError derr;
    dbus_error_init(&derr);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, timeout_ms, &derr);
    dbus_message_unref(msg);
    if (!rep || dbus_error_is_set(&derr)) {
        write_err(err_out, err_cap, "pipewire: no desktop portal with ScreenCast: %s",
                  derr.message ? derr.message : "Get property failed");
        dbus_error_free(&derr);
        if (rep) dbus_message_unref(rep);
        return PLANCK_SHIM_ERR_NO_PORTAL;
    }

    DBusMessageIter it, sub;
    int rc = PLANCK_SHIM_ERR_NO_PORTAL;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &sub);
        if (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_UINT32) {
            dbus_uint32_t v = 0;
            dbus_message_iter_get_basic(&sub, &v);
            *val_out = (uint32_t)v;
            rc = PLANCK_SHIM_OK;
        }
    }
    dbus_message_unref(rep);
    return rc;
}

int32_t planck_portal_available(uint32_t timeout_ms, uint8_t *err_out, size_t err_cap) {
    if (timeout_ms == 0u) timeout_ms = 5000u;
    DBusConnection *conn = connect_session_bus(err_out, err_cap);
    if (!conn) return PLANCK_SHIM_ERR_NO_PORTAL;
    uint32_t version = 0;
    int rc = query_u32_prop(conn, SCREENCAST_IFACE, "version", (int)timeout_ms, &version, err_out, err_cap);
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
    return rc;
}

static void append_dict_str(DBusMessageIter *dict, const char *key, const char *val) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_dict_u32(DBusMessageIter *dict, const char *key, uint32_t val) {
    DBusMessageIter entry, var;
    dbus_uint32_t v = val;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &v);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_dict_bool(DBusMessageIter *dict, const char *key, int val) {
    DBusMessageIter entry, var;
    dbus_bool_t v = val ? TRUE : FALSE;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &v);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static int wait_portal_response(
    DBusConnection *conn,
    const char *handle_path,
    uint32_t timeout_ms,
    DBusMessage **sig_out,
    uint8_t *err_out,
    size_t err_cap
) {
    uint64_t deadline = mono_ns() + (uint64_t)timeout_ms * 1000000ULL;
    for (;;) {
        /* Never dispatch here: without a filter that throws the answer away. */
        DBusMessage *m = dbus_connection_pop_message(conn);
        if (m) {
            if (dbus_message_is_signal(m, REQUEST_IFACE, "Response")) {
                const char *p = dbus_message_get_path(m);
                if (p && strcmp(p, handle_path) == 0) {
                    DBusMessageIter it;
                    dbus_uint32_t code = 2;
                    if (dbus_message_iter_init(m, &it) &&
                        dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_UINT32) {
                        dbus_message_iter_get_basic(&it, &code);
                    }
                    if (code != 0) {
                        dbus_message_unref(m);
                        write_err(err_out, err_cap, "portal: the user declined, or the request was cancelled (response %u)",
                                  (unsigned)code);
                        return PLANCK_SHIM_ERR_DECLINED;
                    }
                    *sig_out = m;
                    return PLANCK_SHIM_OK;
                }
            }
            dbus_message_unref(m);
            continue;
        }
        uint64_t now = mono_ns();
        if (now >= deadline) {
            write_err(err_out, err_cap, "portal: timed out waiting for Response");
            return PLANCK_SHIM_ERR_TIMEOUT;
        }
        int rem_ms = (int)((deadline - now) / 1000000ULL);
        if (rem_ms < 1) rem_ms = 1;
        if (rem_ms > 200) rem_ms = 200;
        if (!dbus_connection_read_write(conn, rem_ms)) {
            write_err(err_out, err_cap, "portal: session bus disconnected");
            return PLANCK_SHIM_ERR_BACKEND;
        }
    }
}

static int call_portal_request(
    DBusConnection *conn,
    const char *method,
    DBusMessage *msg,
    const char *req_path,
    uint32_t timeout_ms,
    DBusMessage **sig_out,
    uint8_t *err_out,
    size_t err_cap
) {
    char rule[512];
    snprintf(rule, sizeof(rule),
             "type='signal',interface='%s',member='Response',path='%s'",
             REQUEST_IFACE, req_path);

    DBusError derr;
    dbus_error_init(&derr);
    dbus_bus_add_match(conn, rule, &derr);
    if (dbus_error_is_set(&derr)) {
        write_err(err_out, err_cap, "%s: add_match: %s", method, derr.message);
        dbus_error_free(&derr);
        return PLANCK_SHIM_ERR_BACKEND;
    }

    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, 15000, &derr);
    if (!rep || dbus_error_is_set(&derr)) {
        write_err(err_out, err_cap, "%s: %s", method, derr.message ? derr.message : "call failed");
        dbus_error_free(&derr);
        if (rep) dbus_message_unref(rep);
        dbus_bus_remove_match(conn, rule, NULL);
        return PLANCK_SHIM_ERR_BACKEND;
    }

    const char *actual_handle = NULL;
    DBusMessageIter it;
    if (dbus_message_iter_init(rep, &it) &&
        dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_OBJECT_PATH) {
        dbus_message_iter_get_basic(&it, &actual_handle);
    }
    char handle_copy[512];
    snprintf(handle_copy, sizeof(handle_copy), "%s", actual_handle ? actual_handle : req_path);
    dbus_message_unref(rep);

    int rc = wait_portal_response(conn, handle_copy, timeout_ms, sig_out, err_out, err_cap);
    dbus_bus_remove_match(conn, rule, NULL);
    return rc;
}

static int find_response_str(DBusMessage *sig, const char *want_key, char *out, size_t cap) {
    DBusMessageIter it, dict;
    if (!dbus_message_iter_init(sig, &it)) return 0;
    if (!dbus_message_iter_next(&it)) return 0;
    if (dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) return 0;
    dbus_message_iter_recurse(&it, &dict);
    while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter entry, var;
        const char *k = NULL;
        dbus_message_iter_recurse(&dict, &entry);
        if (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_STRING) {
            dbus_message_iter_get_basic(&entry, &k);
            if (k && strcmp(k, want_key) == 0 && dbus_message_iter_next(&entry) &&
                dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&entry, &var);
                int vt = dbus_message_iter_get_arg_type(&var);
                if (vt == DBUS_TYPE_STRING || vt == DBUS_TYPE_OBJECT_PATH) {
                    const char *val = NULL;
                    dbus_message_iter_get_basic(&var, &val);
                    if (val) {
                        snprintf(out, cap, "%s", val);
                        return 1;
                    }
                }
            }
        }
        dbus_message_iter_next(&dict);
    }
    return 0;
}

static void parse_int_pair(DBusMessageIter *var, int32_t *a_out, int32_t *b_out) {
    if (dbus_message_iter_get_arg_type(var) != DBUS_TYPE_STRUCT) return;
    DBusMessageIter st;
    dbus_message_iter_recurse(var, &st);
    if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_INT32) {
        dbus_int32_t a = 0, b = 0;
        dbus_message_iter_get_basic(&st, &a);
        if (dbus_message_iter_next(&st) && dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_INT32) {
            dbus_message_iter_get_basic(&st, &b);
            *a_out = (int32_t)a;
            *b_out = (int32_t)b;
        }
    }
}

static int parse_start_streams(DBusMessage *sig, uint32_t *node_out, int32_t geom_out[4]) {
    DBusMessageIter it, dict;
    if (!dbus_message_iter_init(sig, &it)) return 0;
    if (!dbus_message_iter_next(&it)) return 0;
    if (dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) return 0;
    dbus_message_iter_recurse(&it, &dict);
    while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter entry, var;
        const char *k = NULL;
        dbus_message_iter_recurse(&dict, &entry);
        if (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_STRING) {
            dbus_message_iter_get_basic(&entry, &k);
            if (k && strcmp(k, "streams") == 0 && dbus_message_iter_next(&entry) &&
                dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&entry, &var);
                if (dbus_message_iter_get_arg_type(&var) != DBUS_TYPE_ARRAY) return 0;
                DBusMessageIter arr;
                dbus_message_iter_recurse(&var, &arr);
                if (dbus_message_iter_get_arg_type(&arr) != DBUS_TYPE_STRUCT) return 0;
                DBusMessageIter st;
                dbus_message_iter_recurse(&arr, &st);
                if (dbus_message_iter_get_arg_type(&st) != DBUS_TYPE_UINT32) return 0;
                dbus_uint32_t node = 0;
                dbus_message_iter_get_basic(&st, &node);
                *node_out = (uint32_t)node;
                if (dbus_message_iter_next(&st) && dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_ARRAY) {
                    DBusMessageIter props;
                    dbus_message_iter_recurse(&st, &props);
                    while (dbus_message_iter_get_arg_type(&props) == DBUS_TYPE_DICT_ENTRY) {
                        DBusMessageIter pe, pv;
                        const char *pk = NULL;
                        dbus_message_iter_recurse(&props, &pe);
                        if (dbus_message_iter_get_arg_type(&pe) == DBUS_TYPE_STRING) {
                            dbus_message_iter_get_basic(&pe, &pk);
                            if (pk && dbus_message_iter_next(&pe) &&
                                dbus_message_iter_get_arg_type(&pe) == DBUS_TYPE_VARIANT) {
                                dbus_message_iter_recurse(&pe, &pv);
                                if (strcmp(pk, "position") == 0) {
                                    parse_int_pair(&pv, &geom_out[0], &geom_out[1]);
                                } else if (strcmp(pk, "size") == 0) {
                                    parse_int_pair(&pv, &geom_out[2], &geom_out[3]);
                                }
                            }
                        }
                        dbus_message_iter_next(&props);
                    }
                }
                return 1;
            }
        }
        dbus_message_iter_next(&dict);
    }
    return 0;
}

typedef struct {
    DBusConnection *conn;
    char session_path[512];
} planck_portal_session;

static void close_portal_session_raw(DBusConnection *conn, const char *session_path) {
    if (!conn) return;
    if (session_path && session_path[0] != '\0') {
        DBusMessage *m = dbus_message_new_method_call(PORTAL_DEST, session_path, SESSION_IFACE, "Close");
        if (m) {
            DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, m, 2000, NULL);
            dbus_message_unref(m);
            if (rep) dbus_message_unref(rep);
        }
    }
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
}

uint8_t *planck_portal_screencast_start(
    const uint8_t *restore_token,
    size_t restore_token_len,
    uint32_t timeout_ms,
    uint32_t *node_out,
    int32_t *fd_out,
    int32_t *geom_out,
    size_t geom_len,
    uint8_t *new_token_out,
    size_t new_token_cap,
    size_t *new_token_len_out,
    uint8_t *err_out,
    size_t err_cap
) {
    if (!node_out || !fd_out || !geom_out || geom_len < 4u || !new_token_len_out) {
        return NULL;
    }
    *node_out = 0u;
    *fd_out = -1;
    geom_out[0] = geom_out[1] = geom_out[2] = geom_out[3] = 0;
    *new_token_len_out = 0;
    if (timeout_ms == 0u) timeout_ms = 120000u;

    DBusConnection *conn = connect_session_bus(err_out, err_cap);
    if (!conn) return NULL;

    uint32_t version = 0;
    if (query_u32_prop(conn, SCREENCAST_IFACE, "version", 5000, &version, err_out, err_cap) != PLANCK_SHIM_OK) {
        close_portal_session_raw(conn, NULL);
        return NULL;
    }

    const char *unique_name = dbus_bus_get_unique_name(conn);
    char htok[32], stok[32], req_path[512], session_path[512];
    session_path[0] = '\0';

    /* 1. CreateSession */
    make_token(htok);
    make_token(stok);
    make_request_path(unique_name, htok, req_path, sizeof(req_path));
    DBusMessage *msg = dbus_message_new_method_call(PORTAL_DEST, PORTAL_PATH, SCREENCAST_IFACE, "CreateSession");
    if (!msg) {
        close_portal_session_raw(conn, NULL);
        return NULL;
    }
    DBusMessageIter it, dict;
    dbus_message_iter_init_append(msg, &it);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
    append_dict_str(&dict, "handle_token", htok);
    append_dict_str(&dict, "session_handle_token", stok);
    dbus_message_iter_close_container(&it, &dict);

    DBusMessage *sig = NULL;
    int rc = call_portal_request(conn, "CreateSession", msg, req_path, timeout_ms, &sig, err_out, err_cap);
    dbus_message_unref(msg);
    if (rc != PLANCK_SHIM_OK) {
        close_portal_session_raw(conn, NULL);
        return NULL;
    }
    int got_sess = find_response_str(sig, "session_handle", session_path, sizeof(session_path));
    dbus_message_unref(sig);
    if (!got_sess || session_path[0] == '\0') {
        write_err(err_out, err_cap, "portal: CreateSession returned no session_handle");
        close_portal_session_raw(conn, NULL);
        return NULL;
    }

    /* 2. Query AvailableCursorModes */
    uint32_t cursor_mode = CURSOR_HIDDEN;
    uint32_t avail_cursor = 0;
    if (query_u32_prop(conn, SCREENCAST_IFACE, "AvailableCursorModes", 5000, &avail_cursor, NULL, 0) == PLANCK_SHIM_OK) {
        if (avail_cursor & CURSOR_EMBEDDED) {
            cursor_mode = CURSOR_EMBEDDED;
        }
    }

    /* 3. SelectSources */
    make_token(htok);
    make_request_path(unique_name, htok, req_path, sizeof(req_path));
    msg = dbus_message_new_method_call(PORTAL_DEST, PORTAL_PATH, SCREENCAST_IFACE, "SelectSources");
    if (!msg) {
        close_portal_session_raw(conn, session_path);
        return NULL;
    }
    const char *sp_arg = session_path;
    dbus_message_iter_init_append(msg, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &sp_arg);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
    append_dict_str(&dict, "handle_token", htok);
    append_dict_u32(&dict, "types", SOURCE_MONITOR);
    append_dict_bool(&dict, "multiple", 0);
    append_dict_u32(&dict, "cursor_mode", cursor_mode);
    if (version >= 4u) {
        append_dict_u32(&dict, "persist_mode", PERSIST_UNTIL_REVOKED);
        if (restore_token && restore_token_len > 0 && restore_token_len < 512u) {
            char rt[512];
            memcpy(rt, restore_token, restore_token_len);
            rt[restore_token_len] = '\0';
            append_dict_str(&dict, "restore_token", rt);
        }
    }
    dbus_message_iter_close_container(&it, &dict);

    sig = NULL;
    rc = call_portal_request(conn, "SelectSources", msg, req_path, timeout_ms, &sig, err_out, err_cap);
    dbus_message_unref(msg);
    if (sig) dbus_message_unref(sig);
    if (rc != PLANCK_SHIM_OK) {
        close_portal_session_raw(conn, session_path);
        return NULL;
    }

    /* 4. Start */
    make_token(htok);
    make_request_path(unique_name, htok, req_path, sizeof(req_path));
    msg = dbus_message_new_method_call(PORTAL_DEST, PORTAL_PATH, SCREENCAST_IFACE, "Start");
    if (!msg) {
        close_portal_session_raw(conn, session_path);
        return NULL;
    }
    const char *parent_window = "";
    dbus_message_iter_init_append(msg, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &sp_arg);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &parent_window);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
    append_dict_str(&dict, "handle_token", htok);
    dbus_message_iter_close_container(&it, &dict);

    sig = NULL;
    rc = call_portal_request(conn, "Start", msg, req_path, timeout_ms, &sig, err_out, err_cap);
    dbus_message_unref(msg);
    if (rc != PLANCK_SHIM_OK) {
        close_portal_session_raw(conn, session_path);
        return NULL;
    }

    char new_tok[512];
    if (find_response_str(sig, "restore_token", new_tok, sizeof(new_tok)) && new_tok[0] != '\0') {
        size_t tl = strlen(new_tok);
        if (tl > new_token_cap) tl = new_token_cap;
        if (new_token_out && tl > 0) memcpy(new_token_out, new_tok, tl);
        *new_token_len_out = tl;
    }
    int got_stream = parse_start_streams(sig, node_out, geom_out);
    dbus_message_unref(sig);
    if (!got_stream) {
        write_err(err_out, err_cap, "pipewire: the portal started no stream");
        close_portal_session_raw(conn, session_path);
        return NULL;
    }

    /* 5. OpenPipeWireRemote */
    msg = dbus_message_new_method_call(PORTAL_DEST, PORTAL_PATH, SCREENCAST_IFACE, "OpenPipeWireRemote");
    if (!msg) {
        close_portal_session_raw(conn, session_path);
        return NULL;
    }
    dbus_message_iter_init_append(msg, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &sp_arg);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
    dbus_message_iter_close_container(&it, &dict);

    DBusError derr;
    dbus_error_init(&derr);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, 10000, &derr);
    dbus_message_unref(msg);
    if (!rep || dbus_error_is_set(&derr)) {
        write_err(err_out, err_cap, "OpenPipeWireRemote: %s", derr.message ? derr.message : "failed");
        dbus_error_free(&derr);
        if (rep) dbus_message_unref(rep);
        close_portal_session_raw(conn, session_path);
        return NULL;
    }
    int pw_fd = -1;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_UNIX_FD) {
        dbus_message_iter_get_basic(&it, &pw_fd);
    }
    dbus_message_unref(rep);
    if (pw_fd < 0) {
        write_err(err_out, err_cap, "OpenPipeWireRemote: returned no unix fd");
        close_portal_session_raw(conn, session_path);
        return NULL;
    }

    planck_portal_session *sess = (planck_portal_session *)calloc(1, sizeof(*sess));
    if (!sess) {
        close(pw_fd);
        close_portal_session_raw(conn, session_path);
        return NULL;
    }
    sess->conn = conn;
    snprintf(sess->session_path, sizeof(sess->session_path), "%s", session_path);
    *fd_out = pw_fd;
    return (uint8_t *)sess;
}

/* Whether the desktop closed the share, waiting up to wait_ms for word of it. */
int32_t planck_portal_screencast_ended(uint8_t *raw, uint32_t wait_ms) {
    planck_portal_session *sess = (planck_portal_session *)raw;
    if (!sess) return 0;
    uint64_t deadline = mono_ns() + (uint64_t)wait_ms * 1000000ULL;
    for (;;) {
        uint64_t now = mono_ns();
        int left = now < deadline ? (int)((deadline - now) / 1000000ULL) : 0;
        if (!dbus_connection_read_write(sess->conn, left)) return 0;
        DBusMessage *m;
        int ended = 0;
        while ((m = dbus_connection_pop_message(sess->conn)) != NULL) {
            const char *path = dbus_message_get_path(m);
            ended |= dbus_message_is_signal(m, SESSION_IFACE, "Closed") && path && strcmp(path, sess->session_path) == 0;
            dbus_message_unref(m);
        }
        if (ended) return 1;
        if (left == 0) return 0;
    }
}

void planck_portal_screencast_close(uint8_t *raw) {
    if (!raw) return;
    planck_portal_session *sess = (planck_portal_session *)raw;
    close_portal_session_raw(sess->conn, sess->session_path);
    free(sess);
}

/* -------------------------------------------------------------------------- */
/* PipeWire stream over libpipewire-0.3                                       */
/* -------------------------------------------------------------------------- */

static pthread_once_t g_pw_once = PTHREAD_ONCE_INIT;
static void init_pw_once(void) {
    pw_init(NULL, NULL);
}

int32_t planck_pw_available(uint8_t *ver_out, size_t ver_cap, size_t *ver_len_out) {
    if (!ver_len_out) return PLANCK_SHIM_ERR_INVALID;
    pthread_once(&g_pw_once, init_pw_once);
    const char *v = pw_get_library_version();
    if (!v) return PLANCK_SHIM_ERR_UNSUP;
    size_t n = strlen(v);
    if (n > ver_cap) n = ver_cap;
    if (ver_out && n > 0) memcpy(ver_out, v, n);
    *ver_len_out = n;
    return PLANCK_SHIM_OK;
}

static uint32_t spa_to_drm_fourcc(uint32_t spa_fmt) {
    switch (spa_fmt) {
    case SPA_VIDEO_FORMAT_BGRx: return FOURCC_XRGB8888;
    case SPA_VIDEO_FORMAT_RGBx: return FOURCC_XBGR8888;
    case SPA_VIDEO_FORMAT_BGRA: return FOURCC_ARGB8888;
    case SPA_VIDEO_FORMAT_RGBA: return FOURCC_ABGR8888;
    default: return 0u;
    }
}

typedef struct {
    struct pw_buffer *pw;
    uint32_t fourcc;
    uint64_t modifier;
    uint32_t width;
    uint32_t height;
    uint32_t planes;
    int32_t fds[4];
    uint32_t offsets[4];
    uint32_t pitches[4];
    uint32_t memory;
    uint64_t serial;
    uint64_t cpu_addr;
    /* Bytes that may be read from cpu_addr. */
    size_t cpu_size;
    uint64_t presented_ns;
} pw_frame_slot;

typedef struct {
    struct pw_buffer *pw;
    uint64_t serial;
} pw_serial_entry;

#define PW_MAX_SERIALS 64
#define PW_RELEASE_CAP 16

typedef struct {
    int pw_fd;
    uint32_t node_id;
    uint8_t *param0;
    size_t param0_len;
    uint8_t *param1;
    size_t param1_len;

    struct pw_stream *stream;
    struct spa_hook hook;

    uint32_t fmt_fourcc;
    uint32_t fmt_width;
    uint32_t fmt_height;
    uint64_t fmt_modifier;
    int fmt_has_modifier;

    pw_serial_entry serials[PW_MAX_SERIALS];
    size_t n_serials;
    uint64_t next_serial;

    pthread_t thread;
    int thread_started;

    pthread_mutex_t mu;
    pthread_cond_t cv;
    int ready;
    int done;
    int quit;
    char err_msg[256];

    int has_pending;
    pw_frame_slot pending;
    struct pw_buffer *held;
    /* What `held` is, for planck_pw_stream_pixels. */
    pw_frame_slot held_frame;

    struct pw_buffer *release_q[PW_RELEASE_CAP];
    size_t release_n;
} planck_pw_stream;

static uint64_t pw_serial_for(planck_pw_stream *s, struct pw_buffer *pw) {
    for (size_t i = 0; i < s->n_serials; i++) {
        if (s->serials[i].pw == pw) {
            return s->serials[i].serial;
        }
    }
    s->next_serial++;
    if (s->n_serials < PW_MAX_SERIALS) {
        s->serials[s->n_serials].pw = pw;
        s->serials[s->n_serials].serial = s->next_serial;
        s->n_serials++;
    }
    return s->next_serial;
}

static void pw_on_state_changed(
    void *userdata,
    enum pw_stream_state old,
    enum pw_stream_state state,
    const char *error
) {
    planck_pw_stream *s = (planck_pw_stream *)userdata;
    /* A server that goes away only disconnects the stream. */
    int gone = state == PW_STREAM_STATE_UNCONNECTED && old != PW_STREAM_STATE_UNCONNECTED;
    if (state == PW_STREAM_STATE_ERROR || gone) {
        pthread_mutex_lock(&s->mu);
        snprintf(s->err_msg, sizeof(s->err_msg), "pipewire: stream error: %s", error ? error : gone ? "disconnected" : "unknown");
        s->ready = -1;
        s->done = 1;
        pthread_cond_broadcast(&s->cv);
        pthread_mutex_unlock(&s->mu);
    }
}

static void pw_on_param_changed(void *userdata, uint32_t id, const struct spa_pod *param) {
    planck_pw_stream *s = (planck_pw_stream *)userdata;
    if (id != SPA_PARAM_Format || !param) return;

    struct spa_video_info_raw raw;
    memset(&raw, 0, sizeof(raw));
    if (spa_format_video_raw_parse(param, &raw) < 0) {
        return;
    }
    uint32_t fourcc = spa_to_drm_fourcc(raw.format);
    if (fourcc == 0u || raw.size.width == 0u || raw.size.height == 0u) {
        return;
    }

    int has_mod = 0;
    uint64_t modifier = 0u;
    const struct spa_pod_prop *mp = spa_pod_find_prop(param, NULL, SPA_FORMAT_VIDEO_modifier);
    if (mp) {
        int64_t mval = 0;
        const struct spa_pod *mv = &mp->value;
        if (SPA_POD_TYPE(mv) == SPA_TYPE_Choice) {
            uint32_t nvals = 0, choice = 0;
            const struct spa_pod *vals = spa_pod_get_values(mv, &nvals, &choice);
            if (vals && nvals > 0 && vals->type == SPA_TYPE_Long) {
                mval = *(const int64_t *)SPA_POD_BODY(vals);
                has_mod = 1;
            }
        } else if (spa_pod_get_long(mv, &mval) == 0) {
            has_mod = 1;
        }
        if (has_mod) {
            modifier = (uint64_t)mval;
        }
    }

    s->fmt_fourcc = fourcc;
    s->fmt_width = raw.size.width;
    s->fmt_height = raw.size.height;
    s->fmt_modifier = has_mod ? modifier : 0u;
    s->fmt_has_modifier = has_mod;
    s->n_serials = 0;

    int32_t data_types = has_mod
        ? (1 << SPA_DATA_DmaBuf)
        : ((1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr));

    uint8_t buf[128];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof(buf));
    const struct spa_pod *p = spa_pod_builder_add_object(
        &b,
        SPA_TYPE_OBJECT_ParamBuffers,
        SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_dataType,
        SPA_POD_Int(data_types)
    );
    pw_stream_update_params(s->stream, &p, 1);

    pthread_mutex_lock(&s->mu);
    if (s->ready == 0) {
        s->ready = 1;
        pthread_cond_broadcast(&s->cv);
    }
    pthread_mutex_unlock(&s->mu);
}

static int pw_describe_buffer(planck_pw_stream *s, struct pw_buffer *pw, pw_frame_slot *out) {
    struct spa_buffer *spa = pw->buffer;
    if (!spa || spa->n_datas == 0 || spa->n_datas > 4) return 0;

    memset(out, 0, sizeof(*out));
    for (int i = 0; i < 4; i++) out->fds[i] = -1;

    out->pw = pw;
    out->fourcc = s->fmt_fourcc;
    out->modifier = s->fmt_has_modifier ? s->fmt_modifier : 0u;
    out->width = s->fmt_width;
    out->height = s->fmt_height;
    out->planes = spa->n_datas;
    out->serial = pw_serial_for(s, pw);
    out->presented_ns = mono_ns();

    for (uint32_t i = 0; i < spa->n_datas; i++) {
        struct spa_data *sd = &spa->datas[i];
        if (!sd->chunk || (sd->chunk->flags & SPA_CHUNK_FLAG_CORRUPTED)) {
            return 0;
        }
        out->offsets[i] = sd->chunk->offset;
        out->pitches[i] = (uint32_t)sd->chunk->stride;
        if (sd->type == SPA_DATA_DmaBuf) {
            out->fds[i] = (int32_t)sd->fd;
            out->memory = 0u;
        } else if (sd->type == SPA_DATA_MemFd || sd->type == SPA_DATA_MemPtr) {
            if (!sd->data || sd->chunk->stride <= 0 || out->offsets[i] > sd->maxsize) return 0;
            if (i == 0) {
                /* A picture that does not fit its buffer must not be read. */
                size_t size = sd->maxsize - out->offsets[i];
                if ((uint64_t)out->pitches[i] * s->fmt_height > size) return 0;
                out->cpu_addr = (uint64_t)((uintptr_t)sd->data + (uintptr_t)out->offsets[i]);
                out->cpu_size = size;
            }
            out->offsets[i] = 0u;
            out->memory = 1u;
        } else {
            return 0;
        }
    }
    return 1;
}

static void pw_on_process(void *userdata) {
    planck_pw_stream *s = (planck_pw_stream *)userdata;
    struct pw_buffer *newest = NULL;
    for (;;) {
        struct pw_buffer *b = pw_stream_dequeue_buffer(s->stream);
        if (!b) break;
        if (newest) pw_stream_queue_buffer(s->stream, newest);
        newest = b;
    }
    if (!newest) return;

    pw_frame_slot slot;
    if (!pw_describe_buffer(s, newest, &slot)) {
        pw_stream_queue_buffer(s->stream, newest);
        return;
    }

    struct pw_buffer *dropped = NULL;
    pthread_mutex_lock(&s->mu);
    if (s->has_pending) {
        dropped = s->pending.pw;
    }
    s->pending = slot;
    s->has_pending = 1;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);

    if (dropped) {
        pw_stream_queue_buffer(s->stream, dropped);
    }
}

/* The screen changed size or the stream ends: PipeWire unmaps or closes `pw` once
 * this returns. A picture being encoded from it must be done first. */
static void pw_on_remove_buffer(void *userdata, struct pw_buffer *pw) {
    planck_pw_stream *s = (planck_pw_stream *)userdata;
    pthread_mutex_lock(&s->mu);
    if (s->has_pending && s->pending.pw == pw) s->has_pending = 0;
    while (s->held == pw && !s->quit) pthread_cond_wait(&s->cv, &s->mu);
    size_t kept = 0;
    for (size_t i = 0; i < s->release_n; i++) {
        if (s->release_q[i] != pw) s->release_q[kept++] = s->release_q[i];
    }
    s->release_n = kept;
    pthread_mutex_unlock(&s->mu);
}

static const struct pw_stream_events g_pw_stream_events = {
    .version = PW_VERSION_STREAM_EVENTS,
    .state_changed = pw_on_state_changed,
    .param_changed = pw_on_param_changed,
    .remove_buffer = pw_on_remove_buffer,
    .process = pw_on_process,
};

static void *pw_loop_thread(void *arg) {
    planck_pw_stream *s = (planck_pw_stream *)arg;
    struct pw_loop *loop = pw_loop_new(NULL);
    if (!loop) {
        pthread_mutex_lock(&s->mu);
        snprintf(s->err_msg, sizeof(s->err_msg), "pipewire: pw_loop_new failed");
        s->ready = -1;
        s->done = 1;
        pthread_cond_broadcast(&s->cv);
        pthread_mutex_unlock(&s->mu);
        return NULL;
    }

    struct pw_context *ctx = pw_context_new(loop, NULL, 0);
    if (!ctx) {
        pw_loop_destroy(loop);
        pthread_mutex_lock(&s->mu);
        snprintf(s->err_msg, sizeof(s->err_msg), "pipewire: pw_context_new failed");
        s->ready = -1;
        s->done = 1;
        pthread_cond_broadcast(&s->cv);
        pthread_mutex_unlock(&s->mu);
        return NULL;
    }

    int fd = s->pw_fd;
    s->pw_fd = -1; /* core takes ownership */
    struct pw_core *core = pw_context_connect_fd(ctx, fd, NULL, 0);
    if (!core) {
        pw_context_destroy(ctx);
        pw_loop_destroy(loop);
        pthread_mutex_lock(&s->mu);
        snprintf(s->err_msg, sizeof(s->err_msg), "pipewire: cannot connect to the portal's PipeWire remote");
        s->ready = -1;
        s->done = 1;
        pthread_cond_broadcast(&s->cv);
        pthread_mutex_unlock(&s->mu);
        return NULL;
    }

    struct pw_properties *props = pw_properties_new_string(
        "media.type=Video media.category=Capture media.role=Screen"
    );
    s->stream = pw_stream_new(core, "planck-capture", props);
    if (!s->stream) {
        pw_core_disconnect(core);
        pw_context_destroy(ctx);
        pw_loop_destroy(loop);
        pthread_mutex_lock(&s->mu);
        snprintf(s->err_msg, sizeof(s->err_msg), "pipewire: pw_stream_new failed");
        s->ready = -1;
        s->done = 1;
        pthread_cond_broadcast(&s->cv);
        pthread_mutex_unlock(&s->mu);
        return NULL;
    }

    pw_stream_add_listener(s->stream, &s->hook, &g_pw_stream_events, s);

    const struct spa_pod *pods[2];
    uint32_t npods = 0;
    if (s->param0 && s->param0_len >= 8u) {
        pods[npods++] = (const struct spa_pod *)s->param0;
    }
    if (s->param1 && s->param1_len >= 8u) {
        pods[npods++] = (const struct spa_pod *)s->param1;
    }

    int r = pw_stream_connect(
        s->stream,
        PW_DIRECTION_INPUT,
        s->node_id,
        PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS,
        pods,
        npods
    );
    if (r < 0) {
        pw_stream_destroy(s->stream);
        s->stream = NULL;
        pw_core_disconnect(core);
        pw_context_destroy(ctx);
        pw_loop_destroy(loop);
        pthread_mutex_lock(&s->mu);
        snprintf(s->err_msg, sizeof(s->err_msg), "pipewire: pw_stream_connect: %d", r);
        s->ready = -1;
        s->done = 1;
        pthread_cond_broadcast(&s->cv);
        pthread_mutex_unlock(&s->mu);
        return NULL;
    }

    pw_loop_enter(loop);
    for (;;) {
        pw_loop_iterate(loop, 5);

        struct pw_buffer *to_queue[PW_RELEASE_CAP];
        size_t nq = 0;
        int quit_now = 0;
        pthread_mutex_lock(&s->mu);
        while (s->release_n > 0 && nq < PW_RELEASE_CAP) {
            to_queue[nq++] = s->release_q[--s->release_n];
        }
        quit_now = s->quit;
        pthread_mutex_unlock(&s->mu);

        for (size_t i = 0; i < nq; i++) {
            pw_stream_queue_buffer(s->stream, to_queue[i]);
        }
        if (quit_now) break;
    }

    /* Return any unconsumed pending frame before teardown. */
    struct pw_buffer *left = NULL;
    pthread_mutex_lock(&s->mu);
    if (s->has_pending) {
        left = s->pending.pw;
        s->has_pending = 0;
    }
    pthread_mutex_unlock(&s->mu);
    if (left) {
        pw_stream_queue_buffer(s->stream, left);
    }

    pw_loop_leave(loop);
    pw_stream_destroy(s->stream);
    s->stream = NULL;
    pw_core_disconnect(core);
    pw_context_destroy(ctx);
    pw_loop_destroy(loop);

    pthread_mutex_lock(&s->mu);
    s->done = 1;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
    return NULL;
}

static void abs_deadline_mono(struct timespec *ts, uint32_t timeout_ms) {
    clock_gettime(CLOCK_MONOTONIC, ts);
    uint64_t add_ns = (uint64_t)timeout_ms * 1000000ULL;
    uint64_t total_ns = (uint64_t)ts->tv_nsec + add_ns;
    ts->tv_sec += (time_t)(total_ns / 1000000000ULL);
    ts->tv_nsec = (long)(total_ns % 1000000000ULL);
}

void planck_pw_stream_close(uint8_t *raw);

uint8_t *planck_pw_stream_open(
    int32_t pw_fd,
    uint32_t node_id,
    const uint8_t *param0,
    size_t param0_len,
    const uint8_t *param1,
    size_t param1_len,
    uint32_t timeout_ms,
    uint32_t *width_out,
    uint32_t *height_out,
    uint32_t *fourcc_out,
    uint64_t *modifier_out,
    uint32_t *has_modifier_out,
    uint8_t *err_out,
    size_t err_cap
) {
    if (pw_fd < 0 || !width_out || !height_out || !fourcc_out || !modifier_out || !has_modifier_out) {
        write_err(err_out, err_cap, "pipewire: invalid arguments");
        return NULL;
    }
    pthread_once(&g_pw_once, init_pw_once);
    if (timeout_ms == 0u) timeout_ms = 10000u;

    planck_pw_stream *s = (planck_pw_stream *)calloc(1, sizeof(*s));
    if (!s) {
        write_err(err_out, err_cap, "pipewire: out of memory");
        return NULL;
    }
    s->pw_fd = pw_fd;
    s->node_id = node_id;

    if (param0 && param0_len > 0) {
        s->param0 = (uint8_t *)malloc(param0_len);
        if (!s->param0) {
            free(s);
            write_err(err_out, err_cap, "pipewire: out of memory");
            return NULL;
        }
        memcpy(s->param0, param0, param0_len);
        s->param0_len = param0_len;
    }
    if (param1 && param1_len > 0) {
        s->param1 = (uint8_t *)malloc(param1_len);
        if (!s->param1) {
            free(s->param0);
            free(s);
            write_err(err_out, err_cap, "pipewire: out of memory");
            return NULL;
        }
        memcpy(s->param1, param1, param1_len);
        s->param1_len = param1_len;
    }

    pthread_mutex_init(&s->mu, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&s->cv, &attr);
    pthread_condattr_destroy(&attr);

    if (pthread_create(&s->thread, NULL, pw_loop_thread, s) != 0) {
        pthread_cond_destroy(&s->cv);
        pthread_mutex_destroy(&s->mu);
        free(s->param0);
        free(s->param1);
        free(s);
        write_err(err_out, err_cap, "pipewire: failed to spawn loop thread");
        return NULL;
    }
    s->thread_started = 1;

    struct timespec dl;
    abs_deadline_mono(&dl, timeout_ms);
    pthread_mutex_lock(&s->mu);
    while (s->ready == 0 && !s->done) {
        if (pthread_cond_timedwait(&s->cv, &s->mu, &dl) == ETIMEDOUT) {
            break;
        }
    }
    int ready = s->ready;
    char msg[256];
    memcpy(msg, s->err_msg, sizeof(msg));
    pthread_mutex_unlock(&s->mu);

    if (ready <= 0) {
        if (msg[0] != '\0') {
            write_err(err_out, err_cap, "%s", msg);
        } else {
            write_err(err_out, err_cap, "pipewire: the stream negotiated no format in %u ms", timeout_ms);
        }
        planck_pw_stream_close((uint8_t *)s);
        return NULL;
    }

    *width_out = s->fmt_width;
    *height_out = s->fmt_height;
    *fourcc_out = s->fmt_fourcc;
    *modifier_out = s->fmt_modifier;
    *has_modifier_out = s->fmt_has_modifier ? 1u : 0u;
    return (uint8_t *)s;
}

int32_t planck_pw_stream_release(uint8_t *raw) {
    if (!raw) return PLANCK_SHIM_ERR_INVALID;
    planck_pw_stream *s = (planck_pw_stream *)raw;
    pthread_mutex_lock(&s->mu);
    if (s->held && s->release_n < PW_RELEASE_CAP) {
        s->release_q[s->release_n++] = s->held;
        s->held = NULL;
        pthread_cond_broadcast(&s->cv);
    }
    pthread_mutex_unlock(&s->mu);
    return PLANCK_SHIM_OK;
}

/* The picture in memory that planck_pw_stream_next gave last, until it is
 * released. NULL when there is none or it is not laid out like this. */
const uint8_t *planck_pw_stream_pixels(
    uint8_t *raw, uint32_t width, uint32_t height, uint32_t pitch, size_t *size
) {
    planck_pw_stream *s = (planck_pw_stream *)raw;
    if (!s || !size) return NULL;
    const uint8_t *pixels = NULL;
    pthread_mutex_lock(&s->mu);
    const pw_frame_slot *f = &s->held_frame;
    if (s->held && f->memory && f->width == width && f->height == height && f->pitches[0] == pitch) {
        pixels = (const uint8_t *)(uintptr_t)f->cpu_addr;
        *size = f->cpu_size;
    }
    pthread_mutex_unlock(&s->mu);
    return pixels;
}

int32_t planck_pw_stream_next(
    uint8_t *raw,
    uint32_t timeout_ms,
    uint32_t *fourcc_out,
    uint64_t *modifier_out,
    uint32_t *width_out,
    uint32_t *height_out,
    uint32_t *planes_out,
    int32_t *fds_out,
    size_t fds_len,
    uint32_t *offsets_out,
    size_t offsets_len,
    uint32_t *pitches_out,
    size_t pitches_len,
    uint32_t *memory_out,
    uint64_t *serial_out,
    uint64_t *cpu_addr_out,
    uint64_t *presented_ns_out,
    uint64_t *acquired_ns_out,
    uint8_t *err_out,
    size_t err_cap
) {
    if (!raw || !fourcc_out || !modifier_out || !width_out || !height_out || !planes_out ||
        !fds_out || fds_len < 4u || !offsets_out || offsets_len < 4u ||
        !pitches_out || pitches_len < 4u || !memory_out || !serial_out ||
        !cpu_addr_out || !presented_ns_out || !acquired_ns_out) {
        return PLANCK_SHIM_ERR_INVALID;
    }
    planck_pw_stream *s = (planck_pw_stream *)raw;
    planck_pw_stream_release(raw);

    struct timespec dl;
    abs_deadline_mono(&dl, timeout_ms);
    pthread_mutex_lock(&s->mu);
    while (!s->has_pending && !s->done) {
        if (timeout_ms == 0u) break;
        if (pthread_cond_timedwait(&s->cv, &s->mu, &dl) == ETIMEDOUT) {
            break;
        }
    }
    if (s->has_pending) {
        pw_frame_slot f = s->pending;
        s->has_pending = 0;
        s->held = f.pw;
        s->held_frame = f;
        pthread_mutex_unlock(&s->mu);

        *fourcc_out = f.fourcc;
        *modifier_out = f.modifier;
        *width_out = f.width;
        *height_out = f.height;
        *planes_out = f.planes;
        for (int i = 0; i < 4; i++) {
            fds_out[i] = f.fds[i];
            offsets_out[i] = f.offsets[i];
            pitches_out[i] = f.pitches[i];
        }
        *memory_out = f.memory;
        *serial_out = f.serial;
        *cpu_addr_out = f.cpu_addr;
        *presented_ns_out = f.presented_ns;
        *acquired_ns_out = mono_ns();
        return PLANCK_SHIM_OK;
    }
    int done = s->done;
    char msg[256];
    memcpy(msg, s->err_msg, sizeof(msg));
    pthread_mutex_unlock(&s->mu);

    if (done) {
        write_err(err_out, err_cap, "%s", msg[0] ? msg : "capture: access lost");
        return PLANCK_SHIM_ERR_LOST;
    }
    return PLANCK_SHIM_ERR_TIMEOUT;
}

void planck_pw_stream_close(uint8_t *raw) {
    if (!raw) return;
    planck_pw_stream *s = (planck_pw_stream *)raw;
    pthread_mutex_lock(&s->mu);
    if (s->held && s->release_n < PW_RELEASE_CAP) {
        s->release_q[s->release_n++] = s->held;
        s->held = NULL;
    }
    s->quit = 1;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);

    if (s->thread_started) {
        pthread_join(s->thread, NULL);
        s->thread_started = 0;
    }
    if (s->pw_fd >= 0) {
        close(s->pw_fd);
        s->pw_fd = -1;
    }
    pthread_cond_destroy(&s->cv);
    pthread_mutex_destroy(&s->mu);
    free(s->param0);
    free(s->param1);
    free(s);
}
