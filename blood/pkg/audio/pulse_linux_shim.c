/*
 * Narrow C11 shim bridging `planck.audio` to Linux `libpulse` (PulseAudio and
 * PipeWire's `pipewire-pulse` server).
 *
 * - One-shot control/query calls (probe, list sinks/sources, mute/unmute,
 *   module load/unload) run on a short-lived single-threaded `pa_mainloop`
 *   with strict millisecond deadlines and `PA_CONTEXT_NOAUTOSPAWN`.
 * - Streaming playback (`planck_pulse_player`) runs on a `pa_threaded_mainloop`
 *   with a bounded drop-oldest `int16_t` ring buffer and zero-filled underruns.
 * - Streaming capture (`planck_pulse_recorder`) runs on a `pa_threaded_mainloop`
 *   pushing `CLOCK_MONOTONIC`-stamped PCM chunks into a bounded queue read from
 *   Blood without C-to-Blood callback reentry.
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <pulse/pulseaudio.h>

#define PLANCK_PULSE_OK                0
#define PLANCK_PULSE_ERR_INVALID_ARG  -1
#define PLANCK_PULSE_ERR_NOMEM        -2
#define PLANCK_PULSE_ERR_CONNECT      -3
#define PLANCK_PULSE_ERR_TIMEOUT      -4
#define PLANCK_PULSE_ERR_OPERATION    -5
#define PLANCK_PULSE_ERR_NOT_FOUND    -6
#define PLANCK_PULSE_ERR_BUF_TOO_SMALL -7
#define PLANCK_PULSE_ERR_CLOSED       -8
#define PLANCK_PULSE_ERR_STREAM       -9

#define PLANCK_SAMPLE_RATE 48000u
#define PLANCK_REC_MAX_CHUNKS 64u

static int64_t mono_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

int64_t planck_pulse_mono_ns(void) {
    return mono_now_ns();
}

static char *dup_slice_cstr(const uint8_t *ptr, size_t len) {
    char *s = (char *)malloc(len + 1u);
    if (!s) return NULL;
    if (len > 0 && ptr) {
        memcpy(s, ptr, len);
    }
    s[len] = '\0';
    return s;
}

static void init_channel_map(pa_channel_map *map, uint32_t channels) {
    pa_channel_map_init(map);
    if (channels == 1u) {
        map->channels = 1;
        map->map[0] = PA_CHANNEL_POSITION_MONO;
    } else {
        map->channels = 2;
        map->map[0] = PA_CHANNEL_POSITION_FRONT_LEFT;
        map->map[1] = PA_CHANNEL_POSITION_FRONT_RIGHT;
    }
}

/* -------------------------------------------------------------------------- */
/* One-shot single-threaded `pa_mainloop` helpers                             */
/* -------------------------------------------------------------------------- */

static int32_t sync_step_until(
    pa_mainloop *ml,
    pa_context *ctx,
    pa_operation *op,
    int wait_ready,
    int64_t deadline_ns
) {
    for (;;) {
        pa_context_state_t st = pa_context_get_state(ctx);
        if (st == PA_CONTEXT_FAILED || st == PA_CONTEXT_TERMINATED) {
            return PLANCK_PULSE_ERR_CONNECT;
        }
        if (wait_ready && st == PA_CONTEXT_READY) {
            return PLANCK_PULSE_OK;
        }
        if (op && pa_operation_get_state(op) != PA_OPERATION_RUNNING) {
            return PLANCK_PULSE_OK;
        }
        int64_t now = mono_now_ns();
        if (now >= deadline_ns) {
            return PLANCK_PULSE_ERR_TIMEOUT;
        }
        int64_t rem_us = (deadline_ns - now) / 1000LL;
        if (rem_us < 1000LL) rem_us = 1000LL;
        if (rem_us > 100000LL) rem_us = 100000LL;

        if (pa_mainloop_prepare(ml, (int)rem_us) < 0) {
            return PLANCK_PULSE_ERR_CONNECT;
        }
        if (pa_mainloop_poll(ml) < 0) {
            return PLANCK_PULSE_ERR_CONNECT;
        }
        if (pa_mainloop_dispatch(ml) < 0) {
            return PLANCK_PULSE_ERR_CONNECT;
        }
    }
}

static int32_t sync_connect(
    uint32_t timeout_ms,
    pa_mainloop **ml_out,
    pa_context **ctx_out,
    int64_t *deadline_out
) {
    if (timeout_ms == 0u) timeout_ms = 5000u;
    int64_t deadline = mono_now_ns() + (int64_t)timeout_ms * 1000000LL;

    pa_mainloop *ml = pa_mainloop_new();
    if (!ml) return PLANCK_PULSE_ERR_NOMEM;

    pa_mainloop_api *api = pa_mainloop_get_api(ml);
    pa_context *ctx = pa_context_new(api, "Planck");
    if (!ctx) {
        pa_mainloop_free(ml);
        return PLANCK_PULSE_ERR_NOMEM;
    }

    if (pa_context_connect(ctx, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) < 0) {
        pa_context_unref(ctx);
        pa_mainloop_free(ml);
        return PLANCK_PULSE_ERR_CONNECT;
    }

    int32_t rc = sync_step_until(ml, ctx, NULL, 1, deadline);
    if (rc != PLANCK_PULSE_OK) {
        pa_context_disconnect(ctx);
        pa_context_unref(ctx);
        pa_mainloop_free(ml);
        return rc;
    }

    *ml_out = ml;
    *ctx_out = ctx;
    if (deadline_out) *deadline_out = deadline;
    return PLANCK_PULSE_OK;
}

static void sync_disconnect(pa_mainloop *ml, pa_context *ctx) {
    if (ctx) {
        pa_context_disconnect(ctx);
        pa_context_unref(ctx);
    }
    if (ml) {
        pa_mainloop_free(ml);
    }
}

static int32_t sync_wait_op(pa_mainloop *ml, pa_context *ctx, pa_operation *op, int64_t deadline_ns) {
    if (!op) return PLANCK_PULSE_ERR_OPERATION;
    int32_t rc = sync_step_until(ml, ctx, op, 0, deadline_ns);
    if (rc != PLANCK_PULSE_OK) {
        pa_operation_cancel(op);
    }
    pa_operation_unref(op);
    return rc;
}

/* -------------------------------------------------------------------------- */
/* Probe                                                                      */
/* -------------------------------------------------------------------------- */

int32_t planck_pulse_probe(uint32_t timeout_ms) {
    pa_mainloop *ml = NULL;
    pa_context *ctx = NULL;
    int32_t rc = sync_connect(timeout_ms, &ml, &ctx, NULL);
    if (rc != PLANCK_PULSE_OK) {
        return rc;
    }
    sync_disconnect(ml, ctx);
    return PLANCK_PULSE_OK;
}

/* -------------------------------------------------------------------------- */
/* Server info + Device enumeration                                           */
/* -------------------------------------------------------------------------- */

typedef struct {
    char *default_sink;
    char *default_source;
    int done;
} server_info_state;

