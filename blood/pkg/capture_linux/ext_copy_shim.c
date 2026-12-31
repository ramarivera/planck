// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

/*
 * Clean-room C11 session & frame capture loop for `ext-image-copy-capture-v1`
 * + `ext-image-capture-source-v1` over `libwayland-client` with double-buffered
 * `wl_shm` pools.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "ext_copy_internal.h"

static _Atomic uint64_t g_ext_copy_opens = 0u;
static _Atomic uint64_t g_ext_copy_active = 0u;

uint64_t planck_ext_copy_open_count(void) {
    return atomic_load_explicit(&g_ext_copy_opens, memory_order_acquire);
}

uint64_t planck_ext_copy_active_count(void) {
    return atomic_load_explicit(&g_ext_copy_active, memory_order_acquire);
}

typedef struct {
    int32_t x, y, w, h;
} dmg_rect;

typedef struct {
    struct wl_shm_pool *pool;
    struct wl_buffer *buffer;
    uint8_t *data;
    size_t size;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t shm_format;
    bool damaged_all;
    dmg_rect damage[MAX_DAMAGE_RECTS];
    size_t damage_count;
} shm_slot;

typedef struct {
    struct wl_display *display;
    struct wl_shm *shm;
    struct ext_image_copy_capture_manager_v1 *copy_mgr;
    struct ext_output_image_capture_source_manager_v1 *source_mgr;
    struct wl_output *output;
    ext_wl_output_info output_info;
    struct ext_image_capture_source_v1 *source;
    struct ext_image_copy_capture_session_v1 *session;

    uint32_t pend_w;
    uint32_t pend_h;
    uint32_t pend_fmts[MAX_SHM_FORMATS];
    size_t pend_fmt_count;

    uint32_t buf_w;
    uint32_t buf_h;
    uint32_t shm_format;
    uint32_t drm_fourcc;
    int conv_mode;
    bool constraints_done;
    bool constraints_dirty;
    bool stopped;

    shm_slot slots[2];
    int next_slot;
    int last_ready_slot;
    uint32_t last_ready_transform;

    struct ext_image_copy_capture_frame_v1 *frame;
    int frame_slot;
    int frame_state; /* 0 = idle, 1 = pending, 2 = ready, 3 = failed */
    uint32_t frame_fail_reason;
    uint32_t frame_transform;
    uint64_t frame_presented_ns;

    uint8_t *conv_buf;
    size_t conv_cap;

    bool held_valid;
    int held_slot;
    const uint8_t *held_ptr;
    size_t held_size;
    uint32_t held_w;
    uint32_t held_h;
    uint32_t held_stride;
    uint32_t held_fourcc;
    uint64_t serial;

    uint64_t period_ns;
    uint64_t next_capture_ns;
} ext_copy_src;

static void slot_destroy(shm_slot *slot) {
    if (slot->buffer) {
        wl_buffer_destroy(slot->buffer);
        slot->buffer = NULL;
    }
    if (slot->pool) {
        wl_shm_pool_destroy(slot->pool);
        slot->pool = NULL;
    }
    if (slot->data && slot->data != MAP_FAILED && slot->size > 0u) {
        munmap(slot->data, slot->size);
    }
    slot->data = NULL;
    slot->size = 0u;
    slot->width = 0u;
    slot->height = 0u;
    slot->stride = 0u;
    slot->shm_format = 0u;
    slot->damaged_all = true;
    slot->damage_count = 0u;
}

