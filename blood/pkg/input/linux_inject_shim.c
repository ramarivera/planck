#define _POSIX_C_SOURCE 200809L

#include <dbus/dbus.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* -------------------------------------------------------------------------
 * X11 XTest dynamic loader shim (avoids hard-linking libX11/libXtst on
 * headless or Wayland-only Linux hosts).
 * ------------------------------------------------------------------------- */

typedef void *(*fn_x_open_display)(const char *);
typedef int (*fn_x_close_display)(void *);
typedef int (*fn_x_flush)(void *);
typedef int (*fn_x_default_screen)(void *);
typedef int (*fn_x_sync)(void *, int);
typedef int (*fn_x_display_dim)(void *, int);
typedef int (*fn_xtest_query_ext)(void *, int *, int *, int *, int *);
typedef int (*fn_xtest_fake_key)(void *, unsigned int, int, unsigned long);
typedef int (*fn_xtest_fake_button)(void *, unsigned int, int, unsigned long);
typedef int (*fn_xtest_fake_motion)(void *, int, int, int, unsigned long);
typedef int (*fn_xtest_fake_relative)(void *, int, int, unsigned long);

typedef struct {
    void *x11_lib;
    void *xtst_lib;
    void *dpy;
    int screen;
    fn_x_close_display close_display;
    fn_x_flush flush;
    fn_x_sync sync;
    fn_x_display_dim width;
    fn_x_display_dim height;
    fn_xtest_fake_key fake_key;
    fn_xtest_fake_button fake_button;
    fn_xtest_fake_motion fake_motion;
    fn_xtest_fake_relative fake_relative;
} PlanckXTest;

static int load_sym(void *lib, const char *name, void *dst_fn_ptr) {
    void *sym = dlsym(lib, name);
    if (sym == NULL) {
        return 0;
    }
    memcpy(dst_fn_ptr, &sym, sizeof(void *));
    return 1;
}

int32_t planck_xtest_open(uint64_t *out_handle) {
    if (out_handle == NULL) {
        return 10;
    }
    *out_handle = 0;

    void *x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL);
    if (x11 == NULL) {
        return 1;
    }
    void *xtst = dlopen("libXtst.so.6", RTLD_NOW | RTLD_GLOBAL);
    if (xtst == NULL) {
        dlclose(x11);
        return 2;
    }

    PlanckXTest *h = (PlanckXTest *)calloc(1, sizeof(PlanckXTest));
    if (h == NULL) {
        dlclose(xtst);
        dlclose(x11);
        return 3;
    }
    h->x11_lib = x11;
    h->xtst_lib = xtst;

    fn_x_open_display open_display = NULL;
    fn_x_default_screen default_screen = NULL;
    fn_xtest_query_ext query_ext = NULL;

    int ok = 1;
    ok &= load_sym(x11, "XOpenDisplay", &open_display);
    ok &= load_sym(x11, "XCloseDisplay", &h->close_display);
    ok &= load_sym(x11, "XFlush", &h->flush);
    ok &= load_sym(x11, "XSync", &h->sync);
    ok &= load_sym(x11, "XDefaultScreen", &default_screen);
    ok &= load_sym(x11, "XDisplayWidth", &h->width);
    ok &= load_sym(x11, "XDisplayHeight", &h->height);
    ok &= load_sym(xtst, "XTestQueryExtension", &query_ext);
    ok &= load_sym(xtst, "XTestFakeKeyEvent", &h->fake_key);
    ok &= load_sym(xtst, "XTestFakeButtonEvent", &h->fake_button);
    ok &= load_sym(xtst, "XTestFakeMotionEvent", &h->fake_motion);
    ok &= load_sym(xtst, "XTestFakeRelativeMotionEvent", &h->fake_relative);

    if (!ok) {
        free(h);
        dlclose(xtst);
        dlclose(x11);
        return 4;
    }

    h->dpy = open_display(NULL);
    if (h->dpy == NULL) {
        free(h);
        dlclose(xtst);
        dlclose(x11);
        return 5;
    }

    int ev = 0, er = 0, major = 0, minor = 0;
    if (query_ext(h->dpy, &ev, &er, &major, &minor) == 0) {
        h->close_display(h->dpy);
        free(h);
        dlclose(xtst);
        dlclose(x11);
        return 6;
    }

    h->screen = default_screen(h->dpy);
    *out_handle = (uint64_t)(uintptr_t)h;
    return 0;
}