static void server_info_cb(pa_context *c, const pa_server_info *i, void *ud) {
    (void)c;
    server_info_state *st = (server_info_state *)ud;
    if (i) {
        if (i->default_sink_name) {
            st->default_sink = dup_slice_cstr((const uint8_t *)i->default_sink_name, strlen(i->default_sink_name));
        }
        if (i->default_source_name) {
            st->default_source = dup_slice_cstr((const uint8_t *)i->default_source_name, strlen(i->default_source_name));
        }
    }
    st->done = 1;
}

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    const char *def_id;
    int failed;
} dev_list_buf;

static void dev_list_append(dev_list_buf *b, const char *id, const char *desc) {
    if (b->failed || !id) return;
    const char *name = (desc && desc[0] != '\0') ? desc : id;
    size_t id_len = strlen(id);
    size_t name_len = strlen(name);
    if (id_len > UINT16_MAX) id_len = UINT16_MAX;
    if (name_len > UINT16_MAX) name_len = UINT16_MAX;

    size_t rec_len = 1u + 2u + id_len + 2u + name_len;
    if (b->len + rec_len > b->cap) {
        size_t new_cap = b->cap ? b->cap * 2u : 1024u;
        while (new_cap < b->len + rec_len) {
            new_cap *= 2u;
        }
        uint8_t *nb = (uint8_t *)realloc(b->buf, new_cap);
        if (!nb) {
            b->failed = 1;
            return;
        }
        b->buf = nb;
        b->cap = new_cap;
    }

    uint8_t is_def = (b->def_id && strcmp(b->def_id, id) == 0) ? 1u : 0u;
    uint8_t *p = b->buf + b->len;
    p[0] = is_def;
    p[1] = (uint8_t)(id_len & 0xffu);
    p[2] = (uint8_t)((id_len >> 8u) & 0xffu);
    memcpy(p + 3u, id, id_len);
    p[3u + id_len] = (uint8_t)(name_len & 0xffu);
    p[4u + id_len] = (uint8_t)((name_len >> 8u) & 0xffu);
    memcpy(p + 5u + id_len, name, name_len);
    b->len += rec_len;
}

static void sink_list_cb(pa_context *c, const pa_sink_info *i, int eol, void *ud) {
    (void)c;
    if (eol != 0 || !i) return;
    dev_list_buf *b = (dev_list_buf *)ud;
    dev_list_append(b, i->name, i->description);
}

static void source_list_cb(pa_context *c, const pa_source_info *i, int eol, void *ud) {
    (void)c;
    if (eol != 0 || !i) return;
    dev_list_buf *b = (dev_list_buf *)ud;
    dev_list_append(b, i->name, i->description);
}

static int32_t list_devices_impl(
    int is_sources,
    uint32_t timeout_ms,
    uint8_t *out,
    size_t out_cap,
    size_t *needed_out
) {
    if (!needed_out) return PLANCK_PULSE_ERR_INVALID_ARG;
    *needed_out = 0;

    pa_mainloop *ml = NULL;
    pa_context *ctx = NULL;
    int64_t deadline = 0;
    int32_t rc = sync_connect(timeout_ms, &ml, &ctx, &deadline);
    if (rc != PLANCK_PULSE_OK) return rc;

    server_info_state si;
    memset(&si, 0, sizeof(si));
    rc = sync_wait_op(ml, ctx, pa_context_get_server_info(ctx, server_info_cb, &si), deadline);
    if (rc != PLANCK_PULSE_OK) {
        free(si.default_sink);
        free(si.default_source);
        sync_disconnect(ml, ctx);
        return rc;
    }

    dev_list_buf list;
    memset(&list, 0, sizeof(list));
    list.def_id = is_sources ? si.default_source : si.default_sink;

    pa_operation *op = is_sources
        ? pa_context_get_source_info_list(ctx, source_list_cb, &list)
        : pa_context_get_sink_info_list(ctx, sink_list_cb, &list);
    rc = sync_wait_op(ml, ctx, op, deadline);

    free(si.default_sink);
    free(si.default_source);
    sync_disconnect(ml, ctx);

    if (rc != PLANCK_PULSE_OK) {
        free(list.buf);
        return rc;
    }
    if (list.failed) {
        free(list.buf);
        return PLANCK_PULSE_ERR_NOMEM;
    }

    *needed_out = list.len;
    if (list.len > out_cap) {
        free(list.buf);
        return PLANCK_PULSE_ERR_BUF_TOO_SMALL;
    }
    if (list.len > 0 && out) {
        memcpy(out, list.buf, list.len);
    }
    free(list.buf);
    return PLANCK_PULSE_OK;
}

int32_t planck_pulse_list_sinks(uint32_t timeout_ms, uint8_t *out, size_t out_cap, size_t *needed_out) {
    return list_devices_impl(0, timeout_ms, out, out_cap, needed_out);
}

int32_t planck_pulse_list_sources(uint32_t timeout_ms, uint8_t *out, size_t out_cap, size_t *needed_out) {
    return list_devices_impl(1, timeout_ms, out, out_cap, needed_out);
}

/* -------------------------------------------------------------------------- */
/* Mute, Sink/Source Existence, Module Load/Unload                            */
/* -------------------------------------------------------------------------- */

typedef struct {
    int found;
    int mute;
    char *monitor_source;
} sink_info_query;

static void sink_query_cb(pa_context *c, const pa_sink_info *i, int eol, void *ud) {
    (void)c;
    if (eol != 0 || !i) return;
    sink_info_query *q = (sink_info_query *)ud;
    q->found = 1;
    q->mute = i->mute ? 1 : 0;
    if (i->monitor_source_name && !q->monitor_source) {
        q->monitor_source = dup_slice_cstr(
            (const uint8_t *)i->monitor_source_name,
            strlen(i->monitor_source_name)
        );
    }
}

typedef struct {
    int found;
} source_info_query;

static void source_query_cb(pa_context *c, const pa_source_info *i, int eol, void *ud) {
    (void)c;
    if (eol != 0 || !i) return;
    source_info_query *q = (source_info_query *)ud;
    q->found = 1;
}

typedef struct {
    int ok;
    int done;
} success_state;

static void success_cb(pa_context *c, int success, void *ud) {
    (void)c;
    success_state *st = (success_state *)ud;
    st->ok = success ? 1 : 0;
    st->done = 1;
}

typedef struct {
    uint32_t idx;
    int done;
} index_state;

static void index_cb(pa_context *c, uint32_t idx, void *ud) {
    (void)c;
    index_state *st = (index_state *)ud;
    st->idx = idx;
    st->done = 1;
}

