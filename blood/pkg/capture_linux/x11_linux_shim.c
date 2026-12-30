/*
 * Narrow C11 shim bridging `planck.capture_linux` to Linux X11 via XCB
 * (`libxcb`, `xcb-shm`, `xcb-randr`, `xcb-xfixes`) and SysV shared memory.
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <time.h>

#include <xcb/randr.h>
#include <xcb/shm.h>
#include <xcb/xcb.h>
#include <xcb/xfixes.h>

#define PLANCK_SHIM_OK             0
#define PLANCK_SHIM_ERR_INVALID   -1
#define PLANCK_SHIM_ERR_NOMEM     -2
#define PLANCK_SHIM_ERR_NO_DISP   -3
#define PLANCK_SHIM_ERR_NO_EXT    -4
#define PLANCK_SHIM_ERR_TIMEOUT   -5
#define PLANCK_SHIM_ERR_LOST      -6
#define PLANCK_SHIM_ERR_SMALL_BUF -7
#define PLANCK_SHIM_ERR_UNSUP     -11
#define PLANCK_SHIM_ERR_BACKEND   -12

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

uint64_t planck_x11_mono_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

void planck_x11_sleep_ns(uint64_t ns) {
    if (ns == 0u) return;
    struct timespec req;
    req.tv_sec = (time_t)(ns / 1000000000ULL);
    req.tv_nsec = (long)(ns % 1000000000ULL);
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
        /* continue remaining time */
    }
}

static xcb_screen_t *screen_at(xcb_connection_t *c, int screen_num) {
    const xcb_setup_t *setup = xcb_get_setup(c);
    if (!setup) return NULL;
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(setup);
    for (int i = 0; i < screen_num && it.rem > 0; i++) {
        xcb_screen_next(&it);
    }
    return it.rem > 0 ? it.data : NULL;
}

static int xcb_open_default(xcb_connection_t **c_out, xcb_screen_t **scr_out, uint8_t *err, size_t err_cap) {
    const char *disp = getenv("DISPLAY");
    if (!disp || disp[0] == '\0') {
        write_err(err, err_cap, "x11: no X display: DISPLAY is not set");
        return PLANCK_SHIM_ERR_NO_DISP;
    }
    int screen_num = 0;
    xcb_connection_t *c = xcb_connect(NULL, &screen_num);
    if (!c || xcb_connection_has_error(c)) {
        if (c) xcb_disconnect(c);
        write_err(err, err_cap, "x11: no X display: cannot open \"%s\"", disp);
        return PLANCK_SHIM_ERR_NO_DISP;
    }
    xcb_screen_t *scr = screen_at(c, screen_num);
    if (!scr) {
        xcb_disconnect(c);
        write_err(err, err_cap, "x11: no default X screen");
        return PLANCK_SHIM_ERR_NO_DISP;
    }
    *c_out = c;
    *scr_out = scr;
    return PLANCK_SHIM_OK;
}

int32_t planck_x11_available(void) {
    xcb_connection_t *c = NULL;
    xcb_screen_t *scr = NULL;
    int rc = xcb_open_default(&c, &scr, NULL, 0);
    if (rc != PLANCK_SHIM_OK) return rc;
    xcb_disconnect(c);
    return PLANCK_SHIM_OK;
}

int32_t planck_x11_is_xwayland(void) {
    xcb_connection_t *c = NULL;
    xcb_screen_t *scr = NULL;
    if (xcb_open_default(&c, &scr, NULL, 0) != PLANCK_SHIM_OK) {
        return 0;
    }
    static const char ext_name[] = "XWAYLAND";
    xcb_query_extension_cookie_t ck = xcb_query_extension(c, (uint16_t)(sizeof(ext_name) - 1u), ext_name);
    xcb_query_extension_reply_t *rep = xcb_query_extension_reply(c, ck, NULL);
    int present = (rep && rep->present) ? 1 : 0;
    free(rep);
    xcb_disconnect(c);
    return present;
}

/* Display record serialization format:
 *   x: i32 LE
 *   y: i32 LE
 *   w: u32 LE
 *   h: u32 LE
 *   refresh_centihz: u32 LE  (Hz * 100, e.g. 5993 for 59.93 Hz)
 *   primary: u8
 *   id_len: u16 LE
 *   id_bytes: [u8; id_len]
 */
typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    int failed;
} disp_buf;

static void disp_buf_put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8u) & 0xffu);
    p[2] = (uint8_t)((v >> 16u) & 0xffu);
    p[3] = (uint8_t)((v >> 24u) & 0xffu);
}

static void disp_buf_append(
    disp_buf *b,
    int32_t x,
    int32_t y,
    uint32_t w,
    uint32_t h,
    uint32_t refresh_centihz,
    uint8_t primary,
    const char *id,
    size_t id_len
) {
    if (b->failed) return;
    if (id_len > UINT16_MAX) id_len = UINT16_MAX;
    size_t rec = 4u * 5u + 1u + 2u + id_len;
    if (b->len + rec > b->cap) {
        size_t nc = b->cap ? b->cap * 2u : 512u;
        while (nc < b->len + rec) nc *= 2u;
        uint8_t *nb = (uint8_t *)realloc(b->buf, nc);
        if (!nb) {
            b->failed = 1;
            return;
        }
        b->buf = nb;
        b->cap = nc;
    }
    uint8_t *p = b->buf + b->len;
    disp_buf_put_u32(p + 0u, (uint32_t)x);
    disp_buf_put_u32(p + 4u, (uint32_t)y);
    disp_buf_put_u32(p + 8u, w);
    disp_buf_put_u32(p + 12u, h);
    disp_buf_put_u32(p + 16u, refresh_centihz);
    p[20] = primary;
    p[21] = (uint8_t)(id_len & 0xffu);
    p[22] = (uint8_t)((id_len >> 8u) & 0xffu);
    if (id_len > 0 && id) {
        memcpy(p + 23u, id, id_len);
    }
    b->len += rec;
}

static uint32_t calc_mode_centihz(const xcb_randr_mode_info_t *mi) {
    double v = (double)mi->vtotal;
    if (mi->mode_flags & XCB_RANDR_MODE_FLAG_DOUBLE_SCAN) {
        v *= 2.0;
    }
    if (mi->mode_flags & XCB_RANDR_MODE_FLAG_INTERLACE) {
        v /= 2.0;
    }
    if (mi->htotal == 0 || v <= 0.0) return 0u;
    double hz = (double)mi->dot_clock / ((double)mi->htotal * v);
    double chz = floor(hz * 100.0 + 0.5);
    if (chz < 0.0) return 0u;
    return (uint32_t)chz;
}

static uint32_t query_output_centihz(
    xcb_connection_t *c,
    xcb_randr_get_screen_resources_current_reply_t *res,
    xcb_randr_output_t output
) {
    if (!res || output == XCB_NONE) return 0u;
    xcb_randr_get_output_info_cookie_t ock = xcb_randr_get_output_info(c, output, res->config_timestamp);
    xcb_randr_get_output_info_reply_t *oi = xcb_randr_get_output_info_reply(c, ock, NULL);
    if (!oi) return 0u;
    xcb_randr_crtc_t crtc = oi->crtc;
    free(oi);
    if (crtc == XCB_NONE) return 0u;

    xcb_randr_get_crtc_info_cookie_t cck = xcb_randr_get_crtc_info(c, crtc, res->config_timestamp);
    xcb_randr_get_crtc_info_reply_t *ci = xcb_randr_get_crtc_info_reply(c, cck, NULL);
    if (!ci) return 0u;
    xcb_randr_mode_t mode = ci->mode;
    free(ci);
    if (mode == XCB_NONE) return 0u;

    const xcb_randr_mode_info_t *modes = xcb_randr_get_screen_resources_current_modes(res);
    int nmodes = xcb_randr_get_screen_resources_current_modes_length(res);
    for (int i = 0; i < nmodes; i++) {
        if (modes[i].id == mode) {
            return calc_mode_centihz(&modes[i]);
        }
    }
    return 0u;
}