static int slot_ensure(ext_copy_src *s, int idx, uint8_t *err_out, size_t err_cap) {
    shm_slot *slot = &s->slots[idx];
    if (slot->buffer && slot->width == s->buf_w && slot->height == s->buf_h
        && slot->shm_format == s->shm_format) {
        return PLANCK_SHIM_OK;
    }
    if (s->last_ready_slot == idx) s->last_ready_slot = -1;
    slot_destroy(slot);
    if (s->buf_w == 0u || s->buf_h == 0u || s->buf_w > 32768u || s->buf_h > 32768u) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: invalid buffer dimensions %ux%u", s->buf_w, s->buf_h);
        return PLANCK_SHIM_ERR_UNSUP;
    }
    uint32_t stride = s->buf_w * 4u;
    size_t sz = (size_t)stride * (size_t)s->buf_h;
    if (sz == 0u || sz > (size_t)INT32_MAX) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: buffer size overflow");
        return PLANCK_SHIM_ERR_NOMEM;
    }
    int fd = memfd_create("planck-ext-copy", MFD_CLOEXEC);
    if (fd < 0) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: memfd_create failed: %s", strerror(errno));
        return PLANCK_SHIM_ERR_BACKEND;
    }
    if (ftruncate(fd, (off_t)sz) != 0) {
        int e = errno;
        close(fd);
        planck_ext_write_err(err_out, err_cap, "ext-copy: ftruncate failed: %s", strerror(e));
        return PLANCK_SHIM_ERR_NOMEM;
    }
    void *mapped = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        int e = errno;
        close(fd);
        planck_ext_write_err(err_out, err_cap, "ext-copy: mmap failed: %s", strerror(e));
        return PLANCK_SHIM_ERR_NOMEM;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(s->shm, fd, (int32_t)sz);
    close(fd);
    if (!pool) {
        munmap(mapped, sz);
        planck_ext_write_err(err_out, err_cap, "ext-copy: wl_shm_create_pool failed");
        return PLANCK_SHIM_ERR_NOMEM;
    }
    struct wl_buffer *buf = wl_shm_pool_create_buffer(
        pool, 0, (int32_t)s->buf_w, (int32_t)s->buf_h, (int32_t)stride, s->shm_format
    );
    if (!buf) {
        wl_shm_pool_destroy(pool);
        munmap(mapped, sz);
        planck_ext_write_err(err_out, err_cap, "ext-copy: wl_shm_pool_create_buffer failed");
        return PLANCK_SHIM_ERR_NOMEM;
    }
    slot->pool = pool;
    slot->buffer = buf;
    slot->data = (uint8_t *)mapped;
    slot->size = sz;
    slot->width = s->buf_w;
    slot->height = s->buf_h;
    slot->stride = stride;
    slot->shm_format = s->shm_format;
    slot->damaged_all = true;
    slot->damage_count = 0u;
    return PLANCK_SHIM_OK;
}

static void session_on_buffer_size(
    void *data, struct ext_image_copy_capture_session_v1 *sess, uint32_t w, uint32_t h
) {
    (void)sess;
    ext_copy_src *s = (ext_copy_src *)data;
    s->pend_w = w;
    s->pend_h = h;
}

static void session_on_shm_format(
    void *data, struct ext_image_copy_capture_session_v1 *sess, uint32_t format
) {
    (void)sess;
    ext_copy_src *s = (ext_copy_src *)data;
    if (s->pend_fmt_count < MAX_SHM_FORMATS) {
        s->pend_fmts[s->pend_fmt_count++] = format;
    }
}

static void session_on_dmabuf_device(
    void *data, struct ext_image_copy_capture_session_v1 *sess, struct wl_array *dev
) {
    (void)data; (void)sess; (void)dev;
}

static void session_on_dmabuf_format(
    void *data, struct ext_image_copy_capture_session_v1 *sess, uint32_t fmt, struct wl_array *mods
) {
    (void)data; (void)sess; (void)fmt; (void)mods;
}

static void session_on_done(void *data, struct ext_image_copy_capture_session_v1 *sess) {
    (void)sess;
    ext_copy_src *s = (ext_copy_src *)data;
    uint32_t shm_fmt = 0u, drm_fmt = 0u;
    int conv = EXT_CONV_NONE;
    if (s->pend_w > 0u && s->pend_h > 0u
        && planck_ext_pick_shm_format(s->pend_fmts, s->pend_fmt_count, &shm_fmt, &drm_fmt, &conv)) {
        s->buf_w = s->pend_w;
        s->buf_h = s->pend_h;
        s->shm_format = shm_fmt;
        s->drm_fourcc = drm_fmt;
        s->conv_mode = conv;
        s->constraints_dirty = true;
    }
    s->pend_fmt_count = 0u;
    s->constraints_done = true;
}

static void session_on_stopped(void *data, struct ext_image_copy_capture_session_v1 *sess) {
    (void)sess;
    ext_copy_src *s = (ext_copy_src *)data;
    s->stopped = true;
}

static const struct ext_image_copy_capture_session_v1_listener session_listener = {
    .buffer_size = session_on_buffer_size,
    .shm_format = session_on_shm_format,
    .dmabuf_device = session_on_dmabuf_device,
    .dmabuf_format = session_on_dmabuf_format,
    .done = session_on_done,
    .stopped = session_on_stopped,
};

static void frame_on_transform(
    void *data, struct ext_image_copy_capture_frame_v1 *frame, uint32_t transform
) {
    (void)frame;
    ((ext_copy_src *)data)->frame_transform = transform;
}