int32_t planck_pulse_mute_default_sink(
    uint32_t timeout_ms,
    uint8_t *sink_out,
    size_t sink_cap,
    size_t *sink_len_out,
    uint32_t *was_muted_out
) {
    if (!sink_len_out || !was_muted_out) return PLANCK_PULSE_ERR_INVALID_ARG;
    *sink_len_out = 0;
    *was_muted_out = 0;

    pa_mainloop *ml = NULL;
    pa_context *ctx = NULL;
    int64_t deadline = 0;
    int32_t rc = sync_connect(timeout_ms, &ml, &ctx, &deadline);
    if (rc != PLANCK_PULSE_OK) return rc;

    server_info_state si;
    memset(&si, 0, sizeof(si));
    rc = sync_wait_op(ml, ctx, pa_context_get_server_info(ctx, server_info_cb, &si), deadline);
    if (rc != PLANCK_PULSE_OK || !si.default_sink || si.default_sink[0] == '\0') {
        free(si.default_sink);
        free(si.default_source);
        sync_disconnect(ml, ctx);
        return (rc != PLANCK_PULSE_OK) ? rc : PLANCK_PULSE_ERR_NOT_FOUND;
    }

    size_t slen = strlen(si.default_sink);
    *sink_len_out = slen;
    if (slen > sink_cap) {
        free(si.default_sink);
        free(si.default_source);
        sync_disconnect(ml, ctx);
        return PLANCK_PULSE_ERR_BUF_TOO_SMALL;
    }
    if (sink_out && slen > 0) {
        memcpy(sink_out, si.default_sink, slen);
    }

    sink_info_query q;
    memset(&q, 0, sizeof(q));
    rc = sync_wait_op(
        ml, ctx,
        pa_context_get_sink_info_by_name(ctx, si.default_sink, sink_query_cb, &q),
        deadline
    );
    free(q.monitor_source);
    if (rc != PLANCK_PULSE_OK || !q.found) {
        free(si.default_sink);
        free(si.default_source);
        sync_disconnect(ml, ctx);
        return (rc != PLANCK_PULSE_OK) ? rc : PLANCK_PULSE_ERR_NOT_FOUND;
    }

    *was_muted_out = q.mute ? 1u : 0u;
    if (!q.mute) {
        success_state ss;
        memset(&ss, 0, sizeof(ss));
        rc = sync_wait_op(
            ml, ctx,
            pa_context_set_sink_mute_by_name(ctx, si.default_sink, 1, success_cb, &ss),
            deadline
        );
        if (rc == PLANCK_PULSE_OK && !ss.ok) {
            rc = PLANCK_PULSE_ERR_OPERATION;
        }
    }

    free(si.default_sink);
    free(si.default_source);
    sync_disconnect(ml, ctx);
    return rc;
}

int32_t planck_pulse_set_sink_mute(
    const uint8_t *sink_name,
    size_t sink_len,
    uint32_t mute,
    uint32_t timeout_ms
) {
    if (!sink_name || sink_len == 0) return PLANCK_PULSE_ERR_INVALID_ARG;
    char *sname = dup_slice_cstr(sink_name, sink_len);
    if (!sname) return PLANCK_PULSE_ERR_NOMEM;

    pa_mainloop *ml = NULL;
    pa_context *ctx = NULL;
    int64_t deadline = 0;
    int32_t rc = sync_connect(timeout_ms, &ml, &ctx, &deadline);
    if (rc != PLANCK_PULSE_OK) {
        free(sname);
        return rc;
    }

    success_state ss;
    memset(&ss, 0, sizeof(ss));
    rc = sync_wait_op(
        ml, ctx,
        pa_context_set_sink_mute_by_name(ctx, sname, mute ? 1 : 0, success_cb, &ss),
        deadline
    );
    if (rc == PLANCK_PULSE_OK && !ss.ok) {
        rc = PLANCK_PULSE_ERR_OPERATION;
    }

    free(sname);
    sync_disconnect(ml, ctx);
    return rc;
}

int32_t planck_pulse_sink_exists(const uint8_t *sink_name, size_t sink_len, uint32_t timeout_ms) {
    if (!sink_name || sink_len == 0) return PLANCK_PULSE_ERR_INVALID_ARG;
    char *sname = dup_slice_cstr(sink_name, sink_len);
    if (!sname) return PLANCK_PULSE_ERR_NOMEM;

    pa_mainloop *ml = NULL;
    pa_context *ctx = NULL;
    int64_t deadline = 0;
    int32_t rc = sync_connect(timeout_ms, &ml, &ctx, &deadline);
    if (rc != PLANCK_PULSE_OK) {
        free(sname);
        return rc;
    }

    sink_info_query q;
    memset(&q, 0, sizeof(q));
    rc = sync_wait_op(
        ml, ctx,
        pa_context_get_sink_info_by_name(ctx, sname, sink_query_cb, &q),
        deadline
    );
    free(q.monitor_source);
    free(sname);
    sync_disconnect(ml, ctx);
    if (rc != PLANCK_PULSE_OK) return rc;
    return q.found ? 1 : 0;
}

int32_t planck_pulse_source_exists(const uint8_t *source_name, size_t source_len, uint32_t timeout_ms) {
    if (!source_name || source_len == 0) return PLANCK_PULSE_ERR_INVALID_ARG;
    char *sname = dup_slice_cstr(source_name, source_len);
    if (!sname) return PLANCK_PULSE_ERR_NOMEM;

    pa_mainloop *ml = NULL;
    pa_context *ctx = NULL;
    int64_t deadline = 0;
    int32_t rc = sync_connect(timeout_ms, &ml, &ctx, &deadline);
    if (rc != PLANCK_PULSE_OK) {
        free(sname);
        return rc;
    }

    source_info_query q;
    memset(&q, 0, sizeof(q));
    rc = sync_wait_op(
        ml, ctx,
        pa_context_get_source_info_by_name(ctx, sname, source_query_cb, &q),
        deadline
    );
    free(sname);
    sync_disconnect(ml, ctx);
    if (rc != PLANCK_PULSE_OK) return rc;
    return q.found ? 1 : 0;
}

int32_t planck_pulse_load_module(
    const uint8_t *mod_name,
    size_t mod_len,
    const uint8_t *args,
    size_t args_len,
    uint32_t timeout_ms,
    uint32_t *idx_out
) {
    if (!mod_name || mod_len == 0 || !idx_out) return PLANCK_PULSE_ERR_INVALID_ARG;
    *idx_out = PA_INVALID_INDEX;

    char *mname = dup_slice_cstr(mod_name, mod_len);
    char *margs = dup_slice_cstr(args, args_len);
    if (!mname || !margs) {
        free(mname);
        free(margs);
        return PLANCK_PULSE_ERR_NOMEM;
    }

    pa_mainloop *ml = NULL;
    pa_context *ctx = NULL;
    int64_t deadline = 0;
    int32_t rc = sync_connect(timeout_ms, &ml, &ctx, &deadline);
    if (rc != PLANCK_PULSE_OK) {
        free(mname);
        free(margs);
        return rc;
    }

    index_state ist;
    ist.idx = PA_INVALID_INDEX;
    ist.done = 0;
    rc = sync_wait_op(
        ml, ctx,
        pa_context_load_module(ctx, mname, margs, index_cb, &ist),
        deadline
    );

    free(mname);
    free(margs);
    sync_disconnect(ml, ctx);

    if (rc != PLANCK_PULSE_OK) return rc;
    if (!ist.done || ist.idx == PA_INVALID_INDEX) return PLANCK_PULSE_ERR_OPERATION;
    *idx_out = ist.idx;
    return PLANCK_PULSE_OK;
}