int32_t planck_x11_list_displays(
    uint8_t *out,
    size_t out_cap,
    size_t *needed_out,
    uint8_t *err_out,
    size_t err_cap
) {
    if (!needed_out) return PLANCK_SHIM_ERR_INVALID;
    *needed_out = 0;

    xcb_connection_t *c = NULL;
    xcb_screen_t *scr = NULL;
    int rc = xcb_open_default(&c, &scr, err_out, err_cap);
    if (rc != PLANCK_SHIM_OK) return rc;

    disp_buf db;
    memset(&db, 0, sizeof(db));

    const xcb_query_extension_reply_t *rr_ext = xcb_get_extension_data(c, &xcb_randr_id);
    int used_randr = 0;

    if (rr_ext && rr_ext->present) {
        xcb_randr_get_monitors_cookie_t mck = xcb_randr_get_monitors(c, scr->root, 1);
        xcb_randr_get_monitors_reply_t *mrep = xcb_randr_get_monitors_reply(c, mck, NULL);
        if (mrep && mrep->nMonitors > 0) {
            xcb_randr_get_screen_resources_current_cookie_t rck =
                xcb_randr_get_screen_resources_current(c, scr->root);
            xcb_randr_get_screen_resources_current_reply_t *res =
                xcb_randr_get_screen_resources_current_reply(c, rck, NULL);

            xcb_randr_monitor_info_iterator_t it = xcb_randr_get_monitors_monitors_iterator(mrep);
            int idx = 0;
            for (; it.rem > 0; xcb_randr_monitor_info_next(&it), idx++) {
                const xcb_randr_monitor_info_t *m = it.data;
                char fallback_id[32];
                const char *name_ptr = NULL;
                size_t name_len = 0;
                xcb_get_atom_name_reply_t *an = NULL;
                if (m->name != XCB_ATOM_NONE) {
                    xcb_get_atom_name_cookie_t ack = xcb_get_atom_name(c, m->name);
                    an = xcb_get_atom_name_reply(c, ack, NULL);
                    if (an) {
                        int al = xcb_get_atom_name_name_length(an);
                        if (al > 0) {
                            name_ptr = xcb_get_atom_name_name(an);
                            name_len = (size_t)al;
                        }
                    }
                }
                if (!name_ptr || name_len == 0) {
                    int n = snprintf(fallback_id, sizeof(fallback_id), "%d", idx);
                    name_ptr = fallback_id;
                    name_len = n > 0 ? (size_t)n : 0u;
                }

                uint32_t chz = 6000u;
                if (res && m->nOutput > 0) {
                    const xcb_randr_output_t *outs = xcb_randr_monitor_info_outputs(m);
                    uint32_t q = query_output_centihz(c, res, outs[0]);
                    if (q > 0u) chz = q;
                }

                disp_buf_append(
                    &db,
                    (int32_t)m->x,
                    (int32_t)m->y,
                    (uint32_t)m->width,
                    (uint32_t)m->height,
                    chz,
                    m->primary ? 1u : 0u,
                    name_ptr,
                    name_len
                );
                free(an);
            }
            free(res);
            used_randr = 1;
        }
        free(mrep);
    }

    if (!used_randr) {
        static const char whole_id[] = "screen";
        disp_buf_append(
            &db,
            0,
            0,
            (uint32_t)scr->width_in_pixels,
            (uint32_t)scr->height_in_pixels,
            6000u,
            1u,
            whole_id,
            sizeof(whole_id) - 1u
        );
    }

    xcb_disconnect(c);

    if (db.failed) {
        free(db.buf);
        write_err(err_out, err_cap, "x11: out of memory listing displays");
        return PLANCK_SHIM_ERR_NOMEM;
    }

    *needed_out = db.len;
    if (db.len > out_cap) {
        free(db.buf);
        return PLANCK_SHIM_ERR_SMALL_BUF;
    }
    if (db.len > 0 && out) {
        memcpy(out, db.buf, db.len);
    }
    free(db.buf);
    return PLANCK_SHIM_OK;
}