static void frame_on_damage(
    void *data, struct ext_image_copy_capture_frame_v1 *frame,
    int32_t x, int32_t y, int32_t w, int32_t h
) {
    (void)frame;
    ext_copy_src *s = (ext_copy_src *)data;
    if (w <= 0 || h <= 0) return;
    shm_slot *other = &s->slots[1 - s->frame_slot];
    if (other->damaged_all) return;
    if (other->damage_count >= MAX_DAMAGE_RECTS) {
        other->damaged_all = true;
        other->damage_count = 0u;
        return;
    }
    other->damage[other->damage_count++] = (dmg_rect){ .x = x, .y = y, .w = w, .h = h };
}

static void frame_on_presentation_time(
    void *data, struct ext_image_copy_capture_frame_v1 *frame,
    uint32_t tv_sec_hi, uint32_t tv_sec_lo, uint32_t tv_nsec
) {
    (void)frame;
    uint64_t sec = ((uint64_t)tv_sec_hi << 32u) | (uint64_t)tv_sec_lo;
    ((ext_copy_src *)data)->frame_presented_ns = sec * 1000000000ULL + (uint64_t)tv_nsec;
}

static void frame_on_ready(void *data, struct ext_image_copy_capture_frame_v1 *frame) {
    (void)frame;
    ((ext_copy_src *)data)->frame_state = 2;
}

static void frame_on_failed(
    void *data, struct ext_image_copy_capture_frame_v1 *frame, uint32_t reason
) {
    (void)frame;
    ext_copy_src *s = (ext_copy_src *)data;
    s->frame_fail_reason = reason;
    s->frame_state = 3;
    if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED) s->stopped = true;
}

static const struct ext_image_copy_capture_frame_v1_listener frame_listener = {
    .transform = frame_on_transform,
    .damage = frame_on_damage,
    .presentation_time = frame_on_presentation_time,
    .ready = frame_on_ready,
    .failed = frame_on_failed,
};

static void free_ext_copy(ext_copy_src *s, bool count_active) {
    if (!s) return;
    if (s->frame) ext_image_copy_capture_frame_v1_destroy(s->frame);
    if (s->session) ext_image_copy_capture_session_v1_destroy(s->session);
    if (s->source) ext_image_capture_source_v1_destroy(s->source);
    slot_destroy(&s->slots[0]);
    slot_destroy(&s->slots[1]);
    free(s->conv_buf);
    if (s->copy_mgr) ext_image_copy_capture_manager_v1_destroy(s->copy_mgr);
    if (s->source_mgr) ext_output_image_capture_source_manager_v1_destroy(s->source_mgr);
    if (s->shm) wl_shm_destroy(s->shm);
    if (s->output) planck_ext_destroy_wl_output(s->output);
    if (s->display) wl_display_disconnect(s->display);
    if (count_active) atomic_fetch_sub_explicit(&g_ext_copy_active, 1u, memory_order_release);
    free(s);
}