int32_t planck_pulse_unload_module(uint32_t module_idx, uint32_t timeout_ms) {
    pa_mainloop *ml = NULL;
    pa_context *ctx = NULL;
    int64_t deadline = 0;
    int32_t rc = sync_connect(timeout_ms, &ml, &ctx, &deadline);
    if (rc != PLANCK_PULSE_OK) return rc;

    success_state ss;
    memset(&ss, 0, sizeof(ss));
    rc = sync_wait_op(
        ml, ctx,
        pa_context_unload_module(ctx, module_idx, success_cb, &ss),
        deadline
    );
    sync_disconnect(ml, ctx);
    if (rc != PLANCK_PULSE_OK) return rc;
    return ss.ok ? PLANCK_PULSE_OK : PLANCK_PULSE_ERR_OPERATION;
}

/* -------------------------------------------------------------------------- */
/* Threaded mainloop timed-wait helper for streaming handles                  */
/* -------------------------------------------------------------------------- */

typedef struct {
    pa_threaded_mainloop *ml;
    int timed_out;
} ml_timer_ctx;

static void ml_timeout_cb(
    pa_mainloop_api *api,
    pa_time_event *e,
    const struct timeval *tv,
    void *ud
) {
    (void)api;
    (void)e;
    (void)tv;
    ml_timer_ctx *tc = (ml_timer_ctx *)ud;
    tc->timed_out = 1;
    pa_threaded_mainloop_signal(tc->ml, 0);
}

static void ml_ctx_state_cb(pa_context *c, void *ud) {
    (void)c;
    pa_threaded_mainloop *ml = (pa_threaded_mainloop *)ud;
    pa_threaded_mainloop_signal(ml, 0);
}

/* Must be called with pa_threaded_mainloop_lock(ml) held. */
static int32_t threaded_wait_ctx_ready(pa_threaded_mainloop *ml, pa_context *ctx, uint32_t timeout_ms) {
    if (timeout_ms == 0u) timeout_ms = 5000u;
    pa_mainloop_api *api = pa_threaded_mainloop_get_api(ml);
    ml_timer_ctx tc = { ml, 0 };
    struct timeval tv;
    pa_gettimeofday(&tv);
    pa_timeval_add(&tv, (pa_usec_t)timeout_ms * 1000ULL);
    pa_time_event *te = api->time_new(api, &tv, ml_timeout_cb, &tc);

    int32_t rc = PLANCK_PULSE_OK;
    for (;;) {
        pa_context_state_t st = pa_context_get_state(ctx);
        if (st == PA_CONTEXT_READY) {
            rc = PLANCK_PULSE_OK;
            break;
        }
        if (st == PA_CONTEXT_FAILED || st == PA_CONTEXT_TERMINATED) {
            rc = PLANCK_PULSE_ERR_CONNECT;
            break;
        }
        if (tc.timed_out) {
            rc = PLANCK_PULSE_ERR_TIMEOUT;
            break;
        }
        pa_threaded_mainloop_wait(ml);
    }

    if (te) api->time_free(te);
    return rc;
}

/* Must be called with pa_threaded_mainloop_lock(ml) held. */
static int32_t threaded_wait_op(
    pa_threaded_mainloop *ml,
    pa_context *ctx,
    pa_operation *op,
    uint32_t timeout_ms
) {
    if (!op) return PLANCK_PULSE_ERR_OPERATION;
    if (timeout_ms == 0u) timeout_ms = 5000u;
    pa_mainloop_api *api = pa_threaded_mainloop_get_api(ml);
    ml_timer_ctx tc = { ml, 0 };
    struct timeval tv;
    pa_gettimeofday(&tv);
    pa_timeval_add(&tv, (pa_usec_t)timeout_ms * 1000ULL);
    pa_time_event *te = api->time_new(api, &tv, ml_timeout_cb, &tc);

    int32_t rc = PLANCK_PULSE_OK;
    for (;;) {
        if (pa_operation_get_state(op) != PA_OPERATION_RUNNING) {
            rc = PLANCK_PULSE_OK;
            break;
        }
        pa_context_state_t st = pa_context_get_state(ctx);
        if (st == PA_CONTEXT_FAILED || st == PA_CONTEXT_TERMINATED) {
            rc = PLANCK_PULSE_ERR_CONNECT;
            break;
        }
        if (tc.timed_out) {
            pa_operation_cancel(op);
            rc = PLANCK_PULSE_ERR_TIMEOUT;
            break;
        }
        pa_threaded_mainloop_wait(ml);
    }

    if (te) api->time_free(te);
    pa_operation_unref(op);
    return rc;
}

/* Must be called with pa_threaded_mainloop_lock(ml) held. */
static int32_t threaded_wait_stream_ready(
    pa_threaded_mainloop *ml,
    pa_context *ctx,
    pa_stream *stream,
    uint32_t timeout_ms
) {
    if (timeout_ms == 0u) timeout_ms = 5000u;
    pa_mainloop_api *api = pa_threaded_mainloop_get_api(ml);
    ml_timer_ctx tc = { ml, 0 };
    struct timeval tv;
    pa_gettimeofday(&tv);
    pa_timeval_add(&tv, (pa_usec_t)timeout_ms * 1000ULL);
    pa_time_event *te = api->time_new(api, &tv, ml_timeout_cb, &tc);

    int32_t rc = PLANCK_PULSE_OK;
    for (;;) {
        pa_stream_state_t sst = pa_stream_get_state(stream);
        if (sst == PA_STREAM_READY) {
            rc = PLANCK_PULSE_OK;
            break;
        }
        if (sst == PA_STREAM_FAILED || sst == PA_STREAM_TERMINATED) {
            rc = PLANCK_PULSE_ERR_STREAM;
            break;
        }
        pa_context_state_t cst = pa_context_get_state(ctx);
        if (cst == PA_CONTEXT_FAILED || cst == PA_CONTEXT_TERMINATED) {
            rc = PLANCK_PULSE_ERR_CONNECT;
            break;
        }
        if (tc.timed_out) {
            rc = PLANCK_PULSE_ERR_TIMEOUT;
            break;
        }
        pa_threaded_mainloop_wait(ml);
    }

    if (te) api->time_free(te);
    return rc;
}

/* -------------------------------------------------------------------------- */
/* Streaming Playback (`planck_pulse_player`)                                 */
/* -------------------------------------------------------------------------- */

typedef struct {
    pa_threaded_mainloop *ml;
    pa_context *ctx;
    pa_stream *stream;
    uint32_t channels;

    pthread_mutex_t ring_mu;
    int16_t *ring_buf;
    size_t ring_cap;
    size_t ring_r;
    size_t ring_n;
    uint64_t dropped_samples;

    atomic_int closed;
    atomic_int failed;
} planck_pulse_player;

static void player_stream_state_cb(pa_stream *s, void *ud) {
    planck_pulse_player *p = (planck_pulse_player *)ud;
    pa_stream_state_t st = pa_stream_get_state(s);
    if (st == PA_STREAM_FAILED || st == PA_STREAM_TERMINATED) {
        atomic_store(&p->failed, 1);
    }
    pa_threaded_mainloop_signal(p->ml, 0);
}