int32_t planck_x11_resource_manager(uint8_t *out, size_t out_cap, size_t *needed_out) {
    if (!needed_out) return PLANCK_SHIM_ERR_INVALID;
    *needed_out = 0;

    xcb_connection_t *c = NULL;
    xcb_screen_t *scr = NULL;
    if (xcb_open_default(&c, &scr, NULL, 0) != PLANCK_SHIM_OK) {
        return PLANCK_SHIM_ERR_NO_DISP;
    }
    xcb_get_property_cookie_t ck = xcb_get_property(
        c, 0, scr->root, XCB_ATOM_RESOURCE_MANAGER, XCB_ATOM_STRING, 0, 16384u
    );
    xcb_get_property_reply_t *rep = xcb_get_property_reply(c, ck, NULL);
    int32_t rc = PLANCK_SHIM_OK;
    if (rep) {
        int len = xcb_get_property_value_length(rep);
        if (len > 0) {
            *needed_out = (size_t)len;
            if ((size_t)len > out_cap) {
                rc = PLANCK_SHIM_ERR_SMALL_BUF;
            } else if (out) {
                memcpy(out, xcb_get_property_value(rep), (size_t)len);
            }
        }
        free(rep);
    }
    xcb_disconnect(c);
    return rc;
}

/* Shared thread-safe cursor connection so polling pointer/cursor does not
 * open a fresh X11 socket on every frame. */
static pthread_mutex_t g_cursor_mu = PTHREAD_MUTEX_INITIALIZER;
static xcb_connection_t *g_cursor_conn = NULL;
static xcb_window_t g_cursor_root = XCB_NONE;
static int g_cursor_xfixes_ok = 0;

static int cursor_conn_locked(uint8_t *err, size_t err_cap) {
    if (g_cursor_conn && !xcb_connection_has_error(g_cursor_conn)) {
        return PLANCK_SHIM_OK;
    }
    if (g_cursor_conn) {
        xcb_disconnect(g_cursor_conn);
        g_cursor_conn = NULL;
        g_cursor_root = XCB_NONE;
        g_cursor_xfixes_ok = 0;
    }
    xcb_connection_t *c = NULL;
    xcb_screen_t *scr = NULL;
    int rc = xcb_open_default(&c, &scr, err, err_cap);
    if (rc != PLANCK_SHIM_OK) return rc;

    const xcb_query_extension_reply_t *fx = xcb_get_extension_data(c, &xcb_xfixes_id);
    if (fx && fx->present) {
        xcb_xfixes_query_version_cookie_t vck = xcb_xfixes_query_version(c, 5, 0);
        xcb_xfixes_query_version_reply_t *vrep = xcb_xfixes_query_version_reply(c, vck, NULL);
        if (vrep) {
            g_cursor_xfixes_ok = 1;
            free(vrep);
        }
    }
    g_cursor_conn = c;
    g_cursor_root = scr->root;
    return PLANCK_SHIM_OK;
}

int32_t planck_x11_pointer(int32_t *x_out, int32_t *y_out, uint8_t *err_out, size_t err_cap) {
    if (!x_out || !y_out) return PLANCK_SHIM_ERR_INVALID;
    pthread_mutex_lock(&g_cursor_mu);
    int rc = cursor_conn_locked(err_out, err_cap);
    if (rc != PLANCK_SHIM_OK) {
        pthread_mutex_unlock(&g_cursor_mu);
        return rc;
    }
    xcb_query_pointer_cookie_t ck = xcb_query_pointer(g_cursor_conn, g_cursor_root);
    xcb_generic_error_t *xerr = NULL;
    xcb_query_pointer_reply_t *rep = xcb_query_pointer_reply(g_cursor_conn, ck, &xerr);
    pthread_mutex_unlock(&g_cursor_mu);
    if (xerr || !rep) {
        free(xerr);
        free(rep);
        write_err(err_out, err_cap, "x11: XQueryPointer failed");
        return PLANCK_SHIM_ERR_BACKEND;
    }
    if (!rep->same_screen) {
        free(rep);
        write_err(err_out, err_cap, "x11: the pointer is on another screen");
        return PLANCK_SHIM_ERR_BACKEND;
    }
    *x_out = (int32_t)rep->root_x;
    *y_out = (int32_t)rep->root_y;
    free(rep);
    return PLANCK_SHIM_OK;
}