uint8_t *planck_ext_copy_open(
    const uint8_t *id, size_t id_len, uint32_t fps,
    int32_t *geom_out, size_t geom_len,
    uint32_t *refresh_centihz_out, uint32_t *fourcc_out, uint32_t *stride_out,
    uint8_t *resolved_id_out, size_t resolved_id_cap, size_t *resolved_id_len_out,
    uint8_t *resolved_name_out, size_t resolved_name_cap, size_t *resolved_name_len_out,
    int32_t *err_code_out, uint8_t *err_out, size_t err_cap
) {
    atomic_fetch_add_explicit(&g_ext_copy_opens, 1u, memory_order_acq_rel);
    if (err_code_out) *err_code_out = PLANCK_SHIM_ERR_BACKEND;

    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) {
        if (err_code_out) *err_code_out = PLANCK_SHIM_ERR_NO_DISP;
        planck_ext_write_err(err_out, err_cap, "ext-copy: cannot connect to Wayland display");
        return NULL;
    }
    struct wl_registry *reg = wl_display_get_registry(dpy);
    if (!reg) {
        wl_display_disconnect(dpy);
        planck_ext_write_err(err_out, err_cap, "ext-copy: failed to get Wayland registry");
        return NULL;
    }

    ext_enum_state st;
    memset(&st, 0, sizeof(st));
    st.bind_managers = 1;
    wl_registry_add_listener(reg, &planck_ext_enum_reg_listener, &st);
    int rc1 = wl_display_roundtrip(dpy);
    int rc2 = (rc1 >= 0) ? wl_display_roundtrip(dpy) : -1;
    /* Done discovering globals; destroy registry before stack-owned `st` expires. */
    wl_registry_destroy(reg);

    if (rc1 < 0 || rc2 < 0 || !st.copy_mgr || !st.source_mgr || !st.shm || st.output_count == 0u) {
        int32_t code = (!st.copy_mgr || !st.source_mgr) ? PLANCK_SHIM_ERR_NO_EXT
                     : (st.output_count == 0u ? PLANCK_SHIM_ERR_NO_DISP : PLANCK_SHIM_ERR_BACKEND);
        if (err_code_out) *err_code_out = code;
        planck_ext_write_err(err_out, err_cap,
            (!st.copy_mgr || !st.source_mgr)
                ? "ext-copy: compositor does not support ext-image-copy-capture-v1"
                : "ext-copy: no Wayland output available");
        for (size_t i = 0u; i < st.output_count; i++) planck_ext_destroy_wl_output(st.outputs[i].proxy);
        if (st.copy_mgr) ext_image_copy_capture_manager_v1_destroy(st.copy_mgr);
        if (st.source_mgr) ext_output_image_capture_source_manager_v1_destroy(st.source_mgr);
        if (st.shm) wl_shm_destroy(st.shm);
        wl_display_disconnect(dpy);
        return NULL;
    }

    size_t picked = st.output_count;
    if (!id || id_len == 0u) {
        picked = planck_ext_pick_primary_output(st.outputs, st.output_count);
    } else {
        for (size_t i = 0u; i < st.output_count; i++) {
            if (planck_ext_match_output_id(&st.outputs[i], (const char *)id, id_len)) {
                picked = i;
                break;
            }
        }
    }
    if (picked >= st.output_count) {
        if (err_code_out) *err_code_out = PLANCK_SHIM_ERR_NO_DISP;
        planck_ext_write_err(err_out, err_cap, "ext-copy: requested Wayland output not found");
        for (size_t i = 0u; i < st.output_count; i++) planck_ext_destroy_wl_output(st.outputs[i].proxy);
        ext_image_copy_capture_manager_v1_destroy(st.copy_mgr);
        ext_output_image_capture_source_manager_v1_destroy(st.source_mgr);
        wl_shm_destroy(st.shm);
        wl_display_disconnect(dpy);
        return NULL;
    }

    ext_wl_output_info chosen = st.outputs[picked];
    for (size_t i = 0u; i < st.output_count; i++) {
        if (i != picked) planck_ext_destroy_wl_output(st.outputs[i].proxy);
    }

    ext_copy_src *s = (ext_copy_src *)calloc(1u, sizeof(*s));
    if (!s) {
        planck_ext_destroy_wl_output(chosen.proxy);
        ext_image_copy_capture_manager_v1_destroy(st.copy_mgr);
        ext_output_image_capture_source_manager_v1_destroy(st.source_mgr);
        wl_shm_destroy(st.shm);
        wl_display_disconnect(dpy);
        if (err_code_out) *err_code_out = PLANCK_SHIM_ERR_NOMEM;
        planck_ext_write_err(err_out, err_cap, "ext-copy: out of memory");
        return NULL;
    }

    s->display = dpy;
    s->shm = st.shm;
    s->copy_mgr = st.copy_mgr;
    s->source_mgr = st.source_mgr;
    s->output_info = chosen;
    s->output = chosen.proxy;
    /* Retarget wl_output listener user data from stack `st.outputs` to heap `s->output_info`. */
    wl_proxy_set_user_data((struct wl_proxy *)s->output, &s->output_info);
    s->held_slot = -1;
    s->last_ready_slot = -1;
    s->slots[0].damaged_all = true;
    s->slots[1].damaged_all = true;
    if (fps > 0u) s->period_ns = 1000000000ULL / (uint64_t)fps;

    s->source = ext_output_image_capture_source_manager_v1_create_source(s->source_mgr, s->output);
    if (!s->source) {
        if (err_code_out) *err_code_out = PLANCK_SHIM_ERR_DECLINED;
        planck_ext_write_err(err_out, err_cap, "ext-copy: compositor refused screen capture");
        free_ext_copy(s, false);
        return NULL;
    }
    s->session = ext_image_copy_capture_manager_v1_create_session(
        s->copy_mgr, s->source, EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS
    );
    if (!s->session) {
        if (err_code_out) *err_code_out = PLANCK_SHIM_ERR_DECLINED;
        planck_ext_write_err(err_out, err_cap, "ext-copy: compositor refused screen capture");
        free_ext_copy(s, false);
        return NULL;
    }
    ext_image_copy_capture_session_v1_add_listener(s->session, &session_listener, s);

    uint64_t deadline = planck_ext_mono_ns() + (uint64_t)OPEN_TIMEOUT_MS * 1000000ULL;
    while (!s->constraints_done && !s->stopped) {
        uint64_t now = planck_ext_mono_ns();
        if (now >= deadline) break;
        int wait_ms = (int)((deadline - now + 999999ULL) / 1000000ULL);
        if (wait_ms > 200) wait_ms = 200;
        if (planck_ext_pump_wayland(s->display, wait_ms) < 0) {
            if (err_code_out) *err_code_out = PLANCK_SHIM_ERR_DECLINED;
            planck_ext_write_err(err_out, err_cap, "ext-copy: compositor refused screen capture");
            free_ext_copy(s, false);
            return NULL;
        }
    }
    if (s->stopped) {
        if (err_code_out) *err_code_out = PLANCK_SHIM_ERR_DECLINED;
        planck_ext_write_err(err_out, err_cap, "ext-copy: compositor refused screen capture");
        free_ext_copy(s, false);
        return NULL;
    }
    if (!s->constraints_done) {
        if (err_code_out) *err_code_out = PLANCK_SHIM_ERR_TIMEOUT;
        planck_ext_write_err(err_out, err_cap, "ext-copy: timed out waiting for capture constraints");
        free_ext_copy(s, false);
        return NULL;
    }
    if (s->buf_w == 0u || s->buf_h == 0u || s->drm_fourcc == 0u) {
        if (err_code_out) *err_code_out = PLANCK_SHIM_ERR_UNSUP;
        planck_ext_write_err(err_out, err_cap, "ext-copy: compositor advertised no supported shm format");
        free_ext_copy(s, false);
        return NULL;
    }

    int alloc0 = slot_ensure(s, 0, err_out, err_cap);
    int alloc1 = (alloc0 == PLANCK_SHIM_OK) ? slot_ensure(s, 1, err_out, err_cap) : alloc0;
    if (alloc1 != PLANCK_SHIM_OK) {
        if (err_code_out) *err_code_out = alloc1;
        free_ext_copy(s, false);
        return NULL;
    }
    s->constraints_dirty = false;

    uint32_t out_w = s->buf_w;
    uint32_t out_h = s->buf_h;
    if (chosen.transform == WL_OUTPUT_TRANSFORM_90 || chosen.transform == WL_OUTPUT_TRANSFORM_270
        || chosen.transform == WL_OUTPUT_TRANSFORM_FLIPPED_90
        || chosen.transform == WL_OUTPUT_TRANSFORM_FLIPPED_270) {
        uint32_t tmp = out_w; out_w = out_h; out_h = tmp;
    }
    if (geom_out && geom_len >= 4u) {
        geom_out[0] = chosen.x;
        geom_out[1] = chosen.y;
        geom_out[2] = (int32_t)out_w;
        geom_out[3] = (int32_t)out_h;
    }
    if (refresh_centihz_out) *refresh_centihz_out = chosen.refresh_centihz;
    if (fourcc_out) *fourcc_out = s->drm_fourcc;
    if (stride_out) *stride_out = out_w * 4u;

    char id_str[160], label_str[256];
    planck_ext_format_output_identity(&chosen, id_str, label_str);
    planck_ext_copy_str_out(id_str, resolved_id_out, resolved_id_cap, resolved_id_len_out);
    planck_ext_copy_str_out(label_str, resolved_name_out, resolved_name_cap, resolved_name_len_out);

    atomic_fetch_add_explicit(&g_ext_copy_active, 1u, memory_order_acq_rel);
    if (err_code_out) *err_code_out = PLANCK_SHIM_OK;
    return (uint8_t *)s;
}