int32_t planck_xtest_display_size(uint64_t handle, int32_t *out_w, int32_t *out_h) {
    if (handle == 0 || out_w == NULL || out_h == NULL) {
        return 10;
    }
    PlanckXTest *h = (PlanckXTest *)(uintptr_t)handle;
    *out_w = (int32_t)h->width(h->dpy, h->screen);
    *out_h = (int32_t)h->height(h->dpy, h->screen);
    return 0;
}

int32_t planck_xtest_fake_key(uint64_t handle, uint32_t keycode, int32_t press) {
    if (handle == 0) {
        return 10;
    }
    PlanckXTest *h = (PlanckXTest *)(uintptr_t)handle;
    return h->fake_key(h->dpy, (unsigned int)keycode, (int)press, 0UL) ? 0 : 1;
}

int32_t planck_xtest_fake_button(uint64_t handle, uint32_t button, int32_t press) {
    if (handle == 0) {
        return 10;
    }
    PlanckXTest *h = (PlanckXTest *)(uintptr_t)handle;
    return h->fake_button(h->dpy, (unsigned int)button, (int)press, 0UL) ? 0 : 1;
}

int32_t planck_xtest_fake_motion(uint64_t handle, int32_t x, int32_t y) {
    if (handle == 0) {
        return 10;
    }
    PlanckXTest *h = (PlanckXTest *)(uintptr_t)handle;
    return h->fake_motion(h->dpy, -1, (int)x, (int)y, 0UL) ? 0 : 1;
}

int32_t planck_xtest_fake_relative(uint64_t handle, int32_t dx, int32_t dy) {
    if (handle == 0) {
        return 10;
    }
    PlanckXTest *h = (PlanckXTest *)(uintptr_t)handle;
    return h->fake_relative(h->dpy, (int)dx, (int)dy, 0UL) ? 0 : 1;
}

int32_t planck_xtest_flush(uint64_t handle) {
    if (handle == 0) {
        return 10;
    }
    PlanckXTest *h = (PlanckXTest *)(uintptr_t)handle;
    h->flush(h->dpy);
    return 0;
}

int32_t planck_xtest_sync(uint64_t handle) {
    if (handle == 0) {
        return 10;
    }
    PlanckXTest *h = (PlanckXTest *)(uintptr_t)handle;
    h->sync(h->dpy, 0);
    return 0;
}

int32_t planck_xtest_close(uint64_t handle) {
    if (handle == 0) {
        return 0;
    }
    PlanckXTest *h = (PlanckXTest *)(uintptr_t)handle;
    if (h->dpy != NULL) {
        h->close_display(h->dpy);
        h->dpy = NULL;
    }
    if (h->xtst_lib != NULL) {
        dlclose(h->xtst_lib);
    }
    if (h->x11_lib != NULL) {
        dlclose(h->x11_lib);
    }
    free(h);
    return 0;
}

/* -------------------------------------------------------------------------
 * XDG RemoteDesktop portal D-Bus shim using libdbus-1 private session bus.
 * ------------------------------------------------------------------------- */

static const char *PORTAL_BUS_NAME = "org.freedesktop.portal.Desktop";
static const char *PORTAL_OBJ_PATH = "/org/freedesktop/portal/desktop";
static const char *PORTAL_RD_IFACE = "org.freedesktop.portal.RemoteDesktop";
static const char *PORTAL_REQ_IFACE = "org.freedesktop.portal.Request";
static const char *PORTAL_SESSION_IFACE = "org.freedesktop.portal.Session";

typedef struct {
    DBusConnection *conn;
    char session_handle[256];
} PlanckPortal;