static void player_write_cb(pa_stream *s, size_t nbytes, void *ud) {
    planck_pulse_player *p = (planck_pulse_player *)ud;
    while (nbytes > 0) {
        void *dst = NULL;
        size_t chunk = nbytes;
        if (pa_stream_begin_write(s, &dst, &chunk) < 0 || !dst || chunk == 0) {
            break;
        }
        size_t want_samples = chunk / sizeof(int16_t);
        size_t copied = 0;

        pthread_mutex_lock(&p->ring_mu);
        size_t have = (want_samples < p->ring_n) ? want_samples : p->ring_n;
        if (have > 0) {
            int16_t *out = (int16_t *)dst;
            size_t first_avail = p->ring_cap - p->ring_r;
            size_t first = (have < first_avail) ? have : first_avail;
            memcpy(out, p->ring_buf + p->ring_r, first * sizeof(int16_t));
            size_t rest = have - first;
            if (rest > 0) {
                memcpy(out + first, p->ring_buf, rest * sizeof(int16_t));
            }
            p->ring_r = (p->ring_r + have) % p->ring_cap;
            p->ring_n -= have;
            copied = have;
        }
        pthread_mutex_unlock(&p->ring_mu);

        size_t copied_bytes = copied * sizeof(int16_t);
        if (copied_bytes < chunk) {
            memset((uint8_t *)dst + copied_bytes, 0, chunk - copied_bytes);
        }
        if (pa_stream_write(s, dst, chunk, NULL, 0, PA_SEEK_RELATIVE) < 0) {
            atomic_store(&p->failed, 1);
            break;
        }
        nbytes = (chunk >= nbytes) ? 0 : (nbytes - chunk);
    }
}

typedef struct {
    pa_threaded_mainloop *ml;
    int found;
    char *monitor_source;
} threaded_sink_query;

static void threaded_sink_query_cb(pa_context *c, const pa_sink_info *i, int eol, void *ud) {
    (void)c;
    threaded_sink_query *q = (threaded_sink_query *)ud;
    if (eol != 0) {
        pa_threaded_mainloop_signal(q->ml, 0);
        return;
    }
    if (i) {
        q->found = 1;
        if (i->monitor_source_name && !q->monitor_source) {
            q->monitor_source = dup_slice_cstr(
                (const uint8_t *)i->monitor_source_name,
                strlen(i->monitor_source_name)
            );
        }
    }
}

typedef struct {
    pa_threaded_mainloop *ml;
    int found;
} threaded_source_query;

static void threaded_source_query_cb(pa_context *c, const pa_source_info *i, int eol, void *ud) {
    (void)c;
    threaded_source_query *q = (threaded_source_query *)ud;
    if (eol != 0) {
        pa_threaded_mainloop_signal(q->ml, 0);
        return;
    }
    if (i) {
        q->found = 1;
    }
}

typedef struct {
    pa_threaded_mainloop *ml;
    char *default_sink;
    char *default_source;
} threaded_server_query;

static void threaded_server_info_cb(pa_context *c, const pa_server_info *i, void *ud) {
    (void)c;
    threaded_server_query *q = (threaded_server_query *)ud;
    if (i) {
        if (i->default_sink_name) {
            q->default_sink = dup_slice_cstr(
                (const uint8_t *)i->default_sink_name,
                strlen(i->default_sink_name)
            );
        }
        if (i->default_source_name) {
            q->default_source = dup_slice_cstr(
                (const uint8_t *)i->default_source_name,
                strlen(i->default_source_name)
            );
        }
    }
    pa_threaded_mainloop_signal(q->ml, 0);
}

void *planck_pulse_player_open(
    const uint8_t *sink_name,
    size_t sink_len,
    uint32_t channels,
    uint32_t device_buffer_ms,
    uint32_t max_queue_ms,
    uint32_t timeout_ms,
    int32_t *err_out
) {
    if (channels != 1u && channels != 2u) {
        if (err_out) *err_out = PLANCK_PULSE_ERR_INVALID_ARG;
        return NULL;
    }
    if (device_buffer_ms == 0u) device_buffer_ms = 20u;
    if (max_queue_ms == 0u) max_queue_ms = 60u;
    if (timeout_ms == 0u) timeout_ms = 5000u;

    size_t ring_cap = ((size_t)PLANCK_SAMPLE_RATE * (size_t)max_queue_ms / 1000u) * (size_t)channels;
    if (ring_cap < (size_t)channels * 480u) {
        ring_cap = (size_t)channels * 480u;
    }

    planck_pulse_player *p = (planck_pulse_player *)calloc(1u, sizeof(*p));
    if (!p) {
        if (err_out) *err_out = PLANCK_PULSE_ERR_NOMEM;
        return NULL;
    }
    p->channels = channels;
    p->ring_cap = ring_cap;
    p->ring_buf = (int16_t *)calloc(ring_cap, sizeof(int16_t));
    if (!p->ring_buf) {
        free(p);
        if (err_out) *err_out = PLANCK_PULSE_ERR_NOMEM;
        return NULL;
    }
    pthread_mutex_init(&p->ring_mu, NULL);
    atomic_init(&p->closed, 0);
    atomic_init(&p->failed, 0);

    char *sink_cstr = NULL;
    if (sink_name && sink_len > 0) {
        sink_cstr = dup_slice_cstr(sink_name, sink_len);
        if (!sink_cstr) {
            pthread_mutex_destroy(&p->ring_mu);
            free(p->ring_buf);
            free(p);
            if (err_out) *err_out = PLANCK_PULSE_ERR_NOMEM;
            return NULL;
        }
    }

    p->ml = pa_threaded_mainloop_new();
    if (!p->ml) {
        free(sink_cstr);
        pthread_mutex_destroy(&p->ring_mu);
        free(p->ring_buf);
        free(p);
        if (err_out) *err_out = PLANCK_PULSE_ERR_NOMEM;
        return NULL;
    }

    p->ctx = pa_context_new(pa_threaded_mainloop_get_api(p->ml), "Planck");
    if (!p->ctx) {
        pa_threaded_mainloop_free(p->ml);
        free(sink_cstr);
        pthread_mutex_destroy(&p->ring_mu);
        free(p->ring_buf);
        free(p);
        if (err_out) *err_out = PLANCK_PULSE_ERR_NOMEM;
        return NULL;
    }

    pa_context_set_state_callback(p->ctx, ml_ctx_state_cb, p->ml);
    pa_threaded_mainloop_lock(p->ml);

    if (pa_threaded_mainloop_start(p->ml) < 0) {
        pa_threaded_mainloop_unlock(p->ml);
        pa_context_unref(p->ctx);
        pa_threaded_mainloop_free(p->ml);
        free(sink_cstr);
        pthread_mutex_destroy(&p->ring_mu);
        free(p->ring_buf);
        free(p);
        if (err_out) *err_out = PLANCK_PULSE_ERR_CONNECT;
        return NULL;
    }

    int32_t rc = PLANCK_PULSE_OK;
    if (pa_context_connect(p->ctx, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) < 0) {
        rc = PLANCK_PULSE_ERR_CONNECT;
    } else {
        rc = threaded_wait_ctx_ready(p->ml, p->ctx, timeout_ms);
    }

    if (rc == PLANCK_PULSE_OK && sink_cstr) {
        threaded_sink_query q = { p->ml, 0, NULL };
        pa_operation *op = pa_context_get_sink_info_by_name(p->ctx, sink_cstr, threaded_sink_query_cb, &q);
        rc = threaded_wait_op(p->ml, p->ctx, op, timeout_ms);
        free(q.monitor_source);
        if (rc == PLANCK_PULSE_OK && !q.found) {
            rc = PLANCK_PULSE_ERR_NOT_FOUND;
        }
    }

    if (rc == PLANCK_PULSE_OK) {
        pa_sample_spec ss;
        ss.format = PA_SAMPLE_S16LE;
        ss.rate = PLANCK_SAMPLE_RATE;
        ss.channels = (uint8_t)channels;
        pa_channel_map cm;
        init_channel_map(&cm, channels);

        p->stream = pa_stream_new(p->ctx, "Planck", &ss, &cm);
        if (!p->stream) {
            rc = PLANCK_PULSE_ERR_STREAM;
        } else {
            pa_stream_set_state_callback(p->stream, player_stream_state_cb, p);
            pa_stream_set_write_callback(p->stream, player_write_cb, p);

            uint32_t tlength = (uint32_t)(((uint64_t)PLANCK_SAMPLE_RATE * device_buffer_ms / 1000ULL)
                * channels * sizeof(int16_t));
            pa_buffer_attr attr;
            attr.maxlength = (uint32_t)-1;
            attr.tlength = tlength;
            attr.prebuf = (uint32_t)-1;
            attr.minreq = (uint32_t)-1;
            attr.fragsize = (uint32_t)-1;

            if (pa_stream_connect_playback(
                    p->stream, sink_cstr, &attr, PA_STREAM_ADJUST_LATENCY, NULL, NULL) < 0) {
                rc = PLANCK_PULSE_ERR_STREAM;
            } else {
                rc = threaded_wait_stream_ready(p->ml, p->ctx, p->stream, timeout_ms);
            }
        }
    }

    pa_threaded_mainloop_unlock(p->ml);
    free(sink_cstr);

    if (rc != PLANCK_PULSE_OK) {
        if (err_out) *err_out = rc;
        /* Tear down cleanly */
        pa_threaded_mainloop_lock(p->ml);
        if (p->stream) {
            pa_stream_set_write_callback(p->stream, NULL, NULL);
            pa_stream_set_state_callback(p->stream, NULL, NULL);
            pa_stream_disconnect(p->stream);
            pa_stream_unref(p->stream);
        }
        pa_context_set_state_callback(p->ctx, NULL, NULL);
        pa_context_disconnect(p->ctx);
        pa_context_unref(p->ctx);
        pa_threaded_mainloop_unlock(p->ml);
        pa_threaded_mainloop_stop(p->ml);
        pa_threaded_mainloop_free(p->ml);
        pthread_mutex_destroy(&p->ring_mu);
        free(p->ring_buf);
        free(p);
        return NULL;
    }

    if (err_out) *err_out = PLANCK_PULSE_OK;
    return (void *)p;
}

