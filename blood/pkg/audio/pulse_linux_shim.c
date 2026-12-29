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

#include "pulse_linux_streams.h"