static int submit_frame(ext_copy_src *s, uint8_t *err_out, size_t err_cap) {
    int idx = s->next_slot;
    if ((s->held_valid && idx == s->held_slot)
        || (s->last_ready_slot >= 0 && idx == s->last_ready_slot)) {
        idx = 1 - idx;
    }
    int rc = slot_ensure(s, idx, err_out, err_cap);
    if (rc != PLANCK_SHIM_OK) return rc;
    shm_slot *slot = &s->slots[idx];

    struct ext_image_copy_capture_frame_v1 *f = ext_image_copy_capture_session_v1_create_frame(s->session);
    if (!f) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: failed to create capture frame");
        return PLANCK_SHIM_ERR_LOST;
    }
    s->frame = f;
    s->frame_slot = idx;
    s->frame_state = 1;
    s->frame_fail_reason = 0u;
    s->frame_transform = WL_OUTPUT_TRANSFORM_NORMAL;
    s->frame_presented_ns = 0u;
    ext_image_copy_capture_frame_v1_add_listener(f, &frame_listener, s);
    ext_image_copy_capture_frame_v1_attach_buffer(f, slot->buffer);

    if (slot->damaged_all) {
        ext_image_copy_capture_frame_v1_damage_buffer(
            f, 0, 0, (int32_t)slot->width, (int32_t)slot->height
        );
    } else {
        for (size_t i = 0u; i < slot->damage_count; i++) {
            int32_t x = slot->damage[i].x;
            int32_t y = slot->damage[i].y;
            int32_t w = slot->damage[i].w;
            int32_t h = slot->damage[i].h;
            if (x < 0) { w += x; x = 0; }
            if (y < 0) { h += y; y = 0; }
            if (x + w > (int32_t)slot->width) w = (int32_t)slot->width - x;
            if (y + h > (int32_t)slot->height) h = (int32_t)slot->height - y;
            if (w > 0 && h > 0) {
                ext_image_copy_capture_frame_v1_damage_buffer(f, x, y, w, h);
            }
        }
    }
    ext_image_copy_capture_frame_v1_capture(f);
    return PLANCK_SHIM_OK;
}