int32_t planck_pulse_player_write(void *ptr, const int16_t *pcm, size_t pcm_len) {
    planck_pulse_player *p = (planck_pulse_player *)ptr;
    if (!p) return PLANCK_PULSE_ERR_INVALID_ARG;
    if (atomic_load(&p->closed)) return PLANCK_PULSE_ERR_CLOSED;
    if (atomic_load(&p->failed)) return PLANCK_PULSE_ERR_STREAM;
    if (!pcm || pcm_len == 0) return PLANCK_PULSE_OK;

    pthread_mutex_lock(&p->ring_mu);
    const int16_t *src = pcm;
    size_t n = pcm_len;
    if (n > p->ring_cap) {
        p->dropped_samples += (uint64_t)(n - p->ring_cap);
        src += (n - p->ring_cap);
        n = p->ring_cap;
    }
    if (p->ring_n + n > p->ring_cap) {
        size_t over = p->ring_n + n - p->ring_cap;
        p->ring_r = (p->ring_r + over) % p->ring_cap;
        p->ring_n -= over;
        p->dropped_samples += (uint64_t)over;
    }
    size_t w = (p->ring_r + p->ring_n) % p->ring_cap;
    size_t first_avail = p->ring_cap - w;
    size_t first = (n < first_avail) ? n : first_avail;
    memcpy(p->ring_buf + w, src, first * sizeof(int16_t));
    size_t rest = n - first;
    if (rest > 0) {
        memcpy(p->ring_buf, src + first, rest * sizeof(int16_t));
    }
    p->ring_n += n;
    pthread_mutex_unlock(&p->ring_mu);
    return PLANCK_PULSE_OK;
}

int32_t planck_pulse_player_stats(
    void *ptr,
    uint64_t *queued_samples_out,
    uint64_t *dropped_samples_out
) {
    planck_pulse_player *p = (planck_pulse_player *)ptr;
    if (!p || !queued_samples_out || !dropped_samples_out) {
        return PLANCK_PULSE_ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&p->ring_mu);
    *queued_samples_out = (uint64_t)p->ring_n;
    *dropped_samples_out = p->dropped_samples;
    pthread_mutex_unlock(&p->ring_mu);
    return PLANCK_PULSE_OK;
}

void planck_pulse_player_close(void *ptr) {
    planck_pulse_player *p = (planck_pulse_player *)ptr;
    if (!p) return;
    atomic_store(&p->closed, 1);

    pa_threaded_mainloop_lock(p->ml);
    if (p->stream) {
        pa_stream_set_write_callback(p->stream, NULL, NULL);
        pa_stream_set_state_callback(p->stream, NULL, NULL);
        pa_stream_disconnect(p->stream);
        pa_stream_unref(p->stream);
        p->stream = NULL;
    }
    if (p->ctx) {
        pa_context_set_state_callback(p->ctx, NULL, NULL);
        pa_context_disconnect(p->ctx);
        pa_context_unref(p->ctx);
        p->ctx = NULL;
    }
    pa_threaded_mainloop_unlock(p->ml);

    pa_threaded_mainloop_stop(p->ml);
    pa_threaded_mainloop_free(p->ml);
    pthread_mutex_destroy(&p->ring_mu);
    free(p->ring_buf);
    free(p);
}

/* -------------------------------------------------------------------------- */
/* Streaming Capture (`planck_pulse_recorder`)                                */
/* -------------------------------------------------------------------------- */

typedef struct {
    int16_t *samples;
    size_t len;
    size_t offset;
    int64_t pts_ns;
} rec_chunk;

typedef struct {
    pa_threaded_mainloop *ml;
    pa_context *ctx;
    pa_stream *stream;
    uint32_t channels;

    pthread_mutex_t q_mu;
    pthread_cond_t q_cv;
    rec_chunk chunks[PLANCK_REC_MAX_CHUNKS];
    size_t q_head;
    size_t q_count;
    int stopped;
    int failed;
} planck_pulse_recorder;

static void recorder_stream_state_cb(pa_stream *s, void *ud) {
    planck_pulse_recorder *r = (planck_pulse_recorder *)ud;
    pa_stream_state_t st = pa_stream_get_state(s);
    if (st == PA_STREAM_FAILED || st == PA_STREAM_TERMINATED) {
        pthread_mutex_lock(&r->q_mu);
        r->failed = 1;
        pthread_cond_broadcast(&r->q_cv);
        pthread_mutex_unlock(&r->q_mu);
    }
    pa_threaded_mainloop_signal(r->ml, 0);
}