static int copy_bytes_to_cstr(const uint8_t *src, size_t len, char *dst, size_t cap) {
    if (dst == NULL || cap == 0 || len >= cap) {
        return 0;
    }
    if (len > 0 && src == NULL) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        if (src[i] == 0) {
            return 0;
        }
    }
    if (len > 0) {
        memcpy(dst, src, len);
    }
    dst[len] = '\0';
    return 1;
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
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static int build_request_path(const char *sender, const char *token, char *out, size_t cap) {
    if (sender == NULL || token == NULL) {
        return 0;
    }
    if (sender[0] == ':') {
        sender++;
    }
    char clean[128];
    size_t slen = strlen(sender);
    if (slen >= sizeof(clean)) {
        return 0;
    }
    for (size_t i = 0; i < slen; i++) {
        clean[i] = (sender[i] == '.') ? '_' : sender[i];
    }
    clean[slen] = '\0';
    int n = snprintf(out, cap, "/org/freedesktop/portal/desktop/request/%s/%s", clean, token);
    return n > 0 && (size_t)n < cap;
}

static int64_t monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static int32_t wait_portal_response(
    DBusConnection *conn,
    const char *req_handle,
    char *out_session,
    size_t out_session_cap,
    uint32_t *out_devices,
    int *got_devices
) {
    int64_t deadline = monotonic_ms() + 120000LL;
    while (1) {
        int64_t now = monotonic_ms();
        if (now >= deadline) {
            return 20;
        }
        int wait_ms = (int)(deadline - now);
        if (wait_ms > 500) {
            wait_ms = 500;
        }
        if (!dbus_connection_read_write(conn, wait_ms)) {
            return 21;
        }
        DBusMessage *msg = NULL;
        while ((msg = dbus_connection_pop_message(conn)) != NULL) {
            if (!dbus_message_is_signal(msg, PORTAL_REQ_IFACE, "Response")) {
                dbus_message_unref(msg);
                continue;
            }
            const char *mpath = dbus_message_get_path(msg);
            if (mpath == NULL || strcmp(mpath, req_handle) != 0) {
                dbus_message_unref(msg);
                continue;
            }
            DBusMessageIter iter;
            if (!dbus_message_iter_init(msg, &iter) ||
                dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32) {
                dbus_message_unref(msg);
                return 22;
            }
            uint32_t resp_code = 0;
            dbus_message_iter_get_basic(&iter, &resp_code);
            if (resp_code != 0) {
                dbus_message_unref(msg);
                return (int32_t)(100U + resp_code);
            }
            if (dbus_message_iter_next(&iter) &&
                dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_ARRAY) {
                DBusMessageIter dict;
                dbus_message_iter_recurse(&iter, &dict);
                while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
                    DBusMessageIter entry, var;
                    const char *k = NULL;
                    dbus_message_iter_recurse(&dict, &entry);
                    if (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_STRING) {
                        dbus_message_iter_get_basic(&entry, &k);
                        if (dbus_message_iter_next(&entry) &&
                            dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT) {
                            dbus_message_iter_recurse(&entry, &var);
                            int vtype = dbus_message_iter_get_arg_type(&var);
                            if (out_session != NULL && strcmp(k, "session_handle") == 0 &&
                                (vtype == DBUS_TYPE_STRING || vtype == DBUS_TYPE_OBJECT_PATH)) {
                                const char *sh = NULL;
                                dbus_message_iter_get_basic(&var, &sh);
                                if (sh != NULL && strlen(sh) < out_session_cap) {
                                    strcpy(out_session, sh);
                                }
                            } else if (out_devices != NULL && strcmp(k, "devices") == 0 &&
                                       vtype == DBUS_TYPE_UINT32) {
                                dbus_message_iter_get_basic(&var, out_devices);
                                if (got_devices != NULL) {
                                    *got_devices = 1;
                                }
                            }
                        }
                    }
                    dbus_message_iter_next(&dict);
                }
            }
            dbus_message_unref(msg);
            return 0;
        }
    }
}