static int materialize_frame(ext_copy_src *s, int idx, uint8_t *err_out, size_t err_cap) {
    shm_slot *slot = &s->slots[idx];
    uint32_t sw = slot->width;
    uint32_t sh = slot->height;
    uint32_t tr = s->frame_transform;

    if (tr == WL_OUTPUT_TRANSFORM_NORMAL && s->conv_mode == EXT_CONV_NONE) {
        s->held_ptr = slot->data;
        s->held_size = slot->size;
        s->held_w = sw;
        s->held_h = sh;
        s->held_stride = slot->stride;
        s->held_fourcc = s->drm_fourcc;
        return PLANCK_SHIM_OK;
    }

    bool swapped = (tr == WL_OUTPUT_TRANSFORM_90 || tr == WL_OUTPUT_TRANSFORM_270
                 || tr == WL_OUTPUT_TRANSFORM_FLIPPED_90 || tr == WL_OUTPUT_TRANSFORM_FLIPPED_270);
    uint32_t dw = swapped ? sh : sw;
    uint32_t dh = swapped ? sw : sh;
    uint32_t dstride = dw * 4u;
    size_t dsize = (size_t)dstride * (size_t)dh;
    if (dsize > s->conv_cap) {
        uint8_t *nb = (uint8_t *)realloc(s->conv_buf, dsize);
        if (!nb) {
            planck_ext_write_err(err_out, err_cap, "ext-copy: out of memory allocating conversion buffer");
            return PLANCK_SHIM_ERR_NOMEM;
        }
        s->conv_buf = nb;
        s->conv_cap = dsize;
    }

    for (uint32_t dy = 0u; dy < dh; dy++) {
        uint32_t *drow = (uint32_t *)(s->conv_buf + (size_t)dy * dstride);
        for (uint32_t dx = 0u; dx < dw; dx++) {
            uint32_t sx = dx, sy = dy;
            switch (tr) {
                case WL_OUTPUT_TRANSFORM_90:          sx = dy;          sy = sh - 1u - dx; break;
                case WL_OUTPUT_TRANSFORM_180:         sx = sw - 1u - dx; sy = sh - 1u - dy; break;
                case WL_OUTPUT_TRANSFORM_270:         sx = sw - 1u - dy; sy = dx;          break;
                case WL_OUTPUT_TRANSFORM_FLIPPED:     sx = sw - 1u - dx; sy = dy;          break;
                case WL_OUTPUT_TRANSFORM_FLIPPED_90:  sx = dy;          sy = dx;          break;
                case WL_OUTPUT_TRANSFORM_FLIPPED_180: sx = dx;          sy = sh - 1u - dy; break;
                case WL_OUTPUT_TRANSFORM_FLIPPED_270: sx = sw - 1u - dy; sy = sh - 1u - dx; break;
                default: break;
            }
            const uint8_t *sp = slot->data + (size_t)sy * slot->stride + (size_t)sx * 4u;
            drow[dx] = planck_ext_convert_pixel(sp, s->conv_mode);
        }
    }
    s->held_ptr = s->conv_buf;
    s->held_size = dsize;
    s->held_w = dw;
    s->held_h = dh;
    s->held_stride = dstride;
    s->held_fourcc = (s->conv_mode == EXT_CONV_NONE) ? s->drm_fourcc : FOURCC_XRGB8888;
    return PLANCK_SHIM_OK;
}

