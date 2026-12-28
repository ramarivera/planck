/*
 * Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
 * Portions adapted from anomalyco/blood pkg/quic/quic_shim.c,
 * Copyright (c) 2026 Anomaly, licensed under the MIT License.
 */

/* -------------------------------------------------------------------------- */
/* Chunk pool, stream hash map, intrusive writable/blocked/tombstone lists    */
/* -------------------------------------------------------------------------- */

static pq_chunk *pq_chunk_alloc(pq_conn *c, size_t hint_bytes) {
    pq_chunk **head = NULL;
    uint32_t *cnt = NULL;
    uint32_t cap = PQ_CHUNK_SMALL;
    if (hint_bytes > PQ_CHUNK_MED) {
        cap = PQ_CHUNK_LARGE;
        head = &c->free_large;
        cnt = &c->free_large_count;
    } else if (hint_bytes > PQ_CHUNK_SMALL) {
        cap = PQ_CHUNK_MED;
        head = &c->free_med;
        cnt = &c->free_med_count;
    } else {
        cap = PQ_CHUNK_SMALL;
        head = &c->free_small;
        cnt = &c->free_small_count;
    }
    if (*head) {
        pq_chunk *ch = *head;
        *head = ch->next;
        (*cnt)--;
        ch->next = NULL;
        ch->len = 0;
        ch->pos = 0;
        return ch;
    }
    pq_chunk *ch = (pq_chunk *)malloc(sizeof(*ch) + cap);
    if (!ch) return NULL;
    ch->next = NULL;
    ch->cap = cap;
    ch->len = 0;
    ch->pos = 0;
    return ch;
}

static void pq_chunk_release(pq_conn *c, pq_chunk *ch) {
    if (!ch) return;
    if (ch->cap == PQ_CHUNK_SMALL && c->free_small_count < PQ_MAX_FREE_SMALL) {
        ch->next = c->free_small;
        c->free_small = ch;
        c->free_small_count++;
    } else if (ch->cap == PQ_CHUNK_MED && c->free_med_count < PQ_MAX_FREE_MED) {
        ch->next = c->free_med;
        c->free_med = ch;
        c->free_med_count++;
    } else if (ch->cap == PQ_CHUNK_LARGE && c->free_large_count < PQ_MAX_FREE_LARGE) {
        ch->next = c->free_large;
        c->free_large = ch;
        c->free_large_count++;
    } else {
        free(ch);
    }
}

static void pq_push_event(pq_conn *c, uint32_t kind, int64_t stream_id, uint64_t code, uint32_t extra) {
    if (c->ev_len == c->ev_cap) {
        if (c->ev_cap >= PQ_MAX_EVENTS) {
            c->ev_head = (c->ev_head + 1u) % c->ev_cap;
            c->ev_len--;
        } else {
            size_t new_cap = c->ev_cap ? c->ev_cap * 2u : 64u;
            if (new_cap > PQ_MAX_EVENTS) new_cap = PQ_MAX_EVENTS;
            pq_event *ne = (pq_event *)malloc(new_cap * sizeof(pq_event));
            if (!ne) return;
            for (size_t i = 0; i < c->ev_len; i++) {
                ne[i] = c->events[(c->ev_head + i) % c->ev_cap];
            }
            free(c->events);
            c->events = ne;
            c->ev_cap = new_cap;
            c->ev_head = 0;
        }
    }
    size_t idx = (c->ev_head + c->ev_len) % c->ev_cap;
    c->events[idx].kind = kind;
    c->events[idx].extra = extra;
    c->events[idx].stream_id = stream_id;
    c->events[idx].code = code;
    c->ev_len++;
}

static inline size_t pq_stream_hash(int64_t id) {
    uint64_t x = (uint64_t)id;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return (size_t)x;
}