static int32_t portal_call_request(
    DBusConnection *conn,
    const char *method,
    const char *session_path,
    int include_parent_window,
    const char *handle_token,
    const char *session_token,
    int has_types,
    uint32_t types_val,
    char *out_session,
    size_t out_session_cap,
    uint32_t *out_devices,
    int *got_devices
) {
    const char *sender = dbus_bus_get_unique_name(conn);
    char expected_path[256];
    if (!build_request_path(sender, handle_token, expected_path, sizeof(expected_path))) {
        return 11;
    }
    char match_rule[384];
    snprintf(
        match_rule,
        sizeof(match_rule),
        "type='signal',interface='%s',member='Response',path='%s'",
        PORTAL_REQ_IFACE,
        expected_path
    );

    DBusError err;
    dbus_error_init(&err);
    dbus_bus_add_match(conn, match_rule, &err);
    if (dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        return 12;
    }
    dbus_connection_flush(conn);

    DBusMessage *call = dbus_message_new_method_call(
        PORTAL_BUS_NAME, PORTAL_OBJ_PATH, PORTAL_RD_IFACE, method
    );
    if (call == NULL) {
        dbus_bus_remove_match(conn, match_rule, NULL);
        return 13;
    }
    DBusMessageIter args, dict;
    dbus_message_iter_init_append(call, &args);
    if (session_path != NULL) {
        dbus_message_iter_append_basic(&args, DBUS_TYPE_OBJECT_PATH, &session_path);
    }
    if (include_parent_window) {
        const char *empty = "";
        dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &empty);
    }
    dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &dict);
    append_dict_str(&dict, "handle_token", handle_token);
    if (session_token != NULL) {
        append_dict_str(&dict, "session_handle_token", session_token);
    }
    if (has_types) {
        append_dict_u32(&dict, "types", types_val);
    }
    dbus_message_iter_close_container(&args, &dict);

    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, call, 30000, &err);
    dbus_message_unref(call);
    if (reply == NULL) {
        dbus_error_free(&err);
        dbus_bus_remove_match(conn, match_rule, NULL);
        return 14;
    }

    char actual_handle[256];
    actual_handle[0] = '\0';
    DBusMessageIter riter;
    if (dbus_message_iter_init(reply, &riter) &&
        dbus_message_iter_get_arg_type(&riter) == DBUS_TYPE_OBJECT_PATH) {
        const char *hp = NULL;
        dbus_message_iter_get_basic(&riter, &hp);
        if (hp != NULL && strlen(hp) < sizeof(actual_handle)) {
            strcpy(actual_handle, hp);
        }
    }
    dbus_message_unref(reply);

    if (actual_handle[0] == '\0') {
        dbus_bus_remove_match(conn, match_rule, NULL);
        return 15;
    }

    int32_t rc = wait_portal_response(
        conn, actual_handle, out_session, out_session_cap, out_devices, got_devices
    );
    dbus_bus_remove_match(conn, match_rule, NULL);
    return rc;
}

int32_t planck_portal_open(
    const uint8_t *session_tok,
    size_t session_tok_len,
    const uint8_t *t1,
    size_t t1_len,
    const uint8_t *t2,
    size_t t2_len,
    const uint8_t *t3,
    size_t t3_len,
    uint64_t *out_handle
) {
    if (out_handle == NULL) {
        return 10;
    }
    *out_handle = 0;

    char stok[64], tok1[64], tok2[64], tok3[64];
    if (!copy_bytes_to_cstr(session_tok, session_tok_len, stok, sizeof(stok)) ||
        !copy_bytes_to_cstr(t1, t1_len, tok1, sizeof(tok1)) ||
        !copy_bytes_to_cstr(t2, t2_len, tok2, sizeof(tok2)) ||
        !copy_bytes_to_cstr(t3, t3_len, tok3, sizeof(tok3))) {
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

    PlanckPortal *h = (PlanckPortal *)calloc(1, sizeof(PlanckPortal));
    if (h == NULL) {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        return 2;
    }
    h->conn = conn;

    int32_t rc = portal_call_request(
        conn, "CreateSession", NULL, 0, tok1, stok, 0, 0,
        h->session_handle, sizeof(h->session_handle), NULL, NULL
    );
    if (rc != 0 || h->session_handle[0] == '\0') {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        free(h);
        return rc != 0 ? rc : 30;
    }

    rc = portal_call_request(
        conn, "SelectDevices", h->session_handle, 0, tok2, NULL, 1, 3U,
        NULL, 0, NULL, NULL
    );
    if (rc != 0) {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        free(h);
        return rc;
    }

    uint32_t devices = 0;
    int got_devices = 0;
    rc = portal_call_request(
        conn, "Start", h->session_handle, 1, tok3, NULL, 0, 0,
        NULL, 0, &devices, &got_devices
    );
    if (rc != 0) {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        free(h);
        return rc;
    }
    if (!got_devices || (devices & 3U) == 0U) {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        free(h);
        return 31;
    }

    *out_handle = (uint64_t)(uintptr_t)h;
    return 0;
}

static int32_t portal_notify_send(DBusConnection *conn, DBusMessage *call) {
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, call, 5000, &err);
    dbus_message_unref(call);
    if (reply == NULL) {
        dbus_error_free(&err);
        return 40;
    }
    dbus_message_unref(reply);
    return 0;
}