static void recorder_read_cb(pa_stream *s, size_t nbytes, void *ud) {
    (void)nbytes;
    planck_pulse_recorder *r = (planck_pulse_recorder *)ud;
    while (pa_stream_readable_size(s) > 0) {
        const void *data = NULL;
        size_t len = 0;
        if (pa_stream_peek(s, &data, &len) < 0) {
            break;
        }
        if (len == 0) {
            break;
        }
        if (data != NULL) {
            size_t frame_bytes = (size_t)r->channels * sizeof(int16_t);
            size_t frames = len / frame_bytes;
            if (frames > 0) {
                size_t nsamples = frames * (size_t)r->channels;
                int64_t dur_ns = ((int64_t)frames * 1000000000LL) / (int64_t)PLANCK_SAMPLE_RATE;
                int64_t pts_ns = mono_now_ns() - dur_ns;
                int16_t *copy = (int16_t *)malloc(nsamples * sizeof(int16_t));
                if (copy) {
                    memcpy(copy, data, nsamples * sizeof(int16_t));
                    pthread_mutex_lock(&r->q_mu);
                    if (r->stopped) {
                        pthread_mutex_unlock(&r->q_mu);
                        free(copy);
                    } else {
                        if (r->q_count == PLANCK_REC_MAX_CHUNKS) {
                            /* Drop oldest chunk to stay bounded */
                            free(r->chunks[r->q_head].samples);
                            r->chunks[r->q_head].samples = NULL;
                            r->q_head = (r->q_head + 1u) % PLANCK_REC_MAX_CHUNKS;
                            r->q_count--;
                        }
                        size_t tail = (r->q_head + r->q_count) % PLANCK_REC_MAX_CHUNKS;
                        r->chunks[tail].samples = copy;
                        r->chunks[tail].len = nsamples;
                        r->chunks[tail].offset = 0;
                        r->chunks[tail].pts_ns = pts_ns;
                        r->q_count++;
                        pthread_cond_signal(&r->q_cv);
                        pthread_mutex_unlock(&r->q_mu);
                    }
                }
            }
        }
        pa_stream_drop(s);
    }
}

void *planck_pulse_recorder_open(
    uint32_t is_mic,
    const uint8_t *device_id,
    size_t device_len,
    uint32_t timeout_ms,
    int32_t *err_out
) {
    if (timeout_ms == 0u) timeout_ms = 5000u;
    uint32_t channels = is_mic ? 1u : 2u;

    planck_pulse_recorder *r = (planck_pulse_recorder *)calloc(1u, sizeof(*r));
    if (!r) {
        if (err_out) *err_out = PLANCK_PULSE_ERR_NOMEM;
        return NULL;
    }
    r->channels = channels;
    pthread_mutex_init(&r->q_mu, NULL);
    pthread_condattr_t cattr;
    pthread_condattr_init(&cattr);
    pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    pthread_cond_init(&r->q_cv, &cattr);
    pthread_condattr_destroy(&cattr);

    char *dev_cstr = NULL;
    if (device_id && device_len > 0) {
        dev_cstr = dup_slice_cstr(device_id, device_len);
        if (!dev_cstr) {
            pthread_cond_destroy(&r->q_cv);
            pthread_mutex_destroy(&r->q_mu);
            free(r);
            if (err_out) *err_out = PLANCK_PULSE_ERR_NOMEM;
            return NULL;
        }
    }

    r->ml = pa_threaded_mainloop_new();
    if (!r->ml) {
        free(dev_cstr);
        pthread_cond_destroy(&r->q_cv);
        pthread_mutex_destroy(&r->q_mu);
        free(r);
        if (err_out) *err_out = PLANCK_PULSE_ERR_NOMEM;
        return NULL;
    }

    r->ctx = pa_context_new(pa_threaded_mainloop_get_api(r->ml), "Planck");
    if (!r->ctx) {
        pa_threaded_mainloop_free(r->ml);
        free(dev_cstr);
        pthread_cond_destroy(&r->q_cv);
        pthread_mutex_destroy(&r->q_mu);
        free(r);
        if (err_out) *err_out = PLANCK_PULSE_ERR_NOMEM;
        return NULL;
    }

    pa_context_set_state_callback(r->ctx, ml_ctx_state_cb, r->ml);
    pa_threaded_mainloop_lock(r->ml);

    if (pa_threaded_mainloop_start(r->ml) < 0) {
        pa_threaded_mainloop_unlock(r->ml);
        pa_context_unref(r->ctx);
        pa_threaded_mainloop_free(r->ml);
        free(dev_cstr);
        pthread_cond_destroy(&r->q_cv);
        pthread_mutex_destroy(&r->q_mu);
        free(r);
        if (err_out) *err_out = PLANCK_PULSE_ERR_CONNECT;
        return NULL;
    }

    int32_t rc = PLANCK_PULSE_OK;
    char *source_cstr = NULL;

    if (pa_context_connect(r->ctx, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) < 0) {
        rc = PLANCK_PULSE_ERR_CONNECT;
    } else {
        rc = threaded_wait_ctx_ready(r->ml, r->ctx, timeout_ms);
    }

    if (rc == PLANCK_PULSE_OK) {
        if (is_mic) {
            if (dev_cstr) {
                threaded_source_query sq = { r->ml, 0 };
                pa_operation *op = pa_context_get_source_info_by_name(
                    r->ctx, dev_cstr, threaded_source_query_cb, &sq
                );
                rc = threaded_wait_op(r->ml, r->ctx, op, timeout_ms);
                if (rc == PLANCK_PULSE_OK && !sq.found) {
                    rc = PLANCK_PULSE_ERR_NOT_FOUND;
                } else if (rc == PLANCK_PULSE_OK) {
                    source_cstr = dev_cstr;
                    dev_cstr = NULL;
                }
            }
        } else {
            /* Monitor of default or named sink */
            char *target_sink = dev_cstr;
            dev_cstr = NULL;
            if (!target_sink) {
                threaded_server_query svq = { r->ml, NULL, NULL };
                pa_operation *op = pa_context_get_server_info(r->ctx, threaded_server_info_cb, &svq);
                rc = threaded_wait_op(r->ml, r->ctx, op, timeout_ms);
                free(svq.default_source);
                if (rc == PLANCK_PULSE_OK && (!svq.default_sink || svq.default_sink[0] == '\0')) {
                    free(svq.default_sink);
                    rc = PLANCK_PULSE_ERR_NOT_FOUND;
                } else {
                    target_sink = svq.default_sink;
                }
            }
            if (rc == PLANCK_PULSE_OK && target_sink) {
                threaded_sink_query q = { r->ml, 0, NULL };
                pa_operation *op = pa_context_get_sink_info_by_name(
                    r->ctx, target_sink, threaded_sink_query_cb, &q
                );
                rc = threaded_wait_op(r->ml, r->ctx, op, timeout_ms);
                if (rc == PLANCK_PULSE_OK && (!q.found || !q.monitor_source)) {
                    free(q.monitor_source);
                    rc = PLANCK_PULSE_ERR_NOT_FOUND;
                } else if (rc == PLANCK_PULSE_OK) {
                    source_cstr = q.monitor_source;
                } else {
                    free(q.monitor_source);
                }
            }
            free(target_sink);
        }
    }

    if (rc == PLANCK_PULSE_OK) {
        pa_sample_spec ss;
        ss.format = PA_SAMPLE_S16LE;
        ss.rate = PLANCK_SAMPLE_RATE;
        ss.channels = (uint8_t)channels;
        pa_channel_map cm;
        init_channel_map(&cm, channels);

        r->stream = pa_stream_new(r->ctx, "Planck", &ss, &cm);
        if (!r->stream) {
            rc = PLANCK_PULSE_ERR_STREAM;
        } else {
            pa_stream_set_state_callback(r->stream, recorder_stream_state_cb, r);
            pa_stream_set_read_callback(r->stream, recorder_read_cb, r);

            uint32_t fragsize = (uint32_t)((PLANCK_SAMPLE_RATE / 100u) * channels * sizeof(int16_t));
            pa_buffer_attr attr;
            attr.maxlength = (uint32_t)-1;
            attr.tlength = (uint32_t)-1;
            attr.prebuf = (uint32_t)-1;
            attr.minreq = (uint32_t)-1;
            attr.fragsize = fragsize;

            if (pa_stream_connect_record(
                    r->stream, source_cstr, &attr, PA_STREAM_ADJUST_LATENCY) < 0) {
                rc = PLANCK_PULSE_ERR_STREAM;
            } else {
                rc = threaded_wait_stream_ready(r->ml, r->ctx, r->stream, timeout_ms);
            }
        }
    }

    pa_threaded_mainloop_unlock(r->ml);
    free(dev_cstr);
    free(source_cstr);

    if (rc != PLANCK_PULSE_OK) {
        if (err_out) *err_out = rc;
        pa_threaded_mainloop_lock(r->ml);
        if (r->stream) {
            pa_stream_set_read_callback(r->stream, NULL, NULL);
            pa_stream_set_state_callback(r->stream, NULL, NULL);
            pa_stream_disconnect(r->stream);
            pa_stream_unref(r->stream);
        }
        pa_context_set_state_callback(r->ctx, NULL, NULL);
        pa_context_disconnect(r->ctx);
        pa_context_unref(r->ctx);
        pa_threaded_mainloop_unlock(r->ml);
        pa_threaded_mainloop_stop(r->ml);
        pa_threaded_mainloop_free(r->ml);
        for (size_t i = 0; i < r->q_count; i++) {
            size_t idx = (r->q_head + i) % PLANCK_REC_MAX_CHUNKS;
            free(r->chunks[idx].samples);
        }
        pthread_cond_destroy(&r->q_cv);
        pthread_mutex_destroy(&r->q_mu);
        free(r);
        return NULL;
    }

    if (err_out) *err_out = PLANCK_PULSE_OK;
    return (void *)r;
}

