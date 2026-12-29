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
    int hardware;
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
        q->hardware = (i->flags & PA_SINK_HARDWARE) != 0;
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
    uint32_t virtual_mic,
    uint32_t timeout_ms,
    int32_t *err_out
) {
    if ((channels != 1u && channels != 2u) || (virtual_mic && (!sink_name || !sink_len))) {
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
        threaded_sink_query q = { .ml = p->ml };
        pa_operation *op = pa_context_get_sink_info_by_name(p->ctx, sink_cstr, threaded_sink_query_cb, &q);
        rc = threaded_wait_op(p->ml, p->ctx, op, timeout_ms);
        free(q.monitor_source);
        if (rc == PLANCK_PULSE_OK && (!q.found || (virtual_mic && q.hardware))) {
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

            /* A disappearing virtual sink must never redirect voice to speakers. */
            pa_stream_flags_t flags = PA_STREAM_ADJUST_LATENCY;
            if (virtual_mic) flags |= PA_STREAM_DONT_MOVE;
            if (pa_stream_connect_playback(
                    p->stream, sink_cstr, &attr, flags, NULL, NULL) < 0) {
                rc = PLANCK_PULSE_ERR_STREAM;
            } else {
                rc = threaded_wait_stream_ready(p->ml, p->ctx, p->stream, timeout_ms);
                if (rc == PLANCK_PULSE_OK && virtual_mic) {
                    const char *selected = pa_stream_get_device_name(p->stream);
                    if (!selected || strcmp(selected, sink_cstr)) rc = PLANCK_PULSE_ERR_NOT_FOUND;
                }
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
                threaded_sink_query q = { .ml = r->ml };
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

            pa_stream_flags_t flags = PA_STREAM_ADJUST_LATENCY;
            if (is_mic && source_cstr) flags |= PA_STREAM_DONT_MOVE;
            if (pa_stream_connect_record(
                    r->stream, source_cstr, &attr, flags) < 0) {
                rc = PLANCK_PULSE_ERR_STREAM;
            } else {
                rc = threaded_wait_stream_ready(r->ml, r->ctx, r->stream, timeout_ms);
                if (rc == PLANCK_PULSE_OK && is_mic && source_cstr) {
                    const char *selected = pa_stream_get_device_name(r->stream);
                    if (!selected || strcmp(selected, source_cstr)) rc = PLANCK_PULSE_ERR_NOT_FOUND;
                }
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