static DBusMessage *portal_begin_notify(
    const PlanckPortal *h,
    const char *method,
    DBusMessageIter *args
) {
    DBusMessage *call = dbus_message_new_method_call(
        PORTAL_BUS_NAME, PORTAL_OBJ_PATH, PORTAL_RD_IFACE, method
    );
    if (call == NULL) {
        return NULL;
    }
    dbus_message_iter_init_append(call, args);
    const char *spath = h->session_handle;
    dbus_message_iter_append_basic(args, DBUS_TYPE_OBJECT_PATH, &spath);
    DBusMessageIter dict;
    dbus_message_iter_open_container(args, DBUS_TYPE_ARRAY, "{sv}", &dict);
    dbus_message_iter_close_container(args, &dict);
    return call;
}

int32_t planck_portal_notify_key(uint64_t handle, int32_t keycode, uint32_t state) {
    if (handle == 0) {
        return 10;
    }
    PlanckPortal *h = (PlanckPortal *)(uintptr_t)handle;
    DBusMessageIter args;
    DBusMessage *call = portal_begin_notify(h, "NotifyKeyboardKeycode", &args);
    if (call == NULL) {
        return 13;
    }
    dbus_message_iter_append_basic(&args, DBUS_TYPE_INT32, &keycode);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_UINT32, &state);
    return portal_notify_send(h->conn, call);
}

int32_t planck_portal_notify_motion(uint64_t handle, double dx, double dy) {
    if (handle == 0) {
        return 10;
    }
    PlanckPortal *h = (PlanckPortal *)(uintptr_t)handle;
    DBusMessageIter args;
    DBusMessage *call = portal_begin_notify(h, "NotifyPointerMotion", &args);
    if (call == NULL) {
        return 13;
    }
    dbus_message_iter_append_basic(&args, DBUS_TYPE_DOUBLE, &dx);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_DOUBLE, &dy);
    return portal_notify_send(h->conn, call);
}

int32_t planck_portal_notify_button(uint64_t handle, int32_t button, uint32_t state) {
    if (handle == 0) {
        return 10;
    }
    PlanckPortal *h = (PlanckPortal *)(uintptr_t)handle;
    DBusMessageIter args;
    DBusMessage *call = portal_begin_notify(h, "NotifyPointerButton", &args);
    if (call == NULL) {
        return 13;
    }
    dbus_message_iter_append_basic(&args, DBUS_TYPE_INT32, &button);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_UINT32, &state);
    return portal_notify_send(h->conn, call);
}

int32_t planck_portal_notify_axis_discrete(uint64_t handle, uint32_t axis, int32_t steps) {
    if (handle == 0) {
        return 10;
    }
    PlanckPortal *h = (PlanckPortal *)(uintptr_t)handle;
    DBusMessageIter args;
    DBusMessage *call = portal_begin_notify(h, "NotifyPointerAxisDiscrete", &args);
    if (call == NULL) {
        return 13;
    }
    dbus_message_iter_append_basic(&args, DBUS_TYPE_UINT32, &axis);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_INT32, &steps);
    return portal_notify_send(h->conn, call);
}

int32_t planck_portal_close(uint64_t handle) {
    if (handle == 0) {
        return 0;
    }
    PlanckPortal *h = (PlanckPortal *)(uintptr_t)handle;
    if (h->conn != NULL) {
        if (h->session_handle[0] != '\0') {
            DBusMessage *call = dbus_message_new_method_call(
                PORTAL_BUS_NAME, h->session_handle, PORTAL_SESSION_IFACE, "Close"
            );
            if (call != NULL) {
                DBusMessage *reply = dbus_connection_send_with_reply_and_block(
                    h->conn, call, 2000, NULL
                );
                dbus_message_unref(call);
                if (reply != NULL) {
                    dbus_message_unref(reply);
                }
            }
        }
        dbus_connection_close(h->conn);
        dbus_connection_unref(h->conn);
        h->conn = NULL;
    }
    free(h);
    return 0;
}