int32_t planck_ext_copy_next(
    uint8_t *raw, uint32_t timeout_ms,
    uint32_t *fourcc_out, uint32_t *width_out, uint32_t *height_out, uint32_t *stride_out,
    uint64_t *serial_out, uint64_t *cpu_addr_out,
    uint64_t *presented_ns_out, uint64_t *acquired_ns_out,
    uint8_t *err_out, size_t err_cap
) {
    if (!raw) return PLANCK_SHIM_ERR_CLOSED;
    ext_copy_src *s = (ext_copy_src *)raw;
    if (s->stopped) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: capture session stopped");
        return PLANCK_SHIM_ERR_LOST;
    }

    uint64_t start_ns = planck_ext_mono_ns();
    uint64_t deadline = start_ns + (uint64_t)timeout_ms * 1000000ULL;

    if (!s->frame && s->period_ns > 0u && s->next_capture_ns > start_ns) {
        uint64_t wait_ns = s->next_capture_ns - start_ns;
        uint64_t budget_ns = (uint64_t)timeout_ms * 1000000ULL;
        if (wait_ns > budget_ns) {
            planck_ext_sleep_ns(budget_ns);
            return PLANCK_SHIM_ERR_TIMEOUT;
        }
        planck_ext_sleep_ns(wait_ns);
    }

    int retries = 0;
    for (;;) {
        if (s->stopped) {
            planck_ext_write_err(err_out, err_cap, "ext-copy: capture session stopped");
            return PLANCK_SHIM_ERR_LOST;
        }
        if (!s->frame) {
            int sub_rc = submit_frame(s, err_out, err_cap);
            if (sub_rc != PLANCK_SHIM_OK) return sub_rc;
        }
        if (s->frame_state == 2) {
            int idx = s->frame_slot;
            ext_image_copy_capture_frame_v1_destroy(s->frame);
            s->frame = NULL;
            s->frame_state = 0;
            s->slots[idx].damaged_all = false;
            s->slots[idx].damage_count = 0u;

            int mrc = materialize_frame(s, idx, err_out, err_cap);
            if (mrc != PLANCK_SHIM_OK) return mrc;
            s->held_valid = true;
            s->held_slot = idx;
            s->last_ready_slot = idx;
            s->last_ready_transform = s->frame_transform;
            s->next_slot = 1 - idx;
            s->serial++;

            uint64_t acq = planck_ext_mono_ns();
            uint64_t pres = s->frame_presented_ns > 0u ? s->frame_presented_ns : acq;
            if (s->period_ns > 0u) {
                uint64_t next = (s->next_capture_ns == 0u || acq > s->next_capture_ns + 4u * s->period_ns)
                    ? acq + s->period_ns
                    : s->next_capture_ns + s->period_ns;
                s->next_capture_ns = next;
            }
            if (fourcc_out) *fourcc_out = s->held_fourcc;
            if (width_out) *width_out = s->held_w;
            if (height_out) *height_out = s->held_h;
            if (stride_out) *stride_out = s->held_stride;
            if (serial_out) *serial_out = s->serial;
            if (cpu_addr_out) *cpu_addr_out = (uint64_t)(uintptr_t)s->held_ptr;
            if (presented_ns_out) *presented_ns_out = pres;
            if (acquired_ns_out) *acquired_ns_out = acq;
            return PLANCK_SHIM_OK;
        }
        if (s->frame_state == 3) {
            uint32_t reason = s->frame_fail_reason;
            ext_image_copy_capture_frame_v1_destroy(s->frame);
            s->frame = NULL;
            s->frame_state = 0;
            if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS && retries < 3) {
                retries++;
                s->slots[0].damaged_all = true;
                s->slots[1].damaged_all = true;
                if (!s->constraints_dirty && planck_ext_pump_wayland(s->display, 50) < 0) {
                    planck_ext_write_err(err_out, err_cap, "ext-copy: Wayland display disconnected");
                    return PLANCK_SHIM_ERR_LOST;
                }
                s->constraints_dirty = false;
                continue;
            }
            if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED || s->stopped) {
                planck_ext_write_err(err_out, err_cap, "ext-copy: capture session stopped");
                return PLANCK_SHIM_ERR_LOST;
            }
            planck_ext_write_err(err_out, err_cap, "ext-copy: frame capture failed (reason %u)", reason);
            return PLANCK_SHIM_ERR_LOST;
        }

        uint64_t now = planck_ext_mono_ns();
        if (now >= deadline) return PLANCK_SHIM_ERR_TIMEOUT;
        int wait_ms = (int)((deadline - now + 999999ULL) / 1000000ULL);
        if (wait_ms > 50) wait_ms = 50;
        if (planck_ext_pump_wayland(s->display, wait_ms) < 0) {
            planck_ext_write_err(err_out, err_cap, "ext-copy: Wayland display disconnected");
            return PLANCK_SHIM_ERR_LOST;
        }
    }
}