/* meta_out[6] = { x, y, w, h, hot_x, hot_y } */
int32_t planck_x11_cursor_image(
    uint32_t with_pixels,
    int32_t *meta_out,
    size_t meta_len,
    uint64_t *serial_out,
    uint32_t *pixels_out,
    size_t pixels_cap,
    size_t *pixels_needed_out,
    uint8_t *err_out,
    size_t err_cap
) {
    if (!meta_out || meta_len < 6u || !serial_out || !pixels_needed_out) {
        return PLANCK_SHIM_ERR_INVALID;
    }
    *pixels_needed_out = 0;

    pthread_mutex_lock(&g_cursor_mu);
    int rc = cursor_conn_locked(err_out, err_cap);
    if (rc != PLANCK_SHIM_OK) {
        pthread_mutex_unlock(&g_cursor_mu);
        return rc;
    }
    if (!g_cursor_xfixes_ok) {
        pthread_mutex_unlock(&g_cursor_mu);
        write_err(err_out, err_cap, "x11: no XFixes");
        return PLANCK_SHIM_ERR_NO_EXT;
    }
    xcb_xfixes_get_cursor_image_cookie_t ck = xcb_xfixes_get_cursor_image(g_cursor_conn);
    xcb_generic_error_t *xerr = NULL;
    xcb_xfixes_get_cursor_image_reply_t *rep = xcb_xfixes_get_cursor_image_reply(g_cursor_conn, ck, &xerr);
    pthread_mutex_unlock(&g_cursor_mu);

    if (xerr || !rep) {
        free(xerr);
        free(rep);
        write_err(err_out, err_cap, "x11: XFixesGetCursorImage failed");
        return PLANCK_SHIM_ERR_BACKEND;
    }

    meta_out[0] = (int32_t)rep->x;
    meta_out[1] = (int32_t)rep->y;
    meta_out[2] = (int32_t)rep->width;
    meta_out[3] = (int32_t)rep->height;
    meta_out[4] = (int32_t)rep->xhot;
    meta_out[5] = (int32_t)rep->yhot;
    *serial_out = (uint64_t)rep->cursor_serial;

    if (with_pixels != 0u && rep->width > 0 && rep->height > 0) {
        int n = xcb_xfixes_get_cursor_image_cursor_image_length(rep);
        size_t need = n > 0 ? (size_t)n : 0u;
        *pixels_needed_out = need;
        if (need > pixels_cap) {
            free(rep);
            return PLANCK_SHIM_ERR_SMALL_BUF;
        }
        if (need > 0 && pixels_out) {
            const uint32_t *px = xcb_xfixes_get_cursor_image_cursor_image(rep);
            memcpy(pixels_out, px, need * sizeof(uint32_t));
        }
    }

    free(rep);
    return PLANCK_SHIM_OK;
}

/* -------------------------------------------------------------------------- */
/* MIT-SHM capture source                                                     */
/* -------------------------------------------------------------------------- */

typedef struct {
    xcb_connection_t *conn;
    xcb_window_t root;
    xcb_shm_seg_t seg;
    int attached;
    void *shm_addr;
    size_t shm_size;
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t root_width;
    uint32_t root_height;
} planck_x11_source;

static int verify_bgrx_root(xcb_connection_t *c, xcb_screen_t *scr, uint8_t *err, size_t err_cap) {
    if (scr->root_depth != 24 && scr->root_depth != 32) {
        write_err(err, err_cap, "x11: a %u-bit screen; capture takes 24 and 32 bits", (unsigned)scr->root_depth);
        return PLANCK_SHIM_ERR_UNSUP;
    }
    const xcb_setup_t *setup = xcb_get_setup(c);
    uint8_t bpp = 0;
    xcb_format_iterator_t fit = xcb_setup_pixmap_formats_iterator(setup);
    for (; fit.rem > 0; xcb_format_next(&fit)) {
        if (fit.data->depth == scr->root_depth) {
            bpp = fit.data->bits_per_pixel;
            break;
        }
    }
    uint32_t red_mask = 0;
    xcb_depth_iterator_t dit = xcb_screen_allowed_depths_iterator(scr);
    for (; dit.rem > 0; xcb_depth_next(&dit)) {
        if (dit.data->depth != scr->root_depth) continue;
        xcb_visualtype_iterator_t vit = xcb_depth_visuals_iterator(dit.data);
        for (; vit.rem > 0; xcb_visualtype_next(&vit)) {
            if (vit.data->visual_id == scr->root_visual) {
                red_mask = vit.data->red_mask;
                break;
            }
        }
    }
    if (bpp != 32 || red_mask != 0xff0000u) {
        write_err(err, err_cap, "x11: pixels of %u bits with red mask 0x%x; capture takes BGRX",
                  (unsigned)bpp, red_mask);
        return PLANCK_SHIM_ERR_UNSUP;
    }
    return PLANCK_SHIM_OK;
}