static void pq_stream_rehash(pq_conn *c, size_t new_cap) {
    pq_stream **nb = (pq_stream **)calloc(new_cap, sizeof(pq_stream *));
    if (!nb) return;
    size_t mask = new_cap - 1u;
    for (size_t i = 0; i < c->bucket_cap; i++) {
        pq_stream *s = c->buckets[i];
        while (s) {
            pq_stream *next = s->hash_next;
            size_t bi = pq_stream_hash(s->id) & mask;
            s->hash_next = nb[bi];
            nb[bi] = s;
            s = next;
        }
    }
    free(c->buckets);
    c->buckets = nb;
    c->bucket_cap = new_cap;
}

static pq_stream *pq_stream_find(pq_conn *c, int64_t id) {
    if (!c->buckets || c->bucket_cap == 0) return NULL;
    size_t bi = pq_stream_hash(id) & (c->bucket_cap - 1u);
    for (pq_stream *s = c->buckets[bi]; s; s = s->hash_next) {
        if (s->id == id) return s;
    }
    return NULL;
}

static pq_stream *pq_stream_get_or_create(pq_conn *c, int64_t id, int *created) {
    if (created) *created = 0;
    pq_stream *s = pq_stream_find(c, id);
    if (s) return s;
    if (c->stream_count * 4u >= c->bucket_cap * 3u) {
        size_t nc = c->bucket_cap ? c->bucket_cap * 2u : 64u;
        pq_stream_rehash(c, nc);
        if (!c->buckets) return NULL;
    }
    s = (pq_stream *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->id = id;
    size_t bi = pq_stream_hash(id) & (c->bucket_cap - 1u);
    s->hash_next = c->buckets[bi];
    c->buckets[bi] = s;
    c->stream_count++;
    if (created) *created = 1;
    return s;
}

static void pq_writable_add(pq_conn *c, pq_stream *s) {
    if (s->in_writable || s->tx_blocked || s->tx_closed) return;
    if (s->tx_unsent == 0 && !(s->tx_fin_queued && !s->tx_fin_sent)) return;
    s->w_prev = c->writable_tail;
    s->w_next = NULL;
    if (c->writable_tail) {
        c->writable_tail->w_next = s;
    } else {
        c->writable_head = s;
    }
    c->writable_tail = s;
    s->in_writable = 1;
}

static void pq_writable_remove(pq_conn *c, pq_stream *s) {
    if (!s->in_writable) return;
    if (s->w_prev) {
        s->w_prev->w_next = s->w_next;
    } else {
        c->writable_head = s->w_next;
    }
    if (s->w_next) {
        s->w_next->w_prev = s->w_prev;
    } else {
        c->writable_tail = s->w_prev;
    }
    s->w_prev = NULL;
    s->w_next = NULL;
    s->in_writable = 0;
}

static void pq_writable_rotate(pq_conn *c, pq_stream *s) {
    if (!s->in_writable || c->writable_head == c->writable_tail) return;
    pq_writable_remove(c, s);
    pq_writable_add(c, s);
}

static void pq_blocked_add(pq_conn *c, pq_stream *s) {
    if (s->tx_blocked || s->tx_closed) return;
    pq_writable_remove(c, s);
    s->w_prev = c->blocked_tail;
    s->w_next = NULL;
    if (c->blocked_tail) {
        c->blocked_tail->w_next = s;
    } else {
        c->blocked_head = s;
    }
    c->blocked_tail = s;
    s->tx_blocked = 1;
}

static void pq_blocked_remove(pq_conn *c, pq_stream *s) {
    if (!s->tx_blocked) return;
    if (s->w_prev) {
        s->w_prev->w_next = s->w_next;
    } else {
        c->blocked_head = s->w_next;
    }
    if (s->w_next) {
        s->w_next->w_prev = s->w_prev;
    } else {
        c->blocked_tail = s->w_prev;
    }
    s->w_prev = NULL;
    s->w_next = NULL;
    s->tx_blocked = 0;
}

static void pq_wake_blocked_streams(pq_conn *c) {
    while (c->blocked_head) {
        pq_stream *s = c->blocked_head;
        pq_blocked_remove(c, s);
        pq_writable_add(c, s);
    }
}

static void pq_stream_free_tx(pq_conn *c, pq_stream *s) {
    pq_writable_remove(c, s);
    pq_blocked_remove(c, s);
    pq_chunk *ch = s->tx_head;
    while (ch) {
        pq_chunk *next = ch->next;
        pq_chunk_release(c, ch);
        ch = next;
    }
    s->tx_head = NULL;
    s->tx_tail = NULL;
    s->tx_send_chunk = NULL;
    s->tx_send_pos = 0;
    s->tx_unacked = 0;
    s->tx_unsent = 0;
}

static size_t pq_stream_free_rx(pq_conn *c, pq_stream *s) {
    size_t discarded = s->rx_bytes;
    pq_chunk *ch = s->rx_head;
    while (ch) {
        pq_chunk *next = ch->next;
        pq_chunk_release(c, ch);
        ch = next;
    }
    s->rx_head = NULL;
    s->rx_tail = NULL;
    s->rx_bytes = 0;
    s->readable_notified = 0;
    return discarded;
}

static void pq_tomb_remove(pq_conn *c, pq_stream *s) {
    if (!s->in_tombstone) return;
    if (s->w_prev) {
        s->w_prev->w_next = s->w_next;
    } else {
        c->tomb_head = s->w_next;
    }
    if (s->w_next) {
        s->w_next->w_prev = s->w_prev;
    } else {
        c->tomb_tail = s->w_prev;
    }
    s->w_prev = NULL;
    s->w_next = NULL;
    s->in_tombstone = 0;
    if (c->tomb_count > 0) c->tomb_count--;
}

static void pq_stream_free_all(pq_conn *c, pq_stream *s) {
    pq_stream_free_tx(c, s);
    pq_tomb_remove(c, s);
    (void)pq_stream_free_rx(c, s);
    free(s);
}

/* -------------------------------------------------------------------------- */
/* ngtcp2 callbacks                                                           */
/* -------------------------------------------------------------------------- */

static ngtcp2_conn *pq_get_conn_cb(ngtcp2_crypto_conn_ref *conn_ref) {
    pq_conn *c = (pq_conn *)conn_ref->user_data;
    return c->conn;
}

static int pq_client_alpn_matches(const pq_conn *c) {
    if (!c->tls_ctx || !c->tls_ctx->alpn_wire) return 0;
    const unsigned char *selected = NULL;
    unsigned int selected_len = 0;
    SSL_get0_alpn_selected(c->ssl, &selected, &selected_len);
    if (!selected || selected_len == 0) return 0;

    const uint8_t *wire = c->tls_ctx->alpn_wire;
    size_t wire_len = c->tls_ctx->alpn_wire_len;
    size_t off = 0;
    while (off < wire_len) {
        size_t proto_len = wire[off++];
        if (proto_len > wire_len - off) return 0;
        if (proto_len == (size_t)selected_len && memcmp(wire + off, selected, proto_len) == 0) {
            return 1;
        }
        off += proto_len;
    }
    return 0;
}

static int32_t pq_transport_error(const pq_conn *c) {
    if (c->rng_failed) return PQ_ERR_INTERNAL;
    if (c->pin_failed) return PQ_ERR_HOST_NOT_TRUSTED;
    if (c->no_peer_cert_failed) return PQ_ERR_NO_PEER_CERT;
    if (c->alpn_failed) return PQ_ERR_TLS;
    return PQ_OK;
}

static void pq_rand_cb(uint8_t *dest, size_t destlen, const ngtcp2_rand_ctx *rand_ctx) {
    if (destlen == 0) return;
    if (RAND_bytes(dest, (int)destlen) != 1) {
        memset(dest, 0, destlen);
        if (rand_ctx && rand_ctx->native_handle) {
            pq_conn *c = (pq_conn *)rand_ctx->native_handle;
            c->rng_failed = 1;
        }
    }
}

static int pq_get_new_cid_cb(
    ngtcp2_conn *conn,
    ngtcp2_cid *cid,
    uint8_t *token,
    size_t cidlen,
    void *user_data
) {
    (void)conn;
    pq_conn *c = (pq_conn *)user_data;
    if (RAND_bytes(cid->data, (int)cidlen) != 1) {
        return NGTCP2_ERR_CALLBACK_FAILURE;
    }
    cid->datalen = cidlen;
    if (RAND_bytes(token, NGTCP2_STATELESS_RESET_TOKENLEN) != 1) {
        return NGTCP2_ERR_CALLBACK_FAILURE;
    }
    pq_push_event(c, PQ_EV_NEW_SCID, -1, 0, 0);
    return 0;
}

static int pq_remove_cid_cb(ngtcp2_conn *conn, const ngtcp2_cid *cid, void *user_data) {
    (void)conn;
    (void)cid;
    pq_conn *c = (pq_conn *)user_data;
    pq_push_event(c, PQ_EV_RETIRE_SCID, -1, 0, 0);
    return 0;
}

static int pq_handshake_completed_cb(ngtcp2_conn *conn, void *user_data) {
    (void)conn;
    pq_conn *c = (pq_conn *)user_data;

    /* Defense-in-depth peer certificate & fingerprint check */
    int require_peer = (!c->is_server) || (c->tls_ctx && c->tls_ctx->require_client_cert);
    if (require_peer) {
        X509 *peer = SSL_get1_peer_certificate(c->ssl);
        if (!peer) {
            c->no_peer_cert_failed = 1;
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
        unsigned int fp_len = 0;
        int ok = (X509_digest(peer, EVP_sha256(), c->peer_fp, &fp_len) == 1 && fp_len == 32u);
        X509_free(peer);
        if (!ok) {
            c->no_peer_cert_failed = 1;
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
        c->has_peer_fp = 1;
        if (c->has_pinned_fp && CRYPTO_memcmp(c->peer_fp, c->pinned_fp, 32u) != 0) {
            c->pin_failed = 1;
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
    }

    if (!c->is_server && !pq_client_alpn_matches(c)) {
        c->alpn_failed = 1;
        return NGTCP2_ERR_CALLBACK_FAILURE;
    }
    if (!c->handshake_completed) {
        c->handshake_completed = 1;
        if (c->is_server) {
            c->handshake_confirmed = 1;
        }
        pq_push_event(c, PQ_EV_HANDSHAKE_COMPLETED, -1, 0, 0);
    }
    return 0;
}

static int pq_handshake_confirmed_cb(ngtcp2_conn *conn, void *user_data) {
    (void)conn;
    pq_conn *c = (pq_conn *)user_data;
    c->handshake_confirmed = 1;
    return 0;
}

static int pq_stream_open_cb(ngtcp2_conn *conn, int64_t stream_id, void *user_data) {
    (void)conn;
    pq_conn *c = (pq_conn *)user_data;
    int created = 0;
    pq_stream *s = pq_stream_get_or_create(c, stream_id, &created);
    if (!s) return NGTCP2_ERR_CALLBACK_FAILURE;
    pq_push_event(c, PQ_EV_STREAM_OPENED, stream_id, 0, 0);
    return 0;
}

static int pq_recv_stream_data_cb(
    ngtcp2_conn *conn,
    uint32_t flags,
    int64_t stream_id,
    uint64_t offset,
    const uint8_t *data,
    size_t datalen,
    void *user_data,
    void *stream_user_data
) {
    (void)offset;
    (void)stream_user_data;
    pq_conn *c = (pq_conn *)user_data;
    int created = 0;
    pq_stream *s = pq_stream_get_or_create(c, stream_id, &created);
    if (!s) return NGTCP2_ERR_CALLBACK_FAILURE;

    if (s->rx_discarded) {
        if (datalen > 0) {
            ngtcp2_conn_extend_max_offset(conn, datalen);
        }
        if (flags & NGTCP2_STREAM_DATA_FLAG_FIN) {
            s->rx_fin = 1;
            s->rx_fin_delivered = 1;
        }
        return 0;
    }

    size_t off = 0;
    while (off < datalen) {
        if (!s->rx_tail || s->rx_tail->len == s->rx_tail->cap) {
            size_t rem = datalen - off;
            size_t hint = s->rx_tail ? (s->rx_tail->cap >= PQ_CHUNK_MED ? PQ_CHUNK_LARGE : PQ_CHUNK_MED) : rem;
            if (rem > hint) hint = rem;
            pq_chunk *ch = pq_chunk_alloc(c, hint);
            if (!ch) return NGTCP2_ERR_CALLBACK_FAILURE;
            if (s->rx_tail) {
                s->rx_tail->next = ch;
            } else {
                s->rx_head = ch;
            }
            s->rx_tail = ch;
        }
        size_t space = s->rx_tail->cap - s->rx_tail->len;
        size_t take = datalen - off;
        if (take > space) take = space;
        memcpy(s->rx_tail->data + s->rx_tail->len, data + off, take);
        s->rx_tail->len += (uint32_t)take;
        s->rx_bytes += take;
        off += take;
    }

    int got_new_fin = 0;
    if ((flags & NGTCP2_STREAM_DATA_FLAG_FIN) && !s->rx_fin) {
        s->rx_fin = 1;
        got_new_fin = 1;
    }

    if ((!s->readable_notified && (s->rx_bytes > 0 || s->rx_fin)) ||
        (got_new_fin && s->rx_partial_read && !s->rx_fin_notified)) {
        s->readable_notified = 1;
        s->rx_partial_read = 0;
        if (s->rx_fin) s->rx_fin_notified = 1;
        pq_push_event(c, PQ_EV_STREAM_READABLE, stream_id, 0, s->rx_fin ? 1u : 0u);
    }
    return 0;
}

static int pq_acked_stream_data_offset_cb(
    ngtcp2_conn *conn,
    int64_t stream_id,
    uint64_t offset,
    uint64_t datalen,
    void *user_data,
    void *stream_user_data
) {
    (void)conn;
    (void)offset;
    (void)stream_user_data;
    pq_conn *c = (pq_conn *)user_data;
    pq_stream *s = pq_stream_find(c, stream_id);
    if (!s || datalen == 0) return 0;

    size_t rem = (size_t)datalen;
    if (rem > s->tx_unacked) rem = s->tx_unacked;
    s->tx_unacked -= rem;

    while (rem > 0 && s->tx_head) {
        pq_chunk *ch = s->tx_head;
        uint32_t avail = ch->len - ch->pos;
        if (rem >= avail) {
            rem -= avail;
            s->tx_head = ch->next;
            if (s->tx_tail == ch) s->tx_tail = NULL;
            if (s->tx_send_chunk == ch) {
                s->tx_send_chunk = s->tx_head;
                s->tx_send_pos = 0;
            }
            pq_chunk_release(c, ch);
        } else {
            ch->pos += (uint32_t)rem;
            rem = 0;
        }
    }

    if (s->tx_write_stalled && s->tx_unacked < c->max_stream_tx_buf) {
        s->tx_write_stalled = 0;
        pq_push_event(c, PQ_EV_STREAM_WRITABLE, stream_id, 0, 0);
    }
    return 0;
}

static int pq_extend_max_stream_data_cb(
    ngtcp2_conn *conn,
    int64_t stream_id,
    uint64_t max_data,
    void *user_data,
    void *stream_user_data
) {
    (void)conn;
    (void)max_data;
    (void)stream_user_data;
    pq_conn *c = (pq_conn *)user_data;
    pq_stream *s = pq_stream_find(c, stream_id);
    if (!s) return 0;
    if (s->tx_blocked) {
        pq_blocked_remove(c, s);
        pq_writable_add(c, s);
        pq_push_event(c, PQ_EV_STREAM_WRITABLE, stream_id, 0, 0);
    }
    return 0;
}

static int pq_stream_reset_cb(
    ngtcp2_conn *conn,
    int64_t stream_id,
    uint64_t final_size,
    uint64_t app_error_code,
    void *user_data,
    void *stream_user_data
) {
    (void)final_size;
    (void)stream_user_data;
    pq_conn *c = (pq_conn *)user_data;
    pq_stream *s = pq_stream_get_or_create(c, stream_id, NULL);
    if (s) {
        size_t discarded = pq_stream_free_rx(c, s);
        if (discarded > 0) {
            ngtcp2_conn_extend_max_offset(conn, discarded);
        }
        s->peer_reset = 1;
        s->peer_reset_code = app_error_code;
        s->rx_fin = 1;
        s->rx_fin_delivered = 1;
    }
    pq_push_event(c, PQ_EV_STREAM_RESET, stream_id, app_error_code, 0);
    return 0;
}

static int pq_recv_stop_sending_cb(
    ngtcp2_conn *conn,
    int64_t stream_id,
    uint64_t app_error_code,
    void *user_data,
    void *stream_user_data
) {
    (void)conn;
    (void)stream_user_data;
    pq_conn *c = (pq_conn *)user_data;
    pq_stream *s = pq_stream_get_or_create(c, stream_id, NULL);
    if (s) {
        s->peer_stop_sending = 1;
        s->peer_stop_sending_code = app_error_code;
    }
    pq_push_event(c, PQ_EV_STREAM_STOP_SENDING, stream_id, app_error_code, 0);
    return 0;
}

static void pq_stream_unlink_and_free(pq_conn *c, pq_stream *target) {
    if (!c->buckets || c->bucket_cap == 0 || !target) return;
    size_t bi = pq_stream_hash(target->id) & (c->bucket_cap - 1u);
    pq_stream **pp = &c->buckets[bi];
    while (*pp) {
        if (*pp == target) {
            *pp = target->hash_next;
            c->stream_count--;
            pq_stream_free_all(c, target);
            return;
        }
        pp = &(*pp)->hash_next;
    }
}

static void pq_tomb_push_or_evict(pq_conn *c, pq_stream *s) {
    if (s->in_tombstone) return;
    pq_writable_remove(c, s);
    pq_blocked_remove(c, s);
    s->w_prev = c->tomb_tail;
    s->w_next = NULL;
    if (c->tomb_tail) {
        c->tomb_tail->w_next = s;
    } else {
        c->tomb_head = s;
    }
    c->tomb_tail = s;
    s->in_tombstone = 1;
    c->tomb_count++;
    while (c->tomb_count > PQ_MAX_CLOSED_TOMBSTONES && c->tomb_head) {
        pq_stream *oldest = c->tomb_head;
        pq_stream_unlink_and_free(c, oldest);
    }
}

static int pq_stream_close_cb(
    ngtcp2_conn *conn,
    uint32_t flags,
    int64_t stream_id,
    uint64_t app_error_code,
    void *user_data,
    void *stream_user_data
) {
    (void)flags;
    (void)stream_user_data;
    pq_conn *c = (pq_conn *)user_data;
    pq_stream *s = pq_stream_find(c, stream_id);
    int is_local = ((uint32_t)(stream_id & 1) == c->is_server);
    int is_uni = ((stream_id & 2) != 0);
    if (!is_local) {
        if (is_uni) {
            ngtcp2_conn_extend_max_streams_uni(conn, 1);
        } else {
            ngtcp2_conn_extend_max_streams_bidi(conn, 1);
        }
    }
    if (s) {
        s->closed = 1;
        s->tx_closed = 1;
        pq_stream_free_tx(c, s);
        int rx_done = (is_local && is_uni) || (s->rx_bytes == 0 && s->rx_fin_delivered);
        if (rx_done) {
            if (!s->peer_reset && !s->peer_stop_sending) {
                pq_stream_unlink_and_free(c, s);
            } else {
                size_t discarded = pq_stream_free_rx(c, s);
                if (discarded > 0) {
                    ngtcp2_conn_extend_max_offset(conn, discarded);
                }
                pq_tomb_push_or_evict(c, s);
            }
        }
    }
    pq_push_event(c, PQ_EV_STREAM_CLOSED, stream_id, app_error_code, 0);
    return 0;
}