int32_t planck_ext_copy_repeat_last(
    uint8_t *raw,
    uint32_t *fourcc_out, uint32_t *width_out, uint32_t *height_out, uint32_t *stride_out,
    uint64_t *serial_out, uint64_t *cpu_addr_out,
    uint64_t *presented_ns_out, uint64_t *acquired_ns_out,
    uint8_t *err_out, size_t err_cap
) {
    if (!raw) return PLANCK_SHIM_ERR_CLOSED;
    ext_copy_src *s = (ext_copy_src *)raw;
    if (s->stopped) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: capture session stopped");
        return PLANCK_SHIM_ERR_LOST;
    }
    int idx = s->last_ready_slot;
    if (idx < 0 || !s->slots[idx].data || (s->frame && s->frame_slot == idx)) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: no cached frame available");
        return PLANCK_SHIM_ERR_TIMEOUT;
    }
    uint32_t saved_tr = s->frame_transform;
    s->frame_transform = s->last_ready_transform;
    int mrc = materialize_frame(s, idx, err_out, err_cap);
    s->frame_transform = saved_tr;
    if (mrc != PLANCK_SHIM_OK) return mrc;
    s->held_valid = true;
    s->held_slot = idx;
    s->serial++;
    uint64_t now = planck_ext_mono_ns();
    if (fourcc_out) *fourcc_out = s->held_fourcc;
    if (width_out) *width_out = s->held_w;
    if (height_out) *height_out = s->held_h;
    if (stride_out) *stride_out = s->held_stride;
    if (serial_out) *serial_out = s->serial;
    if (cpu_addr_out) *cpu_addr_out = (uint64_t)(uintptr_t)s->held_ptr;
    if (presented_ns_out) *presented_ns_out = now;
    if (acquired_ns_out) *acquired_ns_out = now;
    return PLANCK_SHIM_OK;
}

const uint8_t *planck_ext_copy_pixels(
    uint8_t *raw, uint32_t width, uint32_t height, uint32_t pitch, size_t *size_out
) {
    if (!raw || !size_out) return NULL;
    ext_copy_src *s = (ext_copy_src *)raw;
    if (!s->held_valid || !s->held_ptr) return NULL;
    if (s->held_w != width || s->held_h != height || s->held_stride != pitch) return NULL;
    size_t need = (size_t)pitch * (size_t)height;
    if (need == 0u || s->held_size < need) return NULL;
    *size_out = need;
    return s->held_ptr;
}

int32_t planck_ext_copy_copy_pixels(uint8_t *raw, uint8_t *dst, size_t dst_len) {
    if (!raw || !dst) return PLANCK_SHIM_ERR_INVALID;
    ext_copy_src *s = (ext_copy_src *)raw;
    if (!s->held_valid || !s->held_ptr || s->held_size == 0u) return PLANCK_SHIM_ERR_LOST;
    if (dst_len < s->held_size) return PLANCK_SHIM_ERR_SMALL_BUF;
    memcpy(dst, s->held_ptr, s->held_size);
    return PLANCK_SHIM_OK;
}

void planck_ext_copy_release(uint8_t *raw) {
    if (!raw) return;
    ext_copy_src *s = (ext_copy_src *)raw;
    s->held_valid = false;
    s->held_slot = -1;
}

void planck_ext_copy_close(uint8_t *raw) {
    if (!raw) return;
    free_ext_copy((ext_copy_src *)raw, true);
}