uint8_t *planck_x11_source_open(
    int32_t x,
    int32_t y,
    uint32_t width,
    uint32_t height,
    uint32_t *pitch_out,
    uint64_t *cpu_addr_out,
    uint8_t *err_out,
    size_t err_cap
) {
    if (width == 0 || height == 0 || !pitch_out || !cpu_addr_out) {
        write_err(err_out, err_cap, "x11: invalid capture dimensions");
        return NULL;
    }
    xcb_connection_t *c = NULL;
    xcb_screen_t *scr = NULL;
    if (xcb_open_default(&c, &scr, err_out, err_cap) != PLANCK_SHIM_OK) {
        return NULL;
    }

    const xcb_query_extension_reply_t *shm_ext = xcb_get_extension_data(c, &xcb_shm_id);
    if (!shm_ext || !shm_ext->present) {
        xcb_disconnect(c);
        write_err(err_out, err_cap, "x11: the X server has no MIT-SHM (a remote display?)");
        return NULL;
    }
    xcb_shm_query_version_cookie_t vck = xcb_shm_query_version(c);
    xcb_shm_query_version_reply_t *vrep = xcb_shm_query_version_reply(c, vck, NULL);
    if (!vrep) {
        xcb_disconnect(c);
        write_err(err_out, err_cap, "x11: MIT-SHM query version failed");
        return NULL;
    }
    free(vrep);

    if (verify_bgrx_root(c, scr, err_out, err_cap) != PLANCK_SHIM_OK) {
        xcb_disconnect(c);
        return NULL;
    }

    uint64_t pitch64 = (uint64_t)width * 4ULL;
    uint64_t size64 = pitch64 * (uint64_t)height;
    if (pitch64 > UINT32_MAX || size64 == 0 || size64 > (uint64_t)SIZE_MAX) {
        xcb_disconnect(c);
        write_err(err_out, err_cap, "x11: SHM buffer size overflow");
        return NULL;
    }

    int shmid = shmget(IPC_PRIVATE, (size_t)size64, IPC_CREAT | 0600);
    if (shmid < 0) {
        write_err(err_out, err_cap, "x11: shmget: %s", strerror(errno));
        xcb_disconnect(c);
        return NULL;
    }
    void *addr = shmat(shmid, NULL, 0);
    /* Mark for removal immediately so segment is freed on detach/exit. */
    shmctl(shmid, IPC_RMID, NULL);
    if (addr == (void *)-1) {
        write_err(err_out, err_cap, "x11: shmat: %s", strerror(errno));
        xcb_disconnect(c);
        return NULL;
    }

    xcb_shm_seg_t seg = xcb_generate_id(c);
    xcb_void_cookie_t ack = xcb_shm_attach_checked(c, seg, (uint32_t)shmid, 0);
    xcb_generic_error_t *aerr = xcb_request_check(c, ack);
    if (aerr) {
        write_err(err_out, err_cap, "x11: XShmAttach failed (X error %u)", (unsigned)aerr->error_code);
        free(aerr);
        shmdt(addr);
        xcb_disconnect(c);
        return NULL;
    }

    planck_x11_source *s = (planck_x11_source *)calloc(1, sizeof(*s));
    if (!s) {
        xcb_shm_detach(c, seg);
        xcb_flush(c);
        shmdt(addr);
        xcb_disconnect(c);
        write_err(err_out, err_cap, "x11: out of memory");
        return NULL;
    }
    s->conn = c;
    s->root = scr->root;
    s->seg = seg;
    s->attached = 1;
    s->shm_addr = addr;
    s->shm_size = (size_t)size64;
    s->x = x;
    s->y = y;
    s->width = width;
    s->height = height;
    s->pitch = (uint32_t)pitch64;
    s->root_width = scr->width_in_pixels;
    s->root_height = scr->height_in_pixels;
    /* A screen that grows leaves every later grab valid, but of a part of it.
     * Hear of the change, so that the capture opens again on the whole. */
    uint32_t events = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
    xcb_change_window_attributes(c, scr->root, XCB_CW_EVENT_MASK, &events);

    *pitch_out = s->pitch;
    *cpu_addr_out = (uint64_t)(uintptr_t)addr;
    return (uint8_t *)s;
}