int32_t planck_pulse_recorder_read(
    void *ptr,
    int16_t *pcm_out,
    size_t pcm_cap,
    int64_t *pts_out,
    uint32_t timeout_ms
) {
    planck_pulse_recorder *r = (planck_pulse_recorder *)ptr;
    if (!r || !pcm_out || pcm_cap < r->channels || !pts_out) {
        return PLANCK_PULSE_ERR_INVALID_ARG;
    }

    struct timespec ts;
    if (timeout_ms > 0u) {
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t add_ns = (uint64_t)timeout_ms * 1000000ULL;
        uint64_t nsec = (uint64_t)ts.tv_nsec + add_ns;
        ts.tv_sec += (time_t)(nsec / 1000000000ULL);
        ts.tv_nsec = (long)(nsec % 1000000000ULL);
    }

    pthread_mutex_lock(&r->q_mu);
    while (r->q_count == 0 && !r->stopped && !r->failed) {
        if (timeout_ms == 0u) {
            pthread_mutex_unlock(&r->q_mu);
            return 0;
        }
        int wrc = pthread_cond_timedwait(&r->q_cv, &r->q_mu, &ts);
        if (wrc == ETIMEDOUT) {
            break;
        }
    }

    if (r->q_count == 0) {
        int stopped = r->stopped;
        int failed = r->failed;
        pthread_mutex_unlock(&r->q_mu);
        if (stopped) return PLANCK_PULSE_ERR_CLOSED;
        if (failed) return PLANCK_PULSE_ERR_STREAM;
        return 0;
    }

    rec_chunk *ch = &r->chunks[r->q_head];
    size_t avail = ch->len - ch->offset;
    size_t aligned_cap = (pcm_cap / (size_t)r->channels) * (size_t)r->channels;
    size_t take = (avail < aligned_cap) ? avail : aligned_cap;
    if (take > (size_t)INT32_MAX) {
        take = ((size_t)INT32_MAX / (size_t)r->channels) * (size_t)r->channels;
    }

    memcpy(pcm_out, ch->samples + ch->offset, take * sizeof(int16_t));
    *pts_out = ch->pts_ns + (((int64_t)(ch->offset / (size_t)r->channels) * 1000000000LL) / (int64_t)PLANCK_SAMPLE_RATE);

    ch->offset += take;
    if (ch->offset >= ch->len) {
        free(ch->samples);
        ch->samples = NULL;
        ch->len = 0;
        ch->offset = 0;
        r->q_head = (r->q_head + 1u) % PLANCK_REC_MAX_CHUNKS;
        r->q_count--;
    }

    pthread_mutex_unlock(&r->q_mu);
    return (int32_t)take;
}

void planck_pulse_recorder_stop(void *ptr) {
    planck_pulse_recorder *r = (planck_pulse_recorder *)ptr;
    if (!r) return;
    pthread_mutex_lock(&r->q_mu);
    r->stopped = 1;
    pthread_cond_broadcast(&r->q_cv);
    pthread_mutex_unlock(&r->q_mu);
}

void planck_pulse_recorder_close(void *ptr) {
    planck_pulse_recorder *r = (planck_pulse_recorder *)ptr;
    if (!r) return;
    planck_pulse_recorder_stop(ptr);

    pa_threaded_mainloop_lock(r->ml);
    if (r->stream) {
        pa_stream_set_read_callback(r->stream, NULL, NULL);
        pa_stream_set_state_callback(r->stream, NULL, NULL);
        pa_stream_disconnect(r->stream);
        pa_stream_unref(r->stream);
        r->stream = NULL;
    }
    if (r->ctx) {
        pa_context_set_state_callback(r->ctx, NULL, NULL);
        pa_context_disconnect(r->ctx);
        pa_context_unref(r->ctx);
        r->ctx = NULL;
    }
    pa_threaded_mainloop_unlock(r->ml);

    pa_threaded_mainloop_stop(r->ml);
    pa_threaded_mainloop_free(r->ml);

    pthread_mutex_lock(&r->q_mu);
    for (size_t i = 0; i < r->q_count; i++) {
        size_t idx = (r->q_head + i) % PLANCK_REC_MAX_CHUNKS;
        free(r->chunks[idx].samples);
        r->chunks[idx].samples = NULL;
    }
    r->q_count = 0;
    pthread_mutex_unlock(&r->q_mu);

    pthread_cond_destroy(&r->q_cv);
    pthread_mutex_destroy(&r->q_mu);
    free(r);
}