int32_t planck_x11_source_grab(
    uint8_t *raw,
    uint64_t *presented_ns_out,
    uint64_t *acquired_ns_out,
    uint32_t *x_error_out
) {
    if (!raw || !presented_ns_out || !acquired_ns_out || !x_error_out) {
        return PLANCK_SHIM_ERR_INVALID;
    }
    planck_x11_source *s = (planck_x11_source *)raw;
    *x_error_out = 0u;
    uint64_t at = planck_x11_mono_ns();

    xcb_shm_get_image_cookie_t ck = xcb_shm_get_image(
        s->conn,
        s->root,
        (int16_t)s->x,
        (int16_t)s->y,
        (uint16_t)s->width,
        (uint16_t)s->height,
        ~0u,
        XCB_IMAGE_FORMAT_Z_PIXMAP,
        s->seg,
        0u
    );
    xcb_generic_error_t *xerr = NULL;
    xcb_shm_get_image_reply_t *rep = xcb_shm_get_image_reply(s->conn, ck, &xerr);
    uint64_t acq = planck_x11_mono_ns();
    if (xerr || !rep) {
        if (xerr) {
            *x_error_out = (uint32_t)xerr->error_code;
            free(xerr);
        }
        free(rep);
        return PLANCK_SHIM_ERR_LOST;
    }
    free(rep);
    int resized = 0;
    xcb_generic_event_t *ev;
    while ((ev = xcb_poll_for_queued_event(s->conn)) != NULL) {
        if ((ev->response_type & 0x7fu) == XCB_CONFIGURE_NOTIFY) {
            const xcb_configure_notify_event_t *cn = (const xcb_configure_notify_event_t *)ev;
            resized |= cn->window == s->root && (cn->width != s->root_width || cn->height != s->root_height);
        }
        free(ev);
    }
    if (resized) {
        return PLANCK_SHIM_ERR_LOST;
    }
    *presented_ns_out = at;
    *acquired_ns_out = acq;
    return PLANCK_SHIM_OK;
}

/* Borrow only the completed image with the layout this segment was sized for. */
const uint8_t *planck_x11_source_pixels(
    uint8_t *raw, uint32_t width, uint32_t height, uint32_t pitch, size_t *size
) {
    const planck_x11_source *s = (const planck_x11_source *)raw;
    if (!s || !size || !s->attached || !s->shm_addr ||
        width != s->width || height != s->height || pitch != s->pitch) {
        return NULL;
    }
    *size = s->shm_size;
    return s->shm_addr;
}

int32_t planck_x11_source_copy_pixels(uint8_t *raw, uint8_t *dst, size_t dst_len) {
    if (!raw || !dst) return PLANCK_SHIM_ERR_INVALID;
    planck_x11_source *s = (planck_x11_source *)raw;
    if (!s->shm_addr) return PLANCK_SHIM_ERR_INVALID;
    size_t n = dst_len < s->shm_size ? dst_len : s->shm_size;
    memcpy(dst, s->shm_addr, n);
    return PLANCK_SHIM_OK;
}

void planck_x11_source_close(uint8_t *raw) {
    if (!raw) return;
    planck_x11_source *s = (planck_x11_source *)raw;
    if (s->conn) {
        if (s->attached) {
            xcb_shm_detach(s->conn, s->seg);
            xcb_flush(s->conn);
            s->attached = 0;
        }
        xcb_disconnect(s->conn);
        s->conn = NULL;
    }
    if (s->shm_addr) {
        shmdt(s->shm_addr);
        s->shm_addr = NULL;
    }
    free(s);
}
